// Minimal runtime for the contract hooks in tox2/ppu_context.h. It lets generated code be linked
// and exercised without the real runtime: dispatch works, everything that would need the system
// (HLE calls, unknown targets, unhandled instructions) reports and exits.

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "tox2/ppu_context.h"
#include "tox2/ppu_stub.h"
#include "tox2/versus_combo.h"

// Generated code defines these. They are weak so that targets without generated code still link;
// tox2HleCall then reports the bare index.
extern "C" {
extern const Tox2ImportInfo kTox2PpuImports[] __attribute__((weak));
extern const uint32_t kTox2PpuImportCount __attribute__((weak));
}

namespace {

// Function-local so registration is safe during static initialisation of other translation units.
std::vector<Tox2FuncMapping>& funcTable() {
    static std::vector<Tox2FuncMapping> table;
    return table;
}

// std::abort raises a modal "Debug Error!" dialog in debug CRT builds, which stalls unattended test
// runs; exit with a status code instead.
const char* g_label = nullptr;

[[noreturn]] void fatalExit() {
    if (g_label != nullptr) std::fprintf(stderr, "tox2: while running %s\n", g_label);
    std::fflush(stdout);
    std::fflush(stderr);
    std::_Exit(3);
}

}  // namespace

extern "C" {

void tox2StubResetFuncs(void) { funcTable().clear(); }

void tox2StubSetLabel(const char* label) { g_label = label; }

void tox2RegisterFuncs(const Tox2FuncMapping* mappings, uint32_t count) {
    std::vector<Tox2FuncMapping>& table = funcTable();
    table.insert(table.end(), mappings, mappings + count);
    std::stable_sort(table.begin(), table.end(),
                     [](const Tox2FuncMapping& a, const Tox2FuncMapping& b) { return a.guest < b.guest; });
}

Tox2PpuFunc* tox2Lookup(uint32_t addr) {
    const std::vector<Tox2FuncMapping>& table = funcTable();
    auto it = std::lower_bound(table.begin(), table.end(), addr,
                               [](const Tox2FuncMapping& m, uint32_t a) { return m.guest < a; });
    return (it != table.end() && it->guest == addr) ? it->host : nullptr;
}

void tox2UnknownTarget(Tox2PpuContext* ctx, uint8_t* base, uint32_t target, uint32_t site) {
    (void)ctx;
    (void)base;
    std::fprintf(stderr, "tox2: unknown dynamic target 0x%08x (from 0x%08x)\n", target, site);
    fatalExit();
}

// The musttail keeps dynamic transfers from adding a host frame per hop.
void tox2Dispatch(Tox2PpuContext* __restrict ctx, uint8_t* __restrict base) {
    Tox2PpuFunc* f = tox2Lookup(ctx->jump_target);
    if (f != nullptr) {
        [[clang::musttail]] return f(ctx, base);
    }
    tox2UnknownTarget(ctx, base, ctx->jump_target, ctx->jump_site);
}

void tox2HleCall(Tox2PpuContext* ctx, uint8_t* base, uint32_t import_index) {
    (void)ctx;
    (void)base;
    if (kTox2PpuImports != nullptr && &kTox2PpuImportCount != nullptr && import_index < kTox2PpuImportCount) {
        const Tox2ImportInfo& info = kTox2PpuImports[import_index];
        std::fprintf(stderr, "tox2: HLE call %s::%s (import %u, stub 0x%08x, fnid 0x%08x)\n", info.module, info.name,
                     import_index, info.stub, info.fnid);
    } else {
        std::fprintf(stderr, "tox2: HLE call, import index %u\n", import_index);
    }
    fatalExit();
}

void tox2HleCallImport(Tox2PpuContext* ctx, uint8_t* base, const Tox2ImportInfo* import) {
    (void)ctx;
    (void)base;
    const char* name = import->name != nullptr ? import->name : "-";
    std::fprintf(stderr, "tox2: HLE call %s::%s (stub 0x%08x, fnid 0x%08x)\n", import->module, name, import->stub,
                 import->fnid);
    fatalExit();
}

// Reports success so that a harness can observe the call.
void tox2Syscall(Tox2PpuContext* ctx, uint8_t* base, uint32_t site) {
    (void)base;
    (void)site;
    ctx->gpr[3] = 0;
}

void tox2Yield(Tox2PpuContext* ctx, uint8_t* base) {
    (void)base;
    ctx->preempt_budget = kTox2PreemptBudget;
}

void tox2PadReadHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    (void)ctx;
    (void)base;
    (void)addr;
}

void tox2ActorWatchHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    (void)ctx;
    (void)base;
    (void)addr;
}

const uint32_t* tox2_function_trace_bits = NULL;

void tox2FunctionTraceHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    (void)ctx;
    (void)base;
    (void)addr;
}

void tox2StateProbeHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    (void)ctx;
    (void)base;
    (void)addr;
}

void tox2StageNameHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    (void)ctx;
    (void)base;
    (void)addr;
}

void tox2HitRollHook(Tox2PpuContext* ctx, uint8_t* base) {
    (void)ctx;
    (void)base;
}

void tox2HitEffectsHook(Tox2PpuContext* ctx, uint8_t* base) {
    (void)ctx;
    (void)base;
}

void tox2TraceEnter(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    (void)ctx;
    (void)base;
    (void)addr;
}

void tox2TraceVmExit(uint8_t* base, uint32_t vm) {
    (void)base;
    (void)vm;
}

void tox2RngHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    (void)ctx;
    (void)base;
    (void)addr;
}

void tox2RngPostCall(Tox2PpuContext* ctx) { (void)ctx; }

void tox2DispatchTraceHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    (void)ctx;
    (void)base;
    (void)addr;
}

void tox2DcTraceHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    (void)ctx;
    (void)base;
    (void)addr;
}
void tox2Step56ReturnHook(Tox2PpuContext* ctx, uint32_t ret) {
    (void)ctx;
    (void)ret;
}
TOX2_TLS int tox2Step56RetArmed = 0;
TOX2_TLS int tox2RngPostArmed = 0;

TOX2_TLS Tox2PpuContext* tox2CurCtx = nullptr;
TOX2_TLS bool tox2TraceReadOn = false;
void tox2TraceReadHook(uint32_t size, uint32_t ea, uint64_t value) {
    (void)size;
    (void)ea;
    (void)value;
}
void tox2TraceReadVrHook(uint32_t ea, uint64_t hi, uint64_t lo) {
    (void)ea;
    (void)hi;
    (void)lo;
}
uint32_t tox2WatchLo = 0;
uint32_t tox2WatchHi = 0;
uint32_t tox2TraceWriteAddr = 0;
uint32_t tox2GmtWatch = 0;
uint32_t tox2GmtLo[2] = {0, 0};
uint32_t tox2GmtHi[2] = {0, 0};
TOX2_TLS bool tox2UpdReadOn = false;
uint32_t tox2UpdTraceOn = 0;
uint32_t tox2Step45TraceOn = 0;
uint32_t tox2Step46TraceOn = 0;
uint32_t tox2Step48TraceOn = 0;
uint32_t tox2Step50TraceOn = 0;
uint32_t tox2Step51TraceOn = 0;
uint32_t tox2Step52TraceOn = 0;
uint32_t tox2Step54TraceOn = 0;
uint32_t tox2Step56TraceOn = 0;
uint32_t tox2S57On = 0;
uint32_t tox2S57WriteOn = 0;
uint32_t tox2S64On = 0;
uint32_t tox2DrainGateOn = 0;
void tox2DrainGateHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    (void)ctx;
    (void)base;
    (void)addr;
}
void tox2S57VecHook(const uint8_t* base, uint32_t ea) {
    (void)base;
    (void)ea;
}
void tox2S57EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    (void)ctx;
    (void)base;
    (void)addr;
}
uint32_t tox2TraceHooksOn = 0;
// Step71b: determinism harness hooks (TOX2_STATE_HASH or TOX2_NETPLAY); state_hash.cpp defines it in the game.
uint32_t tox2DetHooksOn = 0;
uint32_t tox2P2WatchOn = 0;
uint32_t tox2P2WatchLo = 0;
uint32_t tox2P2WatchHi = 0;
uint32_t tox2P2WatchElemLo = 0;
uint32_t tox2P2WatchElemHi = 0;
uint32_t tox2S57WatchOn = 0;
void tox2P2WatchHook(const uint8_t* base, uint32_t size, uint32_t ea, uint64_t value) {
    (void)base;
    (void)size;
    (void)ea;
    (void)value;
}
void tox2P2VecHook(const uint8_t* base, uint32_t ea, Tox2U8x16 bytes) {
    (void)base;
    (void)ea;
    (void)bytes;
}
void tox2S57WatchHook(const uint8_t* base, uint32_t size, uint32_t ea, uint64_t value) {
    (void)base;
    (void)size;
    (void)ea;
    (void)value;
}
void tox2UpdTraceHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    (void)ctx;
    (void)base;
    (void)addr;
}
void tox2Step45EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    (void)ctx;
    (void)base;
    (void)addr;
}
void tox2Step46EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    (void)ctx;
    (void)base;
    (void)addr;
}
void tox2Step48EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    (void)ctx;
    (void)base;
    (void)addr;
}
void tox2Step50EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    (void)ctx;
    (void)base;
    (void)addr;
}
void tox2Step51EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    (void)ctx;
    (void)base;
    (void)addr;
}
void tox2Step52EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    (void)ctx;
    (void)base;
    (void)addr;
}
void tox2Step56EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    (void)ctx;
    (void)base;
    (void)addr;
}
void tox2Step54EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    (void)ctx;
    (void)base;
    (void)addr;
}
void tox2TraceWriteHook(const uint8_t* base, uint32_t size, uint32_t ea, uint64_t value) {
    (void)base;
    (void)size;
    (void)ea;
    (void)value;
}
void tox2StateWriteWatch(uint32_t ea, uint32_t value) {
    (void)ea;
    (void)value;
}

void tox2Unhandled(Tox2PpuContext* ctx, uint8_t* base, uint32_t site, uint32_t word) {
    (void)ctx;
    (void)base;
    std::fprintf(stderr, "tox2: unhandled instruction 0x%08x at 0x%08x\n", word, site);
    fatalExit();
}

void tox2Trap(Tox2PpuContext* ctx, uint8_t* base, uint32_t site) {
    (void)ctx;
    (void)base;
    std::fprintf(stderr, "tox2: trap at 0x%08x\n", site);
    fatalExit();
}

// Single-threaded reservation: it holds while the address matches and memory still contains the
// value that lwarx/ldarx observed. Every store-conditional clears it, successful or not. There is no
// reservation table here, so reserve_version stays unused (the real runtime checks it per line).
uint32_t tox2Lwarx(Tox2PpuContext* ctx, uint8_t* base, uint32_t ea) {
    uint32_t value = tox2Read32(base, ea);
    ctx->reserve_addr = ea;
    ctx->reserve_value = value;
    ctx->reserve_valid = 1;
    return value;
}

uint64_t tox2Ldarx(Tox2PpuContext* ctx, uint8_t* base, uint32_t ea) {
    uint64_t value = tox2Read64(base, ea);
    ctx->reserve_addr = ea;
    ctx->reserve_value = value;
    ctx->reserve_valid = 1;
    return value;
}

bool tox2Stwcx(Tox2PpuContext* ctx, uint8_t* base, uint32_t ea, uint32_t value) {
    bool ok = ctx->reserve_valid && ctx->reserve_addr == ea && tox2Read32(base, ea) == ctx->reserve_value;
    if (ok) tox2Write32(base, ea, value);
    ctx->reserve_valid = 0;
    return ok;
}

bool tox2Stdcx(Tox2PpuContext* ctx, uint8_t* base, uint32_t ea, uint64_t value) {
    bool ok = ctx->reserve_valid && ctx->reserve_addr == ea && tox2Read64(base, ea) == ctx->reserve_value;
    if (ok) tox2Write64(base, ea, value);
    ctx->reserve_valid = 0;
    return ok;
}

// No reservation table here, so a notifying store is a plain store.
void tox2NotifyWrite8(uint8_t* base, uint32_t ea, uint8_t value) { tox2Write8(base, ea, value); }

void tox2NotifyWrite16(uint8_t* base, uint32_t ea, uint16_t value) { tox2Write16(base, ea, value); }

void tox2NotifyWrite32(uint8_t* base, uint32_t ea, uint32_t value) { tox2Write32(base, ea, value); }

void tox2NotifyWrite64(uint8_t* base, uint32_t ea, uint64_t value) { tox2Write64(base, ea, value); }

void tox2Dcbz(Tox2PpuContext* ctx, uint8_t* base, uint32_t ea) {
    (void)ctx;
    std::memset(base + (ea & ~(uint32_t)(kTox2DcbzLine - 1)), 0, kTox2DcbzLine);
}

uint64_t tox2Mftb(Tox2PpuContext* ctx) {
    (void)ctx;
    static std::atomic<uint64_t> counter{0};
    return counter.fetch_add(1, std::memory_order_relaxed) + 1;
}

uint64_t tox2Mffs(Tox2PpuContext* ctx) { return ctx->fpscr; }

// Field 0 is the most significant nibble of the 32-bit image.
void tox2Mtfsf(Tox2PpuContext* ctx, uint32_t field_mask, uint64_t value) {
    uint32_t mask = 0;
    for (uint32_t i = 0; i < 8; i++) {
        if (field_mask & (0x80u >> i)) mask |= 0xfu << (28 - 4 * i);
    }
    ctx->fpscr = (ctx->fpscr & ~mask) | ((uint32_t)value & mask);
}

// Bit numbering is big-endian: bit 0 is the most significant bit of the image.
void tox2Mtfsb(Tox2PpuContext* ctx, uint32_t bit, uint32_t value) {
    uint32_t mask = 0x80000000u >> (bit & 31);
    ctx->fpscr = value ? (ctx->fpscr | mask) : (ctx->fpscr & ~mask);
}

}  // extern "C"

// The override wrappers in runtime/src/ppu_overrides/field_hud.c read this; nothing hides the HUD here.
extern "C" bool tox2FieldHudHidden(void) { return false; }

// Asked by runtime/src/ppu_overrides/field_hold.c; no Versus page is open here.
extern "C" bool tox2FieldHeld(void) { return false; }
extern "C" bool tox2EnemiesMayTouch(void) { return true; }
extern "C" bool tox2EnemiesMayCome(const char*, bool) { return true; }

// Asked by runtime/src/ppu_overrides/menu_buttons.c; the game keeps its own buttons here.
extern "C" bool tox2MenuButtonsExchanged(void) { return false; }

// Asked by runtime/src/ppu_overrides/duel_answers.c; the save answers here.
extern "C" bool tox2DuelAsks(const Tox2PpuContext*) { return false; }
extern "C" uint32_t tox2DuelDifficulty(void) { return 0; }
extern "C" bool tox2DuelStoryFlag(uint32_t, bool*) { return false; }

// Read by runtime/src/ppu_overrides/body_push.c; there is no battle here.
extern "C" bool tox2HiddenEnemyBody(uint32_t) { return false; }
extern "C" bool tox2DuelPlayers(uint32_t, uint32_t) { return false; }
extern "C" void tox2ShowThrownTurn(uint8_t*) {}
extern "C" uint32_t tox2HideThrownTurn(uint8_t*, uint32_t) { return 0u; }
extern "C" bool tox2HoldsGround(uint32_t, uint32_t) { return false; }
extern "C" void tox2AddPlayerPush(uint32_t, float, float) {}

// Called by runtime/src/ppu_overrides/load_gate.c; no files are loaded here.
extern "C" bool tox2LoadMoreFiles(const uint8_t*) { return false; }

// Read by runtime/src/ppu_overrides/body_size.c; no other PC runs the same fight here.
extern "C" bool tox2MeasureAtOrigin(void) { return false; }

// Read by runtime/src/ppu_overrides/fight_random.c; the game's own random numbers are used here.
extern "C" bool tox2FightDraws(const Tox2PpuContext*) { return false; }
extern "C" uint32_t tox2FightDraw(const Tox2PpuContext*) { return 0; }
extern "C" double tox2FightFraction(const Tox2PpuContext*, double least, double) { return least; }
extern "C" int32_t tox2FightNumber(const Tox2PpuContext*, int32_t least, int32_t) { return least; }

// Read by runtime/src/ppu_overrides/voice_clock.c; the audio device decides when a sound is over.
extern "C" int tox2VoiceState(const uint8_t*, uint32_t, uint32_t) { return 0; }
extern "C" void tox2VoiceStopped(const uint8_t*, uint32_t) {}
extern "C" int tox2StreamState(const uint8_t*, uint32_t, int state) { return state; }
extern "C" void tox2StreamWait(const uint8_t*, uint32_t) {}
extern "C" void tox2StreamStarted(uint32_t) {}
extern "C" void tox2StreamStopped(const uint8_t*, uint32_t, int32_t) {}

// Read by runtime/src/ppu_overrides/duel_camera.c; the camera is the game's own here.
extern "C" bool tox2DuelCameraWay(const uint8_t*, float*) { return false; }
extern "C" float tox2DuelCameraYaw(const uint8_t*, uint32_t) { return 0.0f; }
extern "C" void tox2DuelCameraGoal(uint8_t*, uint32_t, float, const float*) {}
extern "C" bool tox2DuelCameraMove(uint8_t*, uint32_t) { return false; }
extern "C" uint32_t tox2BurstCameraActor(const uint8_t*) { return 0; }
extern "C" void tox2BurstCamera(uint8_t*, float) {}
extern "C" bool tox2ShowChaseCamera(uint8_t*, uint32_t, uint8_t*) { return false; }
extern "C" void tox2HideChaseCamera(uint8_t*, uint32_t, const uint8_t*) {}
extern "C" uint32_t tox2DuelFighter(uint32_t) { return 0; }
extern "C" float tox2ChasePlaceLight(void) { return 1.0f; }
extern "C" bool tox2SceneFarAway(void) { return false; }
extern "C" void tox2ShowPlace(uint8_t*, uint32_t) {}
extern "C" bool tox2DarkField(float[3]) { return false; }

// Read by runtime/src/ppu_overrides/fight_music.c; the game chooses the music here.
extern "C" int tox2AnswerFightSong(uint8_t*, uint32_t) { return -1; }
extern "C" void tox2NameFightSong(uint8_t*) {}

// Read by runtime/src/ppu_overrides/second_record.c; no two players have the same character here.
extern "C" bool tox2SecondRecordOn() { return false; }
extern "C" bool tox2IsSecondOne(const uint8_t*, uint32_t) { return false; }
extern "C" void tox2FillSecondRecord(uint32_t, uint32_t) {}
extern "C" bool tox2LendSecondLook(uint32_t) { return false; }
extern "C" void tox2TakeSecondLookBack() {}

// Read by runtime/src/ppu_overrides/versus_combo.c; there is no duel here.
extern "C" bool tox2ArteUsedInCombo(const uint8_t*, uint32_t, uint32_t) { return false; }
extern "C" bool tox2HardKnockdown(uint32_t) { return false; }
extern "C" void tox2NoteAttacksOut(const uint8_t*, uint32_t) {}
extern "C" bool tox2DuelOpponents(uint32_t, uint32_t) { return false; }
extern "C" uint32_t tox2YuriHitReaction(const uint8_t*, uint32_t, uint32_t) { return 0; }
extern "C" bool tox2YuriAirHit(const uint8_t*, uint32_t, uint32_t, uint32_t*) { return false; }
extern "C" bool tox2YuriTaunts(const uint8_t*, uint32_t, uint32_t) { return false; }
extern "C" bool tox2VersusDuel() { return false; }
extern "C" bool tox2AskForArteSelect() { return false; }
extern "C" bool tox2IsYuri(const uint8_t*, uint32_t) { return false; }
extern "C" uint32_t tox2GuestOf(const uint8_t*, uint32_t) { return 0; }
extern "C" uint32_t tox2GuestOfHit(const uint8_t*, uint32_t) { return 0; }
extern "C" const char* tox2GuestSounds(uint32_t) { return ""; }
extern "C" uint32_t tox2GuestVoice(const uint8_t*, uint32_t) { return 0; }
extern "C" bool tox2GuestLine(uint32_t, const char*, char*, size_t) { return false; }
extern "C" bool tox2HasOwnLines(const uint8_t*, uint32_t) { return false; }
extern "C" bool tox2GuestHasOwnLines(uint32_t) { return false; }
extern "C" bool tox2OwnLineNow(const uint8_t*, uint32_t, float, char*, size_t) { return false; }
extern "C" uint32_t tox2RoundPose(uint32_t) { return 0; }
extern "C" bool tox2YuriTextKey(uint8_t*, uint32_t, uint32_t, uint32_t) { return false; }
extern "C" uint32_t tox2BattleSoundsRoom(uint32_t) { return 0; }
extern "C" uint32_t tox2YuriTablesRoom() { return 0; }
extern "C" void tox2YuriTablesAt(uint32_t) {}
extern "C" uint32_t tox2YuriFighterRow(uint32_t) { return 0; }
extern "C" uint32_t tox2YuriAttackList(uint32_t) { return 0; }
extern "C" bool tox2BuildsYuri(const uint8_t*, uint32_t) { return false; }
extern "C" bool tox2BreaksKnockdown(const uint8_t*, uint32_t) { return false; }
extern "C" bool tox2PassesOver(const uint8_t*, uint32_t, uint32_t) { return false; }
extern "C" uint32_t tox2AlteredArte(const uint8_t*, uint32_t, uint32_t) { return 0; }
extern "C" bool tox2ExtraArtes(uint32_t, uint32_t*) { return false; }
extern "C" void tox2NotePress(uint32_t) {}
extern "C" void tox2GuestAttacks(const uint8_t*, uint32_t) {}
extern "C" bool tox2NoWeaponElement(const uint8_t*, uint32_t, uint32_t) { return false; }
extern "C" bool tox2KeepsAilmentOff(const uint8_t*, uint32_t, uint32_t) { return false; }
extern "C" void tox2ArmorTakesGuard(uint8_t*, uint32_t) {}
extern "C" Tox2Armor tox2ArmorAgainst(uint8_t*, uint32_t, uint32_t) { return kTox2ArmorNone; }
extern "C" bool tox2StepCancel(const uint8_t*, uint32_t) { return false; }
extern "C" bool tox2RunsFromStep(const uint8_t*, uint32_t) { return false; }
extern "C" bool tox2CanDash(const uint8_t*, uint32_t) { return false; }
extern "C" float tox2AttackSpeed(const uint8_t*, uint32_t) { return 1.0f; }
extern "C" bool tox2StrongStep(const uint8_t*, uint32_t, float[2]) { return false; }
extern "C" bool tox2FreeAfterHit(const uint8_t*, uint32_t) { return false; }
extern "C" void tox2PlaysMotionOut(const uint8_t*, uint32_t) {}
extern "C" bool tox2MotionWaits(uint32_t, uint32_t, double) { return false; }
extern "C" bool tox2MotionPlaysOut(uint32_t) { return false; }
extern "C" bool tox2MotionIsOver(const uint8_t*, uint32_t, uint32_t, double*) { return false; }
extern "C" bool tox2HoldsHeight(const uint8_t*, uint32_t) { return false; }
extern "C" bool tox2HitInLink(const uint8_t*, uint32_t, uint32_t) { return false; }
extern "C" bool tox2TakeBell(uint32_t) { return false; }
extern "C" bool tox2RunsAlready(const uint8_t*, uint32_t, uint32_t) { return false; }
extern "C" bool tox2FollowsBreak(const uint8_t*, uint32_t, uint32_t) { return false; }
extern "C" bool tox2TakeChime(uint32_t) { return false; }
extern "C" bool tox2TcRefuses(const uint8_t*, uint32_t, uint32_t) { return false; }
extern "C" double tox2TakeStandstill(uint32_t) { return 0.0; }
extern "C" bool tox2LinkMoves(const uint8_t*, uint32_t) { return false; }
extern "C" void tox2LinkSpeed(uint32_t, double, float[3]) {}
extern "C" bool tox2ChaseRuns(uint32_t) { return false; }
extern "C" uint32_t tox2NextChaseMove(const uint8_t*, uint32_t, bool) { return 0; }
extern "C" bool tox2IsChaseAttack(const uint8_t*, uint32_t, uint32_t, bool*) { return false; }
extern "C" bool tox2IsChaseMove(const uint8_t*, uint32_t, bool*) { return false; }
extern "C" bool tox2ChasePlace(uint8_t*, uint32_t, float[3]) { return false; }
extern "C" bool tox2NeverWalksBack(const uint8_t*, uint32_t) { return false; }
extern "C" uint32_t tox2StepLanding(const uint8_t*, uint32_t) { return 0; }
extern "C" double tox2OwnBlend(const uint8_t*, uint32_t, uint32_t, double frames) { return frames; }
extern "C" bool tox2RecoversFromDash(uint32_t) { return false; }
extern "C" bool tox2PaysEveryArte(const uint8_t*, uint32_t) { return false; }
extern "C" float tox2MoreHitStun(const uint8_t*, uint32_t, uint32_t) { return 0.0f; }
extern "C" bool tox2MeterPrice(const uint8_t*, uint32_t, uint32_t, uint32_t*) { return false; }
extern "C" uint32_t tox2MysticArteDue(const uint8_t*, uint32_t, double) { return 0u; }
extern "C" bool tox2MysticButtonKept(const uint8_t*, uint32_t) { return false; }
extern "C" uint32_t tox2GuestMysticFrame(uint8_t*, uint32_t, double) { return 0u; }
extern "C" void tox2PayMysticArte(uint8_t*, uint32_t) {}
extern "C" void tox2MysticHitLands(uint8_t*, uint32_t, uint32_t, uint32_t) {}
extern "C" void tox2HangInScene(uint8_t*, uint32_t) {}
extern "C" uint32_t tox2SceneMotion(const uint8_t*, uint32_t) { return 0u; }
extern "C" uint32_t tox2BurstMotion(const uint8_t*, uint32_t) { return 0u; }
extern "C" bool tox2KeepsBurstMotion(const uint8_t*, uint32_t, uint32_t) { return false; }
extern "C" void tox2KeepsBurstSpeed(uint8_t*, uint32_t) {}
extern "C" void tox2MysticSceneEnds(uint8_t*, uint32_t) {}
extern "C" bool tox2FallsForGood(const uint8_t*, uint32_t) { return false; }
extern "C" void tox2StaysDownInScene(uint8_t*, uint32_t) {}
extern "C" bool tox2IsMysticArte(uint32_t, uint32_t) { return false; }
extern "C" uint32_t tox2BurstDue(const uint8_t*, uint32_t, double) { return 0u; }
extern "C" uint32_t tox2BurstAfterArte(const uint8_t*, uint32_t) { return 0u; }
extern "C" void tox2BurstStarts(const uint8_t*, uint32_t) {}
extern "C" void tox2BurstStarted(uint32_t) {}
extern "C" uint32_t tox2ScriptAnswer(const uint8_t*, uint32_t, uint32_t) { return 0u; }
extern "C" bool tox2GoesBack(const uint8_t*, uint32_t, uint32_t) { return false; }
extern "C" bool tox2MeterRefuses(const uint8_t*, uint32_t, int32_t, uint32_t, uint32_t) { return false; }
extern "C" bool tox2StrongTakesStick(uint32_t) { return false; }
extern "C" bool tox2RecoversFromStep(const uint8_t*, uint32_t) { return false; }
extern "C" bool tox2RefusesStep(const uint8_t*, uint32_t, uint32_t, bool*) { return false; }
extern "C" bool tox2HasMissed(const uint8_t*, uint32_t) { return false; }
extern "C" bool tox2MissHoldsGuard(void) { return true; }
extern "C" bool tox2MissLetsStepOut(const uint8_t*, uint32_t) { return false; }
extern "C" bool tox2StepHoldsAttacks(uint32_t) { return false; }
extern "C" bool tox2OnlyBlocked(const uint8_t*, uint32_t) { return false; }
extern "C" bool tox2CannotPayStep(const uint8_t*, uint32_t) { return false; }
extern "C" bool tox2BlockHoldsGuard(void) { return true; }
extern "C" bool tox2MayCharge(const uint8_t*, uint32_t) { return false; }
extern "C" void tox2NoteAttackEnd(uint32_t, uint32_t) {}
extern "C" bool tox2StandsForAttack(const uint8_t*, uint32_t) { return false; }
extern "C" bool tox2StopsShort(const uint8_t*, uint32_t) { return false; }
extern "C" double tox2StoppingFriction(const uint8_t*, uint32_t, double) { return 0.0; }
extern "C" bool tox2NotOfGuest(const uint8_t*, uint32_t, uint32_t) { return false; }
extern "C" bool tox2NotTheNextNormal(const uint8_t*, uint32_t, uint32_t) { return false; }
extern "C" bool tox2HitKeepsStanding(const uint8_t*, uint32_t, uint32_t) { return false; }
extern "C" float tox2TakeStandingHitStun(uint32_t) { return 0.0f; }
extern "C" uint32_t tox2VersusDamage(const uint8_t*, uint32_t, uint32_t full, uint32_t) { return full; }
extern "C" bool tox2StaysInPlace(const uint8_t*, uint32_t) { return false; }
extern "C" bool tox2CritBonusUsed(const uint8_t*, uint32_t) { return false; }
// The AI skip wrappers in runtime/src/ppu_overrides/pvp_enemy_ai.c read this; nothing is skipped here.
extern "C" bool tox2PvpSkipEnemyAi(uint32_t actor) {
    (void)actor;
    return false;
}

// The Step71 body-push skip wrapper in pvp_enemy_ai.c reads this; nothing is skipped here.
extern "C" bool tox2PvpSkipHiddenPush(uint32_t actor) {
    (void)actor;
    return false;
}

// Trace stub for the same wrappers; no trace in the link test.
extern "C" void tox2TraceSkipActor(uint32_t actor) { (void)actor; }
