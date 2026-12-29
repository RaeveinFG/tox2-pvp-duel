// Turns the title menu's Download Shop entry (relabelled "Versus") into the way into Versus: its "Quit game and connect
// to PlayStation Store?" prompt is skipped, and in Vanilla the pick also switches the game to Versus.
//
// The title menu is a script; it calls natives by index through the dispatcher fn_003f4110 (call site 0x003f4370,
// index * 4 in r20). Found with a native trace (2026-12-18):
//   #546 fn_0046afa0  opens the Yes/No window; script arguments: two guest text pointers and flags 0x1400
//   #549 fn_0046af14  after the window closes: 1 = closed
//   #548 fn_0046aaf4  the option picked: 0 = Yes, 1 = No
// For the store prompt, #546 is not run, and the next #549 / #548 answer "closed" and "Yes".

#include "core/versus_title.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <format>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/duel_camera.h"
#include "core/game_mode.h"
#include "hle/hle.h"
#include "core/log.h"
#include "core/guest_memory.h"
#include "core/threads.h"
#include "tox2/field_hold.h"
#include "tox2/versus_combo.h"

namespace tox2 {
namespace {

constexpr std::uint32_t kOpenPrompt = 546;
constexpr std::uint32_t kPromptClosed = 549;
constexpr std::uint32_t kPromptChoice = 548;
constexpr std::uint32_t kChoiceYes = 0;
constexpr std::uint32_t kTextMax = 256;
// Research: #1141 fn_00466154 starts a battle from a script. Its one argument points to a 0x28-byte request: +0x00 a
// word, +0x04..+0x06 bytes, +0x08 the battle type, then up to three (+0x0c/+0x18, +0x10/+0x1c, +0x14/+0x20) pairs and
// two bytes at +0x26/+0x27. Logged to learn the values a field battle uses.
constexpr std::uint32_t kStartBattle = 1141;
constexpr std::uint32_t kBattleRequestSize = 0x28;

// Set when the store prompt was skipped; the two result natives then answer for it. Guest thread only, but atomic
// because a save load on another thread may reset it.
std::atomic<int> g_answers_pending{0};

std::string guestText(const std::uint8_t* base, std::uint32_t addr) {
    std::string text;
    if (addr == 0) return text;
    for (std::uint32_t i = 0; i < kTextMax; ++i) {
        const auto c = static_cast<char>(base[addr + i]);
        if (c == '\0') break;
        text.push_back(c);
    }
    return text;
}

// The native table (OPD pointers by index), from the title-menu research.
constexpr std::uint32_t kNativeTable = 0x010f0860;
constexpr std::size_t kRequestWords = kBattleRequestSize / 4;
static_assert(std::tuple_size_v<BattleRequest> == kRequestWords);
// The train battle's request, logged 2026-12-18: encounter 0x8e7fe, type 0, one slot (0x4b5, 2).
constexpr std::array<std::uint32_t, kRequestWords> kTrainRequest = {0x0008e7fe, 1, 0, 0x4b5, 0, 0, 2, 0, 0, 0};

// Set from the window or render thread, taken on the game thread.
std::mutex g_battle_mutex;
std::optional<BattleRequest> g_battle_queued;
std::atomic<bool> g_battle_pending{false};

// fn_007e65a4() frees every file nobody holds any more. The game itself keeps them until another one needs the room.
constexpr std::uint32_t kDropUnusedFilesOpd = 0x010bdfd8;
std::atomic<bool> g_drop_files_pending{false};

void dropUnusedFiles(Tox2PpuContext* ctx, std::uint8_t* base) {
    if (!g_drop_files_pending.exchange(false)) return;
    const Tox2PpuContext saved = *ctx;
    callGuestFunction(ctx, base, kDropUnusedFilesOpd, {});
    *ctx = saved;
    logInfo("VERSUS: files the game no longer used thrown out");
}

// fn_0028d7d4() takes all enemies off the field and gives back the table of their places: the game calls it when a
// battle begins. fn_0028dd5c(record, answer) loads that table and puts them out, after a change of map and after a
// battle. It sets the second byte of the answer while the table is still on its way, and the game asks again. Both only
// in the state 0x400 of fn_001f0974(), without an event, a menu or a battle: the game asks for the same one before it
// brings a beaten enemy back.
constexpr std::uint32_t kTakeEnemiesAwayOpd = 0x0108cdc0;
constexpr std::uint32_t kPutEnemiesOutOpd = 0x0108cdc8;
constexpr std::uint32_t kArrivalBytes = 0x98;   // the record: the name of the map first, then
constexpr std::uint32_t kArrivalOnMap = 0x40;   // set on every map
constexpr std::uint32_t kArrivalBack = 0x94;    // the party comes back from a battle
constexpr std::uint32_t kArrivalAfresh = 0x95;  // forgets who was picked before, for a new map
constexpr std::uint32_t kMapNameBytes = 0x20;
constexpr std::uint32_t kEnemiesStanding = 0x010fd8cc;  // how many
constexpr std::uint32_t kGameStateOpd = 0x01089168;
constexpr std::uint32_t kFieldIsFree = 0x400;
constexpr std::uint32_t kMapName = 0x01103934;  // of the map the party is on
// Somebody waits for the map to be there with its party (awaitField), and whether it is.
std::atomic<bool> g_field_awaited{false};
std::atomic<bool> g_field_there{false};
std::atomic<bool> g_title_counts{false};

// The title is a map like any other, and a match of a player without a save starts from it. When nobody presses
// anything it changes to itself every 47 s, behind the Versus pages too, and a battle asked for in that half second
// would meet the change of map. It never is in the state kFieldIsFree: its menu is one long event. The game keeps what
// it is doing in a row of bytes, which fn_001f0974() reads as well.
constexpr std::string_view kTitleMap = "TOW_TTL";
constexpr std::uint32_t kGameStateCell = 0x3700;  // below the TOC: the address of those bytes
constexpr std::uint32_t kScene = 3;               // 1 while the title stands, 2 on the way to another map, 0 between
constexpr std::uint32_t kMapLoads = 0x11;

bool onTitle(const std::uint8_t* base) {
    return std::string_view(reinterpret_cast<const char*>(base + kMapName), kTitleMap.size()) == kTitleMap;
}

bool titleStands(const std::uint8_t* base) {
    const std::uint32_t state = tox2Read32(base, tox2Read32(base, kGameStateOpd + 4) - kGameStateCell);
    return onTitle(base) && tox2Read8(base, state + kScene) == 1 && tox2Read8(base, state + kMapLoads) == 0;
}

void updateFieldEnemies(Tox2PpuContext* ctx, std::uint8_t* base) {
    const auto* map = reinterpret_cast<const char*>(base + kMapName);
    const std::uint32_t standing = tox2Read32(base, kEnemiesStanding);
    const bool away = versusMode() && standing != 0;
    const int back = away ? -1 : tox2EnemiesLeftOut(map);
    const bool awaited = g_field_awaited.load();
    if (!away && back < 0 && !awaited) return;
    const Tox2PpuContext saved = *ctx;
    const bool free = (callGuestFunction(ctx, base, kGameStateOpd, {kFieldIsFree}) & 0xff) != 0;
    if (awaited && (free || (g_title_counts.load() && titleStands(base)))) {
        g_field_there.store(true);
        g_field_awaited.store(false);
    }
    if (free && away) {
        callGuestFunction(ctx, base, kTakeEnemiesAwayOpd, {});
        tox2EnemiesTakenAway(map);
        logInfo("VERSUS: {} enemies of {} taken off the field", standing, map);
    } else if (free && back >= 0) {
        const std::uint32_t record = static_cast<std::uint32_t>(ctx->gpr[1] & ~std::uint64_t{15}) - 0x200;
        const std::uint32_t answer = record + kArrivalBytes;
        for (std::uint32_t i = 0; i <= kArrivalBytes; i += 4) tox2Write32(base, record + i, 0);
        for (std::uint32_t i = 0; i + 1 < kMapNameBytes && map[i] != 0; ++i) tox2Write8(base, record + i, map[i]);
        tox2Write8(base, record + kArrivalOnMap, 1);
        tox2Write8(base, record + kArrivalBack, back);
        tox2Write8(base, record + kArrivalAfresh, back == 0);
        ctx->gpr[1] = record - 0x10;
        callGuestFunction(ctx, base, kPutEnemiesOutOpd, {record, answer});
        if (tox2Read8(base, answer + 1) == 0) {
            tox2ProtectParty();
            logInfo("VERSUS: {} enemies of {} are back on the field", tox2Read32(base, kEnemiesStanding), map);
        }
    }
    *ctx = saved;
}

// Nobody stands on the field from the moment Versus is picked, and everybody is back at once when it is left
// (RaeveinFG, 2026-12-26). Also takes away a beaten enemy that comes back meanwhile.
// The enemies run scripts of their own, and one that goes while its script runs stops the game. So the change waits for
// the place between two frames where the game asks for the system's callbacks.
void queueFieldEnemies(std::uint8_t* base) {
    static bool queued = false;  // only the game's thread comes here
    const bool wanted = versusMode() ? tox2Read32(base, kEnemiesStanding) != 0
                                     : tox2EnemiesLeftOut(reinterpret_cast<const char*>(base + kMapName)) >= 0;
    if ((!wanted && !g_field_awaited.load()) || queued) return;
    queued = true;
    queueSysutilCall([](Tox2PpuContext* ctx, std::uint8_t* memory) {
        queued = false;
        updateFieldEnemies(ctx, memory);
    });
}

// fn_000391e4(handle, const float* xyz) sets the position kept behind the actor's position handle (*(actor + 0x50));
// the actor's +0xe8/+0xec/+0xf0 is a copy the game refreshes from it (BATTLE-SLICE.md section 2).
constexpr std::uint32_t kSetPositionOpd = 0x0107f938;
struct ActorMove {
    std::uint32_t actor = 0;
    bool shrink = false;  // instead of a move: scale the model down out of sight
    std::array<std::uint32_t, 3> position{};
    std::uint32_t face_like = 0;
    bool turn_around = false;
};
// The handle's scale, (x, y, z, 0): fn_0003903c / fn_0003908c. Not 0, which a matrix inverse would divide by.
constexpr std::uint32_t kSetScaleOpd = 0x0107f918;
constexpr float kShrunkScale = 0.001f;
// The handle's rotation, read 2026-12-18 from Jude and the arena's enemy: (x, y, z) angles in radians, then a fourth
// value that differs by size (Jude 1.0, the enemy 1.2), so only the angles are taken.
// The pair before it (fn_00038f90 / fn_00038fe0) must not be written back: doing so broke the model.
constexpr std::uint32_t kGetRotationOpd = 0x0107f920;  // fn_000390e8
constexpr std::uint32_t kSetRotationOpd = 0x0107f928;  // fn_00039138

float bitsToFloat(std::uint32_t bits) {
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}
std::vector<ActorMove> g_moves_queued;  // under g_battle_mutex
std::atomic<bool> g_move_pending{false};

void runQueuedMove(Tox2PpuContext* ctx, std::uint8_t* base) {
    if (!g_move_pending.exchange(false)) return;
    std::vector<ActorMove> moves;
    {
        const std::lock_guard lock(g_battle_mutex);
        moves.swap(g_moves_queued);
    }
    for (const ActorMove& move : moves) {
        const std::uint32_t handle = tox2Read32(base, move.actor + 0x50);
        if (handle == 0) {
            logInfo("VERSUS: actor {:#x} has no position handle, not moved", move.actor);
            continue;
        }
        const Tox2PpuContext saved = *ctx;
        const auto top = static_cast<std::uint32_t>(ctx->gpr[1] & ~std::uint64_t{15});
        const std::uint32_t xyz = top - 0x100;
        if (move.shrink) {
            std::uint32_t bits = 0;
            std::memcpy(&bits, &kShrunkScale, sizeof bits);
            for (std::uint32_t i = 0; i < 3; ++i) tox2Write32(base, xyz + (i * 4), bits);
            tox2Write32(base, xyz + 12, 0);
            ctx->gpr[1] = xyz - 0x10;
            callGuestFunction(ctx, base, kSetScaleOpd, {handle, xyz});
            *ctx = saved;
            logInfo("VERSUS: actor {:#x} shrunk through handle {:#x}", move.actor, handle);
            continue;
        }
        for (std::uint32_t i = 0; i < 3; ++i) {
            tox2Write32(base, xyz + (i * 4), move.position[i]);
            tox2Write32(base, move.actor + 0xe8 + (i * 4), move.position[i]);
        }
        tox2Write32(base, xyz + 12, 0);
        ctx->gpr[1] = xyz - 0x10;
        callGuestFunction(ctx, base, kSetPositionOpd, {handle, xyz});
        const std::uint32_t like_handle = move.face_like != 0 ? tox2Read32(base, move.face_like + 0x50) : 0;
        if (like_handle != 0) {
            const auto own = static_cast<std::uint32_t>(callGuestFunction(ctx, base, kGetRotationOpd, {handle}));
            std::array<std::uint32_t, 4> rotation{};
            for (std::uint32_t i = 0; i < 4; ++i) rotation[i] = tox2Read32(base, own + (i * 4));
            // The facing is taken from the actor the first time it is asked for in a battle (its handle changes
            // with the battle) and kept: the hidden arena enemy turns during the duel, and a Training reset later
            // copied that turn, leaving the players facing away from each other (2026-12-20).
            static std::uint32_t kept_handle = 0;
            static std::array<std::uint32_t, 3> kept_rotation{};
            if (like_handle != kept_handle) {
                const auto like =
                        static_cast<std::uint32_t>(callGuestFunction(ctx, base, kGetRotationOpd, {like_handle}));
                for (std::uint32_t i = 0; i < 3; ++i) kept_rotation[i] = tox2Read32(base, like + (i * 4));
                kept_handle = like_handle;
            }
            for (std::uint32_t i = 0; i < 3; ++i) rotation[i] = kept_rotation[i];
            if (move.turn_around) {
                // The second value is the turn about the vertical axis (radians).
                constexpr float kPi = 3.14159265f;
                float yaw = bitsToFloat(rotation[1]) + kPi;
                if (yaw > kPi) yaw -= 2.0f * kPi;
                std::uint32_t bits = 0;
                std::memcpy(&bits, &yaw, sizeof bits);
                rotation[1] = bits;
            }
            for (std::uint32_t i = 0; i < 4; ++i) tox2Write32(base, xyz + (i * 4), rotation[i]);
            callGuestFunction(ctx, base, kSetRotationOpd, {handle, xyz});
            logInfo("VERSUS: actor {:#x} turned to ({:.3f} {:.3f} {:.3f})", move.actor, bitsToFloat(rotation[0]),
                    bitsToFloat(rotation[1]), bitsToFloat(rotation[2]));
        }
        *ctx = saved;
        logInfo("VERSUS: actor {:#x} moved through handle {:#x}", move.actor, handle);
        if (move.actor == versusActor(0) || move.actor == versusActor(1)) {
            startDuelCamera();
            resetChaseLinks();
        }
    }
}

// TOX2_BATTLE_TEST=1 uses the train request; a comma-separated list of hex words replaces it from the start.
std::array<std::uint32_t, kRequestWords> testRequest() {
    std::array<std::uint32_t, kRequestWords> words = kTrainRequest;
    const char* value = std::getenv("TOX2_BATTLE_TEST");  // NOLINT(concurrency-mt-unsafe): only read, never set
    if (value == nullptr || value[1] == '\0') return words;
    std::size_t i = 0;
    for (const char* p = value; *p != '\0' && i < words.size();) {
        char* end = nullptr;
        words[i++] = static_cast<std::uint32_t>(std::strtoul(p, &end, 16));
        if (end == p) break;
        p = *end == ',' ? end + 1 : end;
    }
    return words;
}

bool isStorePrompt(const std::string& text) { return text.find("PlayStation") != std::string::npos; }

}  // namespace

bool titleOnScreen() {
    const GuestMemory& memory = process().memory;
    if (!memory.isCommitted(kMapName, kMapNameBytes) || !memory.isCommitted(kGameStateOpd, 8)) return false;
    const std::uint8_t* const base = memory.base();
    if (!onTitle(base)) return false;
    const std::uint32_t cell = tox2Read32(base, kGameStateOpd + 4) - kGameStateCell;
    if (!memory.isCommitted(cell, 4) || !memory.isCommitted(tox2Read32(base, cell), kMapLoads + 1)) return false;
    return titleStands(base);
}

bool handleScriptNative(Tox2PpuContext* ctx, std::uint8_t* base, std::uint32_t index) {
    // Research (TOX2_TRACE_NATIVES=1): logs each script native the first time it is called, and then again after
    // 2 s without it, to find the natives a menu action runs.
    static const bool trace = std::getenv("TOX2_TRACE_NATIVES") != nullptr;  // NOLINT(concurrency-mt-unsafe)
    if (trace) {
        static std::array<std::chrono::steady_clock::time_point, 4096> last{};
        const auto now = std::chrono::steady_clock::now();
        if (index < last.size()) {
            if (now - last[index] > std::chrono::seconds(2)) logInfo("NATIVE: #{}", index);
            last[index] = now;
        }
    }
    // The battle test runs here, where the field scripts call their natives every frame and where a scripted
    // battle calls #1141 itself; the native that brought us here then runs as usual.
    if (index != kStartBattle) {
        dropUnusedFiles(ctx, base);
        queueFieldEnemies(base);
        runQueuedBattle(ctx, base);
        runQueuedMove(ctx, base);
    }
    if (index == kStartBattle) {
        const std::uint32_t args = tox2Read32(base, static_cast<std::uint32_t>(ctx->gpr[3]) + 0xc);
        const std::uint32_t request = tox2Read32(base, args);
        std::string words;
        for (std::uint32_t off = 0; off < kBattleRequestSize; off += 4) {
            words += std::format(" {:08x}", tox2Read32(base, request + off));
        }
        logInfo("VERSUS: battle request at {:#x}:{}", request, words);
        return false;
    }
    if (index == kOpenPrompt) {
        const std::uint32_t args = tox2Read32(base, static_cast<std::uint32_t>(ctx->gpr[3]) + 0xc);
        const std::string first = guestText(base, tox2Read32(base, args));
        const std::string second = guestText(base, tox2Read32(base, args + 4));
        if (!isStorePrompt(first) && !isStorePrompt(second)) {
            logInfo("VERSUS: prompt kept: \"{}\" / \"{}\"", first, second);
            return false;
        }
        // The entry reads "Versus" in both modes, so in Vanilla it switches the game to Versus (every Versus feature
        // checks the mode while running) and then opens the Versus menu as usual. Leaving that menu switches back
        // (DebugOverlay::leaveVersus).
        if (!versusMode()) {
            setGameMode(GameMode::Versus);
            logInfo("VERSUS: title entry picked in Vanilla, switched to Versus");
        }
        logInfo("VERSUS: store prompt skipped, answering Yes");
        g_answers_pending.store(2);
        ctx->gpr[3] = 0;
        return true;
    }
    if ((index == kPromptClosed || index == kPromptChoice) && g_answers_pending.load() > 0) {
        g_answers_pending.fetch_sub(1);
        ctx->gpr[3] = index == kPromptClosed ? 1 : kChoiceYes;
        return true;
    }
    return false;
}

bool battleTestEnabled() {
    static const bool enabled = std::getenv("TOX2_BATTLE_TEST") != nullptr;  // NOLINT(concurrency-mt-unsafe)
    return enabled;
}

void awaitField(bool title_too) {
    g_field_there.store(false);
    g_title_counts.store(title_too);
    g_field_awaited.store(true);
}
bool fieldIsThere() { return g_field_there.load(); }

void requestBattle(const BattleRequest& request) {
    {
        const std::lock_guard lock(g_battle_mutex);
        g_battle_queued = request;
    }
    g_battle_pending = true;
    logInfo("VERSUS: battle queued, encounter {:#x}", request[0]);
}

void requestUnusedFilesDropped() { g_drop_files_pending = true; }

void requestActorMove(std::uint32_t actor, const std::array<std::uint32_t, 3>& position, std::uint32_t face_like,
                      bool turn_around) {
    {
        const std::lock_guard lock(g_battle_mutex);
        const ActorMove move{.actor = actor, .position = position, .face_like = face_like, .turn_around = turn_around};
        // A move still waiting for the same actor is replaced, so a caller asking every frame (the Local VS flee)
        // never builds up a queue.
        const auto waiting =
                std::find_if(g_moves_queued.begin(), g_moves_queued.end(),
                             [actor](const ActorMove& queued) { return queued.actor == actor && !queued.shrink; });
        if (waiting != g_moves_queued.end()) {
            *waiting = move;
        } else {
            g_moves_queued.push_back(move);
        }
    }
    g_move_pending = true;
}

void requestActorShrink(std::uint32_t actor) {
    {
        const std::lock_guard lock(g_battle_mutex);
        g_moves_queued.push_back(ActorMove{.actor = actor, .shrink = true});
    }
    g_move_pending = true;
}

void requestTestBattle() {
    if (battleTestEnabled()) requestBattle(testRequest());
}

void runQueuedBattle(Tox2PpuContext* ctx, std::uint8_t* base) {
    if (!g_battle_pending.load() || (onTitle(base) && !titleStands(base))) return;
    g_battle_pending.store(false);
    BattleRequest words{};
    {
        const std::lock_guard lock(g_battle_mutex);
        if (!g_battle_queued) return;
        words = *g_battle_queued;
        g_battle_queued.reset();
    }
    const Tox2PpuContext saved = *ctx;
    // The script command reads its argument through the script VM: *(vm + 0xc) -> argument list, whose first entry
    // points to the request. All three go below the current stack pointer, under the frame the call reserves.
    const auto top = static_cast<std::uint32_t>(ctx->gpr[1] & ~std::uint64_t{15});
    const std::uint32_t vm = top - 0x200;
    const std::uint32_t args = vm + 0x40;
    const std::uint32_t request = vm + 0x80;
    for (std::uint32_t i = 0; i < kRequestWords; ++i) tox2Write32(base, request + (i * 4), words[i]);
    tox2Write32(base, vm + 0xc, args);
    tox2Write32(base, args, request);
    ctx->gpr[1] = vm - 0x10;
    const std::uint32_t opd = tox2Read32(base, kNativeTable + (kStartBattle * 4));
    logInfo("VERSUS: battle {:08x} type {} slot ({:#x}, {}) through #{} opd {:#x}", words[0], words[2], words[3],
            words[6], kStartBattle, opd);
    requestPvpNewBattle();
    callGuestFunction(ctx, base, opd, {vm});
    // Everything comes back, the dispatcher's pending jump (jump_target / jump_site) included: the native that
    // brought us here runs next from that state.
    *ctx = saved;
    logInfo("VERSUS: battle requested");
}

void logBattleSettings(const Tox2PpuContext* ctx, const std::uint8_t* base) {
    // Cells of the main TOC (r2 at the battle helpers): -0x6a24 -> the slot block (type, then (a, b) per slot);
    // +0x4140 -> the encounter word; +0x4144..+0x4154 -> the flag bytes #1141 copies from request +0x04..+0x06,
    // +0x26, +0x27.
    const auto toc = static_cast<std::uint32_t>(ctx->gpr[2]);
    const std::uint32_t block = tox2Read32(base, toc - 0x6a24);
    std::string slots;
    for (std::uint32_t off = 0; off < 0x1c; off += 4) slots += std::format(" {:x}", tox2Read32(base, block + off));
    std::string flags;
    for (std::uint32_t cell = 0x424c; cell <= 0x425c; cell += 4) {
        flags += std::format(" {:x}", base[tox2Read32(base, toc + cell)]);
    }
    logInfo("VERSUS: battle switch from {:#x}: encounter {:x}, block{}, flags{}", static_cast<std::uint32_t>(ctx->lr),
            tox2Read32(base, tox2Read32(base, toc + 0x4248)), slots, flags);
}

}  // namespace tox2
