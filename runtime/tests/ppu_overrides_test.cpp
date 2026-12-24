// Self-checking tests for the hand-written replacements of recompiled guest functions. The overrides are linked
// against fakes of the guest functions they call, so no generated tree is needed. Each ATRAC case runs in Legacy and
// in Split2, where every lv2 call the override makes must open its own kernel section; the save DLC check makes no lv2
// call and runs once.

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include "core/fight_random.h"
#include "core/game_mode.h"
#include "core/guest_fighter.h"
#include "core/guest_memory.h"
#include "core/log.h"
#include "core/match_rounds.h"
#include "core/state_hash.h"
#include "core/threads.h"
#include "core/versus_rules.h"
#include "core/voice_clock.h"
#include "lv2/sys_sync.h"
#include "tox2/body_push.h"
#include "tox2/versus_combo.h"
#include "tox2/field_hold.h"
#include "tox2/field_hud.h"
#include "tox2/pvp_ai_skip.h"
#include "tox2/ppu_context.h"

namespace {

int g_passed;
int g_failed;

#define CHECK(cond)                                                                \
    do {                                                                           \
        if (cond) {                                                                \
            g_passed++;                                                            \
        } else {                                                                   \
            g_failed++;                                                            \
            std::fprintf(stderr, "check failed (line %d): %s\n", __LINE__, #cond); \
        }                                                                          \
    } while (0)

constexpr std::uint32_t kCellOk = 0;
constexpr std::uint32_t kSyncPriority = 2;
constexpr std::uint32_t kSyncNotRecursive = 0x20;

// obj layout of the ATRAC stream object (guest offsets).
constexpr std::uint32_t kObjParent = 0x4;
constexpr std::uint32_t kObjDecoder = 0x208;
constexpr std::uint32_t kObjStop = 0x218;
constexpr std::uint32_t kObjMutex = 0x21c;
constexpr std::uint32_t kObjCond = 0x220;
constexpr std::uint32_t kObjRing = 0x224;
constexpr std::uint32_t kObjBufferSize = 0x228;
constexpr std::uint32_t kObjStreaming = 0x230;
constexpr std::uint32_t kObjRingFill = 0x234;
constexpr std::uint32_t kObjFlag = 0x244;
constexpr std::uint32_t kObjStaging = 0x24c;
constexpr std::uint32_t kObjStagingCap = 0x250;
constexpr std::uint32_t kObjStagingFill = 0x254;

// What the fakes of the guest functions saw. Only the one guest thread of a case runs at a time.
struct FakeState {
    std::uint32_t mutex_id = 0;
    int copy_calls = 0;
    std::uint32_t copy_dest = 0;
    std::uint32_t copy_n = 0;
    // Result of sys_mutex_trylock on the stream mutex from inside the copy.
    std::uint32_t copy_trylock = 0xffffffff;
    int free_staging_calls = 0;

    // Guest address of the stream object, for the fakes that look into it.
    std::uint32_t obj = 0;
    // fn_00955eb8 runs on the loader thread right before the loader takes the mutex.
    std::function<void()> free_space_hook;

    // imp_00c900e8 (SetData): its arguments, and the object as the call saw it.
    int set_data_calls = 0;
    std::uint64_t set_data_args[5] = {};  // r3..r7
    std::uint32_t set_data_flag = 0xffffffff;
    std::uint32_t set_data_ring_fill = 0xffffffff;
    std::uint32_t set_data_trylock = 0xffffffff;
    std::uint64_t set_data_result = 0;
    // Runs inside SetData, after the observations above.
    std::function<void()> set_data_hook;

    int release_decoder_calls = 0;  // imp_00c90108
    int teardown_end_calls = 0;     // imp_00c908e8, the last import of the function
    int unexpected_import_calls = 0;
};
FakeState g_fake;

// What the fakes called by the save DLC check (fn_00523fb8) saw and answer.
struct DlcFakeState {
    std::uint32_t items_begin = 0;  // guest address of the item id array the save's DLC set expands to
    std::uint32_t items_end = 0;
    std::uint32_t licensed_count = 2;  // fn_001da10c: number of installed DLC
    std::uint32_t unlicensed_id = 0;   // fn_00522b44 answers "not found" (the count) for this id
    int lookups = 0;
    int frees = 0;
    std::uint32_t freed = 0;
};
DlcFakeState g_dlc;

// Runs a lv2 call as the guest would: number in r11, arguments in r3..r5.
std::uint32_t guestSyscall(Tox2PpuContext* ctx, std::uint8_t* base, std::uint32_t number, std::uint64_t r3,
                           std::uint64_t r4 = 0, std::uint64_t r5 = 0) {
    ctx->gpr[11] = number;
    ctx->gpr[3] = r3;
    ctx->gpr[4] = r4;
    ctx->gpr[5] = r5;
    tox2Syscall(ctx, base, 0x10000);
    return static_cast<std::uint32_t>(ctx->gpr[3]);
}

}  // namespace

// Fakes of the guest functions that the loader override calls. They keep the callee-saved registers.
extern "C" {

// fn_00985a08(dest, src, n): a memcpy in guest memory that records where the bytes went and whether the stream mutex
// was free, as seen by the copying thread itself. A trylock that succeeds leaves no hold behind.
TOX2_PPU_FUNC(fn_00985a08) {
    const auto dest = static_cast<std::uint32_t>(ctx->gpr[3]);
    const auto src = static_cast<std::uint32_t>(ctx->gpr[4]);
    const auto n = static_cast<std::uint32_t>(ctx->gpr[5]);
    g_fake.copy_calls++;
    g_fake.copy_dest = dest;
    g_fake.copy_n = n;
    std::memcpy(base + dest, base + src, n);
    g_fake.copy_trylock = guestSyscall(ctx, base, 103, g_fake.mutex_id);
    if (g_fake.copy_trylock == kCellOk) guestSyscall(ctx, base, 104, g_fake.mutex_id);
    ctx->gpr[3] = dest;
}

// fn_00955eb8: free space in the ring; always enough.
TOX2_PPU_FUNC(fn_00955eb8) {
    (void)base;
    if (g_fake.free_space_hook) g_fake.free_space_hook();
    ctx->gpr[3] = 0x7fffffffu;
}

// fn_00954a08: frees the staging buffer.
TOX2_PPU_FUNC(fn_00954a08) {
    (void)base;
    g_fake.free_staging_calls++;
    ctx->gpr[3] = 0;
}

// The import trampolines store the TOC pointer at r1+0x28, where the body reloads it from after the call.
#define SAVE_TOC() tox2Write64(base, static_cast<std::uint32_t>(ctx->gpr[1] + 0x28), ctx->gpr[2])

// imp_00c900e8: SetData. Records its arguments and the object, and tries the stream mutex from the calling context.
TOX2_PPU_FUNC(imp_00c900e8) {
    SAVE_TOC();
    g_fake.set_data_calls++;
    for (int i = 0; i < 5; i++) g_fake.set_data_args[i] = ctx->gpr[3 + i];
    g_fake.set_data_flag = tox2Read32(base, g_fake.obj + kObjFlag);
    g_fake.set_data_ring_fill = tox2Read32(base, g_fake.obj + kObjRingFill);
    g_fake.set_data_trylock = guestSyscall(ctx, base, 103, g_fake.mutex_id);
    if (g_fake.set_data_trylock == kCellOk) guestSyscall(ctx, base, 104, g_fake.mutex_id);
    if (g_fake.set_data_hook) g_fake.set_data_hook();
    ctx->gpr[3] = g_fake.set_data_result;
}

TOX2_PPU_FUNC(imp_00c90108) {
    SAVE_TOC();
    g_fake.release_decoder_calls++;
    ctx->gpr[3] = 0;
}

TOX2_PPU_FUNC(imp_00c908e8) {
    SAVE_TOC();
    g_fake.teardown_end_calls++;
    ctx->gpr[3] = 0;
}

// The decoder setup links against these imports too, but the cases stop before any of them is reached.
#define UNEXPECTED_IMPORT(name)           \
    TOX2_PPU_FUNC(name) {                 \
        SAVE_TOC();                       \
        g_fake.unexpected_import_calls++; \
        ctx->gpr[3] = 0;                  \
    }
UNEXPECTED_IMPORT(imp_00c90028)
UNEXPECTED_IMPORT(imp_00c90048)
UNEXPECTED_IMPORT(imp_00c90068)
UNEXPECTED_IMPORT(imp_00c90088)
UNEXPECTED_IMPORT(imp_00c900a8)
UNEXPECTED_IMPORT(imp_00c900c8)
UNEXPECTED_IMPORT(imp_00c90128)
UNEXPECTED_IMPORT(imp_00c90148)
UNEXPECTED_IMPORT(imp_00c90168)
UNEXPECTED_IMPORT(imp_00c90188)
UNEXPECTED_IMPORT(imp_00c901a8)
UNEXPECTED_IMPORT(imp_00c901c8)
UNEXPECTED_IMPORT(imp_00c901e8)

TOX2_PPU_FUNC(fn_00956a00);
TOX2_PPU_FUNC(fn_00955f50);

// Fakes of the guest functions the save DLC check calls.

// fn_005333d8: the item manager.
TOX2_PPU_FUNC(fn_005333d8) {
    (void)base;
    ctx->gpr[3] = 0x10;
}

// fn_0053c81c(mgr, vector, save): fills the vector (begin at +4, end at +8) with the ids of the save's DLC items.
TOX2_PPU_FUNC(fn_0053c81c) {
    const auto vec = static_cast<std::uint32_t>(ctx->gpr[4]);
    tox2Write32(base, vec + 4, g_dlc.items_begin);
    tox2Write32(base, vec + 8, g_dlc.items_end);
}

// fn_00522b44(out, id): the index of the installed DLC that owns the item, or the DLC count when none does.
TOX2_PPU_FUNC(fn_00522b44) {
    const auto out = static_cast<std::uint32_t>(ctx->gpr[3]);
    const auto id = static_cast<std::uint32_t>(ctx->gpr[4]);
    g_dlc.lookups++;
    tox2Write32(base, out, id == g_dlc.unlicensed_id ? g_dlc.licensed_count : 0);
}

// fn_001da10c(out): the number of installed DLC.
TOX2_PPU_FUNC(fn_001da10c) { tox2Write32(base, static_cast<std::uint32_t>(ctx->gpr[3]), g_dlc.licensed_count); }

// fn_009b4088(ptr): frees the vector's storage.
TOX2_PPU_FUNC(fn_009b4088) {
    (void)base;
    g_dlc.frees++;
    g_dlc.freed = static_cast<std::uint32_t>(ctx->gpr[3]);
}

TOX2_PPU_FUNC(fn_00523fb8);

int g_field_hud_calls[5];

#define FIELD_HUD_TASK_FAKE(entry, index)   \
    TOX2_PPU_FUNC(fn_##entry##_generated) { \
        (void)base;                         \
        ++g_field_hud_calls[index];         \
        ctx->gpr[3] = 0x1234;               \
    }                                       \
    TOX2_PPU_FUNC(fn_##entry)

FIELD_HUD_TASK_FAKE(002bc734, 0);
FIELD_HUD_TASK_FAKE(002f6c84, 1);
FIELD_HUD_TASK_FAKE(00306724, 2);
FIELD_HUD_TASK_FAKE(003cd424, 3);
FIELD_HUD_TASK_FAKE(003048e4, 4);

// Fake of the game's handler for what an enemy on the field reports.
int g_field_events;
TOX2_PPU_FUNC(fn_0031ef28_generated) {
    (void)base;
    ++g_field_events;
    ctx->gpr[3] = 0x1234;
}
TOX2_PPU_FUNC(fn_0031ef28);

// Fake of the function that makes the phone on the field ring.
int g_phone_calls;
TOX2_PPU_FUNC(fn_0038a918_generated) {
    (void)ctx;
    (void)base;
    ++g_phone_calls;
}
TOX2_PPU_FUNC(fn_0038a918);

// Fakes of the functions that read the difficulty, a setting, a bonus and a story flag of the save.
#define SAVE_FAKE(entry, answer)            \
    TOX2_PPU_FUNC(fn_##entry##_generated) { \
        (void)base;                         \
        ctx->gpr[3] = answer;               \
    }                                       \
    TOX2_PPU_FUNC(fn_##entry)
SAVE_FAKE(001d789c, 3);
SAVE_FAKE(001d79f8, 4);
SAVE_FAKE(00214a80, 5);
SAVE_FAKE(003b0fac, 6);

// Fake of the generated enemy AI body.
int g_enemy_ai_calls;
TOX2_PPU_FUNC(fn_00073220_generated) {
    (void)base;
    ++g_enemy_ai_calls;
    ctx->gpr[3] = 0x1234;
}
TOX2_PPU_FUNC(fn_00073220);

// Fake of the script VM step body (r3 = VM context); a skipped step sets the yield word instead.
int g_vm_step_calls;
TOX2_PPU_FUNC(fn_003e9d64_generated) {
    (void)base;
    ++g_vm_step_calls;
    ctx->gpr[3] = 0x1234;
}
TOX2_PPU_FUNC(fn_003e9d64);

// The skip state the runtime keeps (threads.cpp).
extern volatile uint32_t tox2_pvp_ai_skip_base;
extern volatile uint32_t tox2_pvp_ai_skip_mask;

// The sound player's voice slot (what its update was told about the device) and stream player.
struct {
    bool plays;
    bool in_use;
} g_slot_update;
TOX2_PPU_FUNC(fn_0096748c_generated) {
    (void)base;
    g_slot_update = {.plays = ctx->gpr[5] != 0u, .in_use = ctx->gpr[6] != 0u};
}
TOX2_PPU_FUNC(fn_0096748c);
TOX2_PPU_FUNC(fn_0096b144_generated) {
    (void)ctx;
    (void)base;
}
TOX2_PPU_FUNC(fn_0096b144);

// The game's random numbers: a fraction, a whole number and the C library's.
int g_game_draws;
TOX2_PPU_FUNC(fn_00800f30_generated) {
    (void)base;
    ++g_game_draws;
    ctx->fpr[1].f64 = ctx->fpr[2].f64;
}
TOX2_PPU_FUNC(fn_00800f30);
TOX2_PPU_FUNC(fn_0080129c_generated) {
    (void)base;
    ++g_game_draws;
    ctx->gpr[3] = ctx->gpr[4];
}
TOX2_PPU_FUNC(fn_0080129c);
TOX2_PPU_FUNC(fn_009872a0_generated) {
    (void)base;
    ++g_game_draws;
    ctx->gpr[3] = 5u;
}
TOX2_PPU_FUNC(fn_009872a0);

constexpr std::uint32_t kStreamState = 0x274u;
int g_stream_stops;
bool g_stream_pauses;
TOX2_PPU_FUNC(fn_00980b40_generated) {
    ctx->gpr[3] = g_stream_pauses ? 4u : tox2Read32(base, static_cast<std::uint32_t>(ctx->gpr[3]) + kStreamState);
}
TOX2_PPU_FUNC(fn_00980b40);
TOX2_PPU_FUNC(fn_0097e758);
// A start clears what the last sound's header said; the stream's thread fills it in again.
TOX2_PPU_FUNC(fn_009811c4_generated) {
    const auto player = static_cast<std::uint32_t>(ctx->gpr[3]);
    tox2Write32(base, player + kStreamState, 1u);
    for (const std::uint32_t field : {0x148u, 0x15cu, 0x16cu, 0x180u}) tox2Write32(base, player + field, 0u);
    ctx->gpr[3] = 0u;
}
TOX2_PPU_FUNC(fn_009811c4);
TOX2_PPU_FUNC(fn_009813dc_generated) { fn_009811c4_generated(ctx, base); }
TOX2_PPU_FUNC(fn_009813dc);
TOX2_PPU_FUNC(fn_00981178_generated) {
    ++g_stream_stops;
    tox2Write32(base, static_cast<std::uint32_t>(ctx->gpr[3]) + kStreamState, 0u);
}
TOX2_PPU_FUNC(fn_00981178);
TOX2_PPU_FUNC(fn_00980f80_generated) {
    (void)ctx;
    (void)base;
}
TOX2_PPU_FUNC(fn_00980f80);

int g_body_test_calls;

TOX2_PPU_FUNC(fn_00081c84_generated) {
    (void)base;
    ++g_body_test_calls;
    ctx->gpr[3] = 0x1234;
}
TOX2_PPU_FUNC(fn_00081c84);

std::uint32_t g_push_class;

TOX2_PPU_FUNC(fn_000dca08) {
    (void)base;
    ctx->gpr[3] = g_push_class;
}

// The game's push: moves the first actor 10 units along +x.
TOX2_PPU_FUNC(fn_000dc2b4_generated) {
    const std::uint32_t push = static_cast<std::uint32_t>(ctx->gpr[3]) + 0xf4u;
    tox2Write32(base, push, std::bit_cast<std::uint32_t>(std::bit_cast<float>(tox2Read32(base, push)) + 10.0f));
}
TOX2_PPU_FUNC(fn_000dc2b4);

// Whether the last planned run and the last map of the arena took the body in each slot for one that is out of the
// fight. The game's own answer is no for all of them.
constexpr std::uint32_t kRunTable = 0x38350020u;
std::array<bool, 4> g_body_out{};
TOX2_PPU_FUNC(fn_0005b834_generated) {
    (void)base;
    ctx->gpr[3] = 0;
}
TOX2_PPU_FUNC(fn_0005b834);
TOX2_PPU_FUNC(fn_000759a0_generated) {
    for (std::uint32_t slot = 0; slot < g_body_out.size(); ++slot) {
        ctx->gpr[3] = kRunTable + slot * 0x800u;
        fn_0005b834(ctx, base);
        g_body_out[slot] = ctx->gpr[3] != 0u;
    }
}
TOX2_PPU_FUNC(fn_000759a0);
TOX2_PPU_FUNC(fn_000f5dac_generated) { fn_000759a0_generated(ctx, base); }
TOX2_PPU_FUNC(fn_000f5dac);

TOX2_PPU_FUNC(fn_007e60c0_generated) {
    (void)ctx;
    (void)base;
}

// The game's measuring with one body part 10.1 units beside the fighter: into the world with the node's matrix, back
// with the transform's place.
int g_measurings;
float g_part_in_world;
TOX2_PPU_FUNC(fn_0004fe68_generated) {
    ++g_measurings;
    const auto actor = static_cast<std::uint32_t>(ctx->gpr[3]);
    const std::uint32_t body = tox2Read32(base, actor + 0x2a0u);
    if (body == 0u) return;
    const std::uint32_t node = tox2Read32(base, tox2Read32(base, actor + 0x50u) + 0x34u);
    const std::uint32_t transform = tox2Read32(base, node + 0x9c4u);
    g_part_in_world = std::bit_cast<float>(tox2Read32(base, node + 0x290u)) + 10.1f;
    const float place = std::bit_cast<float>(tox2Read32(base, transform + 0x28u));
    tox2Write32(base, body + 0x50u, std::bit_cast<std::uint32_t>(g_part_in_world - place));
}
TOX2_PPU_FUNC(fn_0004fe68);

std::int64_t g_hp_change;
TOX2_PPU_FUNC(fn_00067230_generated) {
    (void)base;
    g_hp_change = static_cast<std::int64_t>(ctx->gpr[4]);
}
TOX2_PPU_FUNC(fn_00067230);

std::uint64_t g_step_store_only;
TOX2_PPU_FUNC(fn_00085c48_generated) {
    (void)base;
    g_step_store_only = ctx->gpr[4];
}
TOX2_PPU_FUNC(fn_00085c48);

std::uint64_t g_no_launch;
std::uint32_t g_seen_action;
std::array<std::uint32_t, 2> g_seen_speeds{};  // push and lift in the hit's record, where it has one
TOX2_PPU_FUNC(fn_00058f14_generated) {
    const std::uint32_t record = tox2Read32(base, static_cast<std::uint32_t>(ctx->gpr[4]) + 0xacu);
    if (record != 0u) g_seen_speeds = {tox2Read32(base, record + 0x10u), tox2Read32(base, record + 0x14u)};
    g_no_launch = ctx->gpr[5];
    g_seen_action = tox2Read32(base, static_cast<std::uint32_t>(ctx->gpr[3]) + 0x14u);
}
TOX2_PPU_FUNC(fn_00058f14);
TOX2_PPU_FUNC(fn_00062b88_generated) {
    const auto actor = static_cast<std::uint32_t>(ctx->gpr[3]);
    g_seen_action = tox2Read32(base, actor + 0x14u);
    tox2Write32(base, actor + 0x3e8u, 0x41f00000u);  // 30
}
TOX2_PPU_FUNC(fn_00062b88);

int g_combo_rule_calls;

#define COMBO_RULE_FAKE(entry)              \
    TOX2_PPU_FUNC(fn_##entry##_generated) { \
        (void)base;                         \
        ++g_combo_rule_calls;               \
        ctx->gpr[3] = 1;                    \
    }                                       \
    TOX2_PPU_FUNC(fn_##entry)

COMBO_RULE_FAKE(00072ea4);

// Whether a hit makes no one flinch: the game's own answer is always that it does not.
int g_stances_asked;
TOX2_PPU_FUNC(fn_0005947c_generated) {
    (void)base;
    ++g_stances_asked;
    ctx->gpr[3] = 1u;
}
TOX2_PPU_FUNC(fn_0005947c);

COMBO_RULE_FAKE(000718fc);

COMBO_RULE_FAKE(000a88e8);
COMBO_RULE_FAKE(000e0d24);
COMBO_RULE_FAKE(0005d1c4);
COMBO_RULE_FAKE(00066784);
COMBO_RULE_FAKE(00080720);
COMBO_RULE_FAKE(00087418);
COMBO_RULE_FAKE(0003d694);

// Starts a motion of an actor, when there is one with that number.
struct MotionStart {
    std::uint32_t motion = 0;
    double frames = 0.0;     // of the change into it
    bool by_weapon = false;  // looked up with the letter of the weapon in hand
};
std::vector<MotionStart> g_motion_starts;
constexpr std::uint32_t kNoneMissing = 0xffffffffu;
std::uint32_t g_missing_motion = kNoneMissing;
TOX2_PPU_FUNC(fn_0006ed34_generated) {
    ++g_combo_rule_calls;
    const auto actor = static_cast<std::uint32_t>(ctx->gpr[3]);
    const auto motion = static_cast<std::uint32_t>(ctx->gpr[4]);
    const std::uint32_t status = tox2Read32(base, actor + 0x4cu);
    g_motion_starts.push_back({motion, ctx->fpr[1].f64, base[status + 0x4954u] != 0});
    if (motion != g_missing_motion) tox2Write32(base, actor + 0x25cu, motion);
    ctx->gpr[2] = 0;
    ctx->gpr[3] = 1;
    ctx->lr = 0;
}
TOX2_PPU_FUNC(fn_0006ed34);

// Puts eyes or a mouth on a model: the address of its handle and the name.
std::pair<std::uint64_t, std::uint64_t> g_eyes;
std::pair<std::uint64_t, std::uint64_t> g_mouth;
TOX2_PPU_FUNC(fn_009b4c78) {
    (void)base;
    g_eyes = {ctx->gpr[3], ctx->gpr[4]};
    ctx->gpr[2] = 0;
    ctx->lr = 0;
}
TOX2_PPU_FUNC(fn_009b4c68) {
    (void)base;
    g_mouth = {ctx->gpr[3], ctx->gpr[4]};
    ctx->gpr[2] = 0;
    ctx->lr = 0;
}

// The game's display of a hit: a sound whose label it puts together on its stack, then a spark in the colour of the
// attack's element, -1 for none.
constexpr std::uint32_t kLabelOnStack = 0x40u;
std::string g_played_label;
std::uint64_t g_spark = 124u;
std::uint64_t g_spark_colour;
TOX2_PPU_FUNC(fn_0023b7b4_generated) {
    g_played_label = reinterpret_cast<const char*>(base) + static_cast<std::uint32_t>(ctx->gpr[4]);
}
TOX2_PPU_FUNC(fn_0023b7b4);
TOX2_PPU_FUNC(fn_000465a8_generated) { fn_0023b7b4_generated(ctx, base); }
TOX2_PPU_FUNC(fn_000465a8);
TOX2_PPU_FUNC(fn_00118158_generated) {
    (void)base;
    g_spark_colour = ctx->gpr[7];
}
TOX2_PPU_FUNC(fn_00118158);
TOX2_PPU_FUNC(fn_0011fe48_generated) {
    ctx->gpr[4] = ctx->gpr[1] + kLabelOnStack;
    fn_0023b7b4(ctx, base);
    ctx->gpr[4] = g_spark;
    ctx->gpr[7] = ~std::uint64_t{0};
    fn_00118158(ctx, base);
}
TOX2_PPU_FUNC(fn_0011fe48);

// The game's start of its sound files: memory of a given size, then the file with a name.
constexpr std::uint32_t kSoundMemory = 0x33af0020u;
std::vector<std::array<std::uint64_t, 3>> g_sound_calls;  // what was called with which first arguments
TOX2_PPU_FUNC(fn_00949124) {
    (void)base;
    g_sound_calls.push_back({0x949124u, ctx->gpr[3], 0u});
    ctx->gpr[3] = kSoundMemory;
    ctx->lr = 0u;
}
TOX2_PPU_FUNC(fn_00710250) {
    (void)base;
    g_sound_calls.push_back({ctx->gpr[3], ctx->gpr[4], ctx->gpr[5]});
    ctx->lr = 0u;
}
TOX2_PPU_FUNC(fn_00710674_generated) {
    (void)base;
    g_sound_calls.push_back({0x710674u, ctx->lr, 0u});
}
TOX2_PPU_FUNC(fn_00710674);
std::string g_text_key;
TOX2_PPU_FUNC(fn_00038414_generated) {
    g_text_key = reinterpret_cast<const char*>(base) + static_cast<std::uint32_t>(ctx->gpr[3]);
    ctx->gpr[3] = 77u;
}
TOX2_PPU_FUNC(fn_00038414);

// The game's own random number, 0 up to and with r4.
std::uint64_t g_random_number = 1;
std::uint64_t g_random_most;
TOX2_PPU_FUNC(fn_009b47d8) {
    (void)base;
    g_random_most = ctx->gpr[4];
    ctx->gpr[2] = 0;
    ctx->gpr[3] = g_random_number;
    ctx->lr = 0;
}

// The start of a move: the generated bodies give an actor's trails the colour of the element, 0 here.
std::pair<std::uint64_t, std::uint64_t> g_trail;
TOX2_PPU_FUNC(fn_00046dec) {
    (void)base;
    g_trail = {ctx->gpr[3], ctx->gpr[4]};
}
// Puts the weapon of the equipment into the actor's hand. The test looks at which ones that were.
std::vector<std::uint32_t> g_weapons_taken;
TOX2_PPU_FUNC(fn_0005b100_generated) {
    const auto actor = static_cast<std::uint32_t>(ctx->gpr[3]);
    const std::uint32_t weapon = tox2Read32(base, tox2Read32(base, actor + 0x4cu) + 0xf0u);
    if (weapon != 0u && weapon != tox2Read32(base, actor + 0x488u)) {
        tox2Write32(base, actor + 0x488u, weapon);
        g_weapons_taken.push_back(weapon);
    }
    g_trail = {ctx->gpr[3], 0u};
    ctx->gpr[3] = 1;
}
TOX2_PPU_FUNC(fn_0005b100);
TOX2_PPU_FUNC(fn_00070198_generated) {
    (void)base;
    g_trail = {ctx->gpr[3], 0u};
    ctx->gpr[3] = 1;
}
TOX2_PPU_FUNC(fn_00070198);

// The input of an actor: which artes the game found on its arte button (plain and with L1) and on the right stick, and
// whether L1 with R1 or R2 would have switched the weapon.
struct ReadArtes {
    std::array<std::uint32_t, 8> button{};
    std::array<std::uint32_t, 8> stick{};
    bool switches_weapons = false;
};
ReadArtes g_read_artes;
bool g_r2_held;
bool g_l2_held;
std::uint32_t g_pressed_arte;  // the arte a press in this frame, or one that still waits, asks for
TOX2_PPU_FUNC(fn_00060224) {
    (void)base;
    const bool held = (g_r2_held && ctx->gpr[5] == 0x14u) || (g_l2_held && ctx->gpr[5] == 0x11u);
    ctx->gpr[3] = held && ctx->gpr[4] == 0u ? 1u : 0u;
    ctx->gpr[4] = 0x5555u;
}
TOX2_PPU_FUNC(fn_0008d52c_generated) {
    const std::uint32_t record = tox2Read32(base, static_cast<std::uint32_t>(ctx->gpr[3]) + 0x4cu);
    for (std::uint32_t i = 0; i < 8u; ++i) g_read_artes.stick[i] = tox2Read32(base, record + 0x4658u + i * 4u);
}
TOX2_PPU_FUNC(fn_0008d52c);
// The arte button first, then the right stick through the function above, as in the game.
TOX2_PPU_FUNC(fn_0008d8c4_generated) {
    const auto actor = static_cast<std::uint32_t>(ctx->gpr[3]);
    const std::uint32_t record = tox2Read32(base, actor + 0x4cu);
    g_read_artes = {};
    tox2Write32(base, actor + 0x350u, g_pressed_arte != 0u ? 3u : 0u);
    tox2Write32(base, actor + 0x358u, g_pressed_arte);
    if (ctx->gpr[4] != 7u) return;
    for (std::uint32_t i = 0; i < 8u; ++i) g_read_artes.button[i] = tox2Read32(base, record + 0x4618u + i * 4u);
    g_read_artes.switches_weapons = base[record + 0x4954u] != 0u;
    ctx->gpr[4] = 1u;
    fn_0008d52c(ctx, base);
}
TOX2_PPU_FUNC(fn_0008d8c4);

bool g_free_attack;
TOX2_PPU_FUNC(fn_00238708) {
    tox2Write32(base, static_cast<std::uint32_t>(ctx->gpr[3]) + 0x18u, static_cast<std::uint32_t>(ctx->gpr[4]));
}
TOX2_PPU_FUNC(fn_00072830_generated) {
    if (g_free_attack) return;
    ctx->gpr[3] = tox2Read32(base, static_cast<std::uint32_t>(ctx->gpr[3]) + 0x4cu);
    ctx->gpr[4] = tox2Read32(base, static_cast<std::uint32_t>(ctx->gpr[3]) + 0x18u) - 1u;
    fn_00238708(ctx, base);
}
TOX2_PPU_FUNC(fn_00072830);
constexpr std::uint32_t kWeaponElement = 1u;
TOX2_PPU_FUNC(fn_0004bdc0_generated) {
    (void)base;
    ctx->gpr[3] = kWeaponElement;
}
TOX2_PPU_FUNC(fn_0004bdc0);

}  // extern "C"

namespace {

// The room the game itself has for its battle sounds.
constexpr std::uint32_t kSoundRoom = 0x591000u;

// Puts Yuri in Ludger's place: a folder with a file for him and one of the battle sounds that is too large for the
// game, and an archive index that has an entry for each.
void pickYuri() {
    constexpr std::size_t kFileArray = 1754608;
    constexpr const char* kName = "CHR_TEST.TOSHPB";
    constexpr const char* kSounds = "STC_BTL.TSDSE3";
    const auto folder = std::filesystem::temp_directory_path() / "tox2_ppu_overrides_test";
    std::filesystem::remove_all(folder / tox2::kYuriFolder);  // yuriAlteredArtes() of an earlier run left files there
    std::filesystem::create_directories(folder / tox2::kYuriFolder);
    std::filesystem::current_path(folder);
    std::ofstream(std::filesystem::path(tox2::kYuriFolder) / kName) << "model";
    std::ofstream(std::filesystem::path(tox2::kYuriFolder) / kSounds) << "sounds";
    std::filesystem::resize_file(std::filesystem::path(tox2::kYuriFolder) / kSounds, kSoundRoom);
    static std::vector<std::uint8_t> index(kFileArray + 80);
    tox2Write32(index.data(), 12, 2);
    tox2Write32(index.data(), 40, tox2::archiveNameHash(kName));
    tox2Write32(index.data(), 48, tox2::archiveNameHash(kSounds));
    tox2Write32(index.data(), 52, 1);
    std::memcpy(index.data() + kFileArray + 0x1c, "TOSHPB", 6);
    std::memcpy(index.data() + kFileArray + 40 + 0x1c, "TSDSE3", 6);
    tox2::guestFighterOnHeaderRead(0, index.data(), index.size());
    CHECK(tox2::setYuri(true));
}

// Yuri's altered artes, with him as player 1: R2, the AC, the limits one that was paid for breaks, and his sword's
// element.
void yuriAlteredArtes(std::uint8_t* base, const std::array<std::uint32_t, 2>& players,
                      const std::array<std::uint32_t, 2>& records, std::uint32_t hit) {
    constexpr std::uint32_t kPlain = 0x505u;
    constexpr std::uint32_t kAltered = 0x4f8u;
    constexpr std::uint32_t kNoVersion = 0x4d0u;
    constexpr std::uint32_t kOther = 0x456u;  // not an arte of his
    constexpr std::uint32_t kAc = 0x18u;
    constexpr std::uint32_t kRows = 0x3a100000u;
    constexpr std::uint32_t kText = kRows + 0xf00u;  // the texts lie behind the rows, as in the game
    CHECK(tox2::process().memory.commit(kRows, 0x10000u));
    const auto context = std::make_unique<Tox2PpuContext>();
    constexpr const char* kArteList = "505 0 Plain\n4f8 16 tp=14 of=505 weapon=0 stun=0 range=150 Altered\n4d0 1 No Version\n";
    std::ofstream(std::filesystem::path(tox2::kYuriFolder) / tox2::kYuriArtes) << kArteList;
    for (const char* name : {"$009A5B1D.SDBJPN", "$F09228E2.SDBJPN", "$FAB9B332.SDBJPN"})
        std::ofstream(std::filesystem::path(tox2::kYuriFolder) / name) << "texts";
    std::ofstream(std::filesystem::path(tox2::kYuriFolder) / tox2::kYuriAirHits) << "b33 160 -300\n";
    // Their rows in the game's arte table: each needs its own number and three texts.
    const std::uint32_t rows = tox2Read32(base, tox2Read32(base, 0x010aeb54u) + 8u);
    std::array<std::uint32_t, 3> old_rows{};
    constexpr std::array<std::uint32_t, 3> kArtes{kPlain, kAltered, kNoVersion};
    for (std::uint32_t i = 0; i < 3u; ++i) {
        const std::uint32_t row = kRows + 0x100u + i * 0x100u;
        old_rows[i] = tox2Read32(base, rows + kArtes[i] * 4u);
        for (std::uint32_t word = 0; word < 28u; ++word) tox2Write32(base, row + word * 4u, 0u);
        tox2Write32(base, row, kArtes[i]);
        tox2Write32(base, row + 8u, 2u);
        tox2Write32(base, row + 12u, 1u);  // the hammer
        tox2Write32(base, row + 64u, 0x01000000u);  // starts where he stands
        for (std::uint32_t word = 25; word < 28u; ++word) tox2Write32(base, row + word * 4u, kText - (row + word * 4u));
        tox2Write32(base, rows + kArtes[i] * 4u, row);
    }
    base[kText] = 0;
    tox2::setYuriArteRows(base, true);
    CHECK(tox2Read32(base, kRows + 0x200u + 12u) == 0u && tox2Read32(base, kRows + 0x100u + 12u) == 1u);
    // How close he runs up to the opponent first: 150.0 for the one that has it in the list.
    CHECK(tox2Read32(base, kRows + 0x200u + 60u) == 0x43160000u && tox2Read32(base, kRows + 0x200u + 64u) == 0u);
    CHECK(tox2Read32(base, kRows + 0x100u + 60u) == 0u && tox2Read32(base, kRows + 0x100u + 64u) == 0x01000000u);
    CHECK(tox2::yuriAlteredArte(kPlain) == kAltered && tox2::yuriAlteredArte(kAltered) == 0u);
    CHECK(tox2::yuriAlteredArte(kNoVersion) == 0u && tox2::yuriAlteredArte(0u) == 0u);
    CHECK(tox2::yuriArteAltered(kAltered) && !tox2::yuriArteAltered(kPlain) && !tox2::yuriArteAltered(kOther));
    CHECK(!tox2::yuriArteStuns(kAltered) && tox2::yuriArteStuns(kPlain) && tox2::yuriArteStuns(kOther));

    // The game asks for a text: Ludger's name is Yuri's, every other key stays.
    const auto asked = [&](const char* key) {
        constexpr std::uint32_t kKey = kRows + 0xe00u;
        std::strcpy(reinterpret_cast<char*>(base) + kKey, key);
        context->gpr[1] = kRows + 0x8000u;
        context->gpr[3] = kKey;
        fn_00038414(context.get(), base);
        CHECK(context->gpr[1] == kRows + 0x8000u && context->gpr[3] == 77u);
        CHECK(std::strcmp(reinterpret_cast<const char*>(base) + kKey, key) == 0);
        return g_text_key;
    };
    CHECK(asked("STR_CHARACTER_RUT") == "STR_CHARACTER_YUR");
    CHECK(asked("STR_BTL_UNIT_PC_RUT_NAME") == "STR_BTL_UNIT_PC_YUR_NAME");
    CHECK(asked("STR_CHARACTER_JUR") == "STR_CHARACTER_JUR");

    // His hits have numbers of their own for a fighter in the air; they are in the record for the length of the call.
    using Speeds = std::array<std::uint32_t, 2>;
    constexpr Speeds kGround{0x43480000u, 0x43fa0000u};  // 200, 500
    constexpr Speeds kAir{0x43200000u, 0xc3960000u};     // 160, -300
    const auto speeds = [&](std::uint32_t attacker, std::uint32_t number, bool on_ground, bool blocked) {
        constexpr std::uint32_t kHitRecord = kRows + 0xd00u;
        const std::array<std::uint32_t, 6> places{hit + 0x14u, hit + 0x38u,         hit + 0xacu,
                                                  hit + 0x60u, players[1] + 0x194u, players[1] + 0x14u};
        std::array<std::uint32_t, 6> before{};
        for (std::size_t i = 0; i < places.size(); ++i) before[i] = tox2Read32(base, places[i]);
        tox2Write32(base, kHitRecord + 0x10u, kGround[0]);
        tox2Write32(base, kHitRecord + 0x14u, kGround[1]);
        tox2Write32(base, hit + 0x14u, attacker);
        tox2Write32(base, hit + 0x38u, number);
        tox2Write32(base, hit + 0xacu, kHitRecord);
        base[hit + 0x62u] = blocked ? 1u : 0u;
        tox2Write32(base, players[1] + 0x194u, on_ground ? 0x40u : 0u);
        tox2Write32(base, players[1] + 0x14u, 0x18u);
        context->gpr[3] = players[1];
        context->gpr[4] = hit;
        context->gpr[5] = 0;
        fn_00058f14(context.get(), base);
        CHECK(tox2Read32(base, kHitRecord + 0x10u) == kGround[0] && tox2Read32(base, kHitRecord + 0x14u) == kGround[1]);
        for (std::size_t i = 0; i < places.size(); ++i) tox2Write32(base, places[i], before[i]);
        return g_seen_speeds;
    };
    CHECK(speeds(players[0], 0xb33u, false, false) == kAir);
    CHECK(speeds(players[0], 0xb33u, true, false) == kGround);
    CHECK(speeds(players[0], 0xb33u, false, true) == kGround);
    CHECK(speeds(players[0], 0x777u, false, false) == kGround);  // one of the game's own records
    CHECK(speeds(players[1], 0xb33u, false, false) == kGround);

    const std::array<std::uint32_t, 8> on_buttons{kPlain, kNoVersion, 0u, kOther, 0u, kPlain, 0u, 0u};
    for (const std::uint32_t record : records) {
        for (std::uint32_t i = 0; i < 8u; ++i) {
            tox2Write32(base, record + 0x4618u + i * 4u, on_buttons[i]);
            tox2Write32(base, record + 0x4638u + i * 4u, i < 4u ? 9u : 0u);  // artes, then items
            tox2Write32(base, record + 0x4658u + i * 4u, kPlain);
        }
        base[record + 0x4954u] = 1;
        tox2Write32(base, record + kAc, 5u);
    }
    const std::uint32_t old_tp = tox2Read32(base, records[0] + 0x14u);
    tox2Write32(base, records[0] + 0x14u, 14u);
    const auto press = [&](std::uint32_t player, bool r2, bool l2 = false, std::uint32_t arte = 0u) {
        g_r2_held = r2;
        g_l2_held = l2;
        g_pressed_arte = arte;
        context->gpr[3] = players[player];
        context->gpr[4] = 7u;
        fn_0008d8c4(context.get(), base);
        bool same = base[records[player] + 0x4954u] == 1u;
        for (std::uint32_t i = 0; i < 8u; ++i) {
            same = same && tox2Read32(base, records[player] + 0x4618u + i * 4u) == on_buttons[i] &&
                   tox2Read32(base, records[player] + 0x4658u + i * 4u) == kPlain;
        }
        CHECK(same);  // nothing stays changed in the record
        return g_read_artes;
    };
    const std::array<std::uint32_t, 8> all_plain{kPlain, kPlain, kPlain, kPlain, kPlain, kPlain, kPlain, kPlain};
    ReadArtes read = press(0u, false);
    CHECK(read.button == on_buttons && read.stick == all_plain && !read.switches_weapons);
    read = press(0u, true);
    constexpr std::array<std::uint32_t, 8> kAlteredButtons{kAltered, kNoVersion, 0u, kOther, 0u, kAltered, 0u, 0u};
    CHECK(read.button == kAlteredButtons);
    CHECK((read.stick ==
           std::array<std::uint32_t, 8>{kAltered, kAltered, kAltered, kAltered, kPlain, kPlain, kPlain, kPlain}));
    CHECK(!read.switches_weapons);
    read = press(1u, true);  // the opponent is not Yuri
    CHECK(read.button == on_buttons && read.stick == all_plain && read.switches_weapons);
    CHECK(press(0u, false, true).button == on_buttons);  // L2 alone changes nothing
    tox2Write32(base, records[0] + kAc, 1u);             // the last AC is enough
    CHECK(press(0u, true).button == kAlteredButtons && press(0u, true, true).button == kAlteredButtons);
    tox2Write32(base, records[0] + 0x14u, 13u);  // not enough TP: the arte itself
    CHECK(press(0u, true).button == on_buttons);
    tox2Write32(base, records[0] + 0x14u, 14u);

    // The AC an attack takes.
    const auto ac_after = [&](std::uint32_t player, std::uint32_t attack, std::uint32_t ac) {
        tox2Write32(base, records[player] + kAc, ac);
        tox2Write32(base, players[player] + 0x330u, attack);
        context->gpr[3] = players[player];
        fn_00072830(context.get(), base);
        tox2Write32(base, players[player] + 0x330u, 0u);
        return tox2Read32(base, records[player] + kAc);
    };
    CHECK(tox2::yuriLimitBreak() == tox2::LimitBreak::BothTriggers);
    press(0u, true, false, kAltered);
    CHECK(ac_after(0u, kPlain, 5u) == 4u && ac_after(0u, kAltered, 5u) == 4u);
    press(0u, true, true, kAltered);
    CHECK(ac_after(0u, kPlain, 5u) == 4u && ac_after(0u, kAltered, 5u) == 3u && ac_after(0u, kAltered, 1u) == 0u);
    CHECK(ac_after(1u, kAltered, 5u) == 4u);
    g_free_attack = true;
    CHECK(ac_after(0u, kAltered, 5u) == 5u);
    g_free_attack = false;
    press(0u, true, false, kAltered);  // pressed with both, waits for the attack before it, L2 let go
    CHECK(ac_after(0u, kAltered, 5u) == 3u);
    press(0u, false, false, kPlain);  // another press took its place
    press(0u, true, false, kAltered);
    CHECK(ac_after(0u, kAltered, 5u) == 4u);

    // The element: none for his sword, but an arte's own and one from a buff stay.
    const auto element = [&](std::uint32_t player, std::uint32_t attack) {
        context->gpr[3] = players[player];
        context->gpr[4] = attack;
        fn_0004bdc0(context.get(), base);
        return static_cast<std::uint32_t>(context->gpr[3]);
    };
    CHECK(element(0u, kPlain) == 0u && element(0u, 0u) == 0u && element(1u, kPlain) == kWeaponElement);
    tox2Write32(base, kRows + 0x100u + 0x1cu, 3u);
    CHECK(element(0u, kPlain) == kWeaponElement);
    tox2Write32(base, kRows + 0x100u + 0x1cu, 0u);
    tox2Write32(base, players[0] + 0x3b8u, 2u);
    CHECK(element(0u, kPlain) == kWeaponElement);
    tox2Write32(base, players[0] + 0x3b8u, 0u);

    // Hits on a fighter off their feet: an altered arte that was paid for and staggers picks them up, as often as he
    // pays for one, and it reaches a fighter in a hard knockdown. Without that it is an arte like any other.
    constexpr std::uint32_t kData = kRows + 0x800u;
    const std::uint32_t old_data = tox2Read32(base, hit + 0xacu);
    const std::uint32_t old_attack = tox2Read32(base, hit + 0x2cu);
    const std::uint32_t old_hp = tox2Read32(base, records[1] + 0x10u);
    tox2Write32(base, records[1] + 0x10u, 1000u);
    tox2Write32(base, hit + 0xacu, kData);
    tox2Write32(base, hit + 0x14u, players[0]);
    tox2Write32(base, kData + 0x20u, 1u);  // stagger
    const auto picks_up = [&](std::uint32_t attack, std::uint32_t action) {
        tox2Write32(base, hit + 0x2cu, attack);
        tox2Write32(base, players[1] + 0x14u, action);
        const bool up = tox2HitKeepsStanding(base, players[1], hit);
        return up && tox2TakeStandingHitStun(players[1]) == tox2::kStandingHitStun;
    };
    const auto start = [&](std::uint32_t attack, bool l2, std::uint32_t ac = 5u) {
        press(0u, true, l2, attack);
        const std::uint32_t left = ac_after(0u, attack, ac);
        press(0u, false);
        return ac - left;
    };
    CHECK(start(kAltered, false) == 1u && !picks_up(kAltered, 0x19u));
    CHECK(start(kAltered, true, 1u) == 1u && !picks_up(kAltered, 0x19u));  // no AC left to pay for it
    CHECK(start(kAltered, true) == 2u);
    CHECK(picks_up(kAltered, 0x19u) && picks_up(kAltered, 0x1au) && !picks_up(kPlain, 0x19u));
    CHECK(!picks_up(kAltered, 3u) && !picks_up(kAltered, 0x18u));
    CHECK(start(kPlain, true) == 1u && picks_up(kAltered, 0x19u));  // still on its way while he starts something else
    tox2Write32(base, kData + 0x20u, 3u);                           // blows away: the game's own launch
    CHECK(!picks_up(kAltered, 0x19u));
    tox2Write32(base, kData + 0x20u, 1u);
    const auto frames = [&](std::uint32_t action, int count) {
        tox2Write32(base, players[1] + 0x14u, action);
        for (int i = 0; i < count; ++i) tox2::versusComboFrame(base, players[0], players[1]);
    };
    const auto land = [&](std::uint32_t attack) {
        tox2Write32(base, hit + 0x2cu, attack);
        tox2::versusComboHit(base, players[1], hit);
    };
    const auto reaches = [&](std::uint32_t attack) {
        constexpr std::uint32_t kObject = kRows + 0x900u;
        tox2Write32(base, kObject + 0x14u, players[0]);
        tox2Write32(base, kObject + 0x80u, attack);
        g_combo_rule_calls = 0;
        context->gpr[3] = players[1];
        context->gpr[4] = kObject;
        fn_000718fc(context.get(), base);
        return g_combo_rule_calls == 1;
    };
    frames(3u, 10);
    land(kPlain);
    for (int i = 0; i < 3; ++i) {  // down, and up again with the altered arte: no limit
        frames(0x19u, 2);
        land(kAltered);
        frames(0x17u, 2);
    }
    frames(0x19u, 30);
    CHECK(!tox2HardKnockdown(players[1]) && reaches(kPlain));
    land(kPlain);  // the one pickup of the combo
    frames(0x17u, 2);
    frames(0x19u, 2);
    CHECK(tox2HardKnockdown(players[1]) && !reaches(kPlain) && reaches(kAltered));
    CHECK(start(kAltered, false) == 1u && !reaches(kAltered));
    // An altered arte that hit in this combo does not come out again; the arte itself does.
    tox2Write32(base, records[0] + kAc, 5u);
    CHECK(tox2AlteredArte(base, players[0], kPlain) == 0u);
    frames(3u, 10);
    tox2Write32(base, records[0] + 0x14u, 14u);
    CHECK(tox2AlteredArte(base, players[0], kPlain) == kAltered && !tox2HardKnockdown(players[1]));
    tox2::takeVersusBonusAc(0u);

    // The other rule: what opens the combo decides, not L2.
    std::ofstream(std::filesystem::path(tox2::kYuriFolder) / tox2::kYuriArtes) << "limits opener\n" << kArteList;
    tox2::setYuriArteRows(base, true);
    CHECK(tox2::yuriLimitBreak() == tox2::LimitBreak::Opener && tox2::yuriAlteredArte(kPlain) == kAltered);
    CHECK(start(kAltered, true) == 1u);  // nothing hit yet
    land(kAltered);
    CHECK(start(kAltered, true) == 1u);
    land(kPlain);
    CHECK(start(kAltered, true) == 1u);  // the altered arte came first
    frames(3u, 10);
    base[hit + 0x62u] = 1;  // a blocked arte opens no combo
    land(kPlain);
    base[hit + 0x62u] = 0;
    CHECK(start(kAltered, false) == 1u);
    frames(3u, 10);
    land(kPlain);
    CHECK(start(kAltered, false) == 2u && picks_up(kAltered, 0x19u));
    frames(3u, 10);
    tox2::takeVersusBonusAc(0u);

    tox2Write32(base, records[1] + 0x10u, old_hp);
    tox2Write32(base, records[0] + 0x14u, old_tp);
    tox2Write32(base, hit + 0xacu, old_data);
    tox2Write32(base, hit + 0x2cu, old_attack);
    tox2::setYuriArteRows(base, false);
    CHECK(tox2::yuriAlteredArte(kPlain) == 0u && tox2Read32(base, kRows + 0x200u + 12u) == 1u);
    for (std::uint32_t i = 0; i < 3u; ++i) tox2Write32(base, rows + kArtes[i] * 4u, old_rows[i]);
}

// Ends the process when a case hangs, so a broken lock order fails the run instead of blocking it.
class HangGuard {
public:
    explicit HangGuard(const char* name)
        : thread_([this, name] {
              std::unique_lock lock(mutex_);
              if (!cv_.wait_for(lock, std::chrono::seconds(60), [this] { return done_; })) {
                  std::fprintf(stderr, "test hang in %s\n", name);
                  std::fflush(stderr);
                  std::_Exit(1);
              }
          }) {}
    ~HangGuard() {
        {
            std::lock_guard lock(mutex_);
            done_ = true;
        }
        cv_.notify_all();
        thread_.join();
    }
    HangGuard(const HangGuard&) = delete;
    HangGuard& operator=(const HangGuard&) = delete;

private:
    std::mutex mutex_;
    std::condition_variable cv_;
    bool done_ = false;
    std::thread thread_;
};

// Selects a PPU thread mode for a case and restores Legacy at the end.
class ModeScope {
public:
    explicit ModeScope(tox2::PpuThreadsMode mode) { tox2::setPpuThreadsMode(mode); }
    ~ModeScope() { tox2::setPpuThreadsMode(tox2::PpuThreadsMode::Legacy); }
    ModeScope(const ModeScope&) = delete;
    ModeScope& operator=(const ModeScope&) = delete;
};

// Guest memory for one case: the ATRAC stream object with its mutex (created through sc 100 with the attributes the
// game uses) and condition variable (sc 105), a ring, a source buffer, a staging buffer and a stack.
class LoaderEnv {
public:
    static constexpr std::uint32_t kObj = 0x1000;
    static constexpr std::uint32_t kRing = 0x2000;
    static constexpr std::uint32_t kSrc = 0x3000;
    static constexpr std::uint32_t kStaging = 0x4000;
    static constexpr std::uint32_t kTeardown = 0x5000;  // obj[4]: the structure the teardown walks
    static constexpr std::uint32_t kLoaderStackTop = 0xe000;
    static constexpr std::uint32_t kStackTop = 0xf000;

    LoaderEnv() : setup_(1001, tox2::GuestThreadParams{}, 0, 0) {
        tox2::setLogSink([](std::string_view) {});
        tox2::resetSyncObjects();
        CHECK(tox2::process().memory.reserve());
        base_ = tox2::process().memory.base();
        scratch_ = tox2::process().main.allocate(0x10000, 0x10000);
        CHECK(scratch_ != 0);
        g_fake = FakeState{};

        // Legacy: the caller holds the one lock for every guest call.
        tox2::guestLock().lock();
        Tox2PpuContext* ctx = &setup_.context();
        write32(0x100, kSyncPriority);
        write32(0x104, kSyncNotRecursive);
        CHECK(guestSyscall(ctx, base_, 100, at(0x110), at(0x100)) == kCellOk);
        write32(kObj + kObjMutex, read32(0x110));
        CHECK(guestSyscall(ctx, base_, 105, at(0x114), read32(0x110), at(0x100)) == kCellOk);
        write32(kObj + kObjCond, read32(0x114));
        tox2::guestLock().unlock();
        g_fake.mutex_id = read32(kObj + kObjMutex);
        g_fake.obj = at(kObj);

        write32(kObj + kObjRing, at(kRing));
        for (std::uint32_t i = 0; i < 0x100; i++) base_[scratch_ + kSrc + i] = static_cast<std::uint8_t>(0x80 + i);
        // Block align 0x2b0, little endian, in the header the decoder setup reads from the ring.
        base_[scratch_ + kRing + 0x20] = 0xb0;
        base_[scratch_ + kRing + 0x21] = 0x02;
    }
    ~LoaderEnv() {
        tox2::process().main.free(scratch_);
        tox2::resetSyncObjects();
        tox2::setLogSink({});
    }
    LoaderEnv(const LoaderEnv&) = delete;
    LoaderEnv& operator=(const LoaderEnv&) = delete;

    std::uint8_t* base() const { return base_; }
    std::uint32_t at(std::uint32_t offset) const { return scratch_ + offset; }
    std::uint32_t read32(std::uint32_t offset) const { return tox2Read32(base_, at(offset)); }
    void write32(std::uint32_t offset, std::uint32_t value) const { tox2Write32(base_, at(offset), value); }
    // Field of the stream object.
    std::uint32_t field(std::uint32_t member) const { return read32(kObj + member); }
    void setField(std::uint32_t member, std::uint32_t value) const { write32(kObj + member, value); }
    void setByteField(std::uint32_t member, std::uint8_t value) const { tox2Write8(base_, at(kObj + member), value); }

    // Calls fn_00956a00(obj, src, n) on a guest thread in `mode` and returns its r3. Checks that the stream mutex is
    // free afterwards, as seen by a second guest thread.
    std::uint32_t runLoader(tox2::PpuThreadsMode mode, std::uint32_t n) {
        ModeScope scope(mode);
        const bool split = tox2::splitPpuMode();
        tox2::GuestThread loader(1002, tox2::GuestThreadParams{}, 0, 0);
        tox2::GuestThread other(1003, tox2::GuestThreadParams{}, 0, 0);
        std::uint32_t result = 0;
        std::thread runner([&] {
            tox2::setGuestLockPpuPriorityForTesting(1001);
            if (split) {
                tox2::ppuSlots().acquire();
            } else {
                tox2::guestLock().lock();
            }
            Tox2PpuContext* ctx = &loader.context();
            ctx->gpr[1] = at(kStackTop);
            ctx->gpr[3] = at(kObj);
            ctx->gpr[4] = at(kSrc);
            ctx->gpr[5] = n;
            ctx->lr = 0;
            fn_00956a00(ctx, base_);
            result = static_cast<std::uint32_t>(ctx->gpr[3]);
            const std::uint32_t mutex_id = field(kObjMutex);
            const bool free_after = guestSyscall(&other.context(), base_, 103, mutex_id) == kCellOk;
            CHECK(free_after);
            if (free_after) guestSyscall(&other.context(), base_, 104, mutex_id);
            if (split) {
                tox2::ppuSlots().release();
            } else {
                tox2::guestLock().unlock();
            }
            tox2::setGuestLockPpuPriorityForTesting(std::nullopt);
        });
        runner.join();
        return result;
    }

    // Calls fn_00955f50(obj) on a guest thread in `mode`. With `loader_n` != 0, the SetData fake starts the loader
    // override on a second guest thread with its own stack; in Split2 it first waits for that thread to reach the free
    // space call and then 20 ms more, so the loader is blocked on the mutex while SetData runs. Legacy cannot overlap
    // them, and the loader runs once the decoder releases the guest lock. The runner gives up its lock or slot before
    // joining the loader, and checks afterwards that the stream mutex is free.
    void runDecoder(tox2::PpuThreadsMode mode, std::uint32_t loader_n = 0) {
        ModeScope scope(mode);
        const bool split = tox2::splitPpuMode();
        tox2::GuestThread decoder(1002, tox2::GuestThreadParams{}, 0, 0);
        tox2::GuestThread other(1003, tox2::GuestThreadParams{}, 0, 0);
        tox2::GuestThread loader(1004, tox2::GuestThreadParams{}, 0, 0);
        std::thread loader_thread;
        std::atomic<bool> loader_at_free_space{false};

        // The stop byte ends the retry loop, so the function returns after the first SetData; the teardown completes
        // on the structure at obj[4].
        setByteField(kObjStop, 1);
        setByteField(kObjStreaming, 1);
        setField(kObjParent, at(kTeardown));
        setField(kObjDecoder, 5);

        auto acquire = [split] {
            if (split) {
                tox2::ppuSlots().acquire();
            } else {
                tox2::guestLock().lock();
            }
        };
        auto release = [split] {
            if (split) {
                tox2::ppuSlots().release();
            } else {
                tox2::guestLock().unlock();
            }
        };

        if (loader_n != 0) {
            g_fake.free_space_hook = [&] { loader_at_free_space = true; };
            g_fake.set_data_hook = [&] {
                loader_thread = std::thread([&] {
                    tox2::setGuestLockPpuPriorityForTesting(1001);
                    acquire();
                    Tox2PpuContext* ctx = &loader.context();
                    ctx->gpr[1] = at(kLoaderStackTop);
                    ctx->gpr[3] = at(kObj);
                    ctx->gpr[4] = at(kSrc);
                    ctx->gpr[5] = loader_n;
                    ctx->lr = 0;
                    fn_00956a00(ctx, base_);
                    release();
                    tox2::setGuestLockPpuPriorityForTesting(std::nullopt);
                });
                if (!split) return;
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                while (!loader_at_free_space && std::chrono::steady_clock::now() < deadline) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                CHECK(loader_at_free_space);
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            };
        }

        std::thread runner([&] {
            tox2::setGuestLockPpuPriorityForTesting(1001);
            acquire();
            Tox2PpuContext* ctx = &decoder.context();
            ctx->gpr[1] = at(kStackTop);
            ctx->gpr[2] = 0x1234;
            ctx->gpr[3] = at(kObj);
            ctx->lr = 0;
            fn_00955f50(ctx, base_);
            release();
            if (loader_thread.joinable()) loader_thread.join();
            acquire();
            const std::uint32_t mutex_id = field(kObjMutex);
            const bool free_after = guestSyscall(&other.context(), base_, 103, mutex_id) == kCellOk;
            CHECK(free_after);
            if (free_after) guestSyscall(&other.context(), base_, 104, mutex_id);
            release();
            tox2::setGuestLockPpuPriorityForTesting(std::nullopt);
        });
        runner.join();
        g_fake.free_space_hook = nullptr;
        g_fake.set_data_hook = nullptr;
    }

    // Block align in the ATRAC header at the start of the ring, which the decoder setup copies into the flag.
    std::uint32_t ringBlockAlign() const {
        const std::uint8_t* header = base_ + at(kRing);
        return header[0x20] | (header[0x21] << 8);
    }

private:
    std::uint8_t* base_ = nullptr;
    std::uint32_t scratch_ = 0;
    tox2::GuestThread setup_;
};

constexpr tox2::PpuThreadsMode kModes[] = {tox2::PpuThreadsMode::Legacy, tox2::PpuThreadsMode::Split2};

// Flag 0: the bytes go straight into the ring at the current fill, under the mutex, and the count grows by n.
void loaderDirectUnderLock() {
    HangGuard guard("loaderDirectUnderLock");
    for (const tox2::PpuThreadsMode mode : kModes) {
        LoaderEnv env;
        constexpr std::uint32_t kOldFill = 0x30;
        constexpr std::uint32_t kN = 0x40;
        env.setField(kObjFlag, 0);
        env.setField(kObjRingFill, kOldFill);

        const std::uint32_t result = env.runLoader(mode, kN);

        CHECK(g_fake.copy_calls == 1);
        CHECK(g_fake.copy_dest == env.at(LoaderEnv::kRing) + kOldFill);
        CHECK(g_fake.copy_n == kN);
        // The holder's own trylock on a non-recursive mutex fails; a success means the copy ran unlocked.
        CHECK(g_fake.copy_trylock != kCellOk);
        CHECK(env.field(kObjRingFill) == kOldFill + kN);
        CHECK(env.field(kObjFlag) == 0);
        CHECK(result == kN);
        CHECK(std::memcmp(env.base() + env.at(LoaderEnv::kRing) + kOldFill, env.base() + env.at(LoaderEnv::kSrc), kN) ==
              0);
        CHECK(g_fake.free_staging_calls == 0);
    }
}

// Flag != 0 and a staging buffer that is large enough: the bytes go to staging while the mutex is free, the staged
// count is set to n and the ring count stays.
void loaderStagingPath() {
    HangGuard guard("loaderStagingPath");
    for (const tox2::PpuThreadsMode mode : kModes) {
        LoaderEnv env;
        constexpr std::uint32_t kRingFill = 0x30;
        constexpr std::uint32_t kN = 0x40;
        env.setField(kObjFlag, 1);
        env.setField(kObjRingFill, kRingFill);
        env.setField(kObjStaging, env.at(LoaderEnv::kStaging));
        env.setField(kObjStagingCap, 0x100);
        env.setField(kObjStagingFill, 7);

        const std::uint32_t result = env.runLoader(mode, kN);

        CHECK(g_fake.copy_calls == 1);
        CHECK(g_fake.copy_dest == env.at(LoaderEnv::kStaging));
        CHECK(g_fake.copy_n == kN);
        // The staging copy takes its own short lock afterwards; during the copy the mutex is free.
        CHECK(g_fake.copy_trylock == kCellOk);
        CHECK(env.field(kObjStagingCap) == kN);
        CHECK(env.field(kObjStagingFill) == kN);
        CHECK(env.field(kObjRingFill) == kRingFill);
        CHECK(result == kN);
        CHECK(std::memcmp(env.base() + env.at(LoaderEnv::kStaging), env.base() + env.at(LoaderEnv::kSrc), kN) == 0);
        CHECK(g_fake.free_staging_calls == 0);
    }
}

// The decoder setup runs with a ring that already holds data.
constexpr std::uint32_t kRingFill = 0x100;
constexpr std::uint32_t kBufferSize = 0x8000;

void prepareDecoder(const LoaderEnv& env) {
    env.setField(kObjFlag, 0);
    env.setField(kObjRingFill, kRingFill);
    env.setField(kObjBufferSize, kBufferSize);
}

// SetData runs under the mutex, sees the flag still clear and the byte count it was given, and the flag is raised
// once it succeeded.
void decoderSetDataUnderLock() {
    HangGuard guard("decoderSetDataUnderLock");
    for (const tox2::PpuThreadsMode mode : kModes) {
        LoaderEnv env;
        prepareDecoder(env);
        g_fake.set_data_result = 0;

        env.runDecoder(mode);

        CHECK(g_fake.set_data_calls == 1);
        // The holder's own trylock on a non-recursive mutex fails; a success means SetData ran unlocked.
        CHECK(g_fake.set_data_trylock != kCellOk);
        CHECK(g_fake.set_data_flag == 0);
        CHECK(g_fake.set_data_ring_fill == kRingFill);
        CHECK(g_fake.set_data_args[0] == env.at(LoaderEnv::kObj) + 8);
        CHECK(g_fake.set_data_args[1] == env.at(LoaderEnv::kRing));
        CHECK(g_fake.set_data_args[2] == g_fake.set_data_ring_fill);
        CHECK(g_fake.set_data_args[3] == kBufferSize);
        CHECK(env.ringBlockAlign() == 0x2b0);
        CHECK(env.field(kObjFlag) == env.ringBlockAlign());
        CHECK(env.field(kObjRingFill) == kRingFill);
        CHECK(g_fake.release_decoder_calls == 1);
        CHECK(g_fake.teardown_end_calls == 1);
        CHECK(g_fake.unexpected_import_calls == 0);
    }
}

// A push that arrives while SetData runs waits for the mutex and then finds the flag set, so it goes to staging; the
// ring keeps the bytes SetData was given.
void decoderPushDuringSetData() {
    HangGuard guard("decoderPushDuringSetData");
    for (const tox2::PpuThreadsMode mode : kModes) {
        LoaderEnv env;
        constexpr std::uint32_t kN = 0x40;
        prepareDecoder(env);
        env.setField(kObjStaging, env.at(LoaderEnv::kStaging));
        env.setField(kObjStagingCap, 0x100);
        env.setField(kObjStagingFill, 7);
        g_fake.set_data_result = 0;

        env.runDecoder(mode, kN);

        CHECK(g_fake.set_data_calls == 1);
        CHECK(g_fake.set_data_trylock != kCellOk);
        CHECK(g_fake.copy_calls == 1);
        CHECK(g_fake.copy_dest == env.at(LoaderEnv::kStaging));
        CHECK(g_fake.copy_n == kN);
        CHECK(env.field(kObjStagingFill) == kN);
        CHECK(env.field(kObjRingFill) == kRingFill);
        CHECK(g_fake.set_data_args[2] == env.field(kObjRingFill));
        CHECK(env.field(kObjFlag) == env.ringBlockAlign());
        // The ring holds only what it held before the push.
        bool ring_untouched = true;
        for (std::uint32_t i = kRingFill; i < kRingFill + kN; i++) {
            ring_untouched = ring_untouched && env.base()[env.at(LoaderEnv::kRing) + i] == 0;
        }
        CHECK(ring_untouched);
        CHECK(std::memcmp(env.base() + env.at(LoaderEnv::kStaging), env.base() + env.at(LoaderEnv::kSrc), kN) == 0);
        CHECK(g_fake.teardown_end_calls == 1);
        CHECK(g_fake.unexpected_import_calls == 0);
    }
}

// A failed SetData ends at the stop byte without raising the flag and without a second attempt.
void decoderSetDataFailureNoFlag() {
    HangGuard guard("decoderSetDataFailureNoFlag");
    for (const tox2::PpuThreadsMode mode : kModes) {
        LoaderEnv env;
        prepareDecoder(env);
        g_fake.set_data_result = 0x80610001;

        env.runDecoder(mode);

        CHECK(g_fake.set_data_calls == 1);
        CHECK(g_fake.set_data_trylock != kCellOk);
        CHECK(env.field(kObjFlag) == 0);
        CHECK(g_fake.teardown_end_calls == 1);
        CHECK(g_fake.unexpected_import_calls == 0);
    }
}

// Runs the save DLC check with `count` DLC item ids, the one at `unlicensed` (if below `count`) owned by no installed
// DLC, and checks that it passes and frees the item vector.
void dlcCheckCase(std::uint32_t count, std::uint32_t unlicensed) {
    tox2::setLogSink([](std::string_view) {});
    CHECK(tox2::process().memory.reserve());
    std::uint8_t* base = tox2::process().memory.base();
    const std::uint32_t scratch = tox2::process().main.allocate(0x10000, 0x10000);
    CHECK(scratch != 0);
    tox2::GuestThread thread(1001, tox2::GuestThreadParams{}, 0, 0);
    Tox2PpuContext* ctx = &thread.context();

    g_dlc = DlcFakeState{};
    const std::uint32_t items = scratch + 0x100;
    for (std::uint32_t i = 0; i < count; i++) tox2Write32(base, items + 4 * i, 0x06000000u + i);
    g_dlc.items_begin = count != 0 ? items : 0;
    g_dlc.items_end = count != 0 ? items + 4 * count : 0;
    g_dlc.unlicensed_id = unlicensed < count ? 0x06000000u + unlicensed : 0;

    ctx->gpr[1] = scratch + 0xf000;
    ctx->gpr[3] = scratch + 0x8000;  // the save buffer; the fakes do not read it
    ctx->lr = 0;
    fn_00523fb8(ctx, base);

    CHECK(ctx->gpr[3] == 1);
    CHECK(ctx->gpr[1] == scratch + 0xf000);
    CHECK(g_dlc.frees == (count != 0 ? 1 : 0));
    if (count != 0) CHECK(g_dlc.freed == items);
    // The original stops at the first unlicensed item.
    CHECK(g_dlc.lookups == static_cast<int>(unlicensed < count ? unlicensed + 1 : count));

    tox2::process().main.free(scratch);
    tox2::setLogSink({});
}

// The save DLC check passes for an empty set, a fully licensed set and a set with an item of DLC that is not
// installed (the original returns 0 there), for counts that take each of the unrolled loop's paths.
void dlcCheckAlwaysPasses() {
    dlcCheckCase(0, 0);
    for (std::uint32_t count : {1u, 2u, 3u, 4u, 5u, 9u}) {
        dlcCheckCase(count, count);      // all licensed
        dlcCheckCase(count, 0);          // the first is not
        dlcCheckCase(count, count - 1);  // the last is not
    }
}

// A hidden task returns without running its body; a shown one runs it once and comes back with the body's r3.
void fieldHudTasksFollowTheToggle() {
    Tox2PpuFunc* const wrappers[] = {fn_002bc734, fn_002f6c84, fn_00306724, fn_003cd424, fn_003048e4};
    auto context = std::make_unique<Tox2PpuContext>();
    for (std::size_t i = 0; i < std::size(wrappers); ++i) {
        g_field_hud_calls[i] = 0;
        tox2SetFieldHudHidden(true);
        wrappers[i](context.get(), nullptr);
        CHECK(g_field_hud_calls[i] == 0);

        tox2SetFieldHudHidden(false);
        context->gpr[3] = 0;
        wrappers[i](context.get(), nullptr);
        CHECK(g_field_hud_calls[i] == 1);
        CHECK(context->gpr[3] == 0x1234);
    }
}

// While a Versus page is open an enemy's touch starts no battle; its other events, and every touch at another time,
// reach the game.
void heldFieldStartsNothing() {
    constexpr std::uint32_t kEvent = 0x3a200000u;
    constexpr std::uint32_t kTouch = 5;
    CHECK(tox2::process().memory.reserve());
    CHECK(tox2::process().memory.commit(kEvent, 0x10000u));
    std::uint8_t* const base = tox2::process().memory.base();
    auto context = std::make_unique<Tox2PpuContext>();
    const auto reachesTheGame = [&](std::uint32_t kind) {
        tox2Write32(base, kEvent + 8, kind);
        g_field_events = 0;
        context->gpr[7] = kEvent;
        context->gpr[3] = 0x55;
        fn_0031ef28(context.get(), base);
        CHECK(context->gpr[3] == (g_field_events != 0 ? 0x1234u : 0u));
        return g_field_events == 1;
    };
    CHECK(reachesTheGame(kTouch));
    const auto phoneRings = [&] {
        g_phone_calls = 0;
        fn_0038a918(context.get(), base);
        return g_phone_calls == 1;
    };
    CHECK(phoneRings());
    tox2HoldField(true);
    CHECK(!phoneRings());
    CHECK(!reachesTheGame(kTouch));
    CHECK(reachesTheGame(1));
    CHECK(reachesTheGame(2));
    tox2HoldField(false);
    CHECK(reachesTheGame(kTouch));
    CHECK(phoneRings());
}

// In a duel the battle gets the same difficulty, setting, bonuses and story flags whatever save is loaded. The field
// and flags the duel has no answer for go on with the save, and so does everything outside a duel.
void duelsDoNotAskTheSave() {
    constexpr std::uint64_t kBattle = 0x000638a0u;
    constexpr std::uint64_t kRecords = 0x0024f6a0u;
    constexpr std::uint64_t kField = 0x0044a1f0u;
    std::uint8_t* const base = tox2::process().memory.base();
    auto context = std::make_unique<Tox2PpuContext>();
    const auto ask = [&](void (*function)(Tox2PpuContext*, std::uint8_t*), std::uint64_t place,
                         std::uint32_t argument) {
        context->lr = place;
        context->gpr[3] = argument;
        context->gpr[4] = 0x20;
        function(context.get(), base);
        return static_cast<std::uint32_t>(context->gpr[3]);
    };
    const auto asksTheSave = [&](std::uint64_t place) {
        return ask(fn_001d789c, place, 0) == 3u && ask(fn_001d79f8, place, 0) == 4u &&
               ask(fn_00214a80, place, 0) == 5u && ask(fn_003b0fac, place, 0x17b) == 6u;
    };
    CHECK(asksTheSave(kBattle));
    tox2::setPvpLocalVsDuel(true);
    for (const std::uint64_t place : {kBattle, kRecords}) {
        CHECK(ask(fn_001d789c, place, 0) == 0u);
        CHECK(ask(fn_001d79f8, place, 0) == 0u);
        CHECK(ask(fn_00214a80, place, 0) == 0u);
        CHECK(ask(fn_003b0fac, place, 0x17b) == 1u);
        CHECK(ask(fn_003b0fac, place, 0x2bf) == 0u);
        CHECK(ask(fn_003b0fac, place, 0x2de) == 6u);
    }
    CHECK(asksTheSave(kField));
    tox2::setPvpLocalVsDuel(false);
    CHECK(asksTheSave(kBattle));
}

// Only a hidden enemy of a Local VS duel is left out of the body push; every other actor runs the game's test.
void hiddenEnemyBodiesDoNotPush() {
    constexpr std::uint32_t kTable = 0x38350020u;
    constexpr std::uint32_t kStride = 0x800u;
    auto context = std::make_unique<Tox2PpuContext>();
    const auto skipped = [&](std::uint32_t actor) {
        g_body_test_calls = 0;
        context->gpr[3] = actor;
        fn_00081c84(context.get(), nullptr);
        CHECK(context->gpr[3] == (g_body_test_calls != 0 ? 0x1234u : 0u));
        return g_body_test_calls == 0;
    };
    tox2SetHiddenEnemyBodies(kTable, 0b1100u);
    CHECK(!skipped(kTable + 2u * kStride));  // no duel

    tox2::setPvpLocalVsDuel(true);
    CHECK(!skipped(kTable));
    CHECK(!skipped(kTable + kStride));
    CHECK(skipped(kTable + 2u * kStride));
    CHECK(skipped(kTable + 3u * kStride));
    CHECK(!skipped(kTable + 4u * kStride));
    CHECK(!skipped(kTable + 2u * kStride + 0x10u));  // not the start of a slot
    CHECK(!skipped(kTable + 34u * kStride));         // past the table
    CHECK(!skipped(kTable - kStride));

    tox2SetHiddenEnemyBodies(kTable, 0u);
    CHECK(!skipped(kTable + 2u * kStride));
    tox2::setPvpLocalVsDuel(false);
}

// A hidden enemy stands in nobody's way, but it stays alive for the rest of the battle.
void hiddenEnemiesAreNoObstacles() {
    auto context = std::make_unique<Tox2PpuContext>();
    const auto out = [&](Tox2PpuFunc* plan) {
        g_body_out.fill(false);
        plan(context.get(), nullptr);
        return g_body_out;
    };
    constexpr std::array<bool, 4> kNone{};
    constexpr std::array<bool, 4> kEnemies{false, false, true, true};
    tox2SetHiddenEnemyBodies(kRunTable, 0b1100u);
    CHECK(out(fn_000759a0) == kNone);  // no duel
    tox2::setPvpLocalVsDuel(true);
    CHECK(out(fn_000759a0) == kEnemies);
    CHECK(out(fn_000f5dac) == kEnemies);
    context->gpr[3] = kRunTable + 2u * 0x800u;
    fn_0005b834(context.get(), nullptr);
    CHECK(context->gpr[3] == 0u);
    tox2SetHiddenEnemyBodies(kRunTable, 0u);
    CHECK(out(fn_000759a0) == kNone);
    tox2::setPvpLocalVsDuel(false);
}

// While two PCs run the same fight, a fighter's size does not depend on the place, and its model ends up where it was.
void bodiesHaveOneSizeEverywhere() {
    constexpr std::uint32_t kMemory = 0x20020000u;
    constexpr std::uint32_t kModel = kMemory + 0x1000u;
    constexpr std::uint32_t kNode = kMemory + 0x2000u;
    constexpr std::uint32_t kTransform = kMemory + 0x3000u;
    constexpr std::uint32_t kBody = kMemory + 0x4000u;
    constexpr float kPlace = 617.5f;
    tox2::GuestMemory& memory = tox2::process().memory;
    CHECK(memory.reserve());
    CHECK(memory.commit(kMemory, 0x10000u));
    std::uint8_t* base = memory.base();
    tox2Write32(base, kMemory + 0x50u, kModel);
    tox2Write32(base, kMemory + 0x2a0u, kBody);
    tox2Write32(base, kModel + 0x34u, kNode);
    tox2Write32(base, kNode + 0x9c4u, kTransform);
    for (std::uint32_t at = 0; at < 0x40u; at += 4u) tox2Write32(base, kNode + 0x260u + at, 0x100u + at);
    for (std::uint32_t at = 0; at < 0xd0u; at += 4u) tox2Write32(base, kTransform + at, 0x200u + at);
    tox2Write32(base, kNode + 0x290u, std::bit_cast<std::uint32_t>(kPlace));
    tox2Write32(base, kTransform + 0x28u, std::bit_cast<std::uint32_t>(kPlace));
    const std::vector<std::uint8_t> before(base + kNode, base + kTransform + 0xd0u);
    const auto radius = [&] {
        auto context = std::make_unique<Tox2PpuContext>();
        g_measurings = 0;
        context->gpr[3] = kMemory;
        fn_0004fe68(context.get(), base);
        CHECK(g_part_in_world == kPlace + 10.1f);
        CHECK(std::equal(before.begin(), before.end(), base + kNode));
        return std::bit_cast<float>(tox2Read32(base, kBody + 0x50u));
    };
    CHECK(radius() != 10.1f);
    CHECK(g_measurings == 1);
    tox2::startFixedFight();
    CHECK(radius() == 10.1f);
    CHECK(g_measurings == 2);
    tox2Write32(base, kMemory + 0x2a0u, 0u);  // a fighter without a body: the game's own check decides
    g_measurings = 0;
    auto context = std::make_unique<Tox2PpuContext>();
    context->gpr[3] = kMemory;
    fn_0004fe68(context.get(), base);
    CHECK(g_measurings == 1);
    tox2::endFixedFight();
}

// In a fight that runs by its own frames each place that draws has its own numbers, so one spark more on one PC does
// not change the next hit there.
void placesDrawTheirOwnNumbers() {
    constexpr std::uint32_t kHit = 0x00087a10u;
    constexpr std::uint32_t kSparks = 0x0092c8f4u;
    tox2::GuestThread fight_thread(0x01000000u, tox2::GuestThreadParams{}, 0, 0);
    tox2::GuestThread other_thread(0x01000014u, tox2::GuestThreadParams{}, 0, 0);
    std::uint8_t* base = tox2::process().memory.base();
    const auto fraction = [&](std::uint32_t place, double least, double most, tox2::GuestThread& thread) {
        Tox2PpuContext* ctx = &thread.context();
        ctx->lr = place;
        ctx->fpr[1].f64 = least;
        ctx->fpr[2].f64 = most;
        fn_00800f30(ctx, base);
        return ctx->fpr[1].f64;
    };
    const auto number = [&](std::uint32_t place, std::int32_t least, std::int32_t most, tox2::GuestThread& thread) {
        Tox2PpuContext* ctx = &thread.context();
        ctx->lr = place;
        ctx->gpr[3] = static_cast<std::uint64_t>(std::int64_t{least});
        ctx->gpr[4] = static_cast<std::uint64_t>(std::int64_t{most});
        fn_0080129c(ctx, base);
        return static_cast<std::int32_t>(ctx->gpr[3]);
    };
    const auto libraryNumber = [&](std::uint32_t place) {
        fight_thread.context().lr = place;
        fn_009872a0(&fight_thread.context(), base);
        return fight_thread.context().gpr[3];
    };
    // Without such a fight everyone draws the game's numbers.
    g_game_draws = 0;
    CHECK(fraction(kHit, 1.0, 2.0, fight_thread) == 2.0 && number(kHit, 1, 2, other_thread) == 2);
    CHECK(libraryNumber(kHit) == 5u && g_game_draws == 3);

    tox2::startFixedFight();
    tox2::takeFightDraws();
    // Ten hits in one battle frame, with `sparks` of an effect before each and another thread at work.
    const auto hits = [&](std::uint64_t frame, int sparks) {
        std::vector<double> drawn;
        tox2::beginFightNumbers(frame);
        for (int i = 0; i < 10; ++i) {
            for (int k = 0; k < sparks; ++k) {
                fraction(kSparks, 0.0, 1.0, fight_thread);
                number(kSparks + 0x40u, 0, 255, fight_thread);
                fraction(kHit, 0.0, 1.0, other_thread);
            }
            drawn.push_back(fraction(kHit, 0.9, 1.1, fight_thread));
        }
        return drawn;
    };
    const std::vector<double> quiet = hits(1u, 0);
    CHECK(hits(1u, 3) == quiet);
    const tox2::FightDraws draws = tox2::takeFightDraws();
    CHECK(draws.game == 20u && draws.engine == 60u);
    CHECK(hits(2u, 0) != quiet);
    CHECK(std::set<double>(quiet.begin(), quiet.end()).size() == quiet.size());

    // Every number in range, none far more often than the others, whether one place draws them all or each frame one.
    for (const bool one_frame : {true, false}) {
        std::array<int, 6> counts{};
        bool in_range = true;
        double sum = 0.0;
        for (std::uint64_t i = 0; i < 3000u; ++i) {
            if (!one_frame) tox2::beginFightNumbers(i);
            const double share = fraction(kHit, -0.5, 2.0, fight_thread);
            const std::int32_t whole = number(kHit, -2, 3, fight_thread);
            in_range = in_range && share >= -0.5 && share < 2.0 && whole >= -2 && whole <= 3;
            if (!in_range) break;
            sum += share;
            ++counts[static_cast<std::size_t>(whole + 2)];
        }
        CHECK(in_range);
        CHECK(std::abs(sum / 3000 - 0.75) < 0.08);
        CHECK(std::ranges::all_of(counts, [](int count) { return count > 400 && count < 600; }));
    }
    CHECK(number(kHit, 7, 7, fight_thread) == 7);
    CHECK(fraction(kHit, 3.0, 3.0, fight_thread) == 3.0);
    CHECK(libraryNumber(kHit) <= 0x3fffffffu);
    CHECK(g_game_draws == 3);
    tox2::endFixedFight();
}

// Two duel players share the push whichever of them the game would move; other pairs keep the game's result.
void duelPlayersShareThePush() {
    constexpr std::uint32_t kMemory = 0x20000000u;
    constexpr std::uint32_t kManagerGlobal = 0x010afad4u;
    tox2::GuestMemory& memory = tox2::process().memory;
    CHECK(memory.reserve());
    CHECK(memory.commit(kMemory, 0x10000u));
    CHECK(memory.commit(kManagerGlobal & ~0xffffu, 0x10000u));
    std::uint8_t* base = memory.base();
    constexpr std::uint32_t kManager = kMemory + 0x8000u;
    constexpr std::uint32_t kArena = kMemory + 0x9000u;
    tox2Write32(base, kManagerGlobal, kMemory + 0xa000u);
    tox2Write32(base, kMemory + 0xa000u, kManager);
    tox2Write32(base, kManager + 0x64u, kArena);
    tox2Write32(base, kArena + 0x3cu, std::bit_cast<std::uint32_t>(1000.0f));

    const std::uint32_t player1 = kMemory + tox2::pvpPlayer1Slot() * 0x800u;
    const std::uint32_t player2 = kMemory + tox2::pvpPlayer2Slot() * 0x800u;
    const std::uint32_t other = kMemory + 5u * 0x800u;
    auto context = std::make_unique<Tox2PpuContext>();
    const auto moved = [&](std::uint32_t actor) { return std::bit_cast<float>(tox2Read32(base, actor + 0xf4u)); };
    const auto push = [&](std::uint32_t a, std::uint32_t b) {
        tox2Write32(base, a + 0xf4u, 0u);
        tox2Write32(base, b + 0xf4u, 0u);
        context->gpr[3] = a;
        context->gpr[4] = b;
        fn_000dc2b4(context.get(), base);
    };
    tox2SetHiddenEnemyBodies(kMemory, 0u);
    g_push_class = 2;
    push(player2, player1);  // no duel
    CHECK(moved(player2) == 10.0f && moved(player1) == 0.0f);

    tox2::setPvpLocalVsDuel(true);
    push(player2, player1);
    CHECK(moved(player2) == 5.0f && moved(player1) == -5.0f);
    push(player1, player2);
    CHECK(moved(player1) == 5.0f && moved(player2) == -5.0f);
    // Both pushes are counted for each player, and the sum starts over once taken.
    std::array<float, 2> pushed{};
    tox2TakePlayerPush(player2, pushed.data());
    CHECK(pushed[0] == 0.0f && pushed[1] == 0.0f);  // 5 and -5
    push(player2, player1);
    tox2TakePlayerPush(player2, pushed.data());
    CHECK(pushed[0] == 5.0f && pushed[1] == 0.0f);
    tox2TakePlayerPush(player2, pushed.data());
    CHECK(pushed[0] == 0.0f);
    tox2TakePlayerPush(player1, pushed.data());
    CHECK(pushed[0] == -5.0f);
    push(player1, other);
    CHECK(moved(player1) == 10.0f && moved(other) == 0.0f);

    // An attacker keeps their place while the other one is being hit, whoever comes first in the pair.
    const auto act = [&](std::uint32_t first, std::uint32_t second) {
        tox2Write32(base, player1 + 0x14u, first);
        tox2Write32(base, player2 + 0x14u, second);
    };
    act(0x12u, 0x17u);
    push(player2, player1);
    CHECK(moved(player2) == 10.0f && moved(player1) == 0.0f);
    push(player1, player2);
    CHECK(moved(player2) == -10.0f && moved(player1) == 0.0f);
    act(0x17u, 0x12u);
    push(player2, player1);
    CHECK(moved(player1) == -10.0f && moved(player2) == 0.0f);
    act(0x12u, 0xbu);  // blocked
    push(player2, player1);
    CHECK(moved(player2) == 5.0f && moved(player1) == -5.0f);
    act(0x12u, 0x12u);
    push(player2, player1);
    CHECK(moved(player2) == 5.0f && moved(player1) == -5.0f);
    // The one being hit has the arena's edge behind them: the game's own result stands and the attacker moves.
    act(0x17u, 0x12u);
    tox2Write32(base, player1 + 0xe8u, std::bit_cast<std::uint32_t>(-998.0f));
    push(player2, player1);
    CHECK(moved(player2) == 10.0f && moved(player1) == 0.0f);
    tox2Write32(base, player1 + 0xe8u, 0u);
    act(0u, 0u);

    // The player behind stands at the arena's edge: the other one takes the whole push.
    tox2Write32(base, player1 + 0xe8u, std::bit_cast<std::uint32_t>(-998.0f));
    push(player2, player1);
    CHECK(moved(player2) == 10.0f && moved(player1) == 0.0f);
    tox2Write32(base, player1 + 0xe8u, 0u);

    g_push_class = 12;  // a state the game does not let others push
    push(player2, player1);
    CHECK(moved(player2) == 10.0f && moved(player1) == 0.0f);
    tox2::setPvpLocalVsDuel(false);
}

// A hit goes through the game's own data into the combo rules, and the wrappers answer from them.
void comboRulesFollowTheHits() {
    constexpr std::uint32_t kPlayers = 0x30000000u;  // two actors, then their records and the arte table
    constexpr std::uint32_t kRecord[2] = {kPlayers + 0x2000u, kPlayers + 0xa000u};
    constexpr std::uint32_t kHit = kPlayers + 0x12000u;
    constexpr std::uint32_t kTable = kPlayers + 0x14000u;
    constexpr std::uint32_t kArteTableGlobal = 0x010aeb54u;
    constexpr std::uint32_t kNormal = 0x20u;
    constexpr std::uint32_t kArte = 0x21u;
    tox2::GuestMemory& memory = tox2::process().memory;
    CHECK(memory.commit(kPlayers, 0x20000u));
    CHECK(memory.commit(0x010b0000u, 0x10000u));  // holds the address of the script list
    CHECK(memory.commit(0x010c0000u, 0x10000u));  // holds the address of the sound files
    CHECK(memory.commit(0x30a00000u, 0x10000u));  // running scripts
    std::uint8_t* base = memory.base();
    const std::uint32_t players[2] = {kPlayers, kPlayers + 0x800u};
    for (std::size_t i = 0; i < 2u; i++) {
        tox2Write32(base, players[i] + 0x4cu, kRecord[i]);
        tox2Write32(base, players[i] + 0x14u, 3u);
        tox2Write32(base, kRecord[i] + 0x08u, 9u);
        tox2Write32(base, kRecord[i] + 0x14u, 100u);
        tox2Write32(base, kRecord[i] + 0x28u, 250u);
    }
    tox2Write32(base, kArteTableGlobal, kTable);
    tox2Write32(base, kTable + 8u, kTable + 0x100u);
    tox2Write32(base, kTable + 0x100u + kNormal * 4u, kTable + 0x1000u);
    tox2Write32(base, kTable + 0x100u + kArte * 4u, kTable + 0x1100u);
    tox2Write32(base, kTable + 0x1100u + 8u, 2u);
    const auto hit = [&](std::uint32_t attack, bool blocked) {
        tox2Write32(base, kHit + 0x14u, players[0]);
        tox2Write32(base, kHit + 0x2cu, attack);
        base[kHit + 0x62u] = blocked ? 1 : 0;
        tox2::versusComboHit(base, players[1], kHit);
    };
    const auto frames = [&](std::uint32_t action, int count) {
        tox2Write32(base, players[1] + 0x14u, action);
        for (int i = 0; i < count; i++) tox2::versusComboFrame(base, players[0], players[1]);
    };
    auto context = std::make_unique<Tox2PpuContext>();
    // Whether the wrapper left the generated body out.
    const auto refused = [&](auto function, std::uint32_t actor, std::uint32_t argument) {
        context->gpr[3] = actor;
        context->gpr[4] = argument;
        g_combo_rule_calls = 0;
        function(context.get(), base);
        return g_combo_rule_calls == 0;
    };
    const auto tp = [&] { return tox2Read32(base, kRecord[0] + 0x14u); };

    tox2::setPvpLocalVsDuel(true);
    frames(3u, 1);
    CHECK(refused(fn_00066784, players[0], players[1]) && context->gpr[3] == 0u);
    CHECK(refused(fn_00066784, players[1], players[0]));
    CHECK(!refused(fn_00066784, players[0], players[0]) && !refused(fn_00066784, players[1], players[1]));
    CHECK(!refused(fn_00066784, players[0], kHit));  // anyone else: the game decides
    // The animation of Leia's normals plays faster during the wind-up, on top of the speed the game set.
    constexpr std::uint32_t kModel = kPlayers + 0x12000u;
    constexpr std::uint32_t kScene = kPlayers + 0x13000u;
    constexpr std::uint32_t kSpeed = kScene + 0x9e0u + 0x9d8u;
    const auto game_speed = [&](float speed) { tox2Write32(base, kSpeed, std::bit_cast<std::uint32_t>(speed)); };
    const auto speed_in = [&](std::uint32_t action, std::uint32_t attack, std::uint32_t frame) {
        tox2Write32(base, players[0] + 0x14u, action);
        tox2Write32(base, players[0] + 0x20u, frame);
        tox2Write32(base, players[0] + 0x330u, attack);
        tox2::versusComboFrame(base, players[0], players[1]);
        return std::bit_cast<float>(tox2Read32(base, kSpeed));
    };
    constexpr float kFaster = 1.42f;
    tox2Write32(base, players[0] + 0x50u, kModel);
    tox2Write32(base, kModel + 0x34u, kScene);
    game_speed(1.0f);
    CHECK(speed_in(0x12u, kNormal, 1u) == 1.0f);  // Ludger
    tox2Write32(base, kRecord[0] + 0x08u, 6u);
    CHECK(speed_in(0x11u, kNormal, 1u) == kFaster);
    CHECK(speed_in(0x12u, kNormal, 16u) == kFaster);  // not multiplied again each frame
    CHECK(speed_in(0x12u, kNormal, 17u) == 1.0f);
    CHECK(speed_in(0x12u, kArte, 2u) == 1.0f);
    CHECK(speed_in(0x12u, kNormal, 2u) == kFaster);
    game_speed(1.5f);  // the attack sets its own speed on the way
    CHECK(speed_in(0x12u, kNormal, 3u) == 1.5f * kFaster);
    CHECK(speed_in(3u, 0u, 0u) == 1.5f);

    // Alvin's charge: all of it, and only that.
    game_speed(1.0f);
    CHECK(speed_in(0x11u, 0xbeu, 0u) == 1.25f);
    CHECK(speed_in(0x12u, 0xbeu, 90u) == 1.25f);
    CHECK(speed_in(0x12u, 0xbfu, 5u) == 1.0f);

    // The wait in its script: found by its count among the running scripts, then 250 more a frame up to its end.
    {
        constexpr std::uint32_t kScripts = 0x30a00000u;
        constexpr std::uint32_t kOtherScript = 0x30a02000u;
        constexpr std::uint32_t kChargeScript = 0x30a04000u;
        const auto count = [&](std::uint32_t script) {
            return static_cast<std::int32_t>(tox2Read32(base, script + 0x1064u));
        };
        const auto set_count = [&](std::uint32_t script, std::int32_t value) {
            tox2Write32(base, script + 0x1064u, static_cast<std::uint32_t>(value));
        };
        tox2Write32(base, 0x010b8778u, kScripts);
        tox2Write32(base, kScripts + 0xecu, kOtherScript + 8u);
        tox2Write32(base, kOtherScript + 8u, kChargeScript + 8u);
        tox2Write32(base, kChargeScript + 8u, 0u);
        set_count(kOtherScript, -12000);
        set_count(kChargeScript, -37000);
        speed_in(0x12u, 0xbeu, 3u);
        CHECK(count(kChargeScript) == -37000);
        set_count(kChargeScript, -36000);
        speed_in(0x12u, 0xbeu, 4u);
        CHECK(count(kChargeScript) == -35750);
        speed_in(0x12u, 0xbeu, 4u);  // paused
        CHECK(count(kChargeScript) == -35750);
        set_count(kChargeScript, 6);  // the wait is over and the script uses the place for something else
        speed_in(0x12u, 0xbeu, 40u);
        set_count(kChargeScript, 1006);
        speed_in(0x12u, 0xbeu, 41u);
        CHECK(count(kChargeScript) == 1006 && count(kOtherScript) == -12000);
        set_count(kChargeScript, -37000);  // another attack
        speed_in(0x12u, 0xbfu, 3u);
        set_count(kChargeScript, -36000);
        speed_in(0x12u, 0xbfu, 4u);
        CHECK(count(kChargeScript) == -36000);
        tox2Write32(base, 0x010b8778u, 0u);
    }
    CHECK(speed_in(3u, 0u, 0u) == 1.0f);

    // Jude: only the first normal of a string, up to its hit.
    tox2Write32(base, kRecord[0] + 0x08u, 1u);
    game_speed(1.0f);
    CHECK(speed_in(0x11u, kNormal, 0u) == 1.35f);
    CHECK(speed_in(0x12u, kNormal, 0u) == 1.35f);
    CHECK(speed_in(0x12u, kNormal, 14u) == 1.35f);
    CHECK(speed_in(0x12u, kNormal, 15u) == 1.0f);
    CHECK(speed_in(0x11u, kNormal, 1u) == 1.0f);  // the second normal
    CHECK(speed_in(0x12u, kNormal, 0u) == 1.0f);
    CHECK(speed_in(0x12u, kNormal, 5u) == 1.0f);
    CHECK(speed_in(3u, 0u, 0u) == 1.0f);
    CHECK(speed_in(0x11u, kNormal, 0u) == 1.35f);  // a new string
    CHECK(speed_in(3u, 0u, 0u) == 1.0f);
    // Milla: the same, with a longer wind-up.
    tox2Write32(base, kRecord[0] + 0x08u, 2u);
    CHECK(speed_in(0x11u, kNormal, 0u) == 2.0f);
    CHECK(speed_in(0x12u, kNormal, 19u) == 2.0f);
    CHECK(speed_in(0x12u, kNormal, 20u) == 1.0f);
    CHECK(speed_in(0x11u, kNormal, 1u) == 1.0f);  // the second normal
    CHECK(speed_in(3u, 0u, 0u) == 1.0f);

    for (const auto& [character, last_frame, speed] :
         {std::tuple{5u, 13u, 1.65f}, std::tuple{8u, 23u, 1.13f}}) {  // Rowen and Muzet
        tox2Write32(base, kRecord[0] + 0x08u, character);
        CHECK(speed_in(0x11u, kNormal, 0u) == speed);
        CHECK(speed_in(0x12u, kNormal, last_frame) == speed);
        CHECK(speed_in(0x12u, kNormal, last_frame + 1u) == 1.0f);
        CHECK(speed_in(0x11u, kNormal, 1u) == 1.0f);
        CHECK(speed_in(3u, 0u, 0u) == 1.0f);
    }
    tox2Write32(base, kRecord[0] + 0x08u, 2u);

    // The visual effects of her normals end with the attack.
    {
        constexpr std::uint32_t kBattleSystemToc = 0x010aed24u;
        constexpr std::uint32_t kEffects = kPlayers + 0x18000u;  // system, manager and list, then the effects
        constexpr std::uint32_t kList = kEffects + 0x100u;
        constexpr float kPlenty = 0.5f;
        const std::uint32_t old_system = tox2Read32(base, kBattleSystemToc);
        tox2Write32(base, kBattleSystemToc, kEffects + 0x40u);  // the variable
        tox2Write32(base, kEffects + 0x40u, kEffects);
        tox2Write32(base, kEffects + 0x70u, kEffects + 0x80u);
        tox2Write32(base, kEffects + 0x80u + 0x2cu, kList);
        tox2Write32(base, kList + 4u, kList + 0x10u);
        const auto object = [](std::uint32_t index) { return kEffects + 0x1000u + index * 0x200u; };
        for (std::uint32_t i = 0; i < 3u; i++) {
            const std::uint32_t node = object(i) + 0x140u;  // points back to its effect, +0x28: the next node
            tox2Write32(base, object(i) + 4u, node);
            tox2Write32(base, node, object(i));
            tox2Write32(base, node + 0x28u, i < 2u ? object(i + 1u) + 0x140u : 0u);
            tox2Write32(base, object(i) + 0x48u, object(i) + 0x180u);
        }
        tox2Write32(base, kList + 0x10u + 0x24u, object(0) + 0x140u);
        const auto set = [&](std::uint32_t i, std::uint32_t owner, std::uint32_t attack, bool hits, bool started,
                             std::uint32_t age, float seconds) {
            tox2Write32(base, object(i) + 0x20u, age);
            tox2Write32(base, object(i) + 0x40u, owner);
            tox2Write32(base, object(i) + 0x70u, attack);
            tox2Write32(base, object(i) + 0x84u, started ? 2u : 0u);
            tox2Write32(base, object(i) + 0xacu, std::bit_cast<std::uint32_t>(seconds));
            tox2Write32(base, object(i) + 0x180u, hits ? 0x4cu : 0x10u);
        };
        const auto seconds = [&](std::uint32_t i) { return std::bit_cast<float>(tox2Read32(base, object(i) + 0xacu)); };
        // A slash, its hit volume and the opponent's hit spark.
        set(0u, players[0], kNormal, false, true, 10u, kPlenty);
        set(1u, players[0], kNormal, true, false, 10u, 0.0f);
        set(2u, players[1], kNormal, false, true, 10u, kPlenty);
        speed_in(0x11u, kNormal, 0u);
        speed_in(0x12u, kNormal, 10u);
        CHECK(seconds(0u) == kPlenty);  // the hit is still to come
        set(1u, players[0], kNormal, true, true, 20u, kPlenty);
        speed_in(0x12u, kNormal, 20u);
        CHECK(seconds(0u) == kPlenty);
        set(1u, players[0], kNormal, true, true, 40u, 0.03f);
        speed_in(0x12u, kNormal, 40u);
        CHECK(seconds(0u) == tox2::kEndedEffectSeconds);
        CHECK(seconds(1u) == 0.03f && seconds(2u) == kPlenty);  // the hit volume and the opponent's: untouched
        set(0u, players[0], kNormal, false, true, 40u, 0.02f);
        speed_in(0x12u, kNormal, 41u);
        CHECK(seconds(0u) == 0.02f);  // never made longer

        // An attack without hit volumes: until the next action, also while an arte's effects stay.
        set(0u, players[0], kNormal, false, true, 0u, kPlenty);
        set(1u, players[0], kArte, false, true, 60u, kPlenty);
        speed_in(0x11u, kNormal, 0u);
        set(0u, players[0], kNormal, false, true, 32u, kPlenty);
        speed_in(0x12u, kNormal, 30u);
        CHECK(seconds(0u) == kPlenty);
        speed_in(0x11u, kNormal, 0u);
        CHECK(seconds(0u) == tox2::kEndedEffectSeconds && seconds(1u) == kPlenty);

        // A projectile keeps its looks while it flies, whatever the fighter does.
        set(0u, players[0], kNormal, false, true, 60u, kPlenty);
        set(1u, players[0], kNormal, true, true, 60u, kPlenty);
        speed_in(3u, 0u, 5u);
        CHECK(seconds(0u) == kPlenty);

        set(1u, players[0], kArte, false, true, 60u, kPlenty);
        tox2Write32(base, kRecord[0] + 0x08u, 9u);  // Ludger's stay as they are
        speed_in(3u, 0u, 5u);
        CHECK(seconds(0u) == kPlenty);
        tox2Write32(base, kBattleSystemToc, old_system);
    }
    tox2Write32(base, players[0] + 0x50u, 0u);
    tox2Write32(base, kRecord[0] + 0x08u, 9u);
    // The damage rules come off before the HP drops.
    {
        const std::uint32_t old_percent = tox2::pvpDamagePercent();
        const std::uint32_t old_attack = tox2Read32(base, kHit + 0x2cu);
        const auto hp_change = [&](std::uint32_t actor, std::int32_t amount, std::uint32_t from) {
            context->gpr[3] = actor;
            context->gpr[4] = static_cast<std::uint64_t>(static_cast<std::int64_t>(amount));
            context->gpr[9] = from;
            fn_00067230(context.get(), base);
            return g_hp_change;
        };
        tox2::setPvpDamagePercent(25u);
        tox2Write32(base, kRecord[0] + 0x10u, 900u);
        tox2Write32(base, kHit + 0x2cu, kArte);
        base[kHit + 0x61u] = 0;
        CHECK(hp_change(players[0], -940, kHit) == -235);  // more than the 900 HP left, and no KO
        CHECK(hp_change(players[0], -4000, kHit) == -1000);
        CHECK(hp_change(players[0], -2, kHit) == -1);
        base[kHit + 0x61u] = 1;
        CHECK(hp_change(players[0], -1000, kHit) == -150);
        base[kHit + 0x61u] = 0;
        tox2Write32(base, kHit + 0x2cu, kNormal);
        CHECK(hp_change(players[0], -100, kHit) == -50);
        CHECK(hp_change(players[0], 100, 0u) == 100);  // a heal
        CHECK(hp_change(players[0], 0, kHit) == 0);
        CHECK(hp_change(players[0], -100, 0u) == -25);   // poison
        CHECK(hp_change(players[0], -900, 0u) == -900);  // the game knocks the fighter out
        CHECK(hp_change(kPlayers + 0x1000u, -940, kHit) == -940);
        tox2::setPvpLocalVsDuel(false);
        CHECK(hp_change(players[0], -940, kHit) == -940);
        tox2::setPvpLocalVsDuel(true);
        tox2Write32(base, kHit + 0x2cu, old_attack);
        tox2::setPvpDamagePercent(old_percent);
    }
    // A blocked hit builds up no ailment, an open one does.
    base[kHit + 0x62u] = 1;
    CHECK(refused(fn_00087418, players[0], kHit) && refused(fn_00087418, players[1], kHit));
    CHECK(!refused(fn_00087418, kPlayers + 0x1000u, kHit));
    tox2::setPvpLocalVsDuel(false);
    CHECK(!refused(fn_00087418, players[1], kHit));
    tox2::setPvpLocalVsDuel(true);
    base[kHit + 0x62u] = 0;
    CHECK(!refused(fn_00087418, players[1], kHit));
    // The sidestepping arte: no movement along the ground, for its user in a duel only. The game still moves the actor.
    const auto speeds = [&](std::uint32_t actor, std::uint32_t action, std::uint32_t attack) {
        tox2Write32(base, actor + 0x14u, action);
        tox2Write32(base, actor + 0x330u, attack);
        for (std::uint32_t at = 0x100u; at <= 0x114u; at += 4u) tox2Write32(base, actor + at, 1u);
        CHECK(!refused(fn_00080720, actor, 0u));
        std::uint32_t sum = 0;
        for (std::uint32_t at = 0x100u; at <= 0x114u; at += 4u) sum += tox2Read32(base, actor + at);
        tox2Write32(base, actor + 0x14u, 3u);
        tox2Write32(base, actor + 0x330u, 0u);
        return sum;
    };
    CHECK(speeds(players[0], 0x12u, 0x698u) == 2u);  // the two vertical values stay
    CHECK(speeds(players[1], 0x11u, 0x698u) == 2u);
    CHECK(speeds(players[0], 0x12u, 0x699u) == 6u);
    CHECK(speeds(players[0], 0x17u, 0x698u) == 6u);  // hit out of the arte: the hit moves them
    CHECK(speeds(kPlayers + 0x1000u, 0x12u, 0x698u) == 6u);
    tox2::setPvpLocalVsDuel(false);
    CHECK(speeds(players[0], 0x12u, 0x698u) == 6u);
    tox2::setPvpLocalVsDuel(true);
    CHECK(!refused(fn_00072ea4, players[0], kArte));
    hit(kNormal, false);
    CHECK(tp() == 110u);
    hit(kNormal, true);
    CHECK(tp() == 115u);
    hit(kArte, false);
    CHECK(tp() == 115u);
    CHECK(refused(fn_00072ea4, players[0], kArte) && context->gpr[3] == 0u);
    CHECK(!refused(fn_00072ea4, players[0], kNormal));
    CHECK(!refused(fn_00072ea4, players[1], kArte));  // the other player's arte
    // Gaius: Swallow Fury takes Demonic Wrath out of the combo, but not the other way round.
    constexpr std::uint32_t kSwallowFury = 0x3fdu, kDemonicWrath = 0x69du;
    for (const std::uint32_t arte : {kSwallowFury, kDemonicWrath})
        tox2Write32(base, kTable + 0x100u + arte * 4u, kTable + 0x1100u);
    CHECK(!refused(fn_00072ea4, players[0], kDemonicWrath) && !refused(fn_00072ea4, players[0], kSwallowFury));
    hit(kDemonicWrath, false);
    CHECK(refused(fn_00072ea4, players[0], kDemonicWrath) && !refused(fn_00072ea4, players[0], kSwallowFury));
    frames(3u, 5);
    CHECK(!refused(fn_00072ea4, players[0], kDemonicWrath));
    hit(kSwallowFury, false);
    CHECK(refused(fn_00072ea4, players[0], kDemonicWrath) && !refused(fn_00072ea4, players[1], kDemonicWrath));
    frames(3u, 5);
    CHECK(!refused(fn_00072ea4, players[0], kDemonicWrath));
    for (const std::uint32_t arte : {kSwallowFury, kDemonicWrath}) tox2Write32(base, kTable + 0x100u + arte * 4u, 0u);
    hit(kArte, false);

    // Without Yuri picked, a taunt starts the motion the game asked for.
    constexpr std::uint32_t kTaunt = 27u;
    CHECK(!refused(fn_0006ed34, players[0], kTaunt) && context->gpr[4] == kTaunt);

    // The sound and the spark of a hit: the game's own, and Yuri's for the hits he lands.
    constexpr std::uint32_t kStack = kPlayers + 0x16000u;
    const auto shown = [&](std::uint32_t attacker, const char* label, std::uint64_t spark) {
        std::strcpy(reinterpret_cast<char*>(base) + kStack + kLabelOnStack, label);
        tox2Write32(base, kHit + 0x14u, attacker);
        context->gpr[1] = kStack;
        context->gpr[4] = kHit;
        g_spark = spark;
        fn_0011fe48(context.get(), base);
        return std::pair(g_played_label, static_cast<std::int64_t>(g_spark_colour));
    };
    using Shown = std::pair<std::string, std::int64_t>;
    const std::array<std::uint32_t, 2> characters{tox2Read32(base, kRecord[0] + 8u), tox2Read32(base, kRecord[1] + 8u)};
    tox2Write32(base, kRecord[0] + 8u, 9u);
    tox2Write32(base, kRecord[1] + 8u, 1u);
    CHECK(shown(players[0], "SEL_11_BTL_SLASH_HIT01", 124u) == Shown("SEL_11_BTL_SLASH_HIT01", -1));
    const auto trail = [&](Tox2PpuFunc* start, std::uint32_t actor) {
        context->gpr[3] = actor;
        start(context.get(), base);
        return g_trail == std::pair<std::uint64_t, std::uint64_t>(actor, 8u);
    };
    for (const std::uint32_t actor : players) {
        base[actor + 0x29u] = 1u;                       // the model is loaded
        tox2Write32(base, actor + 0x488u, 0x100009fu);  // and holds a weapon
    }
    CHECK(!trail(fn_0005b100, players[0]) && !trail(fn_00070198, players[0]));
    // At the start of a duel Ludger takes all three of his weapons in hand, and ends with the one he had.
    constexpr std::array<std::uint32_t, 3> kThree{0x100009fu, 0x10000c1u, 0x10000e3u};
    const auto taken_at_start = [&](std::uint32_t player, std::uint32_t in_hand) {
        g_weapons_taken.clear();
        tox2Write32(base, players[player] + 0x488u, 0u);
        tox2Write32(base, kRecord[player] + 0xf0u, in_hand);
        context->gpr[3] = players[player];
        fn_0005b100(context.get(), base);
        CHECK(tox2Read32(base, players[player] + 0x488u) == in_hand);
        CHECK(tox2Read32(base, kRecord[player] + 0xf0u) == in_hand);
        return g_weapons_taken;
    };
    using Weapons = std::vector<std::uint32_t>;
    for (std::uint32_t i = 0; i < 3u; ++i) tox2Write32(base, kRecord[0] + 0x4960u + i * 0x68u, kThree[i]);
    CHECK(taken_at_start(0, kThree[0]) == Weapons({kThree[0]}));  // a fighter with one weapon
    base[kRecord[0] + 0x4954u] = 1u;
    CHECK(taken_at_start(0, kThree[0]) == Weapons({kThree[0], kThree[1], kThree[2], kThree[0]}));
    CHECK(taken_at_start(0, kThree[1]) == Weapons({kThree[1], kThree[0], kThree[2], kThree[1]}));
    g_weapons_taken.clear();
    trail(fn_0005b100, players[0]);  // a later frame
    CHECK(g_weapons_taken.empty());
    tox2::setPvpLocalVsDuel(false);
    CHECK(taken_at_start(0, kThree[0]) == Weapons({kThree[0]}));  // the game's own battles
    tox2::setPvpLocalVsDuel(true);
    // The game's start of its sound files, without Yuri's folder and with it.
    constexpr std::uint32_t kSoundFiles = kPlayers + 0x17000u;
    constexpr std::uint32_t kReturn = 0x70e9c4u;
    const std::array<std::uint32_t, 2> sound_words{tox2Read32(base, 0x010c1778u), tox2Read32(base, 0x010c17c0u)};
    tox2Write32(base, 0x010c1778u, kSoundFiles);
    tox2Write32(base, 0x010c17c0u, 0xf676d8u);
    tox2Write32(base, kSoundFiles + 0x58u, 0u);
    using Calls = std::vector<std::array<std::uint64_t, 3>>;
    const auto start_sounds = [&] {
        g_sound_calls.clear();
        context->lr = kReturn;
        fn_00710674(context.get(), base);
        return g_sound_calls;
    };
    CHECK(start_sounds() == Calls({{0x710674u, kReturn, 0u}}));
    pickYuri();
    const std::uint64_t room = kSoundRoom + 0x1000u;
    CHECK(start_sounds() ==
          Calls({{0x949124u, room, 0u}, {kSoundFiles + 0x54u, 0xf676d8u, room}, {0x710674u, kReturn, 0u}}));
    CHECK(tox2Read32(base, kSoundFiles + 0x58u) == kSoundMemory);
    CHECK(start_sounds() == Calls({{0x710674u, kReturn, 0u}}));  // the file has its memory already
    tox2Write32(base, 0x010c1778u, sound_words[0]);
    tox2Write32(base, 0x010c17c0u, sound_words[1]);
    CHECK(trail(fn_0005b100, players[0]) && trail(fn_00070198, players[0]));
    CHECK(taken_at_start(0, kThree[0]) == Weapons({kThree[0]}));  // Yuri has his sword only
    base[kRecord[0] + 0x4954u] = 0u;
    tox2Write32(base, kRecord[0] + 0xf0u, 0u);
    // While the fight loads there is no weapon to colour yet.
    for (const std::uint32_t weapon : {0u, 0x1000084u, 0x100009fu}) {
        base[players[0] + 0x29u] = weapon == 0x100009fu ? 0u : 1u;
        tox2Write32(base, players[0] + 0x488u, weapon);
        CHECK(!trail(fn_0005b100, players[0]));
    }
    CHECK(!trail(fn_0005b100, players[1]) && !trail(fn_00070198, players[1]));
    CHECK(shown(players[0], "SEL_11_BTL_SLASH_HIT01", 124u) == Shown("SEL_YU_BTL_SLASH_HIT01", 8));
    CHECK(shown(players[0], "SEL_11_BTL_THRUST_HIT02", 125u) == Shown("SEL_YU_BTL_THRUST_HIT02", 8));
    CHECK(shown(players[0], "SEL_11_BTL_BLOW_HIT01", 3u) == Shown("SEL_YU_BTL_BLOW_HIT01", -1));
    CHECK(shown(players[0], "SEL_11_BTL_KICK_HIT02", 3u) == Shown("SEL_YU_BTL_KICK_HIT02", -1));
    // The sounds of a weapon's own set, and what stays the game's: critical hits (03), linked artes (04) and elements.
    CHECK(shown(players[0], "Hit_Slash02", 124u) == Shown("SEL_YU_BTL_SLASH_HIT02", 8));
    CHECK(shown(players[0], "Hit_Thrust01", 125u) == Shown("SEL_YU_BTL_THRUST_HIT01", 8));
    CHECK(shown(players[0], "Hit_Slash03", 124u) == Shown("Hit_Slash03", 8));
    CHECK(shown(players[0], "SEL_11_BTL_BLOW_HIT03", 3u) == Shown("SEL_11_BTL_BLOW_HIT03", -1));
    CHECK(shown(players[0], "SEL_11_BTL_KICK_HIT03", 3u) == Shown("SEL_11_BTL_BLOW_HIT03", -1));
    CHECK(shown(players[0], "Hit_Kick03", 3u) == Shown("Hit_Kick03", -1));
    CHECK(shown(players[0], "SEL_11_BTL_SLASH_HIT04", 124u) == Shown("SEL_11_BTL_SLASH_HIT04", 8));
    CHECK(shown(players[0], "SEL_11_BTL_BASE_HIT_WIND", 124u) == Shown("SEL_11_BTL_BASE_HIT_WIND", 8));
    CHECK(shown(players[1], "Hit_Slash02", 124u) == Shown("Hit_Slash02", -1));
    // The swing of the weapon: his own in the taunt with the spin, else none. The opponent keeps the weapon's.
    const auto swing = [&](std::uint32_t actor, std::uint32_t motion) {
        constexpr std::uint32_t kLabel = kStack + 0x800u;
        std::strcpy(reinterpret_cast<char*>(base) + kLabel, "Attack_Slash02");
        const std::uint32_t old = tox2Read32(base, actor + 0x25cu);
        tox2Write32(base, actor + 0x25cu, motion);
        context->gpr[1] = kStack;
        context->gpr[3] = actor;
        context->gpr[4] = kLabel;
        g_played_label.clear();
        fn_000465a8(context.get(), base);
        tox2Write32(base, actor + 0x25cu, old);
        CHECK(context->gpr[1] == kStack);
        return g_played_label;
    };
    CHECK(swing(players[0], 50u).empty() && swing(players[0], 72u) == "SEL_YU_BTL_SLASH_ATTACK");
    CHECK(swing(players[1], 50u) == "Attack_Slash02" && swing(players[1], 72u) == "Attack_Slash02");
    CHECK(shown(players[0], "SEL_11_BTL_MAGIC_HIT01", 127u) == Shown("SEL_11_BTL_MAGIC_HIT01", -1));
    CHECK(shown(players[0], "SEL_11_BTL_SHOT_HIT01", 126u) == Shown("SEL_11_BTL_SHOT_HIT01", -1));
    CHECK(shown(players[1], "SEL_11_BTL_SLASH_HIT01", 124u) == Shown("SEL_11_BTL_SLASH_HIT01", -1));
    yuriAlteredArtes(base, {players[0], players[1]}, {kRecord[0], kRecord[1]}, kHit);
    // Outside a hit of his the two functions leave everything alone.
    std::strcpy(reinterpret_cast<char*>(base) + kStack + kLabelOnStack, "SEL_11_BTL_SLASH_HIT01");
    context->gpr[4] = kStack + kLabelOnStack;
    fn_0023b7b4(context.get(), base);
    CHECK(g_played_label == "SEL_11_BTL_SLASH_HIT01");
    tox2::setYuri(false);
    for (std::size_t i = 0; i < 2; ++i) tox2Write32(base, kRecord[i] + 8u, characters[i]);

    CHECK(!refused(fn_0005d1c4, players[0], 1u));
    CHECK(refused(fn_0005d1c4, players[0], 1u));
    CHECK(!refused(fn_0005d1c4, players[0], 2u));  // another bonus type
    CHECK(tox2::takeVersusCrit(0u) && !tox2::takeVersusCrit(0u));

    frames(0x19u, 5);
    CHECK(!refused(fn_000718fc, players[1], kHit));
    hit(kArte, false);
    frames(0x18u, 5);
    frames(0x19u, 1);
    CHECK(refused(fn_000718fc, players[1], kHit));
    CHECK(!refused(fn_000718fc, players[0], kHit));
    CHECK(tp() == 125u);
    CHECK(tox2::takeVersusBonusAc(0u) == 1u && tox2::takeVersusBonusAc(0u) == 0u);
    tox2::setPvpLocalVsDuel(false);
    CHECK(!refused(fn_000718fc, players[1], kHit) && !refused(fn_00072ea4, players[0], kArte));
    CHECK(!refused(fn_00066784, players[0], players[1]));
    tox2::setPvpLocalVsDuel(true);
    frames(3u, 5);
    CHECK(!refused(fn_000718fc, players[1], kHit) && !refused(fn_00072ea4, players[0], kArte));

    constexpr std::uint32_t kStrong = 0x3f6u;
    // Milla's wind ball catches a launched fighter and holds one in hit stun.
    constexpr std::uint32_t kCondemnation = 0x35u;
    const auto reaction_to = [&](std::uint32_t attack, std::uint32_t reaction, std::uint32_t action, bool on_ground) {
        tox2Write32(base, players[1] + 0x3e4u, reaction);
        tox2Write32(base, players[1] + 0x14u, action);
        tox2Write32(base, players[1] + 0x194u, on_ground ? 0x40u : 0u);
        tox2Write32(base, kHit + 0x2cu, attack);
        context->gpr[3] = players[1];
        context->gpr[4] = kHit;
        context->gpr[5] = 0;
        fn_00058f14(context.get(), base);
        const bool standing = g_no_launch == 1u;
        CHECK(g_seen_action == (standing ? 0x17u : action));
        context->gpr[3] = players[1];
        fn_00062b88(context.get(), base);
        CHECK(g_seen_action == (standing && attack == 0x2bu ? 0x17u : action));
        const std::uint32_t caught = action == 0x17u ? 0x42000000u : 0x42340000u;  // 32 or 45
        const bool own_length = standing && attack == 0x2bu;
        CHECK(tox2Read32(base, players[1] + 0x3e8u) == (own_length ? caught : 0x41f00000u));  // or the game's 30
        CHECK(tox2Read32(base, players[1] + 0x14u) == action);
        CHECK(!standing || tox2Read32(base, players[1] + 0x3e4u) == 1u);
        return standing;
    };
    const std::uint32_t old_hp = tox2Read32(base, kRecord[1] + 0x10u);
    tox2Write32(base, kRecord[1] + 0x10u, 100u);
    base[kHit + 0x62u] = 0;
    constexpr std::uint32_t kWindBall = 0x2bu;
    CHECK(!reaction_to(kCondemnation, 3u, 3u, true));  // its explosion launches
    CHECK(!reaction_to(kCondemnation, 3u, 0x17u, true));
    CHECK(!reaction_to(kStrong, 3u, 3u, true));            // another attack
    CHECK(!reaction_to(kCondemnation, 3u, 0x18u, false));  // already launched
    CHECK(reaction_to(kWindBall, 1u, 0x18u, false));       // the catch
    CHECK(reaction_to(kWindBall, 1u, 0x17u, true));        // held in hit stun
    CHECK(!reaction_to(kWindBall, 1u, 3u, true));
    CHECK(!reaction_to(kWindBall, 1u, 0x19u, true));
    // Binding Sphere staggers where the game's dice would have it knock down.
    constexpr std::uint32_t kBindingSphere = 0x34u;
    for (const std::uint32_t action : {3u, 5u, 8u, 9u, 0x12u, 0x17u})
        CHECK(reaction_to(kBindingSphere, 4u, action, true));
    CHECK(reaction_to(kBindingSphere, 3u, 8u, false));
    CHECK(reaction_to(0x41fu, 4u, 3u, true));  // Muzet's
    CHECK(!reaction_to(kBindingSphere, 4u, 0x18u, false));
    CHECK(!reaction_to(kBindingSphere, 4u, 0x19u, true));
    base[kHit + 0x62u] = 1;
    CHECK(!reaction_to(kBindingSphere, 4u, 3u, true));
    CHECK(!reaction_to(kWindBall, 1u, 0x18u, false));  // blocked
    base[kHit + 0x62u] = 0;
    tox2Write32(base, kRecord[1] + 0x10u, 0u);
    CHECK(!reaction_to(kWindBall, 1u, 0x18u, false));  // a KO
    tox2Write32(base, kRecord[1] + 0x10u, old_hp);

    // A charged Splash pulls the opponent back to where they were at its release.
    const auto pull = [&](std::uint32_t caster_action, std::uint32_t attack, std::uint32_t action, float distance) {
        const auto put = [&](std::uint32_t address, float value) {
            tox2Write32(base, address, std::bit_cast<std::uint32_t>(value));
        };
        const auto get = [&](std::uint32_t address) { return std::bit_cast<float>(tox2Read32(base, address)); };
        const auto frame = [&](std::uint32_t caster, std::uint32_t opponent, float x) {
            tox2Write32(base, players[0] + 0x14u, caster);
            tox2Write32(base, players[0] + 0x330u, attack);
            tox2Write32(base, players[1] + 0x14u, opponent);
            put(players[1] + 0xe8u, x);
            put(players[1] + 0xf0u, 50.0f);
            put(players[1] + 0xf4u, 1.0f);  // of a body push in the same frame
            put(players[1] + 0xfcu, 0.0f);
            tox2::versusComboFrame(base, players[0], players[1]);
        };
        frame(0x13u, 3u, 400.0f);          // where the cast was aimed does not count
        frame(caster_action, 3u, 100.0f);  // the release
        CHECK(get(players[1] + 0xf4u) == 1.0f);
        frame(caster_action, action, 100.0f + distance);
        CHECK(get(players[1] + 0xfcu) == 0.0f);
        return get(players[1] + 0xf4u) - 1.0f;
    };
    constexpr std::uint32_t kSplash = 0x42u;
    const auto about = [](float value, float expected) { return std::abs(value - expected) < 0.001f; };
    CHECK(about(pull(0x15u, kSplash, 3u, 200.0f), -4.0f));
    CHECK(about(pull(0x15u, kSplash, 0x17u, -200.0f), 4.0f));
    CHECK(about(pull(0x15u, kSplash, 3u, 17.0f), -2.0f));  // stops short of the centre
    CHECK(about(pull(0x15u, kSplash, 3u, 10.0f), 0.0f));
    CHECK(about(pull(0x15u, kSplash, 3u, 400.0f), 0.0f));     // got away
    CHECK(about(pull(0x12u, kSplash, 3u, 200.0f), 0.0f));     // not charged
    CHECK(about(pull(0x13u, kSplash, 3u, 200.0f), 0.0f));     // still charging
    CHECK(about(pull(0x15u, kStrong, 3u, 200.0f), 0.0f));     // another arte
    CHECK(about(pull(0x15u, kSplash, 0xfu, 200.0f), 0.0f));   // a step
    CHECK(about(pull(0x15u, kSplash, 0x19u, 200.0f), 0.0f));  // on the ground
    tox2Write32(base, players[0] + 0x14u, 3u);
    tox2Write32(base, players[1] + 0x14u, 3u);
    tox2::versusComboFrame(base, players[0], players[1]);

    // Gaius' strong attack: a step cancels it once it hit, on the ground and in the air.
    const auto attack_with = [&](std::uint32_t attack, std::uint32_t action, bool on_ground) {
        tox2Write32(base, players[0] + 0x14u, action);
        tox2Write32(base, players[0] + 0x330u, attack);
        tox2Write32(base, players[0] + 0x194u, on_ground ? 0x40u : 0u);
        tox2::versusComboFrame(base, players[0], players[1]);
    };
    const auto steps_now = [&](std::uint32_t actor, std::uint32_t store_only) {
        context->gpr[3] = actor;
        context->gpr[4] = store_only;
        fn_00085c48(context.get(), base);
        return g_step_store_only == 0u;
    };
    attack_with(kStrong, 0x12u, true);
    CHECK(!steps_now(players[0], 1u));  // no hit yet
    CHECK(steps_now(players[0], 0u));   // the attack's own cancel window
    hit(kStrong, true);
    CHECK(!steps_now(players[0], 1u));  // blocked
    hit(kStrong, false);
    CHECK(steps_now(players[0], 1u));
    CHECK(!steps_now(players[1], 1u));
    // The one to the side: also before it can hit, to fake it, but not after a miss or a block.
    constexpr std::uint32_t kStrongSide = 0x5ceu;
    const auto side_in = [&](std::uint32_t frame, std::uint32_t action = 0x12u) {
        tox2Write32(base, players[0] + 0x190u, 0x38u);
        tox2Write32(base, players[0] + 0x20u, frame);
        attack_with(kStrongSide, action, true);
        return tox2Read32(base, players[0] + 0x190u) == 0x40038u;  // whether the game reads the step input
    };
    attack_with(kStrongSide, 3u, true);
    CHECK(side_in(1u) && steps_now(players[0], 1u));
    CHECK(side_in(42u) && steps_now(players[0], 1u));
    CHECK(!side_in(43u) && !steps_now(players[0], 1u));
    hit(kStrongSide, true);
    CHECK(!steps_now(players[0], 1u));
    hit(kStrongSide, false);
    CHECK(steps_now(players[0], 1u));
    CHECK(!side_in(1u, 0x17u) && !steps_now(players[0], 1u));  // hit out of it
    tox2Write32(base, players[0] + 0x20u, 0u);
    attack_with(kStrong, 0x12u, true);
    CHECK(!steps_now(players[0], 1u));  // the neutral one cannot be faked
    tox2Write32(base, players[0] + 0x190u, 0x38u);
    attack_with(0xbeu, 0x12u, true);  // Alvin's charge: at any time, and the game reads the input
    CHECK(steps_now(players[0], 1u));
    CHECK(tox2Read32(base, players[0] + 0x190u) == 0x40038u);
    tox2Write32(base, players[0] + 0x190u, 0x38u);
    attack_with(0xbfu, 0x12u, true);
    CHECK(!steps_now(players[0], 1u));
    CHECK(tox2Read32(base, players[0] + 0x190u) == 0x38u);
    attack_with(kStrong, 0x12u, true);
    hit(kStrong, false);
    // In the air the wrapper starts the stored step itself.
    constexpr std::uint32_t kNone = 0xffffffffu;
    const auto air_step = [&](std::uint32_t stored, std::uint32_t requested) {
        tox2Write32(base, players[0] + 0x35cu, stored);
        tox2Write32(base, players[0] + 0x1cu, requested);
        CHECK(!steps_now(players[0], 1u));
        return tox2Read32(base, players[0] + 0x1cu);
    };
    attack_with(kStrong, 0x12u, false);
    CHECK(air_step(0xfu, kNone) == 0xfu);
    CHECK(air_step(0x10u, kNone) == 0x10u);
    CHECK(air_step(kNone, kNone) == kNone);
    CHECK(air_step(0xfu, 0x17u) == 0x17u);  // hit stun requested in the same frame
    attack_with(kStrong, 0x11u, true);
    CHECK(!steps_now(players[0], 1u));  // the next strong attack
    attack_with(kStrong, 0x12u, false);
    CHECK(air_step(0xfu, kNone) == kNone);  // which missed
    attack_with(kNormal, 0x12u, true);
    hit(kNormal, false);
    CHECK(!steps_now(players[0], 1u));

    // Divine Ascension takes three hits without a flinch until the strike, in place of the arte's own guard; the next
    // one, or one that breaks a guard, gets through.
    constexpr std::uint32_t kDivineAscension = 0x404u;
    constexpr std::uint32_t kData = kTable + 0x1800u;
    constexpr std::uint32_t kFlags = 0x190u;
    constexpr std::uint32_t kGuardsAlone = 0x4002u;  // and another flag, which has to stay
    const std::uint32_t old_data = tox2Read32(base, kHit + 0xacu);
    tox2Write32(base, kHit + 0xacu, kData);
    tox2Write32(base, players[1] + kFlags, kGuardsAlone);
    const auto no_flinch = [&](float guard_damage, std::uint32_t actor) {
        tox2Write32(base, kData + 0x2cu, std::bit_cast<std::uint32_t>(guard_damage));
        context->gpr[3] = actor;
        context->gpr[4] = kHit;
        base[kHit + 0x64u] = base[kHit + 0x69u] = 0u;
        tox2Write32(base, kHit + 0x6cu, 0u);
        g_stances_asked = 0;
        fn_0005947c(context.get(), base);
        return context->gpr[3] != 0u;
    };
    // The game's marks for a hit on Iron Stance: held, broken, and that it was Iron Stance.
    const auto marks = [&](bool held, bool broken) {
        return base[kHit + 0x64u] == (held ? 1u : 0u) && base[kHit + 0x69u] == (broken ? 1u : 0u) &&
               tox2Read32(base, kHit + 0x6cu) == (held || broken ? 2u : 0u);
    };
    const auto armor_in = [&](std::uint32_t action, std::uint32_t frame, std::uint32_t attack = kDivineAscension) {
        tox2Write32(base, players[0] + 0x20u, frame);
        attack_with(attack, action, true);
        tox2Write32(base, players[0] + kFlags, kGuardsAlone);
    };
    // Whether a hit on `actor` that something guards stays a guarded one when its damage is set.
    const auto stays_guarded = [&](std::uint32_t actor, std::uint32_t guard) {
        tox2Write32(base, kHit + 0x18u, actor);
        tox2Write32(base, kHit + 0x70u, guard);
        base[kHit + 0x62u] = 1u;
        CHECK(!refused(fn_000a88e8, kHit, 0u));
        const bool guarded = base[kHit + 0x62u] != 0u;
        CHECK(tox2Read32(base, kHit + 0x70u) == (guarded ? guard : 0u));
        base[kHit + 0x62u] = 0u;
        return guarded;
    };
    constexpr std::uint32_t kSkillGuard = 1u;
    constexpr std::uint32_t kArteGuard = 3u;
    armor_in(3u, 0u);  // standing, with the attack's number left over: the game decides
    CHECK(no_flinch(100.0f, players[0]) && g_stances_asked == 1 && marks(false, false));
    CHECK(stays_guarded(players[0], kArteGuard));
    armor_in(0x11u, 1u);
    CHECK(!stays_guarded(players[0], kArteGuard) && stays_guarded(players[1], kArteGuard));
    CHECK(stays_guarded(players[0], kSkillGuard) && stays_guarded(players[0], 0u));
    CHECK(no_flinch(100.0f, players[1]) && g_stances_asked == 1 && marks(false, false));
    CHECK(no_flinch(4.0f, players[0]) && g_stances_asked == 0 && marks(true, false));
    armor_in(0x12u, 0u);  // the count goes on in the attack's next part
    CHECK(no_flinch(4.0f, players[0]) && no_flinch(49.0f, players[0]) && marks(true, false));
    CHECK(!no_flinch(4.0f, players[0]) && g_stances_asked == 0 && marks(false, true));  // the fourth
    armor_in(0x11u, 1u);  // another part of the same attack does not renew it ...
    CHECK(!no_flinch(4.0f, players[0]) && marks(false, false));
    armor_in(0x11u, 0u);  // ... starting it again does
    CHECK(no_flinch(4.0f, players[0]));
    CHECK(!no_flinch(100.0f, players[0]) && marks(false, true));
    CHECK(!no_flinch(4.0f, players[0]) && marks(false, false));  // broken for the rest of the attack
    armor_in(0x17u, 1u);
    armor_in(0x12u, 1u);
    CHECK(!no_flinch(50.0f, players[0]) && marks(false, true));
    armor_in(0x17u, 1u);
    armor_in(0x12u, 1u);
    tox2Write32(base, players[0] + kFlags, 2u);  // after the strike the game decides, and nothing is counted
    CHECK(no_flinch(4.0f, players[0]) && g_stances_asked == 1 && marks(false, false));
    tox2Write32(base, players[0] + kFlags, kGuardsAlone);
    CHECK(no_flinch(4.0f, players[0]) && marks(true, false));
    armor_in(0x12u, 1u, kStrong);  // other attacks keep what the game gives them
    CHECK(no_flinch(100.0f, players[0]) && g_stances_asked == 1 && marks(false, false));
    CHECK(stays_guarded(players[0], kArteGuard));
    armor_in(0x12u, 1u);
    tox2::setPvpLocalVsDuel(false);
    CHECK(stays_guarded(players[0], kArteGuard));
    CHECK(no_flinch(100.0f, players[0]) && g_stances_asked == 1 && marks(false, false));
    for (const std::uint32_t player : players) tox2Write32(base, player + kFlags, 0u);
    tox2Write32(base, kHit + 0xacu, old_data);
}

// Between two rounds a standing fighter shows a pose instead of the stance, and takes the stance again afterwards.
void posesTakeThePlaceOfTheStance() {
    constexpr std::uint32_t kActor = 0x30100000u;
    constexpr std::uint32_t kStatus = kActor + 0x1000u;
    constexpr std::uint32_t kModel = kActor + 0x7000u;
    constexpr std::uint32_t kNone = 0xffffffffu;
    constexpr std::uint32_t kStanding = 3u;
    constexpr std::uint32_t kStunned = 0x01050d28u + 0x1fu * 0x14u;  // in the game's table of actions
    constexpr std::uint64_t kLink = 0x988f4u;
    using tox2::RoundPose;
    tox2::GuestMemory& memory = tox2::process().memory;
    CHECK(memory.commit(kActor, 0x10000u));
    CHECK(memory.commit(kStunned & ~0xffffu, 0x10000u));
    std::uint8_t* const base = memory.base();
    auto context = std::make_unique<Tox2PpuContext>();
    tox2Write32(base, kActor + 0x14u, kStanding);
    tox2Write32(base, kActor + 0x1cu, kNone);
    tox2Write32(base, kActor + 0x4cu, kStatus);
    tox2Write32(base, kActor + 0x50u, kModel);
    tox2Write32(base, kStunned + 0xcu, 0xf27ff0u);
    tox2Write32(base, kStunned + 0x10u, 0xf28000u);
    base[kStatus + 0x4954u] = 1u;  // Ludger: his motions differ by the weapon in his hand
    const auto motion = [&] { return tox2Read32(base, kActor + 0x25cu); };
    const auto requested = [&] { return tox2Read32(base, kActor + 0x1cu); };
    // One frame of the standing action. Returns how many motions were started, and checks that the game's own function
    // gets the registers it expects.
    const auto stand = [&] {
        for (std::uint64_t r = 2; r <= 10u; ++r) context->gpr[r] = 0x100u + r;
        context->gpr[3] = kActor;
        context->gpr[4] = 0u;
        context->fpr[1].f64 = 7.5;
        context->lr = kLink;
        g_motion_starts.clear();
        g_eyes = g_mouth = {};
        g_step_store_only = 9u;
        fn_00085c48(context.get(), base);
        CHECK(g_step_store_only == 0u && context->gpr[3] == kActor && context->gpr[4] == 0u);
        CHECK(context->gpr[2] == 0x102u && context->gpr[5] == 0x105u && context->gpr[10] == 0x10au);
        CHECK(context->fpr[1].f64 == 7.5 && context->lr == kLink);
        CHECK(base[kStatus + 0x4954u] == 1u);
        return g_motion_starts.size();
    };

    tox2::setRoundPose(0u, kActor, RoundPose::Winner);
    CHECK(stand() == 0u && motion() == 0u);  // no duel
    tox2::setPvpLocalVsDuel(true);
    tox2::setRoundPose(0u, kActor, RoundPose::None);
    CHECK(stand() == 0u && requested() == kNone);

    // The winner: one of three poses.
    tox2::setRoundPose(0u, kActor, RoundPose::Winner);
    tox2Write32(base, kActor + 0x14u, 0x12u);
    CHECK(stand() == 0u);  // still in an attack
    tox2Write32(base, kActor + 0x14u, kStanding);
    tox2Write32(base, kActor + 0x1cu, 0xfu);
    CHECK(stand() == 0u);  // about to step
    tox2Write32(base, kActor + 0x1cu, kNone);
    CHECK(stand() == 1u && motion() == 601u && g_random_most == 2u);
    CHECK(!g_motion_starts[0].by_weapon && g_motion_starts[0].frames == 12.0);
    CHECK(g_eyes.second == 0u && g_mouth.second == 0u);
    CHECK(stand() == 0u && motion() == 601u && requested() == kNone);  // and it goes on
    // Back to the stance: the game enters the standing action anew, and takes its time for the change.
    tox2::setRoundPose(0u, kActor, RoundPose::None);
    CHECK(stand() == 0u && requested() == kStanding && base[kActor + 0x28u] == 1u);
    const auto change = [&](std::uint32_t to, double frames) {
        context->gpr[3] = kActor;
        context->gpr[4] = to;
        context->fpr[1].f64 = frames;
        g_motion_starts.clear();
        fn_0006ed34(context.get(), base);
        return g_motion_starts.size() == 1u ? g_motion_starts[0].frames : -1.0;
    };
    CHECK(change(0u, 4.0) == 12.0);
    CHECK(change(0u, 4.0) == 4.0);  // from the stance itself
    tox2Write32(base, kActor + 0x25cu, 600u);
    CHECK(change(0u, 20.0) == 20.0);
    tox2Write32(base, kActor + 0x25cu, 600u);
    tox2Write32(base, kActor + 0x14u, 0x17u);
    CHECK(change(20u, 4.0) == 4.0);  // hit
    tox2Write32(base, kActor + 0x14u, kStanding);
    tox2Write32(base, kActor + 0x1cu, kNone);
    // A fighter without the pose that was drawn (Gaius) shows the first one.
    g_missing_motion = 601u;
    tox2::setRoundPose(0u, kActor, RoundPose::Winner);
    CHECK(stand() == 2u && motion() == 600u);
    CHECK(stand() == 0u);
    g_missing_motion = kNoneMissing;

    // The loser, as player 2: out of breath, with the face of a stunned fighter.
    tox2Write32(base, kActor + 0x25cu, 0u);
    tox2::setRoundPose(0u, kModel, RoundPose::None);
    tox2::setRoundPose(1u, kActor, RoundPose::Tired);
    CHECK(stand() == 1u && motion() == 603u && !g_motion_starts[0].by_weapon);
    CHECK((g_eyes == std::pair<std::uint64_t, std::uint64_t>(kModel + 0x2cu, 0xf27ff0u)));
    CHECK((g_mouth == std::pair<std::uint64_t, std::uint64_t>(kModel + 0x2cu, 0xf28000u)));
    CHECK(stand() == 0u);
    tox2::setRoundPose(1u, kActor, RoundPose::None);
    CHECK(stand() == 0u && requested() == kStanding);

    // The poses are in a file of their own, which the list of a new fighter's files gets as its last entry.
    constexpr std::uint32_t kFiles = kActor + 0x8000u;
    constexpr std::uint32_t kEntries = kFiles + 0x100u;
    constexpr std::uint32_t kRow = kActor + 0x9000u;
    constexpr std::uint32_t kPackage = kActor + 0xa000u;
    tox2Write32(base, 0x010af11cu, kPackage);
    tox2Write32(base, kPackage, 0x1234u);
    tox2Write32(base, kActor + 0x44u, kRow);
    const auto listed = [&](std::uint32_t character, std::uint32_t name, std::uint32_t used, std::uint64_t link) {
        tox2Write32(base, kActor + 0x40u, character);
        tox2Write32(base, kRow + 0x1cu, name);
        tox2Write32(base, kFiles + 0x18u, kEntries);
        tox2Write32(base, kFiles + 0x1cu, kEntries + used * 8u);
        tox2Write32(base, kFiles + 0x20u, kEntries + 32u * 8u);
        context->gpr[3] = kModel;
        context->gpr[4] = kFiles;
        context->gpr[21] = kActor;
        context->lr = link;
        g_combo_rule_calls = 0;
        fn_0003d694(context.get(), base);
        CHECK(g_combo_rule_calls == 1);
        return (tox2Read32(base, kFiles + 0x1cu) - kEntries) / 8u;
    };
    constexpr std::uint64_t kNewFighter = 0x000944f4u;
    CHECK(listed(9u, 0x40u, 5u, kNewFighter) == 6u);
    CHECK(tox2Read32(base, kEntries + 40u) == kRow + 0x1cu + 0x40u && tox2Read32(base, kEntries + 44u) == 0x1234u);
    CHECK(listed(1u, 0x40u, 31u, kNewFighter) == 32u);
    CHECK(listed(1u, 0x40u, 32u, kNewFighter) == 32u);  // no room
    CHECK(listed(1u, 0u, 5u, kNewFighter) == 5u);       // no such file
    CHECK(listed(10u, 0x40u, 5u, kNewFighter) == 5u);   // Teepo, or an enemy
    CHECK(listed(0u, 0x40u, 5u, kNewFighter) == 5u);
    CHECK(listed(9u, 0x40u, 5u, 0x3d000u) == 5u);  // another body
    tox2::setPvpLocalVsDuel(false);
    CHECK(listed(9u, 0x40u, 5u, kNewFighter) == 5u);
}

// Hidden frozen enemy slots skip the AI body; other actors, other slots, Hide off and Vanilla run it.
void enemyAiSkipFollowsHideAndSlot() {
    auto context = std::make_unique<Tox2PpuContext>();
    constexpr std::uint32_t kBase = 0x38360020u;
    tox2_pvp_ai_skip_base = kBase;
    tox2_pvp_ai_skip_mask = 1u << 2;  // slot 2 (an enemy)
    g_enemy_ai_calls = 0;
    const auto pick = [&](std::uint32_t actor) {
        context->gpr[3] = actor;
        fn_00073220(context.get(), nullptr);
        return context->gpr[3];
    };
    // Hide off: runs even for slot 2.
    tox2::setPvpHideEnemies(false);
    CHECK(pick(kBase + 2u * 0x800u) == 0x1234u);
    CHECK(g_enemy_ai_calls == 1);
    // Hide on: slot 2 skipped, r3 = 0.
    tox2::setPvpHideEnemies(true);
    CHECK(pick(kBase + 2u * 0x800u) == 0u);
    CHECK(g_enemy_ai_calls == 1);
    // Hide on: a slot not in the mask (3), a party slot (0) and a non-slot pointer run.
    for (const std::uint32_t actor : {kBase + 3u * 0x800u, kBase, kBase + 0x10u, 0x1000u}) {
        CHECK(pick(actor) == 0x1234u);
    }
    CHECK(g_enemy_ai_calls == 5);
    // The second AI step shares its wrapper with the AC rules (fn_00072830) and is skipped the same way.
    context->gpr[3] = kBase + 2u * 0x800u;
    fn_00072830(context.get(), nullptr);
    CHECK(context->gpr[3] == 0u);
    // Never in Vanilla.
    tox2::setGameMode(tox2::GameMode::Vanilla);
    CHECK(pick(kBase + 2u * 0x800u) == 0x1234u);
    CHECK(g_enemy_ai_calls == 6);
    tox2::setGameMode(tox2::GameMode::Versus);
    tox2::setPvpHideEnemies(false);
    tox2_pvp_ai_skip_base = 0;
    tox2_pvp_ai_skip_mask = 0;
}

// Hidden frozen enemy slots skip the script VM step (found through the engine global), set its
// yield word so fn_003e5a28 leaves its loop, and run the body for other slots and with Hide off.
void enemyVmStepSkipFollowsHideAndSlot() {
    constexpr std::uint32_t kBase = 0x38360020u;
    constexpr std::uint32_t kGlobal = 0x10af8e0u;
    constexpr std::uint32_t kG = 0x1000u, kObj = 0x2000u, kH = 0x3000u, kSelf = 0x4000u, kVm = 0x5000u;
    const auto memory = std::make_unique<std::uint8_t[]>(kGlobal + 16u);
    std::uint8_t* base = memory.get();
    tox2Write32(base, kGlobal, kG);
    tox2Write32(base, kG, kObj);
    tox2Write32(base, kG + 4u, 1u);
    tox2Write32(base, kObj, 1u);
    tox2Write32(base, kG + 8u, kH);
    tox2Write32(base, kH + 0x8cu, kSelf);
    tox2Write32(base, kSelf, kBase + 2u * 0x800u);  // slot 2 (an enemy)

    auto context = std::make_unique<Tox2PpuContext>();
    tox2_pvp_ai_skip_base = kBase;
    tox2_pvp_ai_skip_mask = 1u << 2;
    tox2::setGameMode(tox2::GameMode::Versus);
    g_vm_step_calls = 0;
    const auto step = [&] {
        context->gpr[3] = kVm;
        fn_003e9d64(context.get(), base);
        return context->gpr[3];
    };
    // Hide on: slot 2 skipped, VM context untouched, yield word set to 1.
    tox2::setPvpHideEnemies(true);
    CHECK(step() == kVm);
    CHECK(g_vm_step_calls == 0);
    CHECK(tox2Read32(base, kVm + 0xf0u) == 1u);
    // Hide on, slot 3 (not in the mask): the body runs.
    tox2Write32(base, kSelf, kBase + 3u * 0x800u);
    CHECK(step() == 0x1234u);
    CHECK(g_vm_step_calls == 1);
    // Hide off: slot 2 runs.
    tox2Write32(base, kSelf, kBase + 2u * 0x800u);
    tox2::setPvpHideEnemies(false);
    CHECK(step() == 0x1234u);
    CHECK(g_vm_step_calls == 2);
    tox2_pvp_ai_skip_base = 0;
    tox2_pvp_ai_skip_mask = 0;
}

// The game's sound player as the voice clock reads it, with one voice of the mixer per slot.
struct SoundPlayer {
    static constexpr std::uint32_t kSoundRoot = 0x010c8a88u, kMixerPointer = 0x010c88dcu;
    static constexpr std::uint32_t kRandomPointer = 0x010c8aa0u, kStreamsPointer = 0x010c8bacu;
    static constexpr std::uint32_t kRoot = 0x1000u, kMixer = 0x2000u, kRandom = 0x3000u, kStreamTable = 0x4000u;
    static constexpr std::uint32_t kSlots = 0x10000u, kPlayers = 0x20000u, kVoices = 0x100000u, kDecoders = 0x200000u;
    static constexpr std::uint32_t kStreams = 0x300000u;
    static constexpr std::uint32_t kVag = 0x56414720u, kIs14 = 0x49533134u;

    std::unique_ptr<std::uint8_t[]> memory = std::make_unique<std::uint8_t[]>(kSoundRoot + 0x1000u);
    std::uint8_t* base = memory.get();
    std::unique_ptr<Tox2PpuContext> context = std::make_unique<Tox2PpuContext>();

    SoundPlayer() {
        tox2Write32(base, kSoundRoot, kRoot);
        tox2Write32(base, kRoot + 4u, kPlayers);
        tox2Write32(base, kMixerPointer, kMixer);
        tox2Write32(base, kMixer + 0xb0u, kVoices);
        tox2Write32(base, kRandomPointer, kRandom);
        tox2Write32(base, kStreamsPointer, kStreamTable);
        tox2Write32(base, kStreamTable, 8u);
        for (std::uint32_t i = 0; i < 8u; ++i) {
            tox2Write32(base, kStreamTable + 4u + 4u * i, stream(i));
            tox2Write32(base, stream(i) + 0x290u, 0xffffffffu);
        }
        for (std::uint32_t slot = 0; slot < 192u; ++slot) tox2Write32(base, player(slot) + 4u, 0xffffffffu);
    }

    static std::uint32_t slotAddress(std::uint32_t slot) { return kSlots + slot * 0x16cu; }
    static std::uint32_t player(std::uint32_t slot) { return kPlayers + 0x24014u + slot * 0x48u; }
    static std::uint32_t voice(std::uint32_t slot) { return kVoices + slot * 0x2f0u; }
    static std::uint32_t stream(std::uint32_t index) { return kStreams + index * 0x400u; }

    void startSound(std::uint32_t slot, std::uint32_t handle, std::uint32_t format, std::uint32_t samples,
                    std::uint32_t rate, bool loops = false) {
        const std::uint32_t decoder = kDecoders + slot * 0x100u;
        tox2Write32(base, slotAddress(slot), handle);
        tox2Write32(base, slotAddress(slot) + 8u, 2u);
        tox2Write32(base, player(slot) + 4u, slot);
        tox2Write32(base, voice(slot) + 0x1b4u, format);
        tox2Write32(base, voice(slot) + 0x1bcu, rate);
        tox2Write32(base, voice(slot) + 0x2ecu, decoder);
        tox2Write32(base, decoder + (format == kVag ? 0xa0u : 0x3cu), samples);
        base[decoder + (format == kVag ? 0xa4u : 0x50u)] = loops ? 1u : 0u;
    }

    // One update of the sound player: slot 0, which counts the frames, then the slot in question. Returns whether the
    // game hears that the sound still plays, when the audio device says `device`.
    bool update(std::uint32_t slot, bool device) {
        for (const std::uint32_t each : {0u, slot}) {
            context->gpr[3] = kSlots;
            context->gpr[4] = each;
            context->gpr[5] = context->gpr[6] = each == slot && device ? 1u : 0u;
            fn_0096748c(context.get(), base);
        }
        CHECK(g_slot_update.plays == g_slot_update.in_use);
        const std::uint32_t state = slotAddress(slot) + 8u;
        if (tox2Read32(base, state) == 2u) tox2Write32(base, state, 1u);
        if (!g_slot_update.plays) tox2Write32(base, state, 0u);
        return g_slot_update.plays;
    }

    // How many updates the sound lasts when the device is done after `device_frames`.
    int lasts(std::uint32_t slot, int device_frames, int limit = 1000) {
        for (int frame = 0; frame < limit; ++frame) {
            if (!update(slot, frame < device_frames)) return frame;
        }
        return -1;
    }

    int call(Tox2PpuFunc* function, std::uint32_t index, std::uint32_t argument = 0) {
        context->gpr[3] = stream(index);
        context->gpr[4] = argument;
        function(context.get(), base);
        return static_cast<int>(context->gpr[3]);
    }
    int streamStatus(std::uint32_t index) { return call(&fn_00980b40, index); }

    // What the stream's thread does once it has read the sound's header.
    void header(std::uint32_t index, std::uint32_t samples, std::uint32_t rate, std::uint32_t loop = 0) {
        tox2Write32(base, stream(index) + 0x15cu, rate);
        tox2Write32(base, stream(index) + 0x16cu, loop);
        tox2Write32(base, stream(index) + 0x180u, samples);
        tox2Write32(base, stream(index) + kStreamState, 3u);
    }
    void streamEnds(std::uint32_t index) { tox2Write32(base, stream(index) + kStreamState, 0u); }

    void tick() { update(1u, false); }
};

// While a fight is pinned, a sound lasts as many battle frames as its samples say, whenever the audio device is done.
void soundsEndByFrames() {
    SoundPlayer sound;
    // Off: the device decides.
    sound.startSound(3u, 0x56u, SoundPlayer::kVag, 5776u, 32000u);
    CHECK(sound.lasts(3u, 5) == 5);

    tox2::voiceClockFrame(sound.base, 1u);
    const std::uint32_t random = tox2Read32(sound.base, SoundPlayer::kRandom);
    CHECK(random != 0u);
    for (const int device : {5, 10, 11, 12, 30}) {
        sound.startSound(3u, 0x57u, SoundPlayer::kVag, 5776u, 32000u);  // 10.8 frames
        CHECK(sound.lasts(3u, device) == 11);
    }
    sound.startSound(4u, 0x58u, SoundPlayer::kIs14, 9268u, 32000u);  // 17.4 frames
    CHECK(sound.lasts(4u, 17) == 18);
    // The same slot takes another sound before the first is over.
    sound.startSound(4u, 0x59u, SoundPlayer::kIs14, 9268u, 32000u);
    for (int i = 0; i < 10; ++i) CHECK(sound.update(4u, true));
    sound.startSound(4u, 0x5au, SoundPlayer::kIs14, 9268u, 32000u);
    CHECK(sound.lasts(4u, 3) == 18);

    // Paused, it waits.
    sound.startSound(5u, 0x5bu, SoundPlayer::kVag, 5776u, 32000u);
    for (int i = 0; i < 5; ++i) CHECK(sound.update(5u, true));
    tox2Write32(sound.base, SoundPlayer::player(5u) + 0x1cu, 1u);
    for (int i = 0; i < 100; ++i) CHECK(sound.update(5u, true));
    tox2Write32(sound.base, SoundPlayer::player(5u) + 0x1cu, 0u);
    CHECK(sound.lasts(5u, 100) == 6);

    // A loop ends only when the game stops it, and then at the next update.
    sound.startSound(6u, 0x5cu, SoundPlayer::kVag, 5776u, 32000u, true);
    CHECK(sound.lasts(6u, 1000, 500) == -1);
    sound.context->gpr[3] = SoundPlayer::player(6u);
    fn_0096b144(sound.context.get(), sound.base);
    CHECK(!sound.update(6u, true));

    // A sound the clock cannot read stays with the device.
    sound.startSound(7u, 0x5du, 0x41543350u, 5776u, 32000u);
    CHECK(sound.lasts(7u, 7) == 7);

    // The random numbers depend on the frame only.
    tox2::voiceClockFrame(sound.base, 2u);
    CHECK(tox2Read32(sound.base, SoundPlayer::kRandom) != random);
    tox2::voiceClockFrame(sound.base, 1u);
    CHECK(tox2Read32(sound.base, SoundPlayer::kRandom) == random);
    tox2::stopVoiceClock();
    sound.startSound(3u, 0x5eu, SoundPlayer::kVag, 5776u, 32000u);
    CHECK(sound.lasts(3u, 5) == 5);
}

// Speech and music: the same, for streams that a thread reads from the disk.
void streamsEndByFrames() {
    constexpr int kFree = 0, kPlays = 3;
    constexpr int kLead = 6, kStopLead = 2;
    tox2::guestLock().lock();
    SoundPlayer sound;
    // Off: the stream player's own state.
    CHECK(sound.call(&fn_009811c4, 2u) == 0);
    CHECK(sound.streamStatus(2u) == 1);
    sound.streamEnds(2u);
    CHECK(sound.streamStatus(2u) == kFree && sound.call(&fn_0097e758, 2u) == 0);

    // Music plays when the fight starts and does not end by itself.
    sound.header(0u, 1000u, 48000u, 5000u);
    tox2::voiceClockFrame(sound.base, 1u);
    const auto framesUntilFree = [&](std::uint32_t index, int limit = 1000) {
        for (int frame = 0; frame < limit; ++frame) {
            const int state = sound.streamStatus(index);
            CHECK(sound.call(&fn_0097e758, index) == (state != kFree ? 1 : 0));
            if (state == kFree) return frame;
            CHECK(state == kPlays);
            sound.tick();
        }
        return -1;
    };
    CHECK(framesUntilFree(0u, 300) == -1);

    // A line of 45.06 frames, however long the disk takes for its start and whenever its thread is done.
    constexpr std::uint32_t kSamples = 18025u, kRate = 24000u;
    constexpr int kLine = kLead + 46;
    g_stream_stops = 0;
    CHECK(sound.call(&fn_009811c4, 3u) == 0);
    CHECK(sound.streamStatus(3u) == kPlays);
    sound.header(3u, kSamples, kRate);
    for (int i = 0; i < 40; ++i) sound.tick();
    sound.streamEnds(3u);
    CHECK(framesUntilFree(3u) == kLine - 40);
    CHECK(g_stream_stops == 0);
    // Its thread is late: the stream is stopped.
    CHECK(sound.call(&fn_009811c4, 3u) == 0);
    sound.header(3u, kSamples, kRate);
    CHECK(framesUntilFree(3u) == kLine);
    CHECK(g_stream_stops == 1);
    CHECK(tox2Read32(sound.base, SoundPlayer::stream(3u) + kStreamState) == 0u);
    // The header is late: the fight waits for it, because the end follows from it.
    CHECK(sound.call(&fn_009811c4, 3u) == 0);
    std::atomic<bool> read{false};
    std::thread disk([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        tox2::guestLock().lock();
        sound.header(3u, 400u, kRate);  // one frame
        read.store(true);
        tox2::guestLock().unlock();
    });
    CHECK(framesUntilFree(3u) == kLead + 1);
    CHECK(read.load());
    tox2::guestLock().unlock();
    disk.join();
    tox2::guestLock().lock();
    // The file cannot be opened.
    CHECK(sound.call(&fn_009811c4, 3u) == 0);
    sound.streamEnds(3u);
    CHECK(framesUntilFree(3u) == kLead);

    // Stopped at once, and with a fade of 50 ms (3 frames), also before the header is there.
    for (const bool header_first : {true, false}) {
        CHECK(sound.call(&fn_009811c4, 4u) == 0);
        if (header_first) sound.header(4u, kSamples, kRate);
        sound.tick();
        sound.call(&fn_00981178, 4u);
        CHECK(framesUntilFree(4u) == kStopLead);
    }
    CHECK(sound.call(&fn_009811c4, 4u) == 0);
    sound.header(4u, kSamples, kRate);
    for (int i = 0; i < 20; ++i) sound.tick();
    sound.call(&fn_00980f80, 4u, 50u);
    CHECK(framesUntilFree(4u) == 3 + kStopLead);
    // A stop after the end changes nothing.
    sound.call(&fn_00981178, 4u);
    CHECK(sound.streamStatus(4u) == kFree);

    // Paused, it waits.
    CHECK(sound.call(&fn_009813dc, 5u) == 0);
    sound.header(5u, kSamples, kRate);
    tox2Write32(sound.base, SoundPlayer::stream(5u) + 0x290u, 9u);
    tox2Write32(sound.base, SoundPlayer::voice(9u) + 0x1ccu, 1u);
    g_stream_pauses = true;
    for (int i = 0; i < 100; ++i) {
        CHECK(sound.streamStatus(5u) == 4);
        sound.tick();
    }
    g_stream_pauses = false;
    tox2Write32(sound.base, SoundPlayer::voice(9u) + 0x1ccu, 0u);
    CHECK(framesUntilFree(5u) == kLine);
    tox2::stopVoiceClock();
    tox2::guestLock().unlock();
}

}  // namespace

int main() {
    enemyAiSkipFollowsHideAndSlot();
    enemyVmStepSkipFollowsHideAndSlot();
    soundsEndByFrames();
    streamsEndByFrames();
    hiddenEnemyBodiesDoNotPush();
    hiddenEnemiesAreNoObstacles();
    bodiesHaveOneSizeEverywhere();
    placesDrawTheirOwnNumbers();
    duelPlayersShareThePush();
    comboRulesFollowTheHits();
    posesTakeThePlaceOfTheStance();
    fieldHudTasksFollowTheToggle();
    heldFieldStartsNothing();
    duelsDoNotAskTheSave();
    loaderDirectUnderLock();
    loaderStagingPath();
    decoderSetDataUnderLock();
    decoderPushDuringSetData();
    decoderSetDataFailureNoFlag();
    dlcCheckAlwaysPasses();
    std::printf("ppu overrides tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed != 0 ? 1 : 0;
}
