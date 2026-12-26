// Determinism harness for netplay research.
//
// TOX2_STATE_HASH=<path> (or "1" for state_hash.log): once per battle frame (at the slot 0 actor's
// update, 0x00092280) hash the battle actor table and every known thread's RNG state, and write one
// line per frame. TOX2_PVP_AUTOSTART=1 arms the PvP match rules at the first battle frame, so a
// --no-window run can reach a PvP battle without the overlay.

#include "core/state_hash.h"

#include <algorithm>
#include <array>
#include <bit>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/arena_roles.h"
#include "core/call_order_trace.h"
#include "core/census.h"
#include "core/fatal.h"
#include "core/fight_random.h"
#include "core/fight_state.h"
#include "core/file_wait.h"
#include "core/guest_dump.h"
#include "core/guest_memory.h"
#include "core/log.h"
#include "core/match_clock.h"
#include "core/match_rounds.h"
#include "core/online_fight.h"
#include "core/threads.h"
#include "core/voice_clock.h"
#include "spu/spu_census.h"
#include "spu/spu_thread.h"
#include "tox2/load_gate.h"
#include "tox2/ppu_context.h"

static bool traceRngOn();

namespace tox2 {
namespace {

// Battle frame, readable from other threads (pad trace). Mirrors State::frame.
std::atomic<std::uint64_t> g_traceFrame{0};
std::atomic<std::uint64_t> g_timelineFrame{0};  // State::timelineFrame for matchNow, which any thread may ask

// TOX2_FIXED_CLOCK: fixed step of the virtual wait-site clock. One 60 Hz frame is 16666 us
// (1,330,000 mftb ticks), so a one-frame budget is reached after about 64 wait-site reads.
constexpr std::uint64_t kFixedStepUs = 260;
constexpr std::uint64_t kFixedStepMftbTicks = kTimebaseFrequency * kFixedStepUs / 1000000ull;

constexpr std::uint32_t kActorSlots = 16;  // of the game's table of fighters, 0x800 bytes each
std::array<std::uint16_t, 2> g_draws_last_frame{};  // see FightFrame::draws
std::atomic<std::uint32_t> g_fixed_fights{0};
std::atomic<std::uint64_t> g_fight_seed{kFightSeed};

// TOX2_TRACE_S45: writer read trace (frames 985..992) and guest-thread switch trace (frames 980..1016).
bool traceStep45On() {
    static const bool on = [] {
        const char* v = std::getenv("TOX2_TRACE_S45");
        return v != nullptr && v[0] != '\0' && v[0] != '0';
    }();
    return on;
}

// TOX2_TRACE_S46: per hashed frame (1..986), writes to the pool tick counter (rel -2912) and
// seconds (rel -2908), fn_00016784 entries with caller lr, and the slot 0 frame boundary caller.
constexpr std::uint64_t kS46LastFrame = 986u;
bool traceStep46On() {
    static const bool on = [] {
        const char* v = std::getenv("TOX2_TRACE_S46");
        return v != nullptr && v[0] != '\0' && v[0] != '0';
    }();
    return on;
}
// TOX2_S47_TICK_RESET: at battle start write a fixed value (count 0, seconds 0.0f) into the
// pool tick counter (rel -2912) and seconds float (rel -2908). Off by default.
bool tickResetS47On() {
    static const bool on = [] {
        const char* v = std::getenv("TOX2_S47_TICK_RESET");
        return v != nullptr && v[0] != '\0' && v[0] != '0';
    }();
    return on;
}
// TOX2_TRACE_S48: link the host-time readers to the drifting values (battle frames 985..1016).
// S48W: each wait-site mftb read (caller lr, r13, clock object in r29, returned value).
// S48CW: guest writes into [clockObj, clockObj+0x60) (fn_0080de9c stamp/count, fn_0080de38 accumulator).
// S48CR: guest reads of those fields by any thread outside the updater chain (updater reads stay UPDREAD).
constexpr std::uint64_t kS48Lo = 985u;
constexpr std::uint64_t kS48Hi = 1016u;
bool traceStep48On() {
    static const bool on = [] {
        const char* v = std::getenv("TOX2_TRACE_S48");
        return v != nullptr && v[0] != '\0' && v[0] != '0';
    }();
    return on;
}
std::atomic<std::uint32_t> g_s48ObjCount{0};
std::uint32_t g_s48Objs[32]{};
thread_local bool g_s48ReadArmed = false;
thread_local std::uint64_t g_s48ReadFrame = 0;
thread_local std::uint64_t g_s48ReadLines = 0;
std::atomic<std::uint64_t> g_s48CwSeq{0};

// TOX2_TRACE_S50: consumer-side trace at the frame-1015 split (battle frames 1010..1016).
// S50W: writes to slot 0 position (pos+0x28..0x34, s0.p) and node matrix (node+0x260..0x2c0, s0.m),
// with writer fn, lr, call history and value.
// S50R: inputs attached to each S50W: the last 32 recorded input reads on the writing thread in the
// same frame: host time (mftb/system_time/rtc), wait-clock +0x2c/+0x30 reads, pool floats, node/pos floats.
constexpr std::uint64_t kS50Lo = 1010u;
constexpr std::uint64_t kS50Hi = 1016u;
bool traceStep50On() {
    static const bool on = [] {
        const char* v = std::getenv("TOX2_TRACE_S50");
        return v != nullptr && v[0] != '\0' && v[0] != '0';
    }();
    return on;
}
struct S50Event {
    std::uint64_t frame = 0;
    std::uint64_t seq = 0;
    std::uint32_t kind = 0;
    std::uint32_t fn = 0;
    std::uint32_t lr = 0;
    std::uint32_t r13 = 0;
    std::uint32_t sp = 0;
    std::uint32_t ea = 0;
    std::uint32_t off = 0;
    std::uint32_t size = 0;
    std::uint64_t value = 0;
};
constexpr std::uint32_t kS50Ring = 128u;
constexpr std::uint32_t kS50Emit = 32u;
thread_local S50Event g_s50Events[kS50Ring];
thread_local std::uint64_t g_s50EventCount = 0;
thread_local bool g_s50ReadArmed = false;
thread_local bool g_s50InReadHook = false;
std::atomic<std::uint32_t> g_s50ObjCount{0};
std::uint32_t g_s50Objs[32]{};
std::atomic<std::uint32_t> g_s50PoolBase{0};
std::atomic<std::uint32_t> g_s50Node{0};
std::atomic<std::uint32_t> g_s50Pos{0};
std::atomic<std::uint64_t> g_s50WrSeq{0};
std::atomic<std::uint64_t> g_s50EvCap{0};
std::atomic<std::uint32_t> g_s51TableBase{0};

const char* s50KindName(std::uint32_t kind) {
    switch (kind) {
        case 0u: return "TIME";
        case 1u: return "SYSTIME";
        case 2u: return "WAITCLK";
        case 3u: return "POOL";
        case 4u: return "NODE";
        case 5u: return "POS";
        case 6u: return "RTC";
        default: return "?";
    }
}

void s50RecordEvent(std::uint32_t kind, std::uint64_t frame, std::uint32_t fn, std::uint32_t lr,
                    std::uint32_t r13, std::uint32_t sp, std::uint32_t ea, std::uint32_t off,
                    std::uint32_t size, std::uint64_t value) {
    if (g_s50EvCap.load(std::memory_order_relaxed) >= 4000000u) return;
    g_s50EvCap.fetch_add(1u, std::memory_order_relaxed);
    S50Event& e = g_s50Events[g_s50EventCount % kS50Ring];
    e.frame = frame;
    e.seq = ++g_s50EventCount;
    e.kind = kind;
    e.fn = fn;
    e.lr = lr;
    e.r13 = r13;
    e.sp = sp;
    e.ea = ea;
    e.off = off;
    e.size = size;
    e.value = value;
}

void s50RefreshTargets(const std::uint8_t* base, std::uint32_t tableBase) {
    auto raw = [&](std::uint32_t ea) -> std::uint32_t {
        if (!process().memory.isCommitted(ea, 4u)) return 0u;
        std::uint32_t w = 0;
        std::memcpy(&w, base + ea, sizeof w);
        return __builtin_bswap32(w);
    };
    g_s50PoolBase.store(tableBase != 0u ? tableBase - 0x1af280u : 0u, std::memory_order_relaxed);
    g_s51TableBase.store(tableBase, std::memory_order_relaxed);
    std::uint32_t node = 0u, pos = 0u;
    if (tableBase != 0u) {
        const std::uint32_t model = raw(tableBase + 0x50u);
        if (model != 0u) node = raw(model + 0x34u);
        if (node != 0u) pos = raw(node + 0x9c4u);
    }
    g_s50Node.store(node, std::memory_order_relaxed);
    g_s50Pos.store(pos, std::memory_order_relaxed);
}

void s50ReadInput(std::uint32_t size, std::uint32_t ea, std::uint64_t value) {
    if (g_s50InReadHook) return;
    const std::uint64_t frame = g_traceFrame.load(std::memory_order_relaxed);
    if (frame < kS50Lo || frame > kS50Hi) return;
    g_s50InReadHook = true;
    std::uint32_t kind = 0xffffffffu, off = 0u;
    const std::uint32_t n = g_s50ObjCount.load(std::memory_order_acquire);
    for (std::uint32_t i = 0; i < n; i++) {
        const std::uint32_t o = g_s50Objs[i];
        if (ea >= o + 0x2cu && ea < o + 0x38u) {
            kind = 2u;
            off = ea - o;
            break;
        }
    }
    const std::uint32_t poolBase = g_s50PoolBase.load(std::memory_order_relaxed);
    const std::uint32_t node = g_s50Node.load(std::memory_order_relaxed);
    const std::uint32_t pos = g_s50Pos.load(std::memory_order_relaxed);
    if (kind == 0xffffffffu && (size == 4u || size == 8u)) {
        if (poolBase != 0u && ea >= poolBase - 0x10000u && ea < poolBase + 0x40000u) {
            kind = 3u;
            off = ea - poolBase;
        } else if (node != 0u && ea >= node && ea < node + 0x9d0u) {
            kind = 4u;
            off = ea - node;
        } else if (pos != 0u && ea >= pos && ea < pos + 0x60u) {
            kind = 5u;
            off = ea - pos;
        }
    }
    if (kind != 0xffffffffu) {
        std::uint32_t fn = 0u, lr = 0u, r13 = 0u, sp = 0u;
        if (tox2CurCtx != nullptr) {
            lr = static_cast<std::uint32_t>(tox2CurCtx->lr);
            r13 = static_cast<std::uint32_t>(tox2CurCtx->gpr[13]);
            sp = static_cast<std::uint32_t>(tox2CurCtx->gpr[1]);
            if (tox2CurCtx->trace_pos != 0u)
                fn = static_cast<std::uint32_t>(tox2CurCtx->trace[(tox2CurCtx->trace_pos - 1u) & (kTox2TraceSize - 1u)]);
        }
        s50RecordEvent(kind, frame, fn, lr, r13, sp, ea, off, size, value);
    }
    g_s50InReadHook = false;
}

// TOX2_TRACE_S51: widened capture inside fn_0008108c calls (battle frames 1013..1015).
// One event stream per fn_0008108c call on thread 01000000, from the call entry to its return:
// slot-0 actor reads (all fields, including +0xf4..+0x10c), wait-clock object reads, stack reads
// in fn_006bcc18 (the vec passed in), size 4/8/16 pool/node/pos loads, host-time reads
// (mftb/system_time/rtc), and the fn_006bcc18 writes with a stack frame dump.
constexpr std::uint64_t kS51Lo = 1013u;
constexpr std::uint64_t kS51Hi = 1015u;
bool traceStep51On() {
    static const bool on = [] {
        const char* v = std::getenv("TOX2_TRACE_S51");
        return v != nullptr && v[0] != '\0' && v[0] != '0';
    }();
    return on;
}
thread_local bool g_s51Armed = false;
thread_local bool g_s51Active = false;
thread_local std::uint64_t g_s51EntrySp = 0;
thread_local std::uint64_t g_s51EntryFrame = 0;
thread_local std::uint64_t g_s51Call = 0;
thread_local std::uint64_t g_s51Seq = 0;
thread_local std::uint64_t g_s51Events = 0;
thread_local std::uint64_t g_s51Writes = 0;
thread_local bool g_s51CapHit = false;
std::atomic<std::uint64_t> g_s51CallSeq{0};
std::atomic<std::uint64_t> g_s51Total{0};
constexpr std::uint64_t kS51CallCap = 200000u;
constexpr std::uint64_t kS51TotalCap = 1000000u;

const char* s51KindName(std::uint32_t kind) {
    switch (kind) {
        case 0u: return "TIME";
        case 1u: return "SYSTIME";
        case 2u: return "WAITCLK";
        case 3u: return "POOL";
        case 4u: return "NODE";
        case 5u: return "POS";
        case 6u: return "RTC";
        case 7u: return "ACTOR";
        case 8u: return "STACK";
        case 9u: return "WAITOBJ";
        default: return "?";
    }
}

void s51LogEvent(std::uint32_t kind, std::uint64_t frame, std::uint32_t fn, std::uint32_t lr,
                 std::uint32_t r13, std::uint32_t sp, std::uint32_t ea, std::int32_t off,
                 std::uint32_t size, std::uint64_t value, std::uint64_t value2) {
    if (!g_s51Active) return;
    if (g_s51Events >= kS51CallCap || g_s51Total.load(std::memory_order_relaxed) >= kS51TotalCap) {
        if (!g_s51CapHit) {
            g_s51CapHit = true;
            logInfo("S51CAP frame {} call {} events {} total {}", frame, g_s51Call, g_s51Events,
                    g_s51Total.load(std::memory_order_relaxed));
        }
        return;
    }
    const std::uint64_t seq = ++g_s51Seq;
    g_s51Events++;
    g_s51Total.fetch_add(1u, std::memory_order_relaxed);
    logInfo("S51 frame {} call {} seq {} kind {} fn {:08x} lr {:08x} r13 {:08x} sp {:08x} ea {:08x} off {} sz {} val {:016x} val2 {:016x}",
            frame, g_s51Call, seq, s51KindName(kind), fn, lr, r13, sp, ea, off, size, value, value2);
}

void s51ReadInput(std::uint32_t size, std::uint32_t ea, std::uint64_t value, std::uint64_t value2) {
    if (!g_s51Active || tox2CurCtx == nullptr) return;
    const std::uint64_t frame = g_traceFrame.load(std::memory_order_relaxed);
    const std::uint32_t fn = tox2CurCtx->trace_pos != 0u
        ? static_cast<std::uint32_t>(tox2CurCtx->trace[(tox2CurCtx->trace_pos - 1u) & (kTox2TraceSize - 1u)])
        : 0u;
    const std::uint32_t lr = static_cast<std::uint32_t>(tox2CurCtx->lr);
    const std::uint32_t r13 = static_cast<std::uint32_t>(tox2CurCtx->gpr[13]);
    const std::uint32_t sp = static_cast<std::uint32_t>(tox2CurCtx->gpr[1]);
    auto log = [&](std::uint32_t kind, std::int32_t off) {
        s51LogEvent(kind, frame, fn, lr, r13, sp, ea, off, size, value, value2);
    };
    // Slot-0 actor: whole 0x800 object (covers +0xf4..+0x10c and every other field read).
    const std::uint32_t tableBase = g_s51TableBase.load(std::memory_order_relaxed);
    if (tableBase != 0u && ea >= tableBase && ea < tableBase + 0x800u) {
        log(7u, static_cast<std::int32_t>(ea - tableBase));
        return;
    }
    // Wait-clock objects: +0x2c..+0x37 (WAITCLK) and other fields (WAITOBJ).
    const std::uint32_t n = g_s50ObjCount.load(std::memory_order_acquire);
    for (std::uint32_t i = 0; i < n; i++) {
        const std::uint32_t o = g_s50Objs[i];
        if (ea >= o && ea < o + 0x60u) {
            const std::uint32_t off = ea - o;
            log((off >= 0x2cu && off < 0x38u) ? 2u : 9u, static_cast<std::int32_t>(off));
            return;
        }
    }
    // Stack reads inside fn_006bcc18 (the vec and struct passed in).
    if (fn == 0x006bcc18u && ea >= sp && ea < static_cast<std::uint64_t>(sp) + 0x400u) {
        log(8u, static_cast<std::int32_t>(ea - sp));
        return;
    }
    if (size == 4u || size == 8u || size == 16u) {
        const std::uint32_t poolBase = g_s50PoolBase.load(std::memory_order_relaxed);
        const std::uint32_t node = g_s50Node.load(std::memory_order_relaxed);
        const std::uint32_t pos = g_s50Pos.load(std::memory_order_relaxed);
        if (poolBase != 0u && ea >= poolBase - 0x10000u && ea < poolBase + 0x40000u) {
            log(3u, static_cast<std::int32_t>(ea - poolBase));
        } else if (node != 0u && ea >= node && ea < node + 0x9d0u) {
            log(4u, static_cast<std::int32_t>(ea - node));
        } else if (pos != 0u && ea >= pos && ea < pos + 0x60u) {
            log(5u, static_cast<std::int32_t>(ea - pos));
        }
    }
}

void s51WriteEvent(std::uint64_t frame, std::uint32_t th, std::uint32_t lr, std::uint32_t fn,
                   std::uint32_t r13, std::uint32_t sp, char tgt, std::uint32_t off, std::uint32_t ea,
                   std::uint32_t size, std::uint32_t oldWord, std::uint32_t newWord, std::uint64_t value,
                   const std::uint8_t* base) {
    if (!g_s51Active) return;
    const std::uint64_t seq = ++g_s51Seq;
    g_s51Writes++;
    logInfo("S51W frame {} call {} seq {} th {:08x} lr {:08x} fn {:08x} r13 {:08x} sp {:08x} tgt {} off {:04x} ea {:08x} size {} old {:08x} new {:08x} val {:016x}",
            frame, g_s51Call, seq, th, lr, fn, r13, sp, tgt, off, ea, size, oldWord, newWord, value);
    std::string words;
    for (std::uint32_t i = 0u; i < 0x200u; i += 4u) {
        std::uint32_t w = 0u;
        if (process().memory.isCommitted(sp + i, 4u)) {
            std::memcpy(&w, base + sp + i, sizeof w);
            w = __builtin_bswap32(w);
        }
        words += std::format(" {:08x}", w);
    }
    logInfo("S51S frame {} call {} seq {} sp {:08x} words{}", frame, g_s51Call, seq, sp, words);
}

// TOX2_TRACE_S52: writer trace of slot-0 actor+0xf4..0xfc (fn_000dc2b4 -> fn_46240 -> fn_9b4688),
// battle frames 1012..1014. One stream per fn_000dc2b4 call on thread 01000000, from entry until
// the three actor writes complete (or the next fn_000dc2b4 entry, frame change, sp back at entry
// sp, or the event cap). A last-writer table for words written in frames 990..1014 is kept, and
// every logged read shows the last writer of its word (fn:lr:frame:thread:size).
constexpr std::uint64_t kS52Lo = 1012u;
constexpr std::uint64_t kS52Hi = 1014u;
constexpr std::uint64_t kS52LwLo = 990u;
bool traceStep52On() {
    static const bool on = [] {
        const char* v = std::getenv("TOX2_TRACE_S52");
        return v != nullptr && v[0] != '\0' && v[0] != '0';
    }();
    return on;
}
thread_local bool g_s52Armed = false;
thread_local bool g_s52Active = false;
thread_local std::uint64_t g_s52EntrySp = 0;
thread_local std::uint64_t g_s52EntryFrame = 0;
thread_local std::uint64_t g_s52Call = 0;
thread_local std::uint64_t g_s52Seq = 0;
thread_local std::uint64_t g_s52Events = 0;
thread_local std::uint64_t g_s52Writes = 0;
thread_local std::uint32_t g_s52ActorMask = 0;
thread_local bool g_s52CapHit = false;
thread_local std::uint8_t* g_s52Base = nullptr;
std::atomic<std::uint64_t> g_s52CallSeq{0};
std::atomic<std::uint64_t> g_s52Total{0};
constexpr std::uint64_t kS52CallCap = 200000u;
constexpr std::uint64_t kS52TotalCap = 2000000u;
constexpr std::size_t kS52LwCap = 600000u;

struct S52LastW {
    std::uint32_t fn = 0;
    std::uint32_t lr = 0;
    std::uint32_t r13 = 0;
    std::uint32_t th = 0;
    std::uint32_t frame = 0;
    std::uint32_t size = 0;
};
std::mutex g_s52LwMutex;
std::unordered_map<std::uint32_t, S52LastW> g_s52LastW;

void s52LastWriterUpdate(std::uint64_t frame, std::uint32_t ea, std::uint32_t size, std::uint32_t fn,
                         std::uint32_t lr, std::uint32_t r13, std::uint32_t th) {
    if (frame < kS52LwLo || frame > kS52Hi) return;
    const std::uint32_t first = ea & ~3u;
    const std::uint32_t last = (ea + (size != 0u ? size : 1u) - 1u) & ~3u;
    const std::lock_guard<std::mutex> lock(g_s52LwMutex);
    for (std::uint32_t a = first; a <= last; a += 4u) {
        if (g_s52LastW.size() >= kS52LwCap && g_s52LastW.find(a) == g_s52LastW.end()) continue;
        S52LastW& w = g_s52LastW[a];
        w.fn = fn;
        w.lr = lr;
        w.r13 = r13;
        w.th = th;
        w.frame = static_cast<std::uint32_t>(frame);
        w.size = size;
    }
}

std::string s52LwText(std::uint32_t ea) {
    const std::uint32_t key = ea & ~3u;
    const std::lock_guard<std::mutex> lock(g_s52LwMutex);
    const auto it = g_s52LastW.find(key);
    if (it == g_s52LastW.end()) return "none";
    const S52LastW& w = it->second;
    return std::format("{:08x}:{:08x}:f{}:t{:08x}:s{}", w.fn, w.lr, w.frame, w.th, w.size);
}

const char* s52KindName(std::uint32_t kind) {
    switch (kind) {
        case 0u: return "TIME";
        case 1u: return "SYSTIME";
        case 2u: return "WAITCLK";
        case 3u: return "POOL";
        case 4u: return "NODE";
        case 5u: return "POS";
        case 6u: return "RTC";
        case 7u: return "ACTOR";
        case 8u: return "STACK";
        case 9u: return "WAITOBJ";
        case 10u: return "GLOBAL";
        default: return "?";
    }
}

void s52LogEvent(std::uint32_t kind, std::uint64_t frame, std::uint32_t fn, std::uint32_t lr,
                 std::uint32_t r13, std::uint32_t sp, std::uint32_t ea, std::int32_t off,
                 std::uint32_t size, std::uint64_t value, std::uint64_t value2, const std::string& lw) {
    if (!g_s52Active) return;
    if (g_s52Events >= kS52CallCap || g_s52Total.load(std::memory_order_relaxed) >= kS52TotalCap) {
        if (!g_s52CapHit) {
            g_s52CapHit = true;
            logInfo("S52CAP frame {} call {} events {} total {}", frame, g_s52Call, g_s52Events,
                    g_s52Total.load(std::memory_order_relaxed));
        }
        return;
    }
    const std::uint64_t seq = ++g_s52Seq;
    g_s52Events++;
    g_s52Total.fetch_add(1u, std::memory_order_relaxed);
    logInfo("S52 frame {} call {} seq {} kind {} fn {:08x} lr {:08x} r13 {:08x} sp {:08x} ea {:08x} off {} sz {} val {:016x} val2 {:016x} lw {}",
            frame, g_s52Call, seq, s52KindName(kind), fn, lr, r13, sp, ea, off, size, value, value2, lw);
}

void s52ReadInput(std::uint32_t size, std::uint32_t ea, std::uint64_t value, std::uint64_t value2) {
    if (!g_s52Active || tox2CurCtx == nullptr) return;
    const std::uint64_t frame = g_traceFrame.load(std::memory_order_relaxed);
    const std::uint32_t fn = tox2CurCtx->trace_pos != 0u
        ? static_cast<std::uint32_t>(tox2CurCtx->trace[(tox2CurCtx->trace_pos - 1u) & (kTox2TraceSize - 1u)]) : 0u;
    const std::uint32_t lr = static_cast<std::uint32_t>(tox2CurCtx->lr);
    const std::uint32_t r13 = static_cast<std::uint32_t>(tox2CurCtx->gpr[13]);
    const std::uint32_t sp = static_cast<std::uint32_t>(tox2CurCtx->gpr[1]);
    std::uint32_t kind = 10u;
    std::int32_t off = static_cast<std::int32_t>(ea);
    const std::uint32_t tableBase = g_s51TableBase.load(std::memory_order_relaxed);
    if (tableBase != 0u && ea >= tableBase && ea < tableBase + 0x800u) {
        kind = 7u;
        off = static_cast<std::int32_t>(ea - tableBase);
    } else {
        bool matched = false;
        const std::uint32_t n = g_s50ObjCount.load(std::memory_order_acquire);
        for (std::uint32_t i = 0; i < n; i++) {
            const std::uint32_t o = g_s50Objs[i];
            if (ea >= o && ea < o + 0x60u) {
                const std::uint32_t oo = ea - o;
                kind = (oo >= 0x2cu && oo < 0x38u) ? 2u : 9u;
                off = static_cast<std::int32_t>(oo);
                matched = true;
                break;
            }
        }
        if (!matched && ea >= sp - 0x120u && ea < static_cast<std::uint64_t>(sp) + 0x1000u) {
            kind = 8u;
            off = static_cast<std::int32_t>(ea - sp);
        } else if (!matched) {
            const std::uint32_t poolBase = g_s50PoolBase.load(std::memory_order_relaxed);
            const std::uint32_t node = g_s50Node.load(std::memory_order_relaxed);
            const std::uint32_t pos = g_s50Pos.load(std::memory_order_relaxed);
            if (poolBase != 0u && ea >= poolBase - 0x10000u && ea < poolBase + 0x40000u) {
                kind = 3u;
                off = static_cast<std::int32_t>(ea - poolBase);
            } else if (node != 0u && ea >= node && ea < node + 0x9d0u) {
                kind = 4u;
                off = static_cast<std::int32_t>(ea - node);
            } else if (pos != 0u && ea >= pos && ea < pos + 0x60u) {
                kind = 5u;
                off = static_cast<std::int32_t>(ea - pos);
            }
        }
    }
    s52LogEvent(kind, frame, fn, lr, r13, sp, ea, off, size, value, value2, s52LwText(ea));
}

std::string s52DumpWords(const std::uint8_t* base, std::uint32_t start, std::uint32_t len) {
    std::string words;
    for (std::uint32_t i = 0u; i < len; i += 4u) {
        std::uint32_t w = 0u;
        if (process().memory.isCommitted(start + i, 4u)) {
            std::memcpy(&w, base + start + i, sizeof w);
            w = __builtin_bswap32(w);
        }
        words += std::format(" {:08x}", w);
    }
    return words;
}

void s52DumpStack(const std::uint8_t* base, std::uint64_t frame, const char* tag, std::uint32_t start,
                  std::uint32_t len) {
    if (base == nullptr) return;
    const std::uint32_t chunk = 0x100u;
    for (std::uint32_t o = 0u; o < len; o += chunk) {
        const std::uint32_t n = (len - o) < chunk ? (len - o) : chunk;
        logInfo("S52S frame {} call {} tag {} base {:08x} off {:03x} words{}", frame, g_s52Call, tag, start + o, o,
                s52DumpWords(base, start + o, n));
    }
}

void s52Close(std::uint64_t frame, const char* reason) {
    if (!g_s52Active) return;
    logInfo("S52CALL end frame {} call {} reason {} events {} writes {} mask {:x}", frame, g_s52Call, reason,
            g_s52Events, g_s52Writes, g_s52ActorMask);
    const std::uint8_t* b = g_s52Base;
    const std::uint32_t es = static_cast<std::uint32_t>(g_s52EntrySp);
    if (b != nullptr && es > 0x400u) s52DumpStack(b, frame, "entry", es - 0x300u, 0x400u);
    g_s52Active = false;
    tox2TraceReadOn = false;
}

void s52ArgLog(std::uint8_t* base, std::uint32_t addr, Tox2PpuContext* ctx, std::uint64_t frame) {
    if (!g_s52Active || base == nullptr) return;
    if (addr != 0x009b44e8u && addr != 0x00046240u) return;
    auto rd32 = [&](std::uint32_t ea) -> std::uint32_t {
        if (!process().memory.isCommitted(ea, 4u)) return 0u;
        std::uint32_t w = 0u;
        std::memcpy(&w, base + ea, sizeof w);
        return __builtin_bswap32(w);
    };
    const std::uint32_t r3 = static_cast<std::uint32_t>(ctx->gpr[3]);
    const std::uint32_t r4 = static_cast<std::uint32_t>(ctx->gpr[4]);
    const std::uint32_t r5 = static_cast<std::uint32_t>(ctx->gpr[5]);
    const std::uint32_t lr = static_cast<std::uint32_t>(ctx->lr);
    std::string extra;
    if (addr == 0x009b44e8u) {
        extra = std::format(" vec_r3 {:08x} {:08x} {:08x} vec_r4 {:08x} {:08x} {:08x}", rd32(r3), rd32(r3 + 4u),
                            rd32(r3 + 8u), rd32(r4), rd32(r4 + 4u), rd32(r4 + 8u));
    } else {
        extra = std::format(" actor_f4 {:08x} {:08x} {:08x} vec_r4 {:08x} {:08x} {:08x} {:08x}",
                            rd32(r3 + 0xf4u), rd32(r3 + 0xf8u), rd32(r3 + 0xfcu), rd32(r4), rd32(r4 + 4u),
                            rd32(r4 + 8u), rd32(r4 + 12u));
    }
    logInfo("S52ARG frame {} call {} seq {} addr {:08x} lr {:08x} r3 {:08x} r4 {:08x} r5 {:08x} f1 {:016x} sp {:08x}{}",
            frame, g_s52Call, ++g_s52Seq, addr, lr, r3, r4, r5, ctx->fpr[1].u64,
            static_cast<std::uint32_t>(ctx->gpr[1]), extra);
}

// TOX2_TRACE_S54: part writer chain trace for the fn_000333c8 part bounds/transform update and
// its caller (battle frames 990..1016). One stream per captured caller call on thread 01000000,
// from the caller entry until the stack pointer is back at the entry value (or the next capture
// entry / frame change / cap). Captured entries: the nine fn_000333c8 callers (fn_00034930,
// 00034d10, 00034f50, 00035390, 00035c28, 00035f78, 00036054, 00036188, 00036290) and a direct
// fn_000333c8 entry. Logged: S54ARG at every function entry inside the stream (args r3..r6, f1,
// f2, sp, lr; for fn_000333c8 also the object words o28..o68 and the matrix words v00..v3c),
// every read with the last writer of its word (table kept for frames 985..1016), every write,
// and TIME/SYSTIME/RTC/WAITCLK/WAITOBJ reads.
constexpr std::uint64_t kS54Lo = 990u;
constexpr std::uint64_t kS54Hi = 1016u;
constexpr std::uint64_t kS54LwLo = 985u;
bool traceStep54On() {
    static const bool on = [] {
        const char* v = std::getenv("TOX2_TRACE_S54");
        return v != nullptr && v[0] != '\0' && v[0] != '0';
    }();
    return on;
}
bool s54IsCaller(std::uint32_t a) {
    return a == 0x00034930u || a == 0x00034d10u || a == 0x00034f50u || a == 0x00035390u ||
           a == 0x00035c28u || a == 0x00035f78u || a == 0x00036054u || a == 0x00036188u ||
           a == 0x00036290u;
}
thread_local bool g_s54Armed = false;
thread_local bool g_s54Active = false;
thread_local std::uint64_t g_s54EntrySp = 0;
thread_local std::uint64_t g_s54EntryFrame = 0;
thread_local std::uint64_t g_s54Call = 0;
thread_local std::uint64_t g_s54Seq = 0;
thread_local std::uint64_t g_s54Events = 0;
thread_local std::uint64_t g_s54Writes = 0;
thread_local bool g_s54CapHit = false;
thread_local std::uint8_t* g_s54Base = nullptr;
std::atomic<std::uint64_t> g_s54CallSeq{0};
std::atomic<std::uint64_t> g_s54Total{0};
constexpr std::uint64_t kS54CallCap = 100000u;
constexpr std::uint64_t kS54TotalCap = 4000000u;
constexpr std::size_t kS54LwCap = 800000u;

struct S54LastW {
    std::uint32_t fn = 0;
    std::uint32_t lr = 0;
    std::uint32_t r13 = 0;
    std::uint32_t th = 0;
    std::uint32_t frame = 0;
    std::uint32_t size = 0;
};
std::mutex g_s54LwMutex;
std::unordered_map<std::uint32_t, S54LastW> g_s54LastW;

void s54LastWriterUpdate(std::uint64_t frame, std::uint32_t ea, std::uint32_t size, std::uint32_t fn,
                         std::uint32_t lr, std::uint32_t r13, std::uint32_t th) {
    if (frame < kS54LwLo || frame > kS54Hi) return;
    const std::uint32_t first = ea & ~3u;
    const std::uint32_t last = (ea + (size != 0u ? size : 1u) - 1u) & ~3u;
    const std::lock_guard<std::mutex> lock(g_s54LwMutex);
    for (std::uint32_t a = first; a <= last; a += 4u) {
        if (g_s54LastW.size() >= kS54LwCap && g_s54LastW.find(a) == g_s54LastW.end()) continue;
        S54LastW& w = g_s54LastW[a];
        w.fn = fn;
        w.lr = lr;
        w.r13 = r13;
        w.th = th;
        w.frame = static_cast<std::uint32_t>(frame);
        w.size = size;
    }
}

std::string s54LwText(std::uint32_t ea) {
    const std::uint32_t key = ea & ~3u;
    const std::lock_guard<std::mutex> lock(g_s54LwMutex);
    const auto it = g_s54LastW.find(key);
    if (it == g_s54LastW.end()) return "none";
    const S54LastW& w = it->second;
    return std::format("{:08x}:{:08x}:f{}:t{:08x}:s{}", w.fn, w.lr, w.frame, w.th, w.size);
}

const char* s54KindName(std::uint32_t kind) {
    switch (kind) {
        case 0u: return "TIME";
        case 1u: return "SYSTIME";
        case 2u: return "WAITCLK";
        case 3u: return "POOL";
        case 4u: return "NODE";
        case 5u: return "POS";
        case 6u: return "RTC";
        case 7u: return "ACTOR";
        case 8u: return "STACK";
        case 9u: return "WAITOBJ";
        case 10u: return "GLOBAL";
        default: return "?";
    }
}

void s54LogEvent(std::uint32_t kind, std::uint64_t frame, std::uint32_t fn, std::uint32_t lr,
                 std::uint32_t r13, std::uint32_t sp, std::uint32_t th, std::uint32_t ea, std::int32_t off,
                 std::uint32_t size, std::uint64_t value, std::uint64_t value2, const std::string& lw) {
    if (!g_s54Active) return;
    if (g_s54Events >= kS54CallCap || g_s54Total.load(std::memory_order_relaxed) >= kS54TotalCap) {
        if (!g_s54CapHit) {
            g_s54CapHit = true;
            logInfo("S54CAP frame {} call {} events {} total {}", frame, g_s54Call, g_s54Events,
                    g_s54Total.load(std::memory_order_relaxed));
        }
        return;
    }
    const std::uint64_t seq = ++g_s54Seq;
    g_s54Events++;
    g_s54Total.fetch_add(1u, std::memory_order_relaxed);
    logInfo("S54 frame {} call {} seq {} kind {} fn {:08x} lr {:08x} th {:08x} r13 {:08x} sp {:08x} ea {:08x} off {} sz {} val {:016x} val2 {:016x} lw {}",
            frame, g_s54Call, seq, s54KindName(kind), fn, lr, th, r13, sp, ea, off, size, value, value2, lw);
}

void s54ReadInput(std::uint32_t size, std::uint32_t ea, std::uint64_t value, std::uint64_t value2) {
    if (!g_s54Active || tox2CurCtx == nullptr) return;
    const std::uint64_t frame = g_traceFrame.load(std::memory_order_relaxed);
    const std::uint32_t fn = tox2CurCtx->trace_pos != 0u
        ? static_cast<std::uint32_t>(tox2CurCtx->trace[(tox2CurCtx->trace_pos - 1u) & (kTox2TraceSize - 1u)]) : 0u;
    const std::uint32_t lr = static_cast<std::uint32_t>(tox2CurCtx->lr);
    const std::uint32_t r13 = static_cast<std::uint32_t>(tox2CurCtx->gpr[13]);
    const std::uint32_t sp = static_cast<std::uint32_t>(tox2CurCtx->gpr[1]);
    std::uint32_t th = 0u;
    if (GuestThread* ct = currentThread()) th = ct->id();
    std::uint32_t kind = 10u;
    std::int32_t off = static_cast<std::int32_t>(ea);
    const std::uint32_t tableBase = g_s51TableBase.load(std::memory_order_relaxed);
    if (tableBase != 0u && ea >= tableBase && ea < tableBase + 0x800u) {
        kind = 7u;
        off = static_cast<std::int32_t>(ea - tableBase);
    } else {
        bool matched = false;
        const std::uint32_t n = g_s50ObjCount.load(std::memory_order_acquire);
        for (std::uint32_t i = 0; i < n; i++) {
            const std::uint32_t o = g_s50Objs[i];
            if (ea >= o && ea < o + 0x60u) {
                const std::uint32_t oo = ea - o;
                kind = (oo >= 0x2cu && oo < 0x38u) ? 2u : 9u;
                off = static_cast<std::int32_t>(oo);
                matched = true;
                break;
            }
        }
        if (!matched && ea >= sp - 0x120u && ea < static_cast<std::uint64_t>(sp) + 0x1000u) {
            kind = 8u;
            off = static_cast<std::int32_t>(ea - sp);
        } else if (!matched) {
            const std::uint32_t poolBase = g_s50PoolBase.load(std::memory_order_relaxed);
            const std::uint32_t node = g_s50Node.load(std::memory_order_relaxed);
            const std::uint32_t pos = g_s50Pos.load(std::memory_order_relaxed);
            if (poolBase != 0u && ea >= poolBase - 0x10000u && ea < poolBase + 0x40000u) {
                kind = 3u;
                off = static_cast<std::int32_t>(ea - poolBase);
            } else if (node != 0u && ea >= node && ea < node + 0x9d0u) {
                kind = 4u;
                off = static_cast<std::int32_t>(ea - node);
            } else if (pos != 0u && ea >= pos && ea < pos + 0x60u) {
                kind = 5u;
                off = static_cast<std::int32_t>(ea - pos);
            }
        }
    }
    s54LogEvent(kind, frame, fn, lr, r13, sp, th, ea, off, size, value, value2, s54LwText(ea));
}

std::string s54DumpWords(const std::uint8_t* base, std::uint32_t start, std::uint32_t len) {
    std::string words;
    for (std::uint32_t i = 0u; i < len; i += 4u) {
        std::uint32_t w = 0u;
        if (process().memory.isCommitted(start + i, 4u)) {
            std::memcpy(&w, base + start + i, sizeof w);
            w = __builtin_bswap32(w);
        }
        words += std::format(" {:08x}", w);
    }
    return words;
}

void s54DumpStack(const std::uint8_t* base, std::uint64_t frame, const char* tag, std::uint32_t start,
                  std::uint32_t len) {
    if (base == nullptr) return;
    const std::uint32_t chunk = 0x100u;
    for (std::uint32_t o = 0u; o < len; o += chunk) {
        const std::uint32_t n = (len - o) < chunk ? (len - o) : chunk;
        logInfo("S54S frame {} call {} tag {} base {:08x} off {:03x} words{}", frame, g_s54Call, tag, start + o, o,
                s54DumpWords(base, start + o, n));
    }
}

void s54Close(std::uint64_t frame, const char* reason) {
    if (!g_s54Active) return;
    logInfo("S54CALL end frame {} call {} reason {} events {} writes {}", frame, g_s54Call, reason, g_s54Events,
            g_s54Writes);
    const std::uint8_t* b = g_s54Base;
    const std::uint32_t es = static_cast<std::uint32_t>(g_s54EntrySp);
    if (b != nullptr && es > 0x400u) s54DumpStack(b, frame, "entry", es - 0x300u, 0x400u);
    g_s54Active = false;
    tox2TraceReadOn = false;
}

void s54ArgLog(std::uint8_t* base, std::uint32_t addr, Tox2PpuContext* ctx, std::uint64_t frame, std::uint32_t th) {
    if (!g_s54Active || base == nullptr) return;
    auto rd32 = [&](std::uint32_t ea) -> std::uint32_t {
        if (!process().memory.isCommitted(ea, 4u)) return 0u;
        std::uint32_t w = 0u;
        std::memcpy(&w, base + ea, sizeof w);
        return __builtin_bswap32(w);
    };
    const std::uint32_t r3 = static_cast<std::uint32_t>(ctx->gpr[3]);
    const std::uint32_t r4 = static_cast<std::uint32_t>(ctx->gpr[4]);
    const std::uint32_t r5 = static_cast<std::uint32_t>(ctx->gpr[5]);
    const std::uint32_t r6 = static_cast<std::uint32_t>(ctx->gpr[6]);
    const std::uint32_t lr = static_cast<std::uint32_t>(ctx->lr);
    std::string extra;
    if (addr == 0x000333c8u) {
        extra = std::format(" obj_o28 {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x}",
                            rd32(r3 + 0x28u), rd32(r3 + 0x2cu), rd32(r3 + 0x30u), rd32(r3 + 0x34u),
                            rd32(r3 + 0x38u), rd32(r3 + 0x3cu), rd32(r3 + 0x40u), rd32(r3 + 0x44u),
                            rd32(r3 + 0x48u), rd32(r3 + 0x4cu), rd32(r3 + 0x58u), rd32(r3 + 0x5cu),
                            rd32(r3 + 0x68u));
        for (std::uint32_t o = 0u; o < 0x40u; o += 4u) extra += std::format(" v{:02x} {:08x}", o, rd32(r4 + o));
    }
    logInfo("S54ARG frame {} call {} seq {} addr {:08x} lr {:08x} th {:08x} sp {:08x} r3 {:08x} r4 {:08x} r5 {:08x} r6 {:08x} f1 {:016x} f2 {:016x}{}",
            frame, g_s54Call, ++g_s54Seq, addr, lr, th, static_cast<std::uint32_t>(ctx->gpr[1]), r3, r4, r5, r6,
            ctx->fpr[1].u64, ctx->fpr[2].u64, extra);
}

// TOX2_TRACE_S56: actor bbox writer chain trace for the pre-battle setup (frame 0) and the first
// battle frame (frame 1). S56E: entry of the bbox writers and callers (fn_00048848 bbox reset,
// fn_00036054 part callback, fn_00048340/fn_000483ac bbox max/min updates, fn_000333c8 part bounds,
// fn_009b4738/fn_009b4748 thunks, fn_00805dec/fn_00806788 max/min, fn_00092280 actor update,
// fn_0001d324, RNG draws) with args and key words. Frame 1 only: one call-wide stream per
// fn_00036054 call on thread 01000000 (S56CALL/S56ARG/S56/S56WR) with a last-writer table kept
// for every word written in frames 0..1, and TIME/SYSTIME/RTC read logging.
constexpr std::uint64_t kS56Lo = 0u;
constexpr std::uint64_t kS56Hi = 1u;
constexpr std::uint64_t kS56CapLo = 1u;
constexpr std::uint64_t kS56CapHi = 1u;
bool traceStep56On() {
    static const bool on = [] {
        const char* v = std::getenv("TOX2_TRACE_S56");
        return v != nullptr && v[0] != '\0' && v[0] != '0';
    }();
    return on;
}
thread_local bool g_s56Armed = false;
thread_local bool g_s56Active = false;
thread_local std::uint64_t g_s56EntrySp = 0;
thread_local std::uint32_t g_s56RootLr = 0;
thread_local std::uint64_t g_s56EntryFrame = 0;
thread_local std::uint64_t g_s56Call = 0;
thread_local std::uint64_t g_s56Seq = 0;
thread_local std::uint64_t g_s56Events = 0;
thread_local std::uint64_t g_s56Writes = 0;
thread_local bool g_s56CapHit = false;
std::atomic<std::uint64_t> g_s56CallSeq{0};
std::atomic<std::uint64_t> g_s56Total{0};
constexpr std::uint64_t kS56CallCap = 20000u;
constexpr std::uint64_t kS56TotalCap = 800000u;
constexpr std::size_t kS56LwCap = 1500000u;
std::uint32_t g_s56RngLo[2] = {0u, 0u};
std::uint32_t g_s56RngHi[2] = {0u, 0u};
struct S56LastW {
    std::uint32_t fn = 0;
    std::uint32_t lr = 0;
    std::uint32_t r13 = 0;
    std::uint32_t th = 0;
    std::uint32_t frame = 0;
    std::uint32_t size = 0;
};
thread_local std::unordered_map<std::uint32_t, S56LastW> g_s56LastW;
std::uint32_t s56Raw32(const std::uint8_t* base, std::uint32_t ea) {
    if (base == nullptr || !process().memory.isCommitted(ea, 4u)) return 0u;
    return (static_cast<std::uint32_t>(base[ea]) << 24) | (static_cast<std::uint32_t>(base[ea + 1u]) << 16) |
           (static_cast<std::uint32_t>(base[ea + 2u]) << 8) | static_cast<std::uint32_t>(base[ea + 3u]);
}
std::string s56Words(const std::uint8_t* base, std::uint32_t start, std::uint32_t len) {
    std::string words;
    for (std::uint32_t i = 0u; i < len; i += 4u) words += std::format(" {:08x}", s56Raw32(base, start + i));
    return words;
}
void s56LastWriterUpdate(std::uint64_t frame, std::uint32_t ea, std::uint32_t size, std::uint32_t fn,
                         std::uint32_t lr, std::uint32_t r13, std::uint32_t th) {
    if (frame > kS56Hi) return;
    const std::uint32_t first = ea & ~3u;
    const std::uint32_t last = (ea + (size != 0u ? size : 1u) - 1u) & ~3u;
    for (std::uint32_t a = first; a <= last; a += 4u) {
        if (g_s56LastW.size() >= kS56LwCap && g_s56LastW.find(a) == g_s56LastW.end()) continue;
        S56LastW& w = g_s56LastW[a];
        w.fn = fn;
        w.lr = lr;
        w.r13 = r13;
        w.th = th;
        w.frame = static_cast<std::uint32_t>(frame);
        w.size = size;
    }
}
std::string s56LwText(std::uint32_t ea) {
    const std::uint32_t key = ea & ~3u;
    const auto it = g_s56LastW.find(key);
    if (it == g_s56LastW.end()) return "none";
    const S56LastW& w = it->second;
    return std::format("{:08x}:{:08x}:f{}:t{:08x}:s{}", w.fn, w.lr, w.frame, w.th, w.size);
}
const char* s56KindName(std::uint32_t kind) {
    switch (kind) {
        case 0u: return "TIME";
        case 1u: return "SYSTIME";
        case 2u: return "WAITCLK";
        case 3u: return "POOL";
        case 4u: return "NODE";
        case 5u: return "POS";
        case 6u: return "RTC";
        case 7u: return "ACTOR";
        case 8u: return "STACK";
        case 9u: return "WAITOBJ";
        case 10u: return "GLOBAL";
        case 11u: return "RNGSTATE";
        default: return "?";
    }
}
void s56LogEvent(std::uint32_t kind, std::uint64_t frame, std::uint32_t fn, std::uint32_t lr,
                 std::uint32_t r13, std::uint32_t sp, std::uint32_t th, std::uint32_t ea, std::int32_t off,
                 std::uint32_t size, std::uint64_t value, std::uint64_t value2, const std::string& lw) {
    if (!g_s56Active) return;
    if (g_s56Events >= kS56CallCap || g_s56Total.load(std::memory_order_relaxed) >= kS56TotalCap) {
        if (!g_s56CapHit) {
            g_s56CapHit = true;
            logInfo("S56CAP frame {} call {} events {} total {}", frame, g_s56Call, g_s56Events,
                    g_s56Total.load(std::memory_order_relaxed));
        }
        return;
    }
    const std::uint64_t seq = ++g_s56Seq;
    g_s56Events++;
    g_s56Total.fetch_add(1u, std::memory_order_relaxed);
    logInfo("S56 frame {} call {} seq {} kind {} fn {:08x} lr {:08x} th {:08x} r13 {:08x} sp {:08x} ea {:08x} off {} sz {} val {:016x} val2 {:016x} lw {}",
            frame, g_s56Call, seq, s56KindName(kind), fn, lr, th, r13, sp, ea, off, size, value, value2, lw);
}
void s56ReadInput(std::uint32_t size, std::uint32_t ea, std::uint64_t value, std::uint64_t value2) {
    if (!g_s56Active || tox2CurCtx == nullptr) return;
    const std::uint64_t frame = g_traceFrame.load(std::memory_order_relaxed);
    const std::uint32_t fn = tox2CurCtx->trace_pos != 0u
        ? static_cast<std::uint32_t>(tox2CurCtx->trace[(tox2CurCtx->trace_pos - 1u) & (kTox2TraceSize - 1u)]) : 0u;
    const std::uint32_t lr = static_cast<std::uint32_t>(tox2CurCtx->lr);
    const std::uint32_t r13 = static_cast<std::uint32_t>(tox2CurCtx->gpr[13]);
    const std::uint32_t sp = static_cast<std::uint32_t>(tox2CurCtx->gpr[1]);
    std::uint32_t th = 0u;
    if (GuestThread* ct = currentThread()) th = ct->id();
    std::uint32_t kind = 10u;
    std::int32_t off = static_cast<std::int32_t>(ea);
    const std::uint32_t tableBase = g_s51TableBase.load(std::memory_order_relaxed);
    if (tableBase != 0u && ea >= tableBase && ea < tableBase + 0x800u) {
        kind = 7u;
        off = static_cast<std::int32_t>(ea - tableBase);
    } else {
        bool matched = false;
        const std::uint32_t n = g_s50ObjCount.load(std::memory_order_acquire);
        for (std::uint32_t i = 0; i < n; i++) {
            const std::uint32_t o = g_s50Objs[i];
            if (ea >= o && ea < o + 0x60u) {
                const std::uint32_t oo = ea - o;
                kind = (oo >= 0x2cu && oo < 0x38u) ? 2u : 9u;
                off = static_cast<std::int32_t>(oo);
                matched = true;
                break;
            }
        }
        if (!matched && ea >= sp - 0x120u && ea < static_cast<std::uint64_t>(sp) + 0x1000u) {
            kind = 8u;
            off = static_cast<std::int32_t>(ea - sp);
        } else if (!matched) {
            const std::uint32_t poolBase = g_s50PoolBase.load(std::memory_order_relaxed);
            const std::uint32_t node = g_s50Node.load(std::memory_order_relaxed);
            const std::uint32_t pos = g_s50Pos.load(std::memory_order_relaxed);
            if (poolBase != 0u && ea >= poolBase - 0x10000u && ea < poolBase + 0x40000u) {
                kind = 3u;
                off = static_cast<std::int32_t>(ea - poolBase);
            } else if (node != 0u && ea >= node && ea < node + 0x9d0u) {
                kind = 4u;
                off = static_cast<std::int32_t>(ea - node);
            } else if (pos != 0u && ea >= pos && ea < pos + 0x60u) {
                kind = 5u;
                off = static_cast<std::int32_t>(ea - pos);
            } else if (g_s56RngLo[0] != 0u && ea >= g_s56RngLo[0] && ea < g_s56RngHi[0]) {
                kind = 11u;
                off = static_cast<std::int32_t>(ea - g_s56RngLo[0]);
            } else if (g_s56RngLo[1] != 0u && ea >= g_s56RngLo[1] && ea < g_s56RngHi[1]) {
                kind = 11u;
                off = static_cast<std::int32_t>(ea - g_s56RngLo[1]);
            }
        }
    }
    s56LogEvent(kind, frame, fn, lr, r13, sp, th, ea, off, size, value, value2, s56LwText(ea));
}
void s56ResolveRng(const std::uint8_t* base) {
    g_s56RngLo[0] = g_s56RngLo[1] = g_s56RngHi[0] = g_s56RngHi[1] = 0u;
    if (base == nullptr) return;
    const std::uint32_t root = s56Raw32(base, 0x010c3b60u);
    if (root == 0u || !process().memory.isCommitted(root, 0x3ab8u)) return;
    for (int i = 0; i < 2; i++) {
        const std::uint32_t st = s56Raw32(base, root + (i == 0 ? 0x271cu : 0x3ab0u));
        if (st == 0u || !process().memory.isCommitted(st, 0x1390u)) continue;
        g_s56RngLo[i] = st;
        g_s56RngHi[i] = st + 0x1390u;
    }
}
void s56EntryLog(const std::uint8_t* base, std::uint32_t addr, Tox2PpuContext* ctx, std::uint64_t frame,
                 std::uint32_t th) {
    if (base == nullptr || ctx == nullptr) return;
    const std::uint32_t r3 = static_cast<std::uint32_t>(ctx->gpr[3]);
    const std::uint32_t r4 = static_cast<std::uint32_t>(ctx->gpr[4]);
    const std::uint32_t r5 = static_cast<std::uint32_t>(ctx->gpr[5]);
    const std::uint32_t r6 = static_cast<std::uint32_t>(ctx->gpr[6]);
    const std::uint32_t lr = static_cast<std::uint32_t>(ctx->lr);
    const std::uint32_t sp = static_cast<std::uint32_t>(ctx->gpr[1]);
    const std::uint32_t tableBase = g_s51TableBase.load(std::memory_order_relaxed);
    std::string extra;
    switch (addr) {
        case 0x00048848u: {
            const std::int32_t slot = (tableBase != 0u && r3 >= tableBase && r3 < tableBase + 0x800u)
                ? static_cast<std::int32_t>((r3 - tableBase) >> 11) : -1;
            extra = std::format(" slot {}", slot);
            break;
        }
        case 0x00036054u:
            extra = std::format(" obj o14 {:08x} o18 {:08x} o74 {:08x} o78 {:08x}", s56Raw32(base, r3 + 0x14u),
                                s56Raw32(base, r3 + 0x18u), s56Raw32(base, r3 + 0x74u), s56Raw32(base, r3 + 0x78u));
            break;
        case 0x00048340u:
        case 0x000483acu:
            extra = std::format(" src {:08x} srcw{}", r4, s56Words(base, r4 + 0x5cu, 0x18u));
            break;
        case 0x000333c8u:
            extra = std::format(" obj o30 {:08x} o34 {:08x} o4c {:08x} o58 {:08x} o5c {:08x} o68 {:08x} vec{}",
                                s56Raw32(base, r3 + 0x30u), s56Raw32(base, r3 + 0x34u), s56Raw32(base, r3 + 0x4cu),
                                s56Raw32(base, r3 + 0x58u), s56Raw32(base, r3 + 0x5cu), s56Raw32(base, r3 + 0x68u),
                                s56Words(base, r4, 0x10u));
            break;
        case 0x00805decu:
        case 0x00806788u:
            extra = std::format(" aw{} bw{}", s56Words(base, r4, 0xcu), s56Words(base, r5, 0xcu));
            break;
        case 0x0001d324u:
            extra = std::format(" argw{}", s56Words(base, r3, 8u));
            break;
        case 0x00092280u: {
            const std::int32_t slot = (tableBase != 0u && r3 >= tableBase && r3 < tableBase + 0x800u)
                ? static_cast<std::int32_t>((r3 - tableBase) >> 11) : -1;
            extra = std::format(" slot {}", slot);
            break;
        }
        default:
            break;
    }
    logInfo("S56E frame {} th {:08x} addr {:08x} lr {:08x} sp {:08x} r3 {:08x} r4 {:08x} r5 {:08x} r6 {:08x} f1 {:016x} f2 {:016x}{}",
            frame, th, addr, lr, sp, r3, r4, r5, r6, ctx->fpr[1].u64, ctx->fpr[2].u64, extra);
}
void s56ArgLog(const std::uint8_t* base, std::uint32_t addr, Tox2PpuContext* ctx, std::uint64_t frame,
               std::uint32_t th) {
    if (!g_s56Active || base == nullptr || ctx == nullptr) return;
    if (g_s56Events >= kS56CallCap || g_s56Total.load(std::memory_order_relaxed) >= kS56TotalCap) return;
    ++g_s56Seq;
    ++g_s56Events;
    g_s56Total.fetch_add(1u, std::memory_order_relaxed);
    const std::uint32_t r3 = static_cast<std::uint32_t>(ctx->gpr[3]);
    const std::uint32_t r4 = static_cast<std::uint32_t>(ctx->gpr[4]);
    const std::uint32_t r5 = static_cast<std::uint32_t>(ctx->gpr[5]);
    const std::uint32_t r6 = static_cast<std::uint32_t>(ctx->gpr[6]);
    const std::uint32_t lr = static_cast<std::uint32_t>(ctx->lr);
    const std::uint32_t r13 = static_cast<std::uint32_t>(ctx->gpr[13]);
    const std::uint32_t sp = static_cast<std::uint32_t>(ctx->gpr[1]);
    std::string extra;
    switch (addr) {
        case 0x00036054u:
            extra = std::format(" obj o14 {:08x} o18 {:08x} o74 {:08x} o78 {:08x}", s56Raw32(base, r3 + 0x14u),
                                s56Raw32(base, r3 + 0x18u), s56Raw32(base, r3 + 0x74u), s56Raw32(base, r3 + 0x78u));
            break;
        case 0x00048340u:
        case 0x000483acu:
            extra = std::format(" src {:08x} srcw{}", r4, s56Words(base, r4 + 0x5cu, 0x18u));
            break;
        case 0x000333c8u:
            extra = std::format(" obj o28 {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} vec{}",
                                s56Raw32(base, r3 + 0x28u), s56Raw32(base, r3 + 0x2cu), s56Raw32(base, r3 + 0x30u),
                                s56Raw32(base, r3 + 0x34u), s56Raw32(base, r3 + 0x38u), s56Raw32(base, r3 + 0x3cu),
                                s56Raw32(base, r3 + 0x40u), s56Raw32(base, r3 + 0x44u), s56Raw32(base, r3 + 0x48u),
                                s56Raw32(base, r3 + 0x4cu), s56Raw32(base, r3 + 0x58u), s56Raw32(base, r3 + 0x5cu),
                                s56Raw32(base, r3 + 0x68u), s56Words(base, r4, 0x40u));
            break;
        case 0x00805decu:
        case 0x00806788u:
            extra = std::format(" dst {:08x} aw{} bw{}", r3, s56Words(base, r4, 0xcu), s56Words(base, r5, 0xcu));
            break;
        case 0x0001d324u:
            extra = std::format(" argw{}", s56Words(base, r3, 8u));
            break;
        case 0x00092280u: {
            const std::uint32_t tableBase = g_s51TableBase.load(std::memory_order_relaxed);
            const std::int32_t slot = (tableBase != 0u && r3 >= tableBase && r3 < tableBase + 0x800u)
                ? static_cast<std::int32_t>((r3 - tableBase) >> 11) : -1;
            extra = std::format(" slot {}", slot);
            break;
        }
        default:
            break;
    }
    logInfo("S56ARG frame {} call {} seq {} addr {:08x} lr {:08x} th {:08x} r13 {:08x} sp {:08x} r3 {:08x} r4 {:08x} r5 {:08x} r6 {:08x} f1 {:016x} f2 {:016x}{}",
            frame, g_s56Call, g_s56Seq, addr, lr, th, r13, sp, r3, r4, r5, r6, ctx->fpr[1].u64, ctx->fpr[2].u64,
            extra);
}
void s56Close(std::uint64_t frame, const char* reason) {
    if (!g_s56Active) return;
    logInfo("S56CALL end frame {} call {} reason {} events {} writes {}", frame, g_s56Call, reason, g_s56Events,
            g_s56Writes);
    g_s56Active = false;
    tox2TraceReadOn = false;
    ::tox2Step56RetArmed = 0;
}
// Step56 (TOX2_TRACE_S56): true while the open call capture is at its event or total cap; logs S56CAP once.
bool s56WriteCapped(std::uint64_t frame) {
    if (g_s56Events < kS56CallCap && g_s56Total.load(std::memory_order_relaxed) < kS56TotalCap) return false;
    if (!g_s56CapHit) {
        g_s56CapHit = true;
        logInfo("S56CAP frame {} call {} events {} total {}", frame, g_s56Call, g_s56Events,
                g_s56Total.load(std::memory_order_relaxed));
    }
    return true;
}

std::uint32_t step48ObjOff(std::uint32_t ea) {
    const std::uint32_t n = g_s48ObjCount.load(std::memory_order_acquire);
    for (std::uint32_t i = 0; i < n; i++) {
        const std::uint32_t o = g_s48Objs[i];
        if (ea >= o && ea < o + 0x60u) return ea - o;
    }
    return 0xffffffffu;
}

struct S46Frame {
    std::uint64_t cntWrites = 0;
    std::uint64_t cntWriter = 0;
    std::uint64_t fltWrites = 0;
    std::uint32_t lastVal = 0;
    std::uint32_t lastOld = 0;
    std::uint32_t lastIp = 0;
    std::uint32_t lastLr = 0;
    std::uint32_t lastTh = 0;
    std::uint64_t fn16784 = 0;
    std::map<std::uint32_t, std::uint64_t> fn16784ByLr;
    std::map<std::uint32_t, std::uint32_t> fn16784Sample;
    std::map<std::uint32_t, std::uint64_t> actorEntries;
    std::uint64_t preWrites = 0;
    std::uint64_t writerWrites = 0;
    std::map<std::uint32_t, std::uint64_t> writerEa;
    std::map<std::uint32_t, std::uint32_t> writerLast;
    std::uint64_t pre92280 = 0;
    std::map<std::uint32_t, std::uint64_t> pre92280ByActor;
};
std::mutex g_s46Mutex;
std::map<std::uint64_t, S46Frame> g_s46Frames;
std::atomic<std::uint64_t> g_s46PreSeq{0};

void flushStep46Frame(std::uint64_t frame, const std::uint8_t* base, std::uint32_t tableBase) {
    if (!traceStep46On()) return;
    if (frame > kS46LastFrame) return;
    S46Frame f;
    {
        const std::lock_guard<std::mutex> lock(g_s46Mutex);
        const auto it = g_s46Frames.find(frame);
        if (it != g_s46Frames.end()) {
            f = std::move(it->second);
            g_s46Frames.erase(it);
        }
    }
    std::uint32_t curCnt = 0xdeadbeefu, curFlt = 0xdeadbeefu;
    if (base != nullptr && tableBase != 0u) {
        const std::uint32_t poolBase = tableBase - 0x1af280u;
        if (process().memory.isCommitted(poolBase - 2912u, 8u)) {
            curCnt = tox2Read32(base, poolBase - 2912u);
            curFlt = tox2Read32(base, poolBase - 2908u);
        }
    }
    std::string lrs, actors;
    for (const auto& kv : f.fn16784ByLr) lrs += std::format(" {:08x}:{}", kv.first, kv.second);
    for (const auto& kv : f.actorEntries) actors += std::format(" {}:{}", kv.first, kv.second);
    logInfo("S46FC frame {} cntwr {} cntw {} fltwr {} lastcnt {:08x} lastold {:08x} lastip {:08x} lastlr {:08x} lastth {:08x} curcnt {:08x} curflt {:08x} fn {} lrs{} actors{}",
            frame, f.cntWrites, f.cntWriter, f.fltWrites, f.lastVal, f.lastOld, f.lastIp, f.lastLr, f.lastTh,
            curCnt, curFlt, f.fn16784, lrs, actors);
    if (frame == 0u) {
        logInfo("S46P0 frame 0 prewrites {} writerwrites {} pre92280 {} curcnt {:08x} curflt {:08x}", f.preWrites,
                f.writerWrites, f.pre92280, curCnt, curFlt);
        for (const auto& kv : f.writerEa) {
            const std::uint32_t word = kv.first;
            const auto lit = f.writerLast.find(word);
            const std::uint32_t last = lit != f.writerLast.end() ? lit->second : 0u;
            std::int32_t rel = 0;
            if (tableBase != 0u) rel = static_cast<std::int32_t>(word - (tableBase - 0x1af280u));
            logInfo("S46PE frame 0 ea {:08x} rel {} n {} last {:08x}", word, rel, kv.second, last);
        }
        for (const auto& kv : f.pre92280ByActor) {
            logInfo("S46PA frame 0 actor {:08x} n {}", kv.first, kv.second);
        }
    }
}

constexpr std::uint32_t kStep45ReadRing = 48u;
struct Step45Read {
    std::uint64_t frame = 0;
    std::uint32_t lr = 0;
    std::uint32_t ip = 0;
    std::uint32_t size = 0;
    std::uint32_t ea = 0;
    std::uint64_t value = 0;
};
thread_local Step45Read g_step45Reads[kStep45ReadRing];
thread_local std::uint32_t g_step45ReadHead = 0;
thread_local bool g_step45ReadActive = false;
thread_local std::uint64_t g_step45EntrySp = 0;
std::atomic<std::uint64_t> g_step45WriteSeq{0};

struct ThreadSwitchEvent {
    std::uint64_t seq = 0;
    std::uint32_t id = 0;
    std::uint32_t r13 = 0;
    bool in = false;
};
std::mutex g_threadSwitchMutex;
std::map<std::uint64_t, std::vector<ThreadSwitchEvent>> g_threadSwitchEvents;
std::uint64_t g_threadSwitchSeq = 0;

void flushThreadSwitchFrame(std::uint64_t frame) {
    if (frame < 980u || frame > 1016u) return;
    std::vector<ThreadSwitchEvent> events;
    {
        const std::lock_guard<std::mutex> lock(g_threadSwitchMutex);
        const auto it = g_threadSwitchEvents.find(frame);
        if (it != g_threadSwitchEvents.end()) {
            events = std::move(it->second);
            g_threadSwitchEvents.erase(it);
        }
    }
    struct ThreadCount {
        std::uint32_t r13 = 0;
        std::uint64_t in = 0;
        std::uint64_t out = 0;
        std::uint64_t first = 0;
        std::uint64_t last = 0;
    };
    std::map<std::uint32_t, ThreadCount> counts;
    for (const ThreadSwitchEvent& e : events) {
        ThreadCount& c = counts[e.id];
        c.r13 = e.r13;
        if (e.in)
            c.in++;
        else
            c.out++;
        if (c.first == 0u) c.first = e.seq;
        c.last = e.seq;
    }
    if (events.empty()) {
        logInfo("THCNT frame {} none", frame);
        return;
    }
    for (const auto& kv : counts) {
        const ThreadCount& c = kv.second;
        logInfo("THCNT frame {} th {:08x} r13 {:08x} in {} out {} first {} last {}", frame, kv.first, c.r13, c.in,
                c.out, c.first, c.last);
    }
    constexpr std::size_t kChunk = 32u;
    for (std::size_t i = 0; i < events.size(); i += kChunk) {
        std::string line;
        for (std::size_t j = i; j < events.size() && j < i + kChunk; j++) {
            const ThreadSwitchEvent& e = events[j];
            if (!line.empty()) line += ' ';
            line += std::format("{:08x}:{}", e.id, e.in ? '+' : '-');
        }
        logInfo("THORD frame {} off {} n {} seq {} {}", frame, i, std::min(kChunk, events.size() - i), events[i].seq,
                line);
    }
}

struct Hasher {
    std::uint64_t h = 1469598103934665603ull;
    void byte(std::uint8_t b) {
        h ^= b;
        h *= 1099511628211ull;
    }
    void u32(std::uint32_t v) {
        for (int i = 0; i < 4; i++) byte(static_cast<std::uint8_t>(v >> (8 * i)));
    }
    void u64(std::uint64_t v) {
        for (int i = 0; i < 8; i++) byte(static_cast<std::uint8_t>(v >> (8 * i)));
    }
};

struct RngThread {
    std::uint64_t callsA = 0;  // fn_009872a0
    std::uint64_t callsB = 0;  // fn_009b5d68
    std::uint64_t callsC = 0;  // fn_009b47d8 (global MT19937 rand range)
};

struct ClockDomain {
    bool anchored = false;
    std::uint64_t base = 0;
    std::uint64_t lastReal = 0;
};

// Time calls of one (caller, r13) key: cumulative count plus the first and last value seen
// in the current frame (state frame counter).
struct TimeStat {
    std::uint64_t count = 0;
    std::uint64_t frame = ~0ull;
    std::uint64_t first = 0;
    std::uint64_t last = 0;
};

struct Step20Write {
    std::uint32_t tick = 0;
    std::uint32_t ea = 0;
    std::uint32_t size = 0;
    std::uint32_t lr = 0;
    std::uint32_t ip = 0;
    std::uint32_t oldWord = 0;
    std::uint32_t newWord = 0;
    std::uint32_t hasCtx = 0;
    std::uint32_t oldNext = 0;
    std::uint64_t value = 0;
};

// Step22: one guest write in the pre-battle VM heap window, with the VM handler op that was
// current on the writing thread (curVm/curFn/curBase/curIp/curOp) at the write.
struct Step22Write {
    std::uint32_t tick = 0;
    std::uint32_t ea = 0;
    std::uint32_t size = 0;
    std::uint32_t lr = 0;
    std::uint32_t ip = 0;
    std::uint32_t curVm = 0;
    std::uint32_t curFn = 0;
    std::uint32_t curLr = 0;
    std::uint32_t curBase = 0;
    std::uint32_t curIp = 0;
    std::uint32_t curOp = 0;
    std::uint64_t value = 0;
    std::uint64_t old8 = 0;
    std::uint64_t new8 = 0;
};

// Step21: snapshot of one VM instruction-handler entry (script base, ip, stack slots).
struct Step21Op {
    std::uint32_t tick = 0;
    std::uint32_t seq = 0;
    std::uint32_t fn = 0;
    std::uint32_t vm = 0;
    std::uint32_t lr = 0;
    std::uint32_t base = 0;
    std::uint32_t ip = 0;
    std::uint32_t sp = 0;
    std::uint32_t ret = 0;
    std::uint32_t wait = 0;
    std::uint32_t desc = 0;
    std::uint8_t bytes[12]{};
    std::uint64_t slots[8]{};
    std::uint32_t slotOk = 0;
};

struct State {
    bool enabled = false;
    // Step71b (TOX2_NETPLAY): determinism switches on (hash file open or netplay profile); `enabled` stays the
    // narrower test for the hash output, the traces and their log lines.
    // The switches of the netplay profile are set from the environment at the start, or for one fight by
    // startFixedFight(); every guest thread reads them.
    std::atomic<bool> harness = false;
    std::atomic<bool> netplay = false;
    bool netplayFromEnvironment = false;
    std::atomic<bool> frameClock = false;
    std::atomic<bool> frameClockAll = false;
    std::atomic<bool> zeroClock = false;
    std::atomic<bool> frameTime = false;
    std::atomic<bool> fixedWaitClock = false;
    // TOX2_FIXED_CLOCK: one virtual wait clock shared by the mftb and system_time wait sites,
    // advanced per wait-site read, counted per thread (r13) so another thread cannot move it.
    std::unordered_map<std::uint32_t, std::uint64_t> fixedWaitReads;
    // TOX2_FIXED_CLOCK_RESET: restart n every timeline frame and at battle start.
    std::atomic<bool> fixedWaitReset = false;
    std::uint64_t fixedWaitFrame = ~0ull;
    bool fixedWaitBattle = false;
    // Step61 (TOX2_TRACE_S57_WAIT): pre-battle wait-site read trace (S57Q lines).
    bool s57WaitTrace = false;
    // Step62 (TOX2_TRACE_S57_READY): pre-battle fn_006e0468 ready-entry trace (S57T/S57Y/S57H lines).
    bool s57ReadyTrace = false;
    // Step63 (TOX2_TRACE_S57_WATCH): pre-battle write watch on [e+0xc] (S57X/S57N lines).
    bool s57WatchTrace = false;
    // Step64 (TOX2_TRACE_S64): pre-battle fn_007d2584 pop / fn_007e22fc request trace (S64P/S64R lines).
    bool s64Trace = false;
    // Step67 (TOX2_TRACE_S67): main-thread rng call trace in battle frames 1..1020 (S67R/S67RET/S67A/S67B).
    bool s67Trace = false;
    // Step65 (TOX2_DRAIN_GATE): pre-battle fn_007d2584 drain gate (batches snapshotted at slot-0 tick boundaries, sorted by key).
    bool drainGate = false;
    // Step66 (TOX2_WAVE_GATE): pre-battle wave drain around fn_007d2584. The whole done queue is popped in
    // key order only when the loader is idle (TOX2_WAVE_IDLE bit mask); otherwise the queue is held.
    std::atomic<bool> waveGate = false;
    bool waveProbeOnly = false;
    bool waveProbeLog = true;
    std::atomic<std::uint32_t> waveIdleMask = 0x37u;
    // Step66 (TOX2_STATE_HASH_NOPTR): extra NOPTR hash lines that skip heap-pointer-looking words.
    bool stateHashNoPtr = false;
    bool traceTime = false;
    bool traceUpd = false;
    bool poolHash = false;
    bool traceP2 = false;  // Step69 (TOX2_TRACE_P2): part pool write watch + fn_000dc2b4 proof read
    bool snapMeasure = false;  // Step70 (TOX2_SNAP_MEASURE): snapshot size and copy time at battle frames 1 and 600
    bool dirtyMeasure = false;  // Step71b (TOX2_DIRTY_MEASURE): dirty 4 KiB guest pages per battle frame and collect cost
    std::atomic<bool> entryKey = false;  // Step72 (TOX2_ENTRY_KEY): pre-battle entry draws keyed on the fighter slot
    std::uint32_t updReadLo = 0;
    std::uint32_t updReadHi = 0;
    std::uint32_t updInLo = 0;
    std::uint32_t updInHi = 0;
    std::uint32_t timeChainLo = 0;
    std::uint32_t timeChainHi = 0;
    std::atomic<bool> syncBattle = false;
    std::atomic<bool> rngFramePin = false;
    std::uint64_t pinLogFrame = 0;
    std::uint32_t pinCount = 0;
    bool battleStarted = false;
    ClockDomain mainClock;
    ClockDomain workerClock;
    ClockDomain sceneClock;
    ClockDomain otherClock;
    std::FILE* file = nullptr;
    std::FILE* fields = nullptr;
    std::FILE* entries = nullptr;
    std::FILE* dump = nullptr;
    std::uint64_t frame = 0;
    std::uint64_t timelineFrame = 0;
    std::uint32_t tableBase = 0;
    std::uint64_t entryCount = 0;
    std::unordered_map<std::uint32_t, RngThread> rng;
    std::uint64_t timeCounts[4]{};
    std::uint32_t prevAction350[16]{};
    std::uint32_t prevWatchPos = 0;
    std::uint64_t vrSeq = 0;
    std::uint32_t vrVm = 0;
    std::atomic<std::uint32_t> wx{0};
    std::atomic<std::uint64_t> wxCount{0};
    std::atomic<bool> wxDumped{false};
    std::atomic<std::uint32_t> wxCmdWatch{0};
    std::atomic<std::uint64_t> wxCmdCount{0};
    std::uint64_t wxPreTicks = 0;
    std::vector<Step20Write> step20Writes;
    std::uint64_t step20Overflow = 0;
    bool step20Have = false;
    std::uint32_t step20R5 = 0;
    std::uint32_t step20CallVm = 0;
    std::uint32_t step20Tick = 0;
    std::uint32_t step20Lr = 0;
    std::size_t step20ScanEnd = 0;
    std::array<std::uint32_t, 13> step20Words{};
    std::uint32_t step20WatchLo = 0;
    std::uint32_t step20WatchHi = 0;
    bool step20WatchSet = false;
    std::uint64_t step20VmEntries = 0;
    std::vector<Step21Op> step21Ops;
    std::vector<Step22Write> step22Writes;
    std::uint64_t step22Overflow = 0;
    std::uint32_t step21Seq = 0;
    std::unordered_map<std::uint64_t, TimeStat> timeCallers[4];
    std::unordered_map<std::uint64_t, std::uint64_t> lastTimeCallers[4];
    // Per-frame wait tally (TOX2_TRACE_TIME): calls since the last slot-0 boundary, keyed by
    // (source, caller, r13). Emitted as WAIT frame lines and cleared at each boundary.
    std::map<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>, std::uint64_t> waitTally;
    std::map<std::uint64_t, std::uint32_t> usleepLogged;
    std::map<std::uint32_t, std::uint64_t> updCallers;
    std::map<std::uint32_t, std::uint64_t> lastUpdCallers;
    std::uint64_t lastUpdSite[9]{};
    // Recursive: trace hooks (read hook via tox2Read32 inside tox2TraceEnter, etc.) re-enter.
    std::recursive_mutex mutex;
};

// Render/worker gate (TOX2_SPU_FRAME_LOCK=gate): the 0x01000006 frame loop parks at its dt site
// while no submitted frame is waiting, and runs a pass when one is waiting (submit counter q+0xc
// minus completed counter fo+0x124 is 2 or more). The main frame waits for the park at each slot-0
// boundary, so the pass for the last submitted frame is complete before the boundary state.
std::atomic<bool> g_renderGateActive{false};
std::atomic<bool> g_renderWaiting{false};

void s56MftbLog(State& s, Tox2PpuContext* ctx, std::uint32_t caller, std::uint32_t r13, std::uint64_t value) {
    if (!traceStep56On() || !g_s56Active || ctx == nullptr || !s.battleStarted) return;
    const std::uint32_t obj = static_cast<std::uint32_t>(ctx->gpr[29]);
    const bool waitCaller = caller == 0x0080de50u || caller == 0x0080debcu || caller == 0x0080dec8u;
    std::uint32_t fn = 0u;
    if (ctx->trace_pos != 0u)
        fn = static_cast<std::uint32_t>(ctx->trace[(ctx->trace_pos - 1u) & (kTox2TraceSize - 1u)]);
    std::uint32_t th = 0u;
    if (GuestThread* ct = currentThread()) th = ct->id();
    s56LogEvent(0u, s.frame, fn, caller, r13, static_cast<std::uint32_t>(ctx->gpr[1]), th, waitCaller ? obj : 0u, 0,
                8u, value, 0u, "none");
}
void s56SysTimeLog(State& s, Tox2PpuContext* ctx, std::uint32_t source, std::uint32_t caller, std::uint32_t r13,
                   std::uint64_t value) {
    if (!traceStep56On() || !g_s56Active || ctx == nullptr || !s.battleStarted) return;
    std::uint32_t fn = 0u;
    if (ctx->trace_pos != 0u)
        fn = static_cast<std::uint32_t>(ctx->trace[(ctx->trace_pos - 1u) & (kTox2TraceSize - 1u)]);
    std::uint32_t th = 0u;
    if (GuestThread* ct = currentThread()) th = ct->id();
    const std::uint32_t kind = source == 2u ? 6u : 1u;
    s56LogEvent(kind, s.frame, fn, caller, r13, static_cast<std::uint32_t>(ctx->gpr[1]), th, 0u, 0, 8u, value, 0u,
                "none");
}
void s50MftbLog(State& s, Tox2PpuContext* ctx, std::uint32_t caller, std::uint32_t r13, std::uint64_t value) {
    const bool on50 = traceStep50On();
    const bool on51 = traceStep51On();
    const bool on52 = traceStep52On();
    const bool on54 = traceStep54On();
    if ((!on50 && !on51 && !on52 && !on54) || ctx == nullptr || !s.battleStarted) return;
    const std::uint32_t obj = static_cast<std::uint32_t>(ctx->gpr[29]);
    const bool waitCaller = caller == 0x0080de50u || caller == 0x0080debcu || caller == 0x0080dec8u;
    if (waitCaller && obj != 0u && process().memory.isCommitted(obj, 0x60u)) {
        const std::uint32_t n = g_s50ObjCount.load(std::memory_order_acquire);
        bool found = false;
        for (std::uint32_t i = 0; i < n; i++) {
            if (g_s50Objs[i] == obj) {
                found = true;
                break;
            }
        }
        if (!found && n < 32u) {
            g_s50Objs[n] = obj;
            g_s50ObjCount.store(n + 1u, std::memory_order_release);
        }
    }
    std::uint32_t fn = 0u;
    if (ctx->trace_pos != 0u)
        fn = static_cast<std::uint32_t>(ctx->trace[(ctx->trace_pos - 1u) & (kTox2TraceSize - 1u)]);
    if (on51 && g_s51Active)
        s51LogEvent(0u, s.frame, fn, caller, r13, static_cast<std::uint32_t>(ctx->gpr[1]), waitCaller ? obj : 0u, 0,
                    8u, value, 0u);
    if (on52 && g_s52Active)
        s52LogEvent(0u, s.frame, fn, caller, r13, static_cast<std::uint32_t>(ctx->gpr[1]), waitCaller ? obj : 0u, 0,
                    8u, value, 0u, "none");
    if (on54 && g_s54Active) {
        std::uint32_t th = 0u;
        if (GuestThread* ct = currentThread()) th = ct->id();
        s54LogEvent(0u, s.frame, fn, caller, r13, static_cast<std::uint32_t>(ctx->gpr[1]), th, waitCaller ? obj : 0u,
                    0, 8u, value, 0u, "none");
    }
    if (!on50) return;
    if (s.frame < kS50Lo || s.frame > kS50Hi) return;
    s50RecordEvent(0u, s.frame, fn, caller, r13, static_cast<std::uint32_t>(ctx->gpr[1]), waitCaller ? obj : 0u, 0u,
                   8u, value);
}

void s50SysTimeLog(State& s, Tox2PpuContext* ctx, std::uint32_t source, std::uint32_t caller, std::uint32_t r13,
                   std::uint64_t value) {
    const bool on50 = traceStep50On();
    const bool on51 = traceStep51On();
    const bool on52 = traceStep52On();
    const bool on54 = traceStep54On();
    if ((!on50 && !on51 && !on52 && !on54) || ctx == nullptr || !s.battleStarted) return;
    std::uint32_t fn = 0u;
    if (ctx->trace_pos != 0u)
        fn = static_cast<std::uint32_t>(ctx->trace[(ctx->trace_pos - 1u) & (kTox2TraceSize - 1u)]);
    const std::uint32_t kind = source == 2u ? 6u : 1u;
    if (on51 && g_s51Active)
        s51LogEvent(kind, s.frame, fn, caller, r13, static_cast<std::uint32_t>(ctx->gpr[1]), 0u, 0, 8u, value, 0u);
    if (on52 && g_s52Active)
        s52LogEvent(kind, s.frame, fn, caller, r13, static_cast<std::uint32_t>(ctx->gpr[1]), 0u, 0, 8u, value, 0u,
                    "none");
    if (on54 && g_s54Active) {
        std::uint32_t th = 0u;
        if (GuestThread* ct = currentThread()) th = ct->id();
        s54LogEvent(kind, s.frame, fn, caller, r13, static_cast<std::uint32_t>(ctx->gpr[1]), th, 0u, 0, 8u, value, 0u,
                    "none");
    }
    if (!on50) return;
    if (s.frame < kS50Lo || s.frame > kS50Hi) return;
    s50RecordEvent(kind, s.frame, fn, caller, r13, static_cast<std::uint32_t>(ctx->gpr[1]), 0u, 0u, 8u, value);
}

void step48WaitLog(State& s, Tox2PpuContext* ctx, std::uint32_t caller, std::uint32_t r13, std::uint64_t value) {
    if (!traceStep48On() || !s.battleStarted || s.frame < kS48Lo || s.frame > kS48Hi) return;
    if (caller != 0x00899df4u && caller != 0x00899c98u && caller != 0x0080de50u && caller != 0x0080debcu &&
        caller != 0x0080dec8u) return;
    std::uint32_t obj = 0u;
    if (caller == 0x0080de50u || caller == 0x0080debcu || caller == 0x0080dec8u) {
        obj = static_cast<std::uint32_t>(ctx->gpr[29]);
        if (obj != 0u && process().memory.isCommitted(obj, 0x60u)) {
            const std::uint32_t n = g_s48ObjCount.load(std::memory_order_acquire);
            bool found = false;
            for (std::uint32_t i = 0; i < n; i++) {
                if (g_s48Objs[i] == obj) {
                    found = true;
                    break;
                }
            }
            if (!found && n < 32u) {
                g_s48Objs[n] = obj;
                g_s48ObjCount.store(n + 1u, std::memory_order_release);
            }
        }
    }
    logInfo("S48W frame {} lr {:08x} r13 {:08x} obj {:08x} val {:016x}", s.frame, caller, r13, obj, value);
}

// Step59 (TOX2_S57_PIN=1): pin both global MT19937 states at a fixed seed at the S57W arm
// (fn_000d5d00 tick 0). Step60 (TOX2_S57_PIN=2): same pin, done earlier at the first
// fn_9b47d8 draw with lr 004262f0 (before the pre-arm placement draws), and the S57W arm
// pin is skipped. Default off. Set in the S57 trace block of state().
std::atomic<std::uint32_t> g_s57PinOn{0};
std::atomic<std::uint32_t> g_s57PinEarlyDone{0};

State& state() {
    static State s;
    static const bool once = [](State& st) {
        // Step71b (TOX2_NETPLAY, default off): the deterministic netplay profile. It turns on the
        // determinism switches below without a hash file and without traces: harness = hash file open or
        // netplay on. An explicit env value overrides the profile value; the profile is applied here as
        // the env string each switch would read.
        {
            const char* v = std::getenv("TOX2_NETPLAY");
            st.netplayFromEnvironment = v != nullptr && v[0] != '\0' && std::strcmp(v, "0") != 0;
            st.netplay = st.netplayFromEnvironment;
        }
        const char* path = std::getenv("TOX2_STATE_HASH");
        const bool hashOn = path != nullptr && path[0] != '\0' && std::strcmp(path, "0") != 0;
        const char* dirtyEnv = std::getenv("TOX2_DIRTY_MEASURE");
        const bool dirtyOn = dirtyEnv != nullptr && dirtyEnv[0] != '\0' && dirtyEnv[0] != '0';
        // Step71c: TOX2_DIRTY_MEASURE alone also runs the harness boundary (frame clock for the dirty
        // summary only; netplay is off, so every determinism switch keeps its default off value).
        if (!hashOn && !st.netplay && !dirtyOn) return true;
        st.harness = true;
        const char* use = nullptr;
        if (hashOn) {
            use = std::strcmp(path, "1") == 0 ? "state_hash.log" : path;
            st.file = std::fopen(use, "wb");
            if (st.file == nullptr) {
                logInfo("STATE HASH: cannot open {}", use);
            } else {
                st.enabled = true;
                logInfo("STATE HASH: writing {}", use);
            }
        }
        // Profile value when the env var is unset or empty; an explicit env value wins.
        auto envOr = [&st](const char* name, const char* profile) -> const char* {
            const char* v = std::getenv(name);
            if (v != nullptr && v[0] != '\0') return v;
            return st.netplay ? profile : nullptr;
        };
        if (st.netplay)
            logInfo("NETPLAY: profile on (TOX2_NETPLAY=1): FRAME_CLOCK=all FRAME_TIME=1 FIXED_CLOCK=1 "
                    "FIXED_CLOCK_RESET=1 S57_PIN=2 RNG_FRAME_PIN=1 SYNC_BATTLE=1 WAVE_GATE=1 WAVE_IDLE=0x23 "
                    "SPU_FRAME_LOCK=gate ENTRY_KEY=1; explicit env wins; no hash file, no traces");
        const char* frameClock = envOr("TOX2_FRAME_CLOCK", "all");
            st.frameClock = frameClock != nullptr && frameClock[0] != '\0' && frameClock[0] != '0';
            st.frameClockAll = st.frameClock && std::strcmp(frameClock, "all") == 0;
            st.zeroClock = st.frameClock && std::strcmp(frameClock, "zero") == 0;
            if (st.zeroClock) st.frameClockAll = true;
            if (st.frameClock) logInfo("FRAME CLOCK: enabled all={}", st.frameClockAll.load());
            // Profile FRAME_TIME=1 applies only while the frame clock is on, so an explicit
            // TOX2_FRAME_CLOCK=0 turns the whole clock off; an explicit TOX2_FRAME_TIME still wins.
            const char* frameTime = std::getenv("TOX2_FRAME_TIME");
            if ((frameTime == nullptr || frameTime[0] == '\0') && st.netplay && st.frameClock) frameTime = "1";
            st.frameTime = frameTime != nullptr && frameTime[0] != '\0' && frameTime[0] != '0';
            if (st.frameTime) {
                // Frame-locked clock for mftb and system_time: start + battle frame * (1/60 s).
                st.frameClock = true;
                st.zeroClock = true;
                logInfo("FRAME CLOCK: frame time enabled (mftb + system_time)");
            }
            const char* fixedClock = envOr("TOX2_FIXED_CLOCK", "1");
            const bool fixedRequested = fixedClock != nullptr && fixedClock[0] != '\0' && fixedClock[0] != '0';
            st.fixedWaitClock = fixedRequested && st.frameClock;
            if (fixedRequested && !st.frameClock) logInfo("FIXED CLOCK: ignored, needs TOX2_FRAME_CLOCK");
            if (st.fixedWaitClock)
                logInfo("FIXED CLOCK: wait sites virtual, step {} us (mftb {} ticks, system_time {} us), per-thread reads, shared by both clocks",
                        kFixedStepUs, kFixedStepMftbTicks, kFixedStepUs);
            const char* fixedReset = envOr("TOX2_FIXED_CLOCK_RESET", "1");
            const bool resetRequested = fixedReset != nullptr && fixedReset[0] != '\0' && fixedReset[0] != '0';
            st.fixedWaitReset = resetRequested && st.fixedWaitClock;
            if (resetRequested && !st.fixedWaitClock) logInfo("FIXED CLOCK: reset ignored, needs TOX2_FIXED_CLOCK");
            if (st.fixedWaitReset) logInfo("FIXED CLOCK: per-frame read count reset enabled (n restarts each frame and at battle start)");
            const char* traceTime = std::getenv("TOX2_TRACE_TIME");
            st.traceTime = traceTime != nullptr && traceTime[0] != '\0' && traceTime[0] != '0';
            if (st.traceTime) logInfo("TRACE TIME: values logged in state hash file");
            tox2Step45TraceOn = traceStep45On() ? 1u : 0u;
            if (tox2Step45TraceOn != 0u)
                logInfo("TRACE S45: writer reads (985..992) and thread switches (980..1016) enabled");
            tox2Step46TraceOn = traceStep46On() ? 1u : 0u;
            if (tox2Step46TraceOn != 0u)
                logInfo("TRACE S46: target counter writes, fn_00016784 entries, frame boundary (frames 0..986: pre-battle + battle) enabled");
            tox2Step48TraceOn = traceStep48On() ? 1u : 0u;
            if (tox2Step48TraceOn != 0u) {
                tox2TraceWriteAddr = 1u;
                logInfo("TRACE S48: wait-site reads, clock-object writes and reads enabled (frames {}..{})", kS48Lo, kS48Hi);
            }
            tox2Step50TraceOn = traceStep50On() ? 1u : 0u;
            if (tox2Step50TraceOn != 0u) {
                tox2TraceWriteAddr = 1u;
                logInfo("TRACE S50: slot-0 position/matrix writes and input reads enabled (frames {}..{})", kS50Lo, kS50Hi);
            }
            tox2Step51TraceOn = traceStep51On() ? 1u : 0u;
            if (tox2Step51TraceOn != 0u) {
                tox2TraceWriteAddr = 1u;
                logInfo("TRACE S51: fn_0008108c call-wide read/write/time capture enabled (frames {}..{})", kS51Lo, kS51Hi);
            }
            tox2Step52TraceOn = traceStep52On() ? 1u : 0u;
            if (tox2Step52TraceOn != 0u) {
                tox2TraceWriteAddr = 1u;
                logInfo("TRACE S52: fn_000dc2b4 call-wide read/write capture and last-writer table enabled (frames {}..{})", kS52Lo, kS52Hi);
            }
            tox2Step54TraceOn = traceStep54On() ? 1u : 0u;
            if (tox2Step54TraceOn != 0u) {
                tox2TraceWriteAddr = 1u;
                logInfo("TRACE S54: fn_000333c8 part writer chain call-wide capture and last-writer table enabled (frames {}..{})", kS54Lo, kS54Hi);
            }
            tox2Step56TraceOn = traceStep56On() ? 1u : 0u;
            if (tox2Step56TraceOn != 0u) {
                tox2TraceWriteAddr = 1u;
                logInfo("TRACE S56: actor bbox writer chain enabled (frames {}..{}; fn_00036054 call capture frame {})", kS56Lo, kS56Hi, kS56CapLo);
            }
            {
                const char* v = std::getenv("TOX2_TRACE_S57");
                if (v != nullptr && v[0] != '\0' && v[0] != '0') {
                    tox2S57On = 1u;
                    tox2S57WriteOn = 0u;  // S57 v2: armed in s57Enter at fn_000d5d00 / fn_000d4120
                    logInfo("TRACE S57: pre-battle probe v2 enabled (S57W window arm/disarm, S57P/S57V lattice writes in the "
                            "placement window, S57D fn_000d4120 calls, S57K ticks with stack-VM words, S57C stack-VM command "
                            "build/dispatch, S57R global rng with args)");
                }
            }
            {
                const char* v = envOr("TOX2_S57_PIN", "2");
                std::uint32_t mode = 0u;
                if (v != nullptr && v[0] != '\0' && v[0] != '0') mode = (v[0] == '2') ? 2u : 1u;
                g_s57PinOn.store(mode, std::memory_order_relaxed);
                if (mode == 1u)
                    logInfo("TRACE S57: PIN enabled (both global MT19937 states pinned at S57W arm, fn_000d5d00 tick 0)");
                else if (mode == 2u)
                    logInfo("TRACE S57: PIN enabled early (both global MT19937 states pinned at the first fn_9b47d8 draw with lr 004262f0, before the S57W arm; arm pin skipped)");
            }
            {
                const char* w = std::getenv("TOX2_TRACE_S57_WAIT");
                st.s57WaitTrace = w != nullptr && w[0] != '\0' && w[0] != '0';
                if (st.s57WaitTrace)
                    logInfo("TRACE S57 WAIT: wait-site read trace enabled (pre-battle: r13 0121852c at tick <= 2, r13 01217060 at tick <= 4)");
            }
            {
                const char* r = std::getenv("TOX2_TRACE_S57_READY");
                st.s57ReadyTrace = r != nullptr && r[0] != '\0' && r[0] != '0';
                if (st.s57ReadyTrace)
                    logInfo("TRACE S57 READY: fn_006e0468 ready-entry trace enabled (pre-battle: S57T polls at fn_007cdfe4, "
                            "S57Y calls at fn_006dcc64 lr 006e12bc, S57H first tick [e+0xc] nonzero per e)");
            }
            {
                const char* w = std::getenv("TOX2_TRACE_S57_WATCH");
                st.s57WatchTrace = w != nullptr && w[0] != '\0' && w[0] != '0';
                if (st.s57WatchTrace) {
                    tox2S57WatchOn = 1u;
                    logInfo("TRACE S57 WATCH: pre-battle write watch on [e+0xc] for the 10 Step62 differing entries enabled "
                            "(S57X changing writes with tick/thread/fn/lr/chain, S57N first nonzero with o pool slot and [c] first 0x20 bytes)");
                }
            }
            {
                const char* v = std::getenv("TOX2_TRACE_S64");
                st.s64Trace = v != nullptr && v[0] != '\0' && v[0] != '0';
                if (st.s64Trace) {
                    tox2S64On = 1u;
                    logInfo("TRACE S64: pre-battle pop/request trace enabled (S64P fn_007d2584 pops at fn_00c29614 lr 007d2740: "
                            "tick, node, [node+0x60], R, mgr, mgr+0x14 after the pop; S64R fn_007e22fc requests at "
                            "fn_00c29614 lr 007e2820/007e3274: tick, R, [R+8] before the walk, h)");
                }
            }
            {
                const char* v = std::getenv("TOX2_TRACE_S67");
                st.s67Trace = v != nullptr && v[0] != '\0' && v[0] != '0';
                if (st.s67Trace) {
                    logInfo("TRACE S67: main-thread rng call trace enabled (thread 01000000, battle frames 1..1020: "
                            "S67R fn_009b47d8 entry with lr, r3, r4 and stack chain a1..a4; S67RET its result r3 at return; "
                            "S67A/S67B any fn_009872a0 / fn_009b5d68 call)");
                }
            }
            {
                const char* v = std::getenv("TOX2_DRAIN_GATE");
                st.drainGate = v != nullptr && v[0] != '\0' && v[0] != '0';
                if (st.drainGate) {
                    tox2DrainGateOn = 1u;
                    logInfo("TRACE S65: pre-battle fn_007d2584 drain gate enabled (pop only nodes already queued before the last "
                            "slot-0 tick boundary, sorted by key [node+0x60]; one S65B line per boundary with batch size and "
                            "FNV-1a 64 hash of the sorted keys)");
                }
            }
            {
                const char* v = envOr("TOX2_WAVE_GATE", "1");
                st.waveGate = v != nullptr && v[0] != '\0' && v[0] != '0';
                if (st.waveGate) {
                    st.waveProbeOnly = v[0] == '2';
                    tox2DrainGateOn = 1u;
                    tox2S64On = 1u;
                    const char* m = envOr("TOX2_WAVE_IDLE", "0x23");  // kNetplayIdleMask
                    if (m != nullptr && m[0] != '\0') st.waveIdleMask = static_cast<std::uint32_t>(std::strtoul(m, nullptr, 0));
                    const char* pl = std::getenv("TOX2_WAVE_PROBE");
                    st.waveProbeLog = !(pl != nullptr && pl[0] == '0');
                    logInfo("TRACE S66: pre-battle wave drain {} (TOX2_WAVE_IDLE=0x{:x}: 1 L0 empty, 2 wait list empty, "
                            "4 tree 0x394 empty, 8 tree 0x3f0 empty, 0x10 live requests none, 0x20 retire list empty, "
                            "0x40 tree 0x3dc empty; S66W probe log {})",
                            st.waveProbeOnly ? "probe-only" : "gate", st.waveIdleMask.load(), st.waveProbeLog);
                }
            }
            {
                const char* v = std::getenv("TOX2_STATE_HASH_NOPTR");
                st.stateHashNoPtr = v != nullptr && v[0] != '\0' && v[0] != '0';
                if (st.stateHashNoPtr) {
                    logInfo("STATE HASH: NOPTR variant enabled (words 0x30000000..0x3fffffff are zeroed in NOPTR lines)");
                }
            }
            const char* traceUpd = std::getenv("TOX2_TRACE_UPD");
            st.traceUpd = traceUpd != nullptr && traceUpd[0] != '\0' && traceUpd[0] != '0';
            if (st.traceUpd) {
                auto range = [](const char* name, std::uint32_t& lo, std::uint32_t& hi) {
                    const char* v = std::getenv(name);
                    if (v == nullptr || v[0] == '\0' || v[0] == '0') return;
                    char* end = nullptr;
                    const unsigned long a = std::strtoul(v, &end, 0);
                    unsigned long b = a;
                    if (end != nullptr && *end == '-') b = std::strtoul(end + 1, nullptr, 0);
                    lo = static_cast<std::uint32_t>(a);
                    hi = static_cast<std::uint32_t>(b);
                };
                range("TOX2_TRACE_UPD_IN", st.updInLo, st.updInHi);
                range("TOX2_TRACE_UPD_READS", st.updReadLo, st.updReadHi);
                tox2UpdTraceOn = 1u;
                logInfo("TRACE UPD: enabled in={}..{} reads={}..{}", st.updInLo, st.updInHi, st.updReadLo,
                        st.updReadHi);
            }
            {
                const char* v = std::getenv("TOX2_TRACE_TIME_CHAIN");
                if (v != nullptr && v[0] != '\0' && v[0] != '0') {
                    char* end = nullptr;
                    const unsigned long a = std::strtoul(v, &end, 0);
                    unsigned long b = a;
                    if (end != nullptr && *end == '-') b = std::strtoul(end + 1, nullptr, 0);
                    st.timeChainLo = static_cast<std::uint32_t>(a);
                    st.timeChainHi = static_cast<std::uint32_t>(b);
                    if (st.timeChainLo != 0u)
                        logInfo("TRACE TIME CHAIN: enabled frames {}..{}", st.timeChainLo, st.timeChainHi);
                }
            }
            const char* poolHash = std::getenv("TOX2_STATE_POOL_HASH");
            st.poolHash = poolHash != nullptr && poolHash[0] != '\0' && poolHash[0] != '0';
            if (st.poolHash) logInfo("STATE HASH: part pool hash enabled (debug)");
            const char* traceP2 = std::getenv("TOX2_TRACE_P2");
            st.traceP2 = traceP2 != nullptr && traceP2[0] != '\0' && traceP2[0] != '0';
            if (st.traceP2)
                logInfo("TRACE P2: part pool write watch (actor table load .. battle frame 1) and fn_000dc2b4 entry read (frames 1010..1017) enabled");
            const char* snapMeasure = std::getenv("TOX2_SNAP_MEASURE");
            st.snapMeasure = snapMeasure != nullptr && snapMeasure[0] != '\0' && snapMeasure[0] != '0';
            if (st.snapMeasure) logInfo("SNAP MEASURE: enabled (battle frames 1 and 600)");
            st.dirtyMeasure = dirtyOn;
            if (st.dirtyMeasure)
                logInfo("DIRTY MEASURE: enabled (dirty 4 KiB guest pages per battle frame and collect cost)");
            const char* syncBattle = envOr("TOX2_SYNC_BATTLE", "1");
            st.syncBattle = syncBattle != nullptr && syncBattle[0] != '\0' && syncBattle[0] != '0';
            if (st.syncBattle) logInfo("STATE SYNC: battle state sync enabled");
            const char* rngFramePin = envOr("TOX2_RNG_FRAME_PIN", "1");
            st.rngFramePin = rngFramePin != nullptr && rngFramePin[0] != '\0' && rngFramePin[0] != '0';
            if (st.rngFramePin) logInfo("STATE SYNC: rng frame pin enabled (seed 0x{:016x})", kFightSeed);
            // Step72 (TOX2_ENTRY_KEY, profile value 1): key the two pre-battle entry draws on the slot.
            const char* entryKey = envOr("TOX2_ENTRY_KEY", "1");
            st.entryKey = entryKey != nullptr && entryKey[0] != '\0' && entryKey[0] != '0';
            if (st.entryKey)
                logInfo("ENTRY KEY: pre-battle entry draws (lr 0009ad98 and the lr 004262f0 0x0a draw after it) "
                        "keyed on the slot; fn_9b47d8 MT19937 state reseeded per slot");
            if (hashOn) {
                const char* fieldsPath = std::getenv("TOX2_STATE_HASH_FIELDS");
                if (fieldsPath != nullptr && fieldsPath[0] != '\0') {
                    st.fields = std::fopen(fieldsPath, "wb");
                    if (st.fields == nullptr) {
                        logInfo("STATE HASH: cannot open fields {}", fieldsPath);
                    } else {
                        logInfo("STATE HASH: writing fields {}", fieldsPath);
                    }
                }
                const std::string entryPath = std::string(use) + ".entries";
                st.entries = std::fopen(entryPath.c_str(), "wb");
                if (st.entries == nullptr) {
                    logInfo("STATE HASH: cannot open entries {}", entryPath);
                } else {
                    logInfo("STATE HASH: writing entries {}", entryPath);
                }
                const char* dumpPath = std::getenv("TOX2_STATE_DUMP");
                if (dumpPath != nullptr && dumpPath[0] != '\0') {
                    st.dump = std::fopen(dumpPath, "wb");
                    if (st.dump != nullptr) logInfo("STATE HASH: writing dump {}", dumpPath);
                }
            }
        return true;
    }(s);
    (void)once;
    return s;
}

bool readWord(const std::uint8_t* base, std::uint32_t addr, std::uint32_t& out) {
    if (!process().memory.isCommitted(addr, 4)) return false;
    out = tox2Read32(base, addr);
    return true;
}

std::uint64_t hashRange(const std::uint8_t* base, std::uint32_t addr, std::uint32_t bytes,
                        std::uint32_t tableBase = 0u, bool skipPtr = false) {
    if (addr == 0u || !process().memory.isCommitted(addr, bytes)) return 0u;
    Hasher h;
    h.u32(bytes);
    for (std::uint32_t off = 0; off < bytes; off += 4u) {
        std::uint32_t w = tox2Read32(base, addr + off);
        if (tableBase != 0u && w + 0x300000u >= tableBase && w < tableBase + 0x300000u) {
            w = 0x80000000u | (w - tableBase);
        }
        if (skipPtr && w >= 0x30000000u && w <= 0x3fffffffu) w = 0u;
        h.u32(w);
    }
    return h.h;
}

struct GlobalStateInfo {
    std::uint32_t a = 0, b = 0, c = 0;
    std::uint64_t ha = 0, hb = 0, hc = 0;
};

GlobalStateInfo hashGlobals(const std::uint8_t* base, std::uint32_t tableBase, bool skipPtr = false) {
    GlobalStateInfo out;
    std::uint32_t a = 0, b = 0, c = 0;
    if (readWord(base, 0x010becc4u, a) && a != 0u) {
        out.a = a;
        out.ha = hashRange(base, a, 0x200u, tableBase, skipPtr);
        if (process().memory.isCommitted(a, 4u)) {
            b = tox2Read32(base, a);
            if (b != 0u && process().memory.isCommitted(b, 0x200u)) {
                out.b = b;
                out.hb = hashRange(base, b, 0x200u, tableBase, skipPtr);
                if (process().memory.isCommitted(b + 0x38u, 4u)) {
                    c = tox2Read32(base, b + 0x38u);
                    if (c != 0u && process().memory.isCommitted(c, 0x200u)) {
                        out.c = c;
                        out.hc = hashRange(base, c, 0x200u, tableBase, skipPtr);
                    }
                }
            }
        }
    }
    return out;
}

void writeDump(const State& s, const std::uint8_t* base) {
    if (s.dump == nullptr || s.frame > 100u) return;
    auto put32 = [&](std::uint32_t v) { std::fwrite(&v, 1, 4, s.dump); };
    put32(0x544f5844u);
    put32(static_cast<std::uint32_t>(s.frame));
    const std::uint32_t slotBase = s.tableBase;
    for (std::uint32_t k = 0; k < 4u; k++) {
        const std::uint32_t slot = slotBase + k * 0x800u;
        if (process().memory.isCommitted(slot, 0x800u)) std::fwrite(base + slot, 1, 0x800u, s.dump);
        else { const std::vector<std::uint8_t> z(0x800u, 0); std::fwrite(z.data(), 1, z.size(), s.dump); }
    }
    for (std::uint32_t k = 0; k < 4u; k++) {
        const std::uint32_t slot = slotBase + k * 0x800u;
        std::uint32_t model = 0, node = 0;
        if (readWord(base, slot + 0x50u, model) && process().memory.isCommitted(model, 0x40u)) {
            readWord(base, model + 0x34u, node);
        }
        const bool ok = node != 0u && process().memory.isCommitted(node, 0x9d0u);
        put32(ok ? 1u : 0u);
        if (ok) std::fwrite(base + node, 1, 0x9d0u, s.dump);
        else { const std::vector<std::uint8_t> z(0x9d0u, 0); std::fwrite(z.data(), 1, z.size(), s.dump); }
    }
    for (std::uint32_t k = 0; k < 4u; k++) {
        const std::uint32_t slot = slotBase + k * 0x800u;
        std::uint32_t status = 0;
        const bool ok = readWord(base, slot + 0x4cu, status) && process().memory.isCommitted(status, 0x6f00u);
        put32(ok ? 1u : 0u);
        if (ok) std::fwrite(base + status, 1, 0x6f00u, s.dump);
        else { const std::vector<std::uint8_t> z(0x6f00u, 0); std::fwrite(z.data(), 1, z.size(), s.dump); }
    }
    const GlobalStateInfo g = hashGlobals(base, s.tableBase);
    for (std::uint32_t addr : {g.a, g.b, g.c}) {
        const bool ok = addr != 0u && process().memory.isCommitted(addr, 0x100u);
        put32(ok ? 1u : 0u);
        if (ok) std::fwrite(base + addr, 1, 0x100u, s.dump);
        else { const std::vector<std::uint8_t> z(0x100u, 0); std::fwrite(z.data(), 1, z.size(), s.dump); }
    }
    std::uint32_t ctrlRoot = 0, cfgBase = 0, devBase = 0;
    readWord(base, 0x010b2b58u, ctrlRoot);
    if (ctrlRoot != 0u && process().memory.isCommitted(ctrlRoot + 4u, 4u)) cfgBase = tox2Read32(base, ctrlRoot + 4u);
    // fn_007b4e28 reads the device-table pointer at (adjusted TOC - 0x3308) = 0x010c2fc8.
    if (process().memory.isCommitted(0x010c2fc8u, 4u)) devBase = tox2Read32(base, 0x010c2fc8u);
    for (std::uint32_t k = 0; k < 4u; k++) {
        const std::uint32_t slot = slotBase + k * 0x800u;
        std::uint32_t pad = 0, cfg = 0, id = 0, f10 = 0, f14 = 0, mask20 = 0;
        readWord(base, slot + 0x30u, pad);
        if (cfgBase != 0u) cfg = cfgBase + pad * 0x100u;
        if (cfg != 0u && process().memory.isCommitted(cfg, 0x88u)) {
            id = tox2Read32(base, cfg);
            mask20 = tox2Read32(base, cfg + 0x84u);
        }
        const std::uint32_t dev = devBase + id * 0x168u;
        if (devBase != 0u && dev != 0u && process().memory.isCommitted(dev, 0x168u)) {
            f10 = tox2Read32(base, dev + 0x10u);
            f14 = tox2Read32(base, dev + 0x14u);
        }
        put32(id);
        put32(f10);
        put32(f14);
        put32(mask20);
        put32((f14 & mask20) != 0u ? 1u : 0u);
        put32((f10 & mask20) != 0u ? 1u : 0u);
        put32(cfg != 0u ? 1u : 0u);
        put32(dev != 0u ? 1u : 0u);
    }
    std::fflush(s.dump);
}

std::array<ArenaRole, kArenaSlots> rolesInArena(const std::uint8_t* base, std::uint32_t tableBase) {
    static_assert(kArenaSlots == kActorSlots);
    std::array<std::uint32_t, kArenaSlots> classes{};
    for (std::uint32_t k = 0; k < kArenaSlots; k++) classes[k] = tox2Read32(base, tableBase + k * 0x800u);
    return arenaRoles(classes);
}

void resetEnemyPositions(std::uint8_t* base, std::uint32_t tableBase) {
    tox2::detail::g_pvp_hide_recapture.store(true);
    const std::array<ArenaRole, kArenaSlots> roles = rolesInArena(base, tableBase);
    for (std::uint32_t k = 0; k < kArenaSlots; k++) {
        if (roles[k] != ArenaRole::Enemy) continue;
        const std::uint32_t slot = tableBase + k * 0x800u;
        for (std::uint32_t a = 0; a < 3; a++) tox2Write32(base, slot + 0xe8u + a * 4u, 0u);
        const std::uint32_t model = tox2Read32(base, slot + 0x50u);
        if (!process().memory.isCommitted(model, 0x40u)) continue;
        const std::uint32_t node = tox2Read32(base, model + 0x34u);
        if (!process().memory.isCommitted(node, 0x9d0u) || tox2Read32(base, node + 0x29cu) != 0x3f800000u) continue;
        for (std::uint32_t a = 0; a < 3; a++) tox2Write32(base, node + 0x290u + a * 4u, 0u);
        const std::uint32_t pos = tox2Read32(base, node + 0x9c4u);
        if (pos != 0u && process().memory.isCommitted(pos + 0x28u, 12u)) {
            for (std::uint32_t a = 0; a < 3; a++) tox2Write32(base, pos + 0x28u + a * 4u, 0u);
        }
    }
}

bool battleReady(const std::uint8_t* base, std::uint32_t tableBase) {
    if (tableBase == 0u) return false;
    std::uint32_t vtable = 0;
    if (!readWord(base, tableBase, vtable) || vtable == 0u) return false;
    // The two players and the enemies behind them, of which a Versus duel has only one. Elize's doll stands in the
    // table too, but it is no fighter: it has a class of its own and never gets a faction.
    std::uint32_t fighters = 0;
    for (std::uint32_t k = 0; k < kActorSlots; k++) {
        const std::uint32_t slot = tableBase + k * 0x800u;
        if (!process().memory.isCommitted(slot, 0x280u)) break;
        std::uint32_t faction = 0;
        if (tox2Read32(base, slot) != vtable) continue;
        if (!readWord(base, slot + 0x278u, faction) || faction == 0u) return false;
        ++fighters;
    }
    return fighters >= 3u;
}

constexpr std::uint32_t kActorFields[] = {0x14u, 0x29u, 0x30u, 0x34u, 0x44u, 0x48u, 0xe8u, 0xecu, 0xf0u,
                                           0x194u, 0x198u, 0x19cu, 0x1a0u, 0x260u, 0x278u, 0x350u, 0x358u,
                                           0x468u, 0x474u, 0x478u};
constexpr std::uint32_t kStatusFields[] = {0x08u, 0x10u, 0x14u, 0x18u, 0x30u, 0x6efcu};

// Radius, height and scale of a fighter's body. The game measures them before the battle's first frame, and they only
// show in the fight once somebody runs around that body, so a difference has to be found here.
std::array<std::uint32_t, 3> bodySize(const std::uint8_t* base, std::uint32_t slot) {
    std::array<std::uint32_t, 3> size{};
    std::uint32_t body = 0;
    if (readWord(base, slot + 0x2a0u, body) && body != 0u && process().memory.isCommitted(body, 0x58u)) {
        size[0] = tox2Read32(base, body + 0x50u);
        size[1] = tox2Read32(base, body + 0x54u);
    }
    readWord(base, slot + 0xe4u, size[2]);
    return size;
}

std::uint64_t hashActor(const std::uint8_t* base, std::uint32_t slot, std::uint32_t tableBase,
                        bool skipPtr = false, std::uint32_t* skipped = nullptr) {
    Hasher h;
    auto put = [&](std::uint32_t v) {
        if (skipPtr && v >= 0x30000000u && v <= 0x3fffffffu) {
            v = 0u;
            if (skipped != nullptr) (*skipped)++;
        }
        h.u32(v);
    };
    for (const std::uint32_t off : kActorFields) {
        std::uint32_t v = 0;
        if (!readWord(base, slot + off, v)) v = 0xdeadbeefu;
        if (off == 0x260u && v != 0u) {
            const std::uint32_t delta = v - tableBase;
            v = (v >= tableBase && delta % 0x800u == 0u && delta / 0x800u < 16u)
                        ? (0x80000000u | (delta / 0x800u))
                        : 0u;
        }
        put(v);
    }
    std::uint32_t status = 0;
    if (readWord(base, slot + 0x4cu, status) && status != 0u && process().memory.isCommitted(status, 0x6f00u)) {
        for (const std::uint32_t off : kStatusFields) {
            std::uint32_t v = 0;
            readWord(base, status + off, v);
            put(v);
        }
    } else {
        put(0u);
    }
    // Model world matrix and position node: animation/matrix output that the SPU jobs write.
    std::uint32_t model = 0, node = 0, pos = 0;
    bool hasNode = false, hasPos = false;
    if (readWord(base, slot + 0x50u, model) && process().memory.isCommitted(model, 0x40u)) {
        if (readWord(base, model + 0x34u, node) && process().memory.isCommitted(node, 0x9d0u)) {
            hasNode = true;
            for (std::uint32_t off = 0x260u; off < 0x2c0u; off += 4u) put(tox2Read32(base, node + off));
            const std::uint32_t p = tox2Read32(base, node + 0x9c4u);
            if (p != 0u && process().memory.isCommitted(p + 0x28u, 12u)) {
                pos = p;
                hasPos = true;
                for (std::uint32_t a = 0; a < 3u; a++) put(tox2Read32(base, pos + 0x28u + a * 4u));
            }
        }
    }
    if (!hasNode) put(0u);
    if (!hasPos) put(0u);
    for (const std::uint32_t value : bodySize(base, slot)) put(value);
    return h.h;
}


struct GlobalRngInfo {
    bool valid = false;
    std::uint32_t root = 0;
    std::uint32_t rng = 0;
    std::uint64_t hash = 0;
};

GlobalRngInfo hashGlobalRng(const std::uint8_t* base, bool skipPtr = false) {
    GlobalRngInfo out;
    std::uint32_t root = 0, rng1 = 0, rng2 = 0;
    // The game keeps the root pointer at 0x010c3b60 (main TOC - 0x2770): root + 0x271c is
    // the fn_9b47d8 MT state and root + 0x3ab0 is the fn_9b4458 MT state.
    if (readWord(base, 0x010c3b60u, root) && root != 0u && process().memory.isCommitted(root, 0x3ab8u)) {
        out.root = root;
        rng1 = tox2Read32(base, root + 0x271cu);
        rng2 = tox2Read32(base, root + 0x3ab0u);
    }
    static bool probed = false;
    if (!probed) {
        probed = true;
        const std::uint32_t v = tox2Read32(base, 0x010d3b00u);
        std::uint32_t devA = 0, devB = 0;
        readWord(base, 0x010c2fc8u, devA);
        readWord(base, 0x010d2f68u, devB);
        logInfo("GLOBAL RNG: base 0x10c3b60=0x{:x} old 0x10d3b00=0x{:x} state1=0x{:x} state2=0x{:x} devA 0x10c2fc8=0x{:x} devB 0x10d2f68=0x{:x}",
                root, v, rng1, rng2, devA, devB);
    }
    if (rng1 == 0u || rng2 == 0u || !process().memory.isCommitted(rng1, 0x1390u) ||
        !process().memory.isCommitted(rng2, 0x1390u)) {
        return out;
    }
    out.rng = rng1;
    Hasher h;
    auto put = [&](std::uint32_t v) {
        if (skipPtr && v >= 0x30000000u && v <= 0x3fffffffu) v = 0u;
        h.u32(v);
    };
    h.u32(0x4d54524eu);
    for (std::uint32_t off = 0; off < 0x1390u; off += 4u) put(tox2Read32(base, rng1 + off));
    h.u32(0x4d54524fu);
    for (std::uint32_t off = 0; off < 0x1390u; off += 4u) put(tox2Read32(base, rng2 + off));
    out.hash = h.h;
    out.valid = true;
    return out;
}

// The state of the whole fight, value by value. Guest addresses are left out of it: two PCs that show the same fight may
// have its objects in different places.
std::vector<FightValue> fightValues(const std::uint8_t* base, std::uint32_t tableBase) {
    using Part = FightValue::Part;
    std::vector<FightValue> values;
    values.reserve(512);
    std::uint8_t slot = 0;
    const auto put = [&values, &slot](Part part, std::uint32_t offset, std::uint32_t value) {
        if (value >= 0x30000000u && value <= 0x3fffffffu) value = 0u;
        values.push_back({.part = part, .slot = slot, .offset = static_cast<std::uint16_t>(offset), .value = value});
    };
    for (; slot < kActorSlots; ++slot) {
        const std::uint32_t actor = tableBase + slot * 0x800u;
        std::uint32_t kind = 0;
        readWord(base, actor, kind);
        put(Part::Fighter, 0u, kind);
        if (kind == 0u) continue;  // an empty slot keeps parts of who stood there last
        for (const std::uint32_t off : kActorFields) {
            std::uint32_t v = 0;
            readWord(base, actor + off, v);
            if (off == 0x260u && v != 0u) {  // the opponent, as a slot number
                const std::uint32_t delta = v - tableBase;
                const bool in_table = v >= tableBase && delta % 0x800u == 0u && delta / 0x800u < kActorSlots;
                v = in_table ? (0x80000000u | (delta / 0x800u)) : 0u;
            }
            put(Part::Fighter, off, v);
        }
        std::uint32_t status = 0;
        if (readWord(base, actor + 0x4cu, status) && status != 0u && process().memory.isCommitted(status, 0x6f00u)) {
            for (const std::uint32_t off : kStatusFields) put(Part::Status, off, tox2Read32(base, status + off));
        }
        // The model's matrix and place come from the animation, which the SPU works out.
        std::uint32_t model = 0, node = 0;
        if (readWord(base, actor + 0x50u, model) && process().memory.isCommitted(model, 0x40u) &&
            readWord(base, model + 0x34u, node) && process().memory.isCommitted(node, 0x9d0u)) {
            for (std::uint32_t off = 0x260u; off < 0x2c0u; off += 4u) put(Part::Matrix, off, tox2Read32(base, node + off));
            const std::uint32_t place = tox2Read32(base, node + 0x9c4u);
            if (place != 0u && process().memory.isCommitted(place + 0x28u, 12u)) {
                for (std::uint32_t off = 0x28u; off < 0x34u; off += 4u) put(Part::Place, off, tox2Read32(base, place + off));
            }
        }
        std::uint32_t off = 0;
        for (const std::uint32_t value : bodySize(base, actor)) put(Part::Body, 4u * off++, value);
    }
    slot = 0;
    const auto putLong = [&values](Part part, std::uint16_t offset, std::uint64_t value) {
        values.push_back({.part = part, .offset = offset, .value = static_cast<std::uint32_t>(value >> 32)});
        values.push_back({.part = part,
                          .offset = static_cast<std::uint16_t>(offset + 4u),
                          .value = static_cast<std::uint32_t>(value)});
    };
    constexpr bool kSkipPointers = true;
    const GlobalRngInfo rng = hashGlobalRng(base, kSkipPointers);
    putLong(Part::Random, 0u, rng.valid ? rng.hash : 0u);
    const GlobalStateInfo globals = hashGlobals(base, tableBase, kSkipPointers);
    putLong(Part::Globals, 0u, globals.ha);
    putLong(Part::Globals, 0x10u, globals.hb);
    putLong(Part::Globals, 0x20u, globals.hc);
    return values;
}

FightFrame fightFrame(const State& s, const std::uint8_t* base) {
    FightFrame frame{.number = s.frame, .draws = g_draws_last_frame, .values = fightValues(base, s.tableBase)};
    Hasher all;
    for (const FightValue& value : frame.values) all.u32(value.value);
    frame.hash = all.h;
    return frame;
}

std::string actorDetail(const std::uint8_t* base, std::uint32_t slot) {
    std::string out;
    for (const std::uint32_t off : kActorFields) {
        std::uint32_t v = 0;
        readWord(base, slot + off, v);
        out += std::format(" {:x}={:08x}", off, v);
    }
    std::uint32_t status = 0;
    readWord(base, slot + 0x4cu, status);
    out += std::format(" 4c={:08x}", status);
    if (status != 0u && process().memory.isCommitted(status, 0x6f00u)) {
        for (const std::uint32_t off : kStatusFields) {
            std::uint32_t v = 0;
            readWord(base, status + off, v);
            out += std::format(" st{:x}={:08x}", off, v);
        }
    }
    // Step35 detail: DESYNC CHECK words not in kActorFields, plus the model node matrix hash
    // and the position triple that hashActor also covers.
    for (const std::uint32_t off : {0x100u, 0x104u, 0x108u, 0x10cu}) {
        std::uint32_t v = 0;
        readWord(base, slot + off, v);
        out += std::format(" {:x}={:08x}", off, v);
    }
    std::uint32_t model = 0, node = 0;
    if (readWord(base, slot + 0x50u, model) && process().memory.isCommitted(model, 0x40u) &&
        readWord(base, model + 0x34u, node) && process().memory.isCommitted(node, 0x9d0u)) {
        Hasher nh;
        for (std::uint32_t off = 0x260u; off < 0x2c0u; off += 4u) nh.u32(tox2Read32(base, node + off));
        out += std::format(" m={:016x}", nh.h);
        const std::uint32_t p = tox2Read32(base, node + 0x9c4u);
        if (p != 0u && process().memory.isCommitted(p + 0x28u, 12u)) {
            out += std::format(" p={:08x},{:08x},{:08x}", tox2Read32(base, p + 0x28u),
                               tox2Read32(base, p + 0x2cu), tox2Read32(base, p + 0x30u));
        }
    } else {
        out += " m=0";
    }
    const std::array<std::uint32_t, 3> body = bodySize(base, slot);
    out += std::format(" body={:08x},{:08x},{:08x}", body[0], body[1], body[2]);
    return out;
}

std::uint64_t hashRng(const std::uint8_t* base, std::uint32_t r13, const RngThread& t, std::string* detail,
                      bool skipPtr = false) {
    Hasher h;
    auto put = [&](std::uint32_t v) {
        if (skipPtr && v >= 0x30000000u && v <= 0x3fffffffu) v = 0u;
        h.u32(v);
    };
    h.u32(r13);
    h.u64(t.callsA);
    h.u64(t.callsB);
    h.u64(t.callsC);
    const std::uint32_t seedAddr = r13 - 0x7000u;
    if (r13 >= 0x7000u && process().memory.isCommitted(seedAddr, 0x100u)) {
        const std::uint32_t seed = tox2Read32(base, seedAddr);
        const std::uint32_t init = tox2Read32(base, r13 - 0x6ff8u);
        const std::uint32_t last = tox2Read32(base, r13 - 0x6ff4u);
        put(seed);
        put(init);
        put(last);
        for (std::uint32_t i = 0; i < 32u; i++) put(tox2Read32(base, r13 - 0x6ff0u + i * 4u));
        if (detail != nullptr) {
            *detail = std::format("r13=0x{:08x} seed=0x{:08x} init=0x{:08x} last=0x{:08x} table0=0x{:08x} callsA={} callsB={} callsC={}",
                                  r13, seed, init, last, tox2Read32(base, r13 - 0x6ff0u), t.callsA, t.callsB, t.callsC);
        }
    } else {
        h.u32(0u);
        if (detail != nullptr) {
            *detail = std::format("r13=0x{:08x} uncommitted callsA={} callsB={} callsC={}", r13, t.callsA, t.callsB, t.callsC);
        }
    }
    return h.h;
}

}  // namespace

// TOX2_TRACE_TIME: one WAIT line per thread that touched a wait site since the last slot-0 boundary.
// A frame number F here means the wait calls made between slot-0 boundary F and F+1 (the same interval
// that state-hash detail lines label frame F+1).
void emitWaitFrame(State& s, std::uint64_t f) {
    struct Row {
        std::uint64_t mftb[5]{};
        std::uint64_t usleep = 0;
    };
    static const std::uint32_t sites[5] = {0x00899df4u, 0x00899c98u, 0x0080de50u, 0x0080debcu, 0x0080dec8u};
    std::map<std::uint32_t, Row> rows;
    for (const auto& kv : s.waitTally) {
        const std::uint32_t src = std::get<0>(kv.first);
        const std::uint32_t lr = std::get<1>(kv.first);
        const std::uint32_t r13 = std::get<2>(kv.first);
        if (src == 0u) {
            for (int i = 0; i < 5; i++) {
                if (lr == sites[i]) rows[r13].mftb[i] += kv.second;
            }
        } else if (src == 3u && lr == 0x008071c4u) {
            rows[r13].usleep += kv.second;
        }
    }
    for (const auto& kv : rows) {
        const Row& r = kv.second;
        const std::uint64_t any = r.mftb[0] + r.mftb[1] + r.mftb[2] + r.mftb[3] + r.mftb[4] + r.usleep;
        if (any == 0u) continue;
        logInfo("WAIT frame {} r13=0x{:08x} mftb 899df4={} 899c98={} 80de50={} 80debc={} 80dec8={} usleep8071c4={}", f,
                kv.first, r.mftb[0], r.mftb[1], r.mftb[2], r.mftb[3], r.mftb[4], r.usleep);
    }
    s.waitTally.clear();
}

static std::uint32_t loadBe32Raw(const uint8_t* base, std::uint32_t ea);
static std::uint32_t resolveStep16X(const uint8_t* base);
static void step17ProbeLoad(State& s, const uint8_t* base, uint32_t site, uint32_t lr);

// Step22: last VM handler op entered on this thread (before battle, ticks <= 37).
struct Step22Cur {
    std::uint32_t vm = 0;
    std::uint32_t fn = 0;
    std::uint32_t lr = 0;
    std::uint32_t base = 0;
    std::uint32_t ip = 0;
    std::uint32_t tick = 0;
    std::uint8_t b[4]{};
};
thread_local Step22Cur g_step22Cur;

// Step21: record the VM script state at each VM instruction-handler entry before battle.
static void step21Capture(State& s, const uint8_t* base, Tox2PpuContext* ctx, std::uint32_t fn) {
    if (!s.enabled || !s.traceTime || s.battleStarted || s.tableBase == 0u) return;
    if (s.wxPreTicks > 37u) return;
    if (s.step21Ops.size() >= 400000u) return;
    const std::uint32_t vm = static_cast<std::uint32_t>(ctx->gpr[3]);
    if (vm == 0u || !process().memory.isCommitted(vm, 0x100u)) return;
    Step21Op o;
    o.tick = static_cast<std::uint32_t>(s.wxPreTicks);
    o.seq = ++s.step21Seq;
    o.fn = fn;
    o.vm = vm;
    o.lr = static_cast<std::uint32_t>(ctx->lr);
    o.base = tox2Read32(base, vm + 4u);
    o.ip = tox2Read32(base, vm + 0x14u);
    o.sp = tox2Read32(base, vm + 0x24u);
    o.ret = tox2Read32(base, vm + 0x38u);
    o.wait = tox2Read32(base, vm + 0xf0u);
    o.desc = tox2Read32(base, vm + 0x78u);
    if (o.ip != 0u && process().memory.isCommitted(o.ip, 12u)) {
        for (int i = 0; i < 12; i++) o.bytes[i] = tox2Read8(base, o.ip + static_cast<std::uint32_t>(i));
    }
    if (o.sp != 0u && process().memory.isCommitted(o.sp, 64u)) {
        o.slotOk = 1u;
        for (int i = 0; i < 8; i++) {
            o.slots[i] = (static_cast<std::uint64_t>(tox2Read32(base, o.sp + 8u * static_cast<std::uint32_t>(i))) << 32) |
                         tox2Read32(base, o.sp + 8u * static_cast<std::uint32_t>(i) + 4u);
        }
    }
    s.step21Ops.push_back(o);
    g_step22Cur.vm = vm;
    g_step22Cur.fn = fn;
    g_step22Cur.lr = o.lr;
    g_step22Cur.base = o.base;
    g_step22Cur.ip = o.ip;
    for (int i = 0; i < 4; i++) g_step22Cur.b[i] = o.bytes[i];
    g_step22Cur.tick = o.tick;
}

// ---- Step57 (TOX2_TRACE_S57): Option 1 + Option 2 combined pre-battle probe (S57 v2) ------------
// Pre-battle only (TOX2_STATE_HASH on + TOX2_TRACE_S57 nonzero). Trace only, no pin/fix. Streams:
//   S57W  placement window arm (fn_000d5d00 / fn_000d4120 entry) and disarm (first fn_00092280 entry)
//   S57P  scalar write with a start-position lattice float word (placement window only)
//   S57V  same value filter for 16-byte vector stores (placement window only)
//   S57D  one line per fn_000d4120 call (r3..r8, sp, lr)
//   S57K  one line per pre-battle tick (slot 0 fn_00092280 entry): timeline, flip, waits, wv, stack-VM words
//   S57C  command build (fn_003f4110, r27 in the stack VM range) and dispatch (fn_000b9334, r3 in that
//         range) with the command words c0..c3 and the VM words; ev F and ev D have separate counters/caps
//   S57R  global RNG draws (fn_9b47d8) with the call args a3/a4 and the result; at lr 000d4aec also the
//         candidate list [sp+0x94]/[sp+0x98] and count = (end - begin) >> 2
constexpr std::uint32_t kS57MainR13 = 0x01217060u;
constexpr std::uint32_t kS57StackVmLo = 0xd0000000u;
constexpr std::uint32_t kS57StackVmHi = 0xd0020000u;
constexpr std::uint64_t kS57PCap = 400000ull;
constexpr std::uint64_t kS57FEvCap = 50000ull;
constexpr std::uint64_t kS57DevCap = 50000ull;
constexpr std::uint64_t kS57KCap = 2000ull;
constexpr std::uint64_t kS57RCap = 200000ull;
constexpr std::uint64_t kS57XCap = 20000ull;
std::atomic<std::uint64_t> g_s57PCnt{0};
std::atomic<std::uint64_t> g_s57VCnt{0};
std::atomic<std::uint64_t> g_s57KSeq{0};
std::atomic<std::uint64_t> g_s57FSeq{0};
std::atomic<std::uint64_t> g_s57DSeq{0};
std::atomic<std::uint64_t> g_s57XSeq{0};
std::atomic<std::uint64_t> g_s57RSeq{0};
std::atomic<std::uint64_t> g_s57Flip{0};
std::atomic<std::uint32_t> g_s57ArmOn{0};
std::atomic<std::uint32_t> g_s57Vm[4];
thread_local bool g_s57RngOn = false;
thread_local std::uint64_t g_s57RngSeq = 0;
thread_local std::uint32_t g_s57RngLr = 0;
thread_local std::uint32_t g_s57RngR13 = 0;
thread_local std::uint32_t g_s57RngTick = 0;
thread_local std::uint32_t g_s57RngA3 = 0;
thread_local std::uint32_t g_s57RngA4 = 0;
thread_local std::uint32_t g_s57RngB94 = 0;
thread_local std::uint32_t g_s57RngB98 = 0;
thread_local std::uint32_t g_s57RngListN = 0;
thread_local std::uint32_t g_s57RngList[16];

std::uint32_t s57Raw32(const std::uint8_t* base, std::uint32_t ea) {
    if (base == nullptr || !process().memory.isCommitted(ea, 4u)) return 0u;
    return (static_cast<std::uint32_t>(base[ea]) << 24) | (static_cast<std::uint32_t>(base[ea + 1u]) << 16) |
           (static_cast<std::uint32_t>(base[ea + 2u]) << 8) | static_cast<std::uint32_t>(base[ea + 3u]);
}

bool s57WordFloat(std::uint32_t word, float* out) {
    static const float kCand[] = {162.5f, -162.5f, 227.5f, -227.5f, 292.5f, -292.5f, 357.5f, -357.5f,
                                  -422.5f, -487.5f, -552.5f, -617.5f, -325.0f, 325.0f, 422.5f, 487.5f, 552.5f,
                                  617.5f};
    float f = 0.0f;
    std::memcpy(&f, &word, 4u);
    *out = f;
    if (!(f > -1000.0f && f < 1000.0f)) return false;
    for (const float c : kCand) {
        const float d = f - c;
        if (d > -0.02f && d < 0.02f) return true;
    }
    return false;
}

void s57Hit(const std::uint8_t* base, char tag, std::uint32_t size, std::uint32_t ea, std::uint32_t off,
            std::uint32_t word, float f) {
    std::atomic<std::uint64_t>& cnt = tag == 'V' ? g_s57VCnt : g_s57PCnt;
    const std::uint64_t n = cnt.fetch_add(1u, std::memory_order_relaxed) + 1u;
    if (n > kS57PCap) return;
    State& s = state();
    std::uint32_t fn = 0, lr = 0, r13 = 0, sp = 0, th = 0;
    if (tox2CurCtx != nullptr) {
        fn = static_cast<std::uint32_t>(tox2CurCtx->trace[(tox2CurCtx->trace_pos - 1u) & (kTox2TraceSize - 1u)]);
        lr = static_cast<std::uint32_t>(tox2CurCtx->lr);
        r13 = static_cast<std::uint32_t>(tox2CurCtx->gpr[13]);
        sp = static_cast<std::uint32_t>(tox2CurCtx->gpr[1]);
    }
    if (GuestThread* ct = currentThread()) th = ct->id();
    const std::uint32_t oldw = tag == 'P' ? s57Raw32(base, ea + off) : 0u;
    logInfo("S57{} n {} tick {} sz {} ea {:08x} woff {} word {:08x} f {:.4f} fn {:08x} lr {:08x} r13 {:08x} th {:08x} sp {:08x} old {:08x}",
            tag, n, static_cast<std::uint32_t>(s.wxPreTicks), size, ea, off, word, static_cast<double>(f), fn, lr, r13,
            th, sp, oldw);
}

void s57Write(const std::uint8_t* base, std::uint32_t size, std::uint32_t ea, std::uint64_t value) {
    if (tox2S57WriteOn == 0u || base == nullptr) return;
    State& s = state();
    if (!s.enabled || s.battleStarted) return;
    if (g_s57PCnt.load(std::memory_order_relaxed) >= kS57PCap) return;
    for (std::uint32_t off = 0u; off + 4u <= size; off += 4u) {
        const std::uint32_t word = size >= 8u ? static_cast<std::uint32_t>(value >> (8u * (size - 4u - off)))
                                              : static_cast<std::uint32_t>(value);
        float f = 0.0f;
        if (s57WordFloat(word, &f)) s57Hit(base, 'P', size, ea, off, word, f);
    }
}

void s57Vec(const std::uint8_t* base, std::uint32_t ea) {
    if (tox2S57WriteOn == 0u || base == nullptr) return;
    State& s = state();
    if (!s.enabled || s.battleStarted) return;
    if (g_s57VCnt.load(std::memory_order_relaxed) >= kS57PCap) return;
    for (std::uint32_t off = 0u; off < 16u; off += 4u) {
        const std::uint32_t word = s57Raw32(base, ea + off);
        float f = 0.0f;
        if (s57WordFloat(word, &f)) s57Hit(base, 'V', 16u, ea, off, word, f);
    }
}

std::string s57VmText(const std::uint8_t* base, std::uint32_t vm) {
    if (vm == 0u) return {};
    std::string out = std::format("vm {:08x} base {:08x} ip {:08x} sp {:08x} ret {:08x} wait {:08x} w", vm,
                                  s57Raw32(base, vm + 4u), s57Raw32(base, vm + 0x14u), s57Raw32(base, vm + 0x24u),
                                  s57Raw32(base, vm + 0x38u), s57Raw32(base, vm + 0xf0u));
    for (std::uint32_t off = 0u; off < 0x50u; off += 4u) out += std::format(" {:08x}", s57Raw32(base, vm + off));
    out += std::format(" | f0 {:08x} f4 {:08x} f8 {:08x} fc {:08x}", s57Raw32(base, vm + 0xf0u),
                       s57Raw32(base, vm + 0xf4u), s57Raw32(base, vm + 0xf8u), s57Raw32(base, vm + 0xfcu));
    return out;
}

void s57ReadyTick(const std::uint8_t* base, std::uint32_t tick);

void s57Tick(State& s, Tox2PpuContext* ctx, const std::uint8_t* base) {
    if (s.s57ReadyTrace) s57ReadyTick(base, static_cast<std::uint32_t>(s.wxPreTicks));
    if (g_s57KSeq.load(std::memory_order_relaxed) >= kS57KCap) return;
    const std::uint64_t n = g_s57KSeq.fetch_add(1u, std::memory_order_relaxed) + 1u;
    std::string waits;
    for (const auto& kv : s.fixedWaitReads) waits += std::format(" {:08x}:{}", kv.first, kv.second);
    const auto it = s.fixedWaitReads.find(kS57MainR13);
    const std::uint64_t wn = it != s.fixedWaitReads.end() ? it->second : 0ull;
    const std::uint64_t wv = s.timelineFrame * (kTimebaseFrequency / 60u) + wn * kFixedStepMftbTicks;
    std::string vms;
    for (int i = 0; i < 4; i++) {
        const std::uint32_t v = g_s57Vm[i].load(std::memory_order_relaxed);
        if (v == 0u) continue;
        const std::string t = s57VmText(base, v);
        if (!t.empty()) vms += " " + t;
    }
    logInfo("S57K n {} tick {} timeline {} flip {} r13 {:08x} waits{} wv {:016x}{}", n,
            static_cast<std::uint32_t>(s.wxPreTicks), s.timelineFrame, g_s57Flip.load(std::memory_order_relaxed),
            ctx != nullptr ? static_cast<std::uint32_t>(ctx->gpr[13]) : 0u, waits, wv, vms);
}

// Step62 (TOX2_TRACE_S57_READY): pre-battle trace of the fn_006e0468 ready-entry loop.
//   S57T  fn_007cdfe4 poll (lr inside fn_006e0468): e = r3 - 8, o owner object, b [e+0x6e], c [e+0xc]
//   S57Y  fn_006dcc64 call with lr 006e12bc: e = r4 - 0x1c, o owner object, b [e+0x6e], c [e+0xc]
//   S57H  first tick each tracked e is seen with [e+0xc] != 0 (src poll/call/tick); this is a first-seen
//         tick: on the poll/call itself, or at the next once-per-tick sweep (at most one tick late)
constexpr std::uint64_t kS57ReadyCap = 200000ull;
std::atomic<std::uint64_t> g_s57ReadySeq{0};
std::mutex g_s57ReadyMutex;
struct S57ReadyEnt {
    std::uint32_t e = 0;
    std::uint32_t o = 0;
    std::uint32_t b = 0;
    bool nonzeroSeen = false;
};
std::vector<S57ReadyEnt> g_s57ReadyEnts;

// Owner object o of entry e: walk the global object list (head [G2+0x48], sentinel [0x010c0ddc], o = node - 8,
// entry list head and sentinel at o+0x1658, next at e+0). Returns 0 when not found or not committed.
std::uint32_t s57FindOwner(const std::uint8_t* base, std::uint32_t e) {
    const std::uint32_t g2 = s57Raw32(base, 0x010c0dd8u);
    if (g2 == 0u) return 0u;
    std::uint32_t node = s57Raw32(base, g2 + 0x48u);
    const std::uint32_t sentinel = s57Raw32(base, 0x010c0ddcu);
    for (int i = 0; i < 256 && node != 0u && node != sentinel; i++) {
        const std::uint32_t o = node - 8u;
        const std::uint32_t end = o + 0x1658u;
        std::uint32_t en = s57Raw32(base, end);
        for (int j = 0; j < 1024 && en != 0u && en != end; j++) {
            if (en == e) return o;
            en = s57Raw32(base, en);
        }
        node = s57Raw32(base, node);
    }
    return 0u;
}

// Mark e as tracked, record the first time [e+0xc] is seen nonzero, and return true when this is that time.
bool s57ReadyObserve(std::uint32_t e, std::uint32_t o, std::uint32_t b, std::uint32_t c) {
    const std::lock_guard<std::mutex> lock(g_s57ReadyMutex);
    S57ReadyEnt* ent = nullptr;
    for (auto& x : g_s57ReadyEnts) {
        if (x.e == e) {
            ent = &x;
            break;
        }
    }
    if (ent == nullptr) {
        g_s57ReadyEnts.push_back(S57ReadyEnt{});
        ent = &g_s57ReadyEnts.back();
        ent->e = e;
    }
    if (ent->o == 0u && o != 0u) ent->o = o;
    ent->b = b;
    if (ent->nonzeroSeen || c == 0u) return false;
    ent->nonzeroSeen = true;
    return true;
}

void s57ReadyTick(const std::uint8_t* base, std::uint32_t tick) {
    if (g_s57ReadySeq.load(std::memory_order_relaxed) >= kS57ReadyCap) return;
    std::vector<std::uint32_t> es;
    {
        const std::lock_guard<std::mutex> lock(g_s57ReadyMutex);
        es.reserve(g_s57ReadyEnts.size());
        for (const auto& x : g_s57ReadyEnts) {
            if (!x.nonzeroSeen) es.push_back(x.e);
        }
    }
    for (const std::uint32_t e : es) {
        const std::uint32_t c = s57Raw32(base, e + 0xcu);
        if (c == 0u) continue;
        const std::uint32_t b = (s57Raw32(base, e + 0x6eu) >> 24) & 0xffu;
        std::uint32_t o = 0;
        {
            const std::lock_guard<std::mutex> lock(g_s57ReadyMutex);
            for (const auto& x : g_s57ReadyEnts) {
                if (x.e == e) {
                    o = x.o;
                    break;
                }
            }
        }
        if (s57ReadyObserve(e, 0u, b, c) && g_s57ReadySeq.fetch_add(1u, std::memory_order_relaxed) < kS57ReadyCap)
            logInfo("S57H tick {} e {:08x} o {:08x} c {:08x} b {:02x} src tick first nonzero", tick, e, o, c, b);
    }
}

// One poll (fn_007cdfe4, isCall false: S57T) or one call (fn_006dcc64 lr 006e12bc, isCall true: S57Y).
void s57ReadyEvent(const std::uint8_t* base, std::uint32_t e, std::uint32_t tick, std::uint32_t lr, bool isCall) {
    if (e == 0u) return;
    const std::uint64_t n = g_s57ReadySeq.fetch_add(1u, std::memory_order_relaxed) + 1u;
    if (n > kS57ReadyCap) return;
    const std::uint32_t o = s57FindOwner(base, e);
    const std::uint32_t b = (s57Raw32(base, e + 0x6eu) >> 24) & 0xffu;
    const std::uint32_t c = s57Raw32(base, e + 0xcu);
    if (isCall)
        logInfo("S57Y tick {} e {:08x} o {:08x} b {:02x} c {:08x} lr {:08x}", tick, e, o, b, c, lr);
    else
        logInfo("S57T tick {} e {:08x} o {:08x} b {:02x} c {:08x} res {} lr {:08x}", tick, e, o, b, c, c != 0u ? 1 : 0, lr);
    if (s57ReadyObserve(e, o, b, c))
        logInfo("S57H tick {} e {:08x} o {:08x} c {:08x} b {:02x} src {} first nonzero", tick, e, o, c, b, isCall ? "call" : "poll");
}

void s57NoteVm(std::uint32_t vm) {
    if (vm < kS57StackVmLo || vm >= kS57StackVmHi) return;
    for (int i = 0; i < 4; i++) {
        const std::uint32_t v = g_s57Vm[i].load(std::memory_order_relaxed);
        if (v == vm) return;
        if (v == 0u) {
            std::uint32_t zero = 0u;
            if (g_s57Vm[i].compare_exchange_strong(zero, vm)) return;
            if (g_s57Vm[i].load(std::memory_order_relaxed) == vm) return;
        }
    }
}

static std::uint64_t splitmix64(std::uint64_t x);
void s57PinMtStates(std::uint8_t* base, const char* where);

// Step64 (TOX2_TRACE_S64): pre-battle trace of the two fn_00c29614 walk sources.
//   S64P  fn_007d2584 queue pop that reaches the walk (fn_00c29614 lr 007d2740): tick, node (pop base = r3),
//         key = [node+0x60], R (= r3 of fn_00c29614), mgr = [0x010c32fc], mgr+0x14 after the pop, lr, th.
//         Pops that are retired to the mgr+0x404 list do not call fn_00c29614 and are not logged.
//   S64R  fn_007e22fc request walk (fn_00c29614 lr 007e2820 or 007e3274): tick, R (= r3), st = [R+8] at the
//         walk entry, h = r24 (fn_007e22fc param 1), lr, th.
constexpr std::uint64_t kS64Cap = 50000ull;
std::atomic<std::uint64_t> g_s64Seq{0};

void s64Event(Tox2PpuContext* ctx, const std::uint8_t* base, std::uint32_t tick) {
    const std::uint32_t lr = static_cast<std::uint32_t>(ctx->lr);
    const bool pop = lr == 0x007d2740u;
    const bool req = lr == 0x007e2820u || lr == 0x007e3274u;
    if (!pop && !req) return;
    if (g_s64Seq.load(std::memory_order_relaxed) >= kS64Cap) return;
    const std::uint64_t n = g_s64Seq.fetch_add(1u, std::memory_order_relaxed) + 1u;
    if (n > kS64Cap) return;
    std::uint32_t th = 0;
    if (GuestThread* ct = currentThread()) th = ct->id();
    const std::uint32_t r = static_cast<std::uint32_t>(ctx->gpr[3]);
    if (pop) {
        const std::uint32_t key = s57Raw32(base, r + 0x60u);
        const std::uint32_t mgr = s57Raw32(base, 0x010c32fcu);
        const std::uint32_t m14 = s57Raw32(base, mgr + 0x14u);
        logInfo("S64P n {} tick {} node {:08x} key {:08x} R {:08x} mgr {:08x} m14 {} lr {:08x} th {:08x}", n, tick, r,
                key, r, mgr, m14, lr, th);
    } else {
        const std::uint32_t st = s57Raw32(base, r + 8u);
        const std::uint32_t h = static_cast<std::uint32_t>(ctx->gpr[24]);
        logInfo("S64R n {} tick {} R {:08x} st {:08x} h {:08x} lr {:08x} th {:08x}", n, tick, r, st, h, lr, th);
    }
}

// Step65 (TOX2_DRAIN_GATE): pre-battle drain gate around fn_007d2584 (the only caller is fn_007e60c0 at lr 007e6128;
// fn_007d5468 follows at lr 007e612c, both under the mgr+0x328 lock taken in fn_007e60c0).
//   Boundary: in stateHashActorHook at each slot-0 entry pre-battle (the wxPreTicks++ boundary) the queue list
//   at mgr+0x18 (mgr = [0x010c32fc]) is snapshotted. Those nodes were queued before this boundary and are the
//   active batch for this tick; S65B logs the batch size and FNV-1a 64 hash of its sorted keys [node+0x60].
//   Gate: at the fn_007d2584 entry hook the guest queue is cut down to the active nodes that are still queued,
//   linked in ascending key order; every other queued node (queued after the boundary) is detached and kept in
//   host memory. mgr+0x14 is set to the number of linked nodes. fn_007d2584 then pops (and walks or retires to
//   mgr+0x404) only the active batch, in key order.
//   Restore: at the fn_007d5468 entry hook the detached nodes are appended to the queue again, in their old order,
//   and mgr+0x14 is increased by their count. Nodes of the batch that were popped are dropped from the eligible
//   set, so a reused node address cannot join the batch by accident.
struct DrainGateState {
    std::mutex mutex;
    std::unordered_set<std::uint32_t> eligible;
    std::vector<std::uint32_t> active;
    std::vector<std::uint32_t> held;
    bool heldActive = false;
    // Armed by the first slot-0 boundary snapshot. Before it (tick 0) the guest boot/load drain depends on
    // popping nodes that are pushed inside the same drain loop, so the gate stays open until the first boundary.
    bool armed = false;
};

DrainGateState g_drainGate;

bool s65NodeOk(const std::uint8_t* base, std::uint32_t node) {
    return node >= 0x10000u && node < 0xffff0000u && (node & 3u) == 0u && process().memory.isCommitted(node, 0x64u);
}

std::vector<std::uint32_t> s65ReadQueue(const std::uint8_t* base, std::uint32_t mgr) {
    std::vector<std::uint32_t> nodes;
    const std::uint32_t sentinel = mgr + 0x18u;
    std::uint32_t link = s57Raw32(base, sentinel);
    std::unordered_set<std::uint32_t> seen;
    for (std::uint32_t i = 0u; i < 300000u && link != 0u && link != sentinel; i++) {
        if (link < 0x40u || (link & 3u) != 0u) break;
        const std::uint32_t node = link - 0x40u;
        if (!s65NodeOk(base, node)) break;
        if (!seen.insert(node).second) break;
        nodes.push_back(node);
        link = s57Raw32(base, link);
    }
    return nodes;
}

void s65LogBoundary(const std::uint8_t* base, std::uint32_t tick) {
    State& s = state();
    if (!s.enabled || !s.drainGate || s.waveGate || s.battleStarted) return;
    std::lock_guard<std::mutex> lock(g_drainGate.mutex);
    if (g_drainGate.heldActive) return;
    const std::uint32_t mgr = s57Raw32(base, 0x010c32fcu);
    std::vector<std::uint32_t> nodes;
    if (mgr != 0u) nodes = s65ReadQueue(base, mgr);
    std::vector<std::uint32_t> keys;
    keys.reserve(nodes.size());
    for (std::uint32_t n : nodes) keys.push_back(s57Raw32(base, n + 0x60u));
    std::sort(keys.begin(), keys.end());
    const std::size_t raw = keys.size();
    const std::size_t uniq = static_cast<std::size_t>(std::unique(keys.begin(), keys.end()) - keys.begin());
    std::uint64_t hash = 0xcbf29ce484222325ull;
    for (std::size_t i = 0u; i < uniq; i++) {
        const std::uint32_t k = keys[i];
        hash = (hash ^ ((k >> 24) & 0xffu)) * 1099511628211ull;
        hash = (hash ^ ((k >> 16) & 0xffu)) * 1099511628211ull;
        hash = (hash ^ ((k >> 8) & 0xffu)) * 1099511628211ull;
        hash = (hash ^ (k & 0xffu)) * 1099511628211ull;
    }
    g_drainGate.eligible.clear();
    g_drainGate.eligible.reserve(nodes.size() * 2u + 1u);
    for (std::uint32_t n : nodes) g_drainGate.eligible.insert(n);
    g_drainGate.armed = true;
    const std::uint32_t first = uniq != 0u ? keys.front() : 0u;
    const std::uint32_t last = uniq != 0u ? keys.back() : 0u;
    logInfo("S65B tick {} n {} uniq {} hash {:016x} first {:08x} last {:08x}", tick, raw, uniq, hash, first, last);
}

// Step66 (TOX2_WAVE_GATE): pre-battle wave drain around fn_007d2584.
//   Wave: at the fn_007d2584 entry hook, when no load is in flight (TOX2_WAVE_IDLE mask over loader counters:
//   L0 head mgr+4, wait list head mgr+0x3b4, active tree count mgr+0x390, pending tree count mgr+0x3ec,
//   sequence tree count mgr+0x3d8, retire list count mgr+0x400, host-tracked live requests with [R+8]==0), the
//   whole done queue (mgr+0x18) is linked in ascending key [node+0x60] order so fn_007d2584 pops it in that
//   order. S66B logs wave number, queue size, ready count, unique key count and FNV-1a 64 hash of sorted keys.
//   Hold: when a load is in flight, the queue is cut to one blocker node (first node fn_007d2584 skips while
//   its byte [node+0x121] is 0, kept 0 for that call); all other queued nodes are detached and kept in host
//   memory, so fn_007d2584 returns without a pop and the guest pump loop keeps waiting. At the fn_007d5468
//   entry hook (next in fn_007e60c0) the blocker byte is restored and the detached nodes are appended again.
//   Probe: S66W lines (TOX2_WAVE_PROBE=0 to silence) log the counters at each fn_007d2584 entry.
//   TOX2_WAVE_GATE=2 probes only (no hold, no sort).
struct WaveGateState {
    std::vector<std::uint32_t> held;
    std::atomic<bool> heldActive = false;
    std::uint32_t blocker = 0;
    std::uint32_t blockerWord = 0;
    std::uint64_t wave = 0;
    std::uint64_t calls = 0;
    std::unordered_set<std::uint32_t> live;
};

WaveGateState g_wave;

// The loader counts as idle with nothing in its first queue, its wait list and its retire list.
constexpr std::uint32_t kNetplayIdleMask = 0x23u;

bool s66RetireReady(const std::uint8_t* base, std::uint32_t node) {
    const std::uint32_t owner = s57Raw32(base, node + 0x18u);
    const std::uint32_t w120 = s57Raw32(base, node + 0x120u);
    const bool ownerEmpty = owner == 0u || owner == node + 0x18u;
    return ownerEmpty && (w120 & 0x0000ff00u) == 0u;  // [node+0x122] == 0
}

void s66WalkEvent(Tox2PpuContext* ctx, const std::uint8_t* base) {
    if (ctx == nullptr || base == nullptr) return;
    const std::uint32_t lr = static_cast<std::uint32_t>(ctx->lr);
    if (lr != 0x007e2820u && lr != 0x007e3274u) return;
    const std::uint32_t r = static_cast<std::uint32_t>(ctx->gpr[3]);
    if (r < 0x10000u || (r & 3u) != 0u) return;
    std::lock_guard<std::mutex> lock(g_drainGate.mutex);
    if (s57Raw32(base, r + 8u) == 0u)
        g_wave.live.insert(r);
    else
        g_wave.live.erase(r);
}

void s66Restore(std::uint8_t* base, std::uint32_t mgr) {
    if (!g_wave.heldActive) return;
    g_wave.heldActive = false;
    if (g_wave.blocker != 0u) {
        const std::uint32_t cur = s57Raw32(base, g_wave.blocker + 0x120u);
        tox2Write32(base, g_wave.blocker + 0x120u, cur | g_wave.blockerWord);
        g_wave.blocker = 0u;
        g_wave.blockerWord = 0u;
    }
    if (g_wave.held.empty()) return;
    const std::uint32_t sentinel = mgr + 0x18u;
    const std::uint32_t header = s57Raw32(base, sentinel);
    std::uint32_t tail = sentinel;
    if (header == sentinel || header == 0u) {
        tox2Write32(base, sentinel, sentinel);
        tox2Write32(base, sentinel + 4u, sentinel);
    } else {
        std::uint32_t link = header;
        std::unordered_set<std::uint32_t> seen;
        for (std::uint32_t i = 0u; i < 300000u && link != 0u && link != sentinel; i++) {
            if (link < 0x40u || (link & 3u) != 0u) break;
            const std::uint32_t node = link - 0x40u;
            if (!s65NodeOk(base, node)) break;
            if (!seen.insert(node).second) break;
            tail = link;
            link = s57Raw32(base, link);
        }
    }
    std::uint32_t count = s57Raw32(base, mgr + 0x14u);
    for (std::uint32_t n : g_wave.held) {
        const std::uint32_t nl = n + 0x40u;
        tox2Write32(base, nl + 4u, tail);
        tox2Write32(base, tail, nl);
        tail = nl;
        count++;
    }
    tox2Write32(base, tail, sentinel);
    tox2Write32(base, sentinel + 4u, tail);
    tox2Write32(base, mgr + 0x14u, count);
    g_wave.held.clear();
}

void s66Hook(std::uint8_t* base, std::uint32_t addr) {
    State& s = state();
    std::lock_guard<std::mutex> lock(g_drainGate.mutex);
    const std::uint32_t mgr = s57Raw32(base, 0x010c32fcu);
    if (mgr == 0u) return;
    if (addr == 0x007d5468u) {
        s66Restore(base, mgr);
        return;
    }
    if (!s.harness || !s.waveGate || s.battleStarted) return;
    if (addr != 0x007d2584u) return;
    if (g_wave.heldActive) s66Restore(base, mgr);
    const std::vector<std::uint32_t> queued = s65ReadQueue(base, mgr);
    const std::uint32_t l0 = s57Raw32(base, mgr + 0x0u);
    const std::uint32_t l0h = s57Raw32(base, mgr + 0x4u);
    const std::uint32_t wl = s57Raw32(base, mgr + 0x3b0u);
    const std::uint32_t wlh = s57Raw32(base, mgr + 0x3b4u);
    const std::uint32_t t394 = s57Raw32(base, mgr + 0x390u);
    const std::uint32_t t3f0 = s57Raw32(base, mgr + 0x3ecu);
    const std::uint32_t t3dc = s57Raw32(base, mgr + 0x3d8u);
    const std::uint32_t ret = s57Raw32(base, mgr + 0x400u);
    const std::uint32_t q14 = s57Raw32(base, mgr + 0x14u);
    const std::uint32_t live = static_cast<std::uint32_t>(g_wave.live.size());
    const std::uint32_t mask = s.waveIdleMask;
    bool idle = true;
    if ((mask & 0x1u) != 0u) idle = idle && (l0h == 0u || l0h == mgr + 4u);
    if ((mask & 0x2u) != 0u) idle = idle && (wlh == 0u || wlh == mgr + 0x3b4u);
    if ((mask & 0x4u) != 0u) idle = idle && t394 == 0u;
    if ((mask & 0x8u) != 0u) idle = idle && t3f0 == 0u;
    if ((mask & 0x10u) != 0u) idle = idle && live == 0u;
    if ((mask & 0x20u) != 0u) idle = idle && ret == 0u;
    if ((mask & 0x40u) != 0u) idle = idle && t3dc == 0u;
    std::uint32_t ready = 0u;
    std::uint32_t blockerCand = 0u;
    for (std::uint32_t n : queued) {
        const bool rr = s66RetireReady(base, n);
        const bool f121 = (s57Raw32(base, n + 0x120u) & 0x00ff0000u) != 0u;
        if (rr || f121) ready++;
        if (blockerCand == 0u && !rr) blockerCand = n;
    }
    const std::uint64_t seq = ++g_wave.calls;
    if (s.enabled && s.waveProbeLog) {
        logInfo("S66W n {} tick {} q {} qh {} rdy {} l0 {} l0h {:08x} wl {} wlh {:08x} t394 {} t3f0 {} t3dc {} ret {} live {} idle {}",
                seq, static_cast<std::uint32_t>(s.wxPreTicks), queued.size(), q14, ready, l0, l0h, wl, wlh,
                t394, t3f0, t3dc, ret, live, idle ? 1 : 0);
    }
    if (s.waveProbeOnly || queued.empty() || ready == 0u) return;
    const std::uint32_t sentinel = mgr + 0x18u;
    if (!idle) {
        // Blocker: first queued node that fn_007d2584 skips (not retire-ready, byte [node+0x121] == 0).
        if (blockerCand == 0u) return;  // only retire-ready nodes: let fn_007d2584 retire them
        std::vector<std::uint32_t> held;
        held.reserve(queued.size());
        for (std::uint32_t n : queued) {
            if (n == blockerCand) continue;
            held.push_back(n);
        }
        const std::uint32_t w120 = s57Raw32(base, blockerCand + 0x120u);
        g_wave.blockerWord = w120 & 0x00ff0000u;
        if (g_wave.blockerWord != 0u) tox2Write32(base, blockerCand + 0x120u, w120 & ~0x00ff0000u);
        const std::uint32_t bl = blockerCand + 0x40u;
        tox2Write32(base, sentinel, bl);
        tox2Write32(base, sentinel + 4u, bl);
        tox2Write32(base, bl, sentinel);
        tox2Write32(base, bl + 4u, sentinel);
        tox2Write32(base, mgr + 0x14u, 1u);
        g_wave.blocker = blockerCand;
        g_wave.held = std::move(held);
        g_wave.heldActive = true;
        return;
    }
    std::vector<std::pair<std::uint32_t, std::uint32_t>> keyed;
    keyed.reserve(queued.size());
    for (std::uint32_t n : queued) keyed.emplace_back(s57Raw32(base, n + 0x60u), n);
    std::stable_sort(keyed.begin(), keyed.end(),
                     [](const std::pair<std::uint32_t, std::uint32_t>& a,
                        const std::pair<std::uint32_t, std::uint32_t>& b) { return a.first < b.first; });
    std::vector<std::uint32_t> keys;
    keys.reserve(keyed.size());
    for (const auto& kv : keyed) keys.push_back(kv.first);
    const std::size_t raw = keys.size();
    const std::size_t uniq = static_cast<std::size_t>(std::unique(keys.begin(), keys.end()) - keys.begin());
    std::uint64_t hash = 0xcbf29ce484222325ull;
    for (std::size_t i = 0u; i < uniq; i++) {
        const std::uint32_t k = keys[i];
        hash = (hash ^ ((k >> 24) & 0xffu)) * 1099511628211ull;
        hash = (hash ^ ((k >> 16) & 0xffu)) * 1099511628211ull;
        hash = (hash ^ ((k >> 8) & 0xffu)) * 1099511628211ull;
        hash = (hash ^ (k & 0xffu)) * 1099511628211ull;
    }
    std::uint32_t prev = sentinel;
    for (const auto& kv : keyed) {
        const std::uint32_t link = kv.second + 0x40u;
        tox2Write32(base, link + 4u, prev);
        tox2Write32(base, prev, link);
        prev = link;
    }
    tox2Write32(base, prev, sentinel);
    tox2Write32(base, sentinel + 4u, prev);
    tox2Write32(base, mgr + 0x14u, static_cast<std::uint32_t>(keyed.size()));
    ++g_wave.wave;
    if (s.enabled) logInfo("S66B wave {} tick {} n {} rdy {} uniq {} hash {:016x} first {:08x} last {:08x}", g_wave.wave,
            static_cast<std::uint32_t>(s.wxPreTicks), raw, ready, uniq, hash, uniq != 0u ? keys.front() : 0u,
            uniq != 0u ? keys.back() : 0u);
}

// What tox2LoadMoreFiles did.
struct FileWaits {
    std::uint32_t files = 0;
    std::uint32_t updates = 0;
    std::uint32_t steps = 0;
    double total_ms = 0;
    double longest_ms = 0;
    std::uint32_t given_up = 0;
};
FileWaits g_file_waits;        // while the last fight loaded
FileWaits g_fight_file_waits;  // for the files that were first needed during it

// How many files the game has asked for and not taken yet: those in its loader's queue, and one more while the
// loader's first list or its wait list hold any.
std::size_t missingFiles(const std::uint8_t* base) {
    std::lock_guard<std::mutex> lock(g_drainGate.mutex);
    const std::uint32_t mgr = s57Raw32(base, 0x010c32fcu);
    if (mgr == 0u) return 0;
    const auto any = [base](std::uint32_t list) {
        const std::uint32_t first = s57Raw32(base, list);
        return first != 0u && first != list;
    };
    return s65ReadQueue(base, mgr).size() + (any(mgr + 4u) || any(mgr + 0x3b4u) ? 1 : 0);
}

void drainGateHook(Tox2PpuContext* ctx, std::uint8_t* base, std::uint32_t addr) {
    (void)ctx;
    if (base == nullptr) return;
    State& s = state();
    if (g_wave.heldActive.load(std::memory_order_relaxed)) {
        s66Hook(base, addr);
        return;
    }
    if (!s.harness || s.battleStarted) return;
    if (s.waveGate) {
        s66Hook(base, addr);
        return;
    }
    if (!s.drainGate) return;
    std::lock_guard<std::mutex> lock(g_drainGate.mutex);
    if (!g_drainGate.armed) return;
    const std::uint32_t mgr = s57Raw32(base, 0x010c32fcu);
    if (mgr == 0u) return;
    const std::uint32_t sentinel = mgr + 0x18u;
    if (addr == 0x007d2584u) {
        if (g_drainGate.heldActive) return;
        const std::vector<std::uint32_t> queued = s65ReadQueue(base, mgr);
        if (queued.empty()) return;
        std::vector<std::pair<std::uint32_t, std::uint32_t>> keyed;
        std::vector<std::uint32_t> held;
        for (std::uint32_t n : queued) {
            if (g_drainGate.eligible.count(n) != 0u)
                keyed.emplace_back(s57Raw32(base, n + 0x60u), n);
            else
                held.push_back(n);
        }
        std::stable_sort(keyed.begin(), keyed.end(),
                         [](const std::pair<std::uint32_t, std::uint32_t>& a,
                            const std::pair<std::uint32_t, std::uint32_t>& b) { return a.first < b.first; });
        g_drainGate.active.clear();
        g_drainGate.active.reserve(keyed.size());
        for (const auto& kv : keyed) g_drainGate.active.push_back(kv.second);
        if (keyed.empty()) {
            tox2Write32(base, sentinel, sentinel);
            tox2Write32(base, sentinel + 4u, sentinel);
            tox2Write32(base, mgr + 0x14u, 0u);
        } else {
            std::uint32_t prev = sentinel;
            for (const auto& kv : keyed) {
                const std::uint32_t link = kv.second + 0x40u;
                tox2Write32(base, link + 4u, prev);
                tox2Write32(base, prev, link);
                prev = link;
            }
            tox2Write32(base, prev, sentinel);
            tox2Write32(base, sentinel + 4u, prev);
            tox2Write32(base, mgr + 0x14u, static_cast<std::uint32_t>(keyed.size()));
        }
        g_drainGate.held = std::move(held);
        g_drainGate.heldActive = true;
        return;
    }
    if (addr == 0x007d5468u) {
        if (!g_drainGate.heldActive) return;
        g_drainGate.heldActive = false;
        for (std::uint32_t n : g_drainGate.active) g_drainGate.eligible.erase(n);
        g_drainGate.active.clear();
        if (g_drainGate.held.empty()) return;
        const std::uint32_t header = s57Raw32(base, sentinel);
        std::uint32_t tail = sentinel;
        if (header == sentinel || header == 0u) {
            tox2Write32(base, sentinel, sentinel);
            tox2Write32(base, sentinel + 4u, sentinel);
        } else {
            std::uint32_t link = header;
            std::unordered_set<std::uint32_t> seen;
            for (std::uint32_t i = 0u; i < 300000u && link != 0u && link != sentinel; i++) {
                if (link < 0x40u || (link & 3u) != 0u) break;
                const std::uint32_t node = link - 0x40u;
                if (!s65NodeOk(base, node)) break;
                if (!seen.insert(node).second) break;
                tail = link;
                link = s57Raw32(base, link);
            }
        }
        std::uint32_t count = s57Raw32(base, mgr + 0x14u);
        for (std::uint32_t n : g_drainGate.held) {
            const std::uint32_t nl = n + 0x40u;
            tox2Write32(base, nl + 4u, tail);
            tox2Write32(base, tail, nl);
            tail = nl;
            count++;
        }
        tox2Write32(base, tail, sentinel);
        tox2Write32(base, sentinel + 4u, tail);
        tox2Write32(base, mgr + 0x14u, count);
        g_drainGate.held.clear();
        return;
    }
}

void s57Enter(Tox2PpuContext* ctx, const std::uint8_t* base, std::uint32_t addr) {
    if (ctx == nullptr || base == nullptr) return;
    State& s = state();
    if (!s.harness || s.battleStarted) return;
    const std::uint32_t tick = static_cast<std::uint32_t>(s.wxPreTicks);
    // Step64: fn_00c29614 walk entries (only dispatched while tox2S64On != 0). Return before the S57W arm block.
    if (addr == 0x00c29614u) {
        if (s.s64Trace) s64Event(ctx, base, tick);
        if (s.waveGate) s66WalkEvent(ctx, base);
        return;
    }
    // Step62 trace entries: handle and return here so these two addresses never reach the S57W arm
    // block below (that block is unchanged and still checks only the tick-0 hits it always saw).
    if (addr == 0x006dcc64u || addr == 0x007cdfe4u) {
        if (s.s57ReadyTrace) {
            const std::uint32_t lr = static_cast<std::uint32_t>(ctx->lr);
            if (addr == 0x006dcc64u && lr == 0x006e12bcu) {
                s57ReadyEvent(base, static_cast<std::uint32_t>(ctx->gpr[4]) - 0x1cu, tick, lr, true);
            } else if (addr == 0x007cdfe4u && lr >= 0x006e0468u && lr < 0x006e1e24u) {
                s57ReadyEvent(base, static_cast<std::uint32_t>(ctx->gpr[3]) - 8u, tick, lr, false);
            }
        }
        return;
    }
    if (addr == 0x00092280u) {
        if (g_s57ArmOn.load(std::memory_order_relaxed) != 0u) {
            g_s57ArmOn.store(0u, std::memory_order_relaxed);
            tox2S57WriteOn = 0u;
            logInfo("S57W DISARM tick {} fn 00092280 lines P {} V {}", tick,
                    g_s57PCnt.load(std::memory_order_relaxed), g_s57VCnt.load(std::memory_order_relaxed));
        }
        return;
    }
    if (tick == 0u && g_s57ArmOn.load(std::memory_order_relaxed) == 0u) {
        g_s57ArmOn.store(1u, std::memory_order_relaxed);
        tox2S57WriteOn = 1u;
        logInfo("S57W ARM tick {} fn {:08x} lr {:08x} r13 {:08x}", tick, addr, static_cast<std::uint32_t>(ctx->lr),
                static_cast<std::uint32_t>(ctx->gpr[13]));
        if (g_s57PinOn.load(std::memory_order_relaxed) == 1u && addr == 0x000d5d00u)
            s57PinMtStates(const_cast<std::uint8_t*>(base), "S57W arm fn 000d5d00 tick 0");
    }
    if (addr == 0x000d4120u) {
        if (g_s57XSeq.load(std::memory_order_relaxed) >= kS57XCap) return;
        const std::uint64_t n = g_s57XSeq.fetch_add(1u, std::memory_order_relaxed) + 1u;
        std::uint32_t th = 0;
        if (GuestThread* ct = currentThread()) th = ct->id();
        logInfo("S57D n {} tick {} fn 000d4120 lr {:08x} r3 {:08x} r4 {:08x} r5 {:08x} r6 {:08x} r7 {:08x} r8 {:08x} sp {:08x} r13 {:08x} th {:08x}",
                n, tick, static_cast<std::uint32_t>(ctx->lr), static_cast<std::uint32_t>(ctx->gpr[3]),
                static_cast<std::uint32_t>(ctx->gpr[4]), static_cast<std::uint32_t>(ctx->gpr[5]),
                static_cast<std::uint32_t>(ctx->gpr[6]), static_cast<std::uint32_t>(ctx->gpr[7]),
                static_cast<std::uint32_t>(ctx->gpr[8]), static_cast<std::uint32_t>(ctx->gpr[1]),
                static_cast<std::uint32_t>(ctx->gpr[13]), th);
    }
}

void s57Proc(Tox2PpuContext* ctx, const std::uint8_t* base, std::uint32_t addr) {
    if (addr != 0x003f4110u && addr != 0x000b9334u) return;
    if (ctx == nullptr || base == nullptr) return;
    State& s = state();
    if (!s.enabled || s.battleStarted) return;
    const std::uint32_t tick = static_cast<std::uint32_t>(s.wxPreTicks);
    if (addr == 0x003f4110u) {
        const std::uint32_t r27 = static_cast<std::uint32_t>(ctx->gpr[27]);
        if (r27 < kS57StackVmLo || r27 >= kS57StackVmHi) return;
        s57NoteVm(r27);
        if (g_s57FSeq.load(std::memory_order_relaxed) >= kS57FEvCap) return;
        const std::uint64_t n = g_s57FSeq.fetch_add(1u, std::memory_order_relaxed) + 1u;
        logInfo("S57C n {} tick {} ev F lr {:08x} r3 {:08x} r4 {:08x} r5 {:08x} r6 {:08x} r27 {:08x} sp {:08x}", n,
                tick, static_cast<std::uint32_t>(ctx->lr), static_cast<std::uint32_t>(ctx->gpr[3]),
                static_cast<std::uint32_t>(ctx->gpr[4]), static_cast<std::uint32_t>(ctx->gpr[5]),
                static_cast<std::uint32_t>(ctx->gpr[6]), r27, static_cast<std::uint32_t>(ctx->gpr[1]));
        return;
    }
    const std::uint32_t vm = static_cast<std::uint32_t>(ctx->gpr[3]);
    if (vm < kS57StackVmLo || vm >= kS57StackVmHi) return;
    s57NoteVm(vm);
    if (g_s57DSeq.load(std::memory_order_relaxed) >= kS57DevCap) return;
    const std::uint64_t n = g_s57DSeq.fetch_add(1u, std::memory_order_relaxed) + 1u;
    const std::uint32_t cmd = s57Raw32(base, vm + 0xcu);
    logInfo("S57C n {} tick {} ev D lr {:08x} vm {:08x} cmd {:08x} c0 {:08x} c1 {:08x} c2 {:08x} c3 {:08x} {}", n,
            tick, static_cast<std::uint32_t>(ctx->lr), vm, cmd, s57Raw32(base, cmd), s57Raw32(base, cmd + 4u),
            s57Raw32(base, cmd + 8u), s57Raw32(base, cmd + 0xcu), s57VmText(base, vm));
}

void s57RngPost(Tox2PpuContext* ctx) {
    if (!g_s57RngOn) return;
    g_s57RngOn = false;
    State& s = state();
    if (!s.enabled || s.battleStarted) return;
    const std::uint32_t res = static_cast<std::uint32_t>(ctx->gpr[3]);
    std::string extra;
    if (g_s57RngLr == 0x000d4aecu) {
        const std::uint32_t cnt = g_s57RngB98 >= g_s57RngB94 ? (g_s57RngB98 - g_s57RngB94) >> 2 : 0u;
        extra = std::format(" b94 {:08x} b98 {:08x} cnt {}", g_s57RngB94, g_s57RngB98, cnt);
        if (g_s57RngListN != 0u) {
            extra += " lst";
            for (std::uint32_t i = 0; i < g_s57RngListN; i++) extra += std::format(" {:08x}", g_s57RngList[i]);
        }
    }
    logInfo("S57R n {} tick {} lr {:08x} r13 {:08x} a3 {:08x} a4 {:08x} res {:08x} ({}){}", g_s57RngSeq, g_s57RngTick,
            g_s57RngLr, g_s57RngR13, g_s57RngA3, g_s57RngA4, res, static_cast<std::int32_t>(res), extra);
}

void stateHashProcHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    if (ctx == nullptr || base == nullptr) return;
    if (tox2S57On != 0u) s57Proc(ctx, base, addr);
    State& s = state();
    const std::lock_guard<std::recursive_mutex> lock(s.mutex);
    if (addr == 0x003e9d64u || addr == 0x003e5e4cu || addr == 0x003e5fd4u || addr == 0x003e609cu || addr == 0x003e623cu ||
        addr == 0x003e6378u || addr == 0x003e6420u || addr == 0x003e665cu || addr == 0x003e6a54u) {
        step21Capture(s, base, ctx, addr);
    }
    if (addr == 0x003e6378u && s.enabled && s.traceTime && !s.battleStarted && s.tableBase != 0u &&
        s.wxPreTicks <= 37u) {
        // Step23: handler fn_003e6378 consumes: op bytes at [vm+0x14], the stack top [vm+0x24]
        // (pushes 8 bytes at sp-8), and the 8-byte VM slot at vm+0x38+idx*8 (idx = byte1 unless
        // byte0>>4 == 1, then 0). No stack operands, no native or table call.
        const std::uint32_t vm = static_cast<std::uint32_t>(ctx->gpr[3]);
        if (vm != 0u && process().memory.isCommitted(vm, 0x100u)) {
            const std::uint32_t sbase = tox2Read32(base, vm + 4u);
            const std::uint32_t ip = tox2Read32(base, vm + 0x14u);
            const std::uint32_t sp = tox2Read32(base, vm + 0x24u);
            if (ip != 0u && process().memory.isCommitted(ip, 8u)) {
                const std::uint32_t b0 = tox2Read8(base, ip);
                const std::uint32_t b1 = tox2Read8(base, ip + 1u);
                const std::uint32_t len = b0 >> 4;
                const std::uint32_t idx = (len == 1u) ? 0u : b1;
                const std::uint32_t src = vm + 0x38u + idx * 8u;
                std::uint64_t src64 = 0u;
                if (process().memory.isCommitted(src, 8u)) src64 = tox2Read64(base, src);
                tox2::logInfo("STEP23 H tick {} vm {:08x} ip {:08x} off {:08x} lr {:08x} b0 {:02x} b1 {:02x} len {} idx {} src {:08x} srcval {:016x} srcw {:08x} {:08x} sp {:08x} spnew {:08x} arg {:016x}",
                              static_cast<std::uint32_t>(s.wxPreTicks), vm, ip, ip - sbase,
                              static_cast<std::uint32_t>(ctx->lr), b0, b1, len, idx, src, src64,
                              tox2Read32(base, src), tox2Read32(base, src + 4u), sp, sp - 8u,
                              static_cast<std::uint64_t>(ctx->gpr[4]));
                // Step24: at the 0x17d read in the duel VM, list every write to the 8-byte
                // slot [vm+0x38] (low word [vm+0x3c]) from table load until this read.
                const std::uint32_t off = ip - sbase;
                if (off == 0x17du && len == 1u && idx == 0u && s.step20Have && vm == s.step20CallVm) {
                    const std::uint32_t slotLo = vm + 0x38u;
                    const std::uint32_t slotHi = vm + 0x40u;
                    std::uint32_t shown = 0u;
                    std::uint32_t total = 0u;
                    std::uint32_t other = 0u;
                    std::size_t lastIdx = 0u;
                    bool haveLast = false;
                    tox2::logInfo("STEP24 SLOT tick {} vm {:08x} slot {:08x} srcval {:016x} now {:016x}",
                                  static_cast<std::uint32_t>(s.wxPreTicks), vm, slotLo, src64,
                                  (static_cast<std::uint64_t>(tox2Read32(base, slotLo)) << 32) | tox2Read32(base, slotLo + 4u));
                    for (std::size_t i = 0; i < s.step22Writes.size(); i++) {
                        const Step22Write& r = s.step22Writes[i];
                        const std::uint64_t rlo = r.ea;
                        const std::uint64_t rhi = rlo + r.size;
                        if (rlo >= slotHi || rhi <= slotLo) continue;
                        total++;
                        if (r.curVm != 0u && r.curVm != vm) other++;
                        haveLast = true;
                        lastIdx = i;
                        if (shown >= 400u) continue;
                        shown++;
                        if (r.curVm == 0u) {
                            tox2::logInfo("STEP24 W n {} tick {} size {} ea {:08x} old {:016x} new {:016x} curwin {:016x} lr {:08x} ip {:08x} writer native",
                                          shown, r.tick, r.size, r.ea, r.old8, r.new8, r.value, r.lr, r.ip);
                        } else {
                            tox2::logInfo("STEP24 W n {} tick {} size {} ea {:08x} old {:016x} new {:016x} curwin {:016x} lr {:08x} ip {:08x} curvm {:08x} curfn {:08x} curlr {:08x} curoff {:08x} curop {:08x} vmrole {}",
                                          shown, r.tick, r.size, r.ea, r.old8, r.new8, r.value, r.lr, r.ip, r.curVm, r.curFn, r.curLr,
                                          r.curIp - r.curBase, r.curOp, r.curVm == vm ? "self" : "other");
                        }
                    }
                    tox2::logInfo("STEP24 COUNT tick {} writes {} shown {} other {}",
                                  static_cast<std::uint32_t>(s.wxPreTicks), total, shown, other);
                    if (haveLast) {
                        const Step22Write& r = s.step22Writes[lastIdx];
                        tox2::logInfo("STEP24 LAST idx {} tick {} size {} ea {:08x} old {:016x} new {:016x} lr {:08x} ip {:08x}",
                                      lastIdx, r.tick, r.size, r.ea, r.old8, r.new8, r.lr, r.ip);
                    } else {
                        tox2::logInfo("STEP24 LAST none");
                    }
                }
            }
        }
    }
    if (addr == 0x003f4110u) {
        // Step19: fn_003f4110 builds the command struct in its stack frame; the command
        // words start at new_sp+0xa8 = old_r1-0xe8 (fn_b9334 reads [vm+0xc] = sp+0xa8).
        // Arm the write watch on cmd+8 before the body copies operands into the frame.
        if (s.enabled && s.traceTime && !s.battleStarted && s.tableBase != 0u) {
            const std::uint32_t sp = static_cast<std::uint32_t>(ctx->gpr[1]) - 0x190u;
            const std::uint32_t cmd = sp + 0xa8u;
            s.wxCmdWatch.store(cmd + 8u, std::memory_order_relaxed);
            if (static_cast<std::uint32_t>(ctx->lr) == 0x003ea258u &&
                static_cast<std::uint32_t>(ctx->gpr[4]) == 3u) {
                const std::uint32_t r5 = static_cast<std::uint32_t>(ctx->gpr[5]);
                if (process().memory.isCommitted(r5, 0x34u)) {
                    s.step20Have = true;
                    s.step20R5 = r5;
                    s.step20CallVm = static_cast<std::uint32_t>(ctx->gpr[27]);
                    s.step20Tick = static_cast<std::uint32_t>(s.wxPreTicks);
                    s.step20Lr = static_cast<std::uint32_t>(ctx->lr);
                    s.step20ScanEnd = s.step20Writes.size();
                    logInfo("STEP20 R5CAP tick {} lr {:08x} r5 {:08x} vm {:08x} argp {:08x} rec {}",
                            s.step20Tick, s.step20Lr, r5, static_cast<std::uint32_t>(ctx->gpr[27]),
                            tox2Read32(base, static_cast<std::uint32_t>(ctx->gpr[27]) + 0x24u), s.step20ScanEnd);
                    for (int i = 0; i < 13; i++) {
                        s.step20Words[static_cast<std::size_t>(i)] = loadBe32Raw(base, r5 + 4u * static_cast<std::uint32_t>(i));
                    }
                }
            }
        }
        return;
    }
    if (addr == 0x000b9334u) {
        if (s.enabled && s.traceTime && !s.battleStarted) {
            const std::uint32_t vm = static_cast<std::uint32_t>(ctx->gpr[3]);
            std::uint32_t cmd = 0u;
            std::uint32_t words[4] = {0u, 0u, 0u, 0u};
            if (process().memory.isCommitted(vm, 0x10u)) {
                cmd = tox2Read32(base, vm + 0xcu);
                if (cmd != 0u && process().memory.isCommitted(cmd, 0x10u)) {
                    for (int i = 0; i < 4; i++) words[i] = tox2Read32(base, cmd + 4u * static_cast<std::uint32_t>(i));
                }
            }
            if (words[1] == 3u) {
                std::uint32_t watch = s.wxCmdWatch.load(std::memory_order_relaxed);
                logInfo("STEP19 CMD tf {} frame {} tick {} lr {:08x} vm {:08x} cmd {:08x} c0 {:08x} c1 {:08x} c2 {:08x} c3 {:08x} watch {:08x} wval {:08x}",
                        s.timelineFrame, s.frame, s.wxPreTicks, static_cast<std::uint32_t>(ctx->lr), vm, cmd,
                        words[0], words[1], words[2], words[3], watch,
                        watch != 0u ? loadBe32Raw(base, watch) : 0u);
            }
        }
        return;
    }
    if (addr == 0x003e9d64u && s.enabled && s.traceTime && !s.battleStarted) {
        const std::uint32_t r3 = static_cast<std::uint32_t>(ctx->gpr[3]);
        if (process().memory.isCommitted(r3, 0x40u)) {
            if (s.tableBase != 0u && !s.step20WatchSet) {
                const std::uint32_t argp = tox2Read32(base, r3 + 0x24u);
                const std::uint32_t lo = r3 & ~0xffffu;
                s.step20WatchLo = lo;
                s.step20WatchHi = lo + 0x10000u;
                s.step20WatchSet = true;
                logInfo("STEP20 WATCH tick {} table {:08x} vm {:08x} argp {:08x} range {:08x}..{:08x} prewrites {}",
                        s.wxPreTicks, s.tableBase, r3, argp, s.step20WatchLo, s.step20WatchHi, s.step20Writes.size());
            }
            if (s.step20WatchSet && s.step20VmEntries < 8u) {
                s.step20VmEntries++;
                logInfo("STEP20 VM entry {} tick {} frame {} vm {:08x} argp {:08x} lr {:08x}",
                        s.step20VmEntries, s.wxPreTicks, s.frame, r3, tox2Read32(base, r3 + 0x24u),
                        static_cast<std::uint32_t>(ctx->lr));
            }
            const std::uint32_t pc0 = tox2Read32(base, r3 + 0x14u);
            if ((pc0 & 0xffffu) == 0x0218u) {
                step17ProbeLoad(s, base, 0x003e9d64u, static_cast<std::uint32_t>(ctx->lr));
            }
        }
        return;
    }
    if (addr == 0x003e5a28u) {
        // Step loop entry (fn_003e5a28): r3 = VM context, r4 = param_2 (bit 0 skips the loop).
        if (!s.enabled || !s.traceTime || !s.battleStarted || s.frame < 15u || s.frame > 22u) return;
        const std::uint32_t vm = static_cast<std::uint32_t>(ctx->gpr[3]);
        if (vm != 0x302e36c8u || !process().memory.isCommitted(vm, 0x100u)) return;
        logInfo("VMLOOP frame {} r3={:x} r4={:x} lr={:x} f0={:x} flag={:x} pc14={:x} w24={:x} t {} {} {} {}", s.frame, vm,
                static_cast<std::uint32_t>(ctx->gpr[4]), static_cast<std::uint32_t>(ctx->lr),
                tox2Read32(base, vm + 0xf0u), tox2Read32(base, vm + 0xacu), tox2Read32(base, vm + 0x14u),
                tox2Read32(base, vm + 0x24u), s.timeCounts[0], s.timeCounts[1], s.timeCounts[2], s.timeCounts[3]);
        return;
    }
    if (addr == 0x003e9d64u) {
        if (!s.enabled || !s.battleStarted || s.frame < 1u || s.frame > 30u) return;
        const std::uint32_t r3 = static_cast<std::uint32_t>(ctx->gpr[3]);
        if (!process().memory.isCommitted(r3, 0x40u)) return;
        auto w = [&](std::uint32_t off) { return tox2Read32(base, r3 + off); };
        std::string f;
        for (std::uint32_t off = 0; off < 0x38u; off += 4u) f += std::format(" {:x}", w(off));
        std::uint32_t pc0 = w(0x14u);
        std::uint32_t opb = 0;
        std::uint32_t op0 = 0;
        if (pc0 != 0u && process().memory.isCommitted(pc0, 8u)) {
            op0 = tox2Read8(base, pc0);
            opb = tox2Read8(base, pc0 + 1u);
        }
        // Current actor from the engine global chain 0x10af8e0 (same as pvpVmCurrentActor).
        std::uint32_t cur = 0;
        const std::uint32_t g = tox2Read32(base, 0x10af8e0u);
        if (g != 0u && process().memory.isCommitted(g, 12u)) {
            const std::uint32_t g0 = tox2Read32(base, g);
            const std::uint32_t g1 = tox2Read32(base, g + 4u);
            if (g0 == 0u ? g1 == 0u : (process().memory.isCommitted(g0, 4u) && tox2Read32(base, g0) == g1)) {
                const std::uint32_t h = tox2Read32(base, g + 8u);
                if (h != 0u && process().memory.isCommitted(h, 0x90u)) {
                    const std::uint32_t self = tox2Read32(base, h + 0x8cu);
                    if (self != 0u && process().memory.isCommitted(self, 4u)) cur = tox2Read32(base, self);
                }
            }
        }
        std::uint32_t curSlot = 0xffffu;
        if (s.tableBase != 0u && cur >= s.tableBase && cur - s.tableBase < 16u * 0x800u &&
            (cur - s.tableBase) % 0x800u == 0u) {
            curSlot = (cur - s.tableBase) / 0x800u;
        }
        const std::uint32_t wait = w(0xf0u);
        const std::uint32_t flag = w(0xacu);
        const std::uint32_t w10 = w(0x10u);
        logInfo("VM frame {} tf {} r13={:x} r3={:x} lr={:x} cur={:08x} slot={} ip={:x} op={:x} op2={:x} wait={:x} flag={:x} w10={:x} t {} {} {} {} f{}",
                s.frame, s.timelineFrame, static_cast<std::uint32_t>(ctx->gpr[13]), r3,
                static_cast<std::uint32_t>(ctx->lr), cur, curSlot, pc0, op0, opb, wait, flag, w10,
                s.timeCounts[0], s.timeCounts[1], s.timeCounts[2], s.timeCounts[3], f);
        if (s.traceTime && (pc0 & 0xffffu) == 0x0218u) {
            if (s.frame >= 1u && s.frame <= 20u) {
                step17ProbeLoad(s, base, 0x003e9d64u, static_cast<std::uint32_t>(ctx->lr));
            }
            if (s.frame == 20u) {
                const std::uint32_t x = s.wx.load(std::memory_order_relaxed);
                if (x != 0u && !s.wxDumped.exchange(true)) {
                    std::string d = std::format("WX DUMP frame 20 x {:08x}", x);
                    for (std::uint32_t off = 0; off <= 0x30u; off += 4u) {
                        d += std::format(" +{:02x}={:08x}", off, loadBe32Raw(base, x + off));
                    }
                    logInfo("{}", d);
                }
            }
            s.vrSeq = 0;
            s.vrVm = r3;
            tox2TraceReadOn = true;
        }
        return;
    }
    if (!s.enabled || !s.battleStarted || s.frame < 24u || s.frame > 36u) return;
    const bool inner = (addr == 0x00081a74u || addr == 0x00081abcu);
    const std::uint32_t actor = static_cast<std::uint32_t>(inner ? ctx->gpr[31] : ctx->gpr[3]);
    if (s.tableBase == 0u || actor < s.tableBase) return;
    const std::uint32_t slot = (actor - s.tableBase) / 0x800u;
    if (slot != 2u) return;
    auto word = [&](std::uint32_t ea) {
        std::uint32_t v = 0;
        readWord(base, ea, v);
        return v;
    };
    auto flt = [&](std::uint32_t ea) {
        const std::uint32_t bits = word(ea);
        float f = 0.0f;
        std::memcpy(&f, &bits, sizeof(f));
        return f;
    };
    const std::uint32_t w198 = word(actor + 0x198u);
    const std::uint32_t w194 = word(actor + 0x194u);
    const std::uint32_t w19c = word(actor + 0x19cu);
    const std::uint32_t w3d4 = word(actor + 0x3d4u);
    const std::uint32_t w330 = word(actor + 0x330u);
    const std::uint32_t w48c = word(actor + 0x48cu);
    const std::uint32_t w350 = word(actor + 0x350u);
    const std::uint32_t w358 = word(actor + 0x358u);
    const std::uint32_t c0 = word(actor + 0xc0u);
    const float c0f = process().memory.isCommitted(c0, 0x1cu) ? flt(c0 + 0x18u) : 0.0f;
    // fn_0081908 reads this through the function TOC: r2 - 0x7610 = 0x010becc0 (Ghidra label 0x010aed20 + 0xffa0).
    const std::uint32_t toc = static_cast<std::uint32_t>(ctx->gpr[2]);
    const std::uint32_t g20Addr = toc - 0x7610u;
    const std::uint32_t g20 = word(g20Addr);
    const float gf = process().memory.isCommitted(g20, 0xd0u) ? flt(g20 + 0xccu) : 0.0f;
    logInfo("PROC PROBE frame {} fn {:x} actor={:x} slot={} 198={:x} 194={:x} 19c={:x} 3d4={:x} 330={:x} 350={:x} 358={:x} 48c={:x} c0={:x} c0f={:.6f} g20={:x} gf={:.6f}",
            s.frame, addr, actor, slot, w198, w194, w19c, w3d4, w330, w350, w358, w48c, c0, c0f, g20, gf);
}

// Step 16: resolve the global runtime object x from the 0x010af8e0 chain.
static std::uint32_t loadBe32Raw(const uint8_t* base, std::uint32_t ea) {
    std::uint32_t raw = 0;
    std::memcpy(&raw, base + ea, sizeof raw);
    return __builtin_bswap32(raw);
}

// Step39 debug (TOX2_STATE_POOL_HASH): all part-node pools (actor+0x27c lists), values only.
// Layout (fn_191a8): list = *(slot+0x27c); map = *(list+4); count = s16 at map+0x12;
// head = *(map+0x24); node: +0 elem pointer, +0x28 next node.
static std::uint32_t loadBe32Raw(const uint8_t* base, std::uint32_t ea);

struct PoolInfo {
    std::uint64_t hash = 0;
    std::uint64_t offHash = 0;
    std::uint64_t valHash = 0;
    std::uint32_t nodes = 0;
    std::uint32_t slots = 0;
    std::uint32_t bad = 0;
};

// Step68 (TOX2_STATE_POOL_HASH): the full hash as before, plus two split hashes:
//   offHash = layout only: magic, slot k, count, per node node-poolBase and elem-poolBase, node count n.
//   valHash = values only: magic, slot k, count, per node the 12 element words, node count n.
PoolInfo hashPools(const std::uint8_t* base, std::uint32_t tableBase) {
    PoolInfo out;
    Hasher h;
    Hasher ho;
    Hasher hv;
    if (tableBase == 0u) return out;
    const std::uint32_t poolBase = tableBase - 0x1af280u;
    auto w = [&](std::uint32_t ea) -> std::uint32_t {
        if (!process().memory.isCommitted(ea, 4u)) return 0xdeadbeefu;
        return loadBe32Raw(base, ea);
    };
    h.u32(0x504f4f4cu);
    ho.u32(0x504f4f4cu);
    hv.u32(0x504f4f4cu);
    for (std::uint32_t k = 0; k < 4u; k++) {
        h.u32(k);
        ho.u32(k);
        hv.u32(k);
        const std::uint32_t list = w(tableBase + k * 0x800u + 0x27cu);
        if (list == 0u || !process().memory.isCommitted(list, 8u)) {
            h.u32(0xffffffffu);
            ho.u32(0xffffffffu);
            hv.u32(0xffffffffu);
            continue;
        }
        const std::uint32_t map = w(list + 4u);
        if (map == 0u || !process().memory.isCommitted(map, 0x28u)) {
            h.u32(0xfffffffeu);
            ho.u32(0xfffffffeu);
            hv.u32(0xfffffffeu);
            continue;
        }
        out.slots++;
        const std::uint32_t countWord = w(map + 0x10u);
        const std::uint32_t count = countWord & 0xffffu;
        std::uint32_t node = w(map + 0x24u);
        h.u32(count);
        ho.u32(count);
        hv.u32(count);
        std::uint32_t n = 0u;
        while (node != 0u && n < 1024u) {
            if (!process().memory.isCommitted(node, 0x2cu)) {
                out.bad++;
                h.u32(0xbad0bad0u);
                ho.u32(0xbad0bad0u);
                hv.u32(0xbad0bad0u);
                break;
            }
            const std::uint32_t elem = w(node);
            const std::uint32_t eoff = elem != 0u ? elem - poolBase : 0u;
            h.u32(node - poolBase);
            h.u32(eoff);
            ho.u32(node - poolBase);
            ho.u32(eoff);
            if (elem != 0u && process().memory.isCommitted(elem + 0x28u, 0x48u)) {
                for (std::uint32_t off : {0x28u, 0x2cu, 0x30u, 0x34u, 0x38u, 0x3cu, 0x40u, 0x44u, 0x48u,
                                          0x58u, 0x5cu, 0x68u}) {
                    h.u32(w(elem + off));
                    hv.u32(w(elem + off));
                }
            } else {
                out.bad++;
                h.u32(0xbade1e00u);
                hv.u32(0xbade1e00u);
            }
            node = w(node + 0x28u);
            n++;
            out.nodes++;
        }
        h.u32(n);
        ho.u32(n);
        hv.u32(n);
    }
    out.hash = h.h;
    out.offHash = ho.h;
    out.valHash = hv.h;
    return out;
}

// Step68 (TOX2_STATE_POOL_HASH): one POOLNODE line per pool node at the early battle frames (1..20,
// every 10th to 120), so a sum difference can be traced to the node, its relative offsets and its
// element words. Format: POOLNODE frame F slot K idx I node <node-poolBase> elem <elem-poolBase> w <12 words>.
static void logPoolNodes(const std::uint8_t* base, std::uint32_t tableBase, std::uint64_t frame) {
    static std::uint32_t logged = 0u;
    if (tableBase == 0u || logged >= 20000u) return;
    const std::uint32_t poolBase = tableBase - 0x1af280u;
    auto w = [&](std::uint32_t ea) -> std::uint32_t {
        if (!process().memory.isCommitted(ea, 4u)) return 0xdeadbeefu;
        return loadBe32Raw(base, ea);
    };
    for (std::uint32_t k = 0; k < 4u; k++) {
        const std::uint32_t list = w(tableBase + k * 0x800u + 0x27cu);
        if (list == 0u || !process().memory.isCommitted(list, 8u)) continue;
        const std::uint32_t map = w(list + 4u);
        if (map == 0u || !process().memory.isCommitted(map, 0x28u)) continue;
        std::uint32_t node = w(map + 0x24u);
        std::uint32_t idx = 0u;
        while (node != 0u && idx < 1024u) {
            if (logged >= 20000u) return;
            if (!process().memory.isCommitted(node, 0x2cu)) {
                logInfo("POOLNODE frame {} slot {} idx {} bad", frame, k, idx);
                logged++;
                break;
            }
            const std::uint32_t elem = w(node);
            const std::uint32_t eoff = elem != 0u ? elem - poolBase : 0u;
            std::string r = std::format("POOLNODE frame {} slot {} idx {} node {:08x} elem {:08x} w", frame, k, idx,
                                        node - poolBase, eoff);
            if (elem != 0u && process().memory.isCommitted(elem + 0x28u, 0x48u)) {
                for (std::uint32_t off : {0x28u, 0x2cu, 0x30u, 0x34u, 0x38u, 0x3cu, 0x40u, 0x44u, 0x48u,
                                          0x58u, 0x5cu, 0x68u}) {
                    r += std::format(" {:08x}", w(elem + off));
                }
            } else {
                r += " bad";
            }
            logInfo("{}", r);
            logged++;
            node = w(node + 0x28u);
            idx++;
        }
    }
}

static std::uint32_t resolveStep16X(const uint8_t* base) {
    const auto& mem = process().memory;
    if (!mem.isCommitted(0x010af8e0u, 4)) return 0;
    const std::uint32_t g = loadBe32Raw(base, 0x010af8e0u);
    if (g == 0u || !mem.isCommitted(g, 12)) return 0;
    const std::uint32_t g0 = loadBe32Raw(base, g);
    const std::uint32_t g1 = loadBe32Raw(base, g + 4u);
    const bool ok = g0 == 0u ? g1 == 0u : (mem.isCommitted(g0, 4) && loadBe32Raw(base, g0) == g1);
    if (!ok) return 0;
    const std::uint32_t h = loadBe32Raw(base, g + 8u);
    if (h == 0u || !mem.isCommitted(h, 0x90)) return 0;
    const std::uint32_t x = loadBe32Raw(base, h + 0x8cu);
    if (x == 0u || !mem.isCommitted(x, 0x34)) return 0;
    return x;
}

// Step 17: arm the write trace as early as the harness sees the chain, before battle start.
static void step17ProbeLoad(State& s, const uint8_t* base, uint32_t site, uint32_t lr) {
    if (!s.enabled || !s.traceTime) return;
    const std::uint32_t x = resolveStep16X(base);
    if (x == 0u) return;
    const std::uint32_t cur = s.wx.load(std::memory_order_relaxed);
    if (cur == x) return;
    s.wx.store(x, std::memory_order_relaxed);
    tox2TraceWriteAddr = x + 0x14u;
    if (cur == 0u) {
        logInfo("WX LOAD RESOLVE tf {} frame {} tick {} site {:x} lr {:x} table {:08x} x {:08x} val {:08x} d00 {:08x} d04 {:08x}",
                s.timelineFrame, s.frame, s.wxPreTicks, site, lr, s.tableBase, x,
                loadBe32Raw(base, x + 0x14u), loadBe32Raw(base, x), loadBe32Raw(base, x + 4u));
    } else {
        logInfo("WX LOAD XCHG tf {} frame {} tick {} site {:x} lr {:x} table {:08x} old {:08x} new {:08x} val {:08x}",
                s.timelineFrame, s.frame, s.wxPreTicks, site, lr, s.tableBase, cur, x,
                loadBe32Raw(base, x + 0x14u));
    }
}

// Step 17: reach x through actor slot 1 (actor+0x50 -> +0x48 -> x) during load.
static void step17ProbeActorX(State& s, const uint8_t* base, uint32_t site, uint32_t lr) {
    if (!s.enabled || !s.traceTime || s.tableBase == 0u) return;
    const std::uint32_t a1 = s.tableBase + 0x800u;
    if (!process().memory.isCommitted(a1 + 0x50u, 4u)) return;
    const std::uint32_t m = tox2Read32(base, a1 + 0x50u);
    if (m == 0u || !process().memory.isCommitted(m + 0x48u, 4u)) return;
    const std::uint32_t x = tox2Read32(base, m + 0x48u);
    if (x == 0u || !process().memory.isCommitted(x, 0x34u)) return;
    const std::uint32_t cur = s.wx.load(std::memory_order_relaxed);
    if (cur == x) return;
    s.wx.store(x, std::memory_order_relaxed);
    tox2TraceWriteAddr = x + 0x14u;
    if (cur == 0u) {
        logInfo("WX LOAD RESOLVE tf {} frame {} tick {} site {:x} lr {:x} table {:08x} x {:08x} val {:08x} d00 {:08x} d04 {:08x}",
                s.timelineFrame, s.frame, s.wxPreTicks, site, lr, s.tableBase, x,
                loadBe32Raw(base, x + 0x14u), loadBe32Raw(base, x), loadBe32Raw(base, x + 4u));
    } else {
        logInfo("WX LOAD XCHG tf {} frame {} tick {} site {:x} lr {:x} table {:08x} old {:08x} new {:08x} val {:08x}",
                s.timelineFrame, s.frame, s.wxPreTicks, site, lr, s.tableBase, cur, x,
                loadBe32Raw(base, x + 0x14u));
    }
}

// Step30 (TOX2_TRACE_RNG): flag set while pinGlobalMtStates writes the covered ranges, so the
// write trace can label those writes as the pin.
static thread_local bool tox2GmtInPin = false;

// Step30: resolve the two MT state ranges that gmt hashes: [root+0x271c] and [root+0x3ab0],
// root = [0x010c3b60], each 0x1390 bytes. Same addresses as hashGlobalRng.
static void resolveGmtWatch(const uint8_t* base) {
    if (!traceRngOn()) {
        tox2GmtWatch = 0;
        return;
    }
    std::uint32_t root = 0;
    if (!readWord(base, 0x010c3b60u, root) || root == 0u || !process().memory.isCommitted(root, 0x3ab8u)) {
        tox2GmtWatch = 0;
        return;
    }
    const std::uint32_t st[2] = {tox2Read32(base, root + 0x271cu), tox2Read32(base, root + 0x3ab0u)};
    for (int i = 0; i < 2; i++) {
        if (st[i] == 0u || !process().memory.isCommitted(st[i], 0x1390u)) {
            tox2GmtWatch = 0;
            return;
        }
    }
    for (int i = 0; i < 2; i++) {
        tox2GmtLo[i] = st[i];
        tox2GmtHi[i] = st[i] + 0x1390u;
    }
    tox2GmtWatch = 1u;
}

// Step26: pin both global MT19937 state structs (fn_9b47d8 at root+0x271c, fn_9b4458 at
// root+0x3ab0) to fixed contents. The pre-battle script draws from fn_9b47d8 before battle
// frame 1, so the pin also runs at actor-table load.
static void pinGlobalMtStates(uint8_t* base, const char* where) {
    std::uint32_t root = 0;
    const bool rootOk = readWord(base, 0x010c3b60u, root) && root != 0u &&
                        process().memory.isCommitted(root, 0x3ab8u);
    if (!rootOk) {
        logInfo("STATE SYNC: global rng pin at {}: root unavailable (0x10c3b60=0x{:x})", where, root);
        return;
    }
    const std::uint32_t states[2] = {tox2Read32(base, root + 0x271cu), tox2Read32(base, root + 0x3ab0u)};
    int pinned = 0;
    for (std::uint32_t st : states) {
        if (st == 0u || !process().memory.isCommitted(st, 0x1390u)) continue;
        tox2GmtInPin = true;
        for (std::uint32_t w = 0; w < 0x1380u; w += 4u) {
            tox2Write32(base, st + w, 0x12345678u ^ (0x9e3779b9u * (w / 4u + 1u)));
        }
        tox2Write32(base, st + 0x1380u, 0x270u);
        tox2GmtInPin = false;
        pinned++;
    }
    logInfo("STATE SYNC: pinned global rng states 0x{:x} 0x{:x} ({} of 2) at {}", states[0], states[1], pinned, where);
}

// Step33b (TOX2_RNG_FRAME_PIN): at every battle frame, seed both global MT19937 states
// (root+0x271c and root+0x3ab0, each 0x1390 bytes) with the standard init_genrand(seed) and
// set index +0x1380 to 624 (next draw twists). +0x1384/+0x1388/+0x138c are left as game state.
// Step34a: the pin also writes the twisted array A (+0x9c0, 624 words) = twist(B), the same
// result fn_00800f30 computes when the game's next draw sees index 624. At every pin the
// whole struct (B, A, index) then depends on the frame only, also when the game's own twist
// lands on a different frame in the two processes.
static std::uint64_t splitmix64(std::uint64_t x) {
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

// Write one global MT19937 state: init_genrand(seed) at +0, twist(B) at +0x9c0 words, index 624 at
// +0x1380. Returns false (and writes nothing) when the state is not committed. tox2GmtInPin is held
// during the writes so the state hash does not observe the pin itself.
static bool writeMtState(std::uint8_t* base, std::uint32_t st, std::uint32_t seed) {
    if (st == 0u || !process().memory.isCommitted(st, 0x1390u)) return false;
    tox2GmtInPin = true;
    std::uint32_t b[624];
    std::uint32_t prev = seed;
    b[0] = seed;
    tox2Write32(base, st, seed);
    for (std::uint32_t i = 1u; i < 624u; i++) {
        prev = 1812433253u * (prev ^ (prev >> 30)) + i;
        b[i] = prev;
        tox2Write32(base, st + i * 4u, prev);
    }
    for (std::uint32_t i = 0u; i < 624u; i++) {
        const std::uint32_t y = (b[i] & 0x80000000u) | (b[(i + 1u) % 624u] & 0x7fffffffu);
        const std::uint32_t a = b[(i + 397u) % 624u] ^ (y >> 1) ^ ((y & 1u) != 0u ? 0x9908b0dfu : 0u);
        tox2Write32(base, st + 0x9c0u + i * 4u, a);
    }
    tox2Write32(base, st + 0x1380u, 624u);
    tox2GmtInPin = false;
    return true;
}

// Step59/60 (TOX2_S57_PIN): same pin as framePinMtStates, but one fixed seed and both states.
// Value 1 calls it at the S57W arm (fn_000d5d00 tick 0); value 2 calls it earlier, at the first
// fn_9b47d8 draw with lr 004262f0, so the pre-arm placement draws start from the same state.
void s57PinMtStates(std::uint8_t* base, const char* where) {
    if (base == nullptr) return;
    std::uint32_t root = 0;
    if (!readWord(base, 0x010c3b60u, root) || root == 0u || !process().memory.isCommitted(root, 0x3ab8u)) {
        logInfo("S57R PIN {}: root unavailable (0x10c3b60=0x{:x})", where, root);
        return;
    }
    const std::uint32_t states[2] = {tox2Read32(base, root + 0x271cu), tox2Read32(base, root + 0x3ab0u)};
    const std::uint32_t seed = static_cast<std::uint32_t>(splitmix64(0x544f583200000009ull));
    beginFightNumbers(seed);
    int pinned = 0;
    for (std::uint32_t st : states) {
        if (writeMtState(base, st, seed)) pinned++;
    }
    logInfo("S57R PIN {} seed {:08x} states {:08x} {:08x} pinned {} of 2", where, seed, states[0], states[1], pinned);
}

// Step72 (TOX2_ENTRY_KEY): key the pre-battle entry draws on the fighter slot instead of arrival order.
// Each of the four entry draws (lr 0009ad98) has one lr 004262f0 draw (a4 0x0a) right after it.
// Reseeding the fn_9b47d8 global MT19937 state (root+0x271c, the state fn_9b47d8 draws from) per slot
// before the lr 0009ad98 draw makes both draws depend only on the slot, whatever the arrival order.
static void entryKeySeed(std::uint8_t* base, std::uint32_t slot) {
    if (base == nullptr) return;
    std::uint32_t root = 0;
    if (!readWord(base, 0x010c3b60u, root) || root == 0u || !process().memory.isCommitted(root, 0x3ab8u)) {
        logInfo("ENTRY KEY: slot {} skipped, root unavailable (0x10c3b60=0x{:x})", slot, root);
        return;
    }
    const std::uint32_t st = tox2Read32(base, root + 0x271cu);
    const std::uint32_t seed =
            static_cast<std::uint32_t>(splitmix64(0x544f583200000072ull ^ static_cast<std::uint64_t>(slot)));
    beginFightNumbers(seed);
    if (!writeMtState(base, st, seed)) {
        logInfo("ENTRY KEY: slot {} skipped, state {:08x} not committed", slot, st);
        return;
    }
    logInfo("ENTRY KEY: slot {} fn_9b47d8 MT19937 state {:08x} reseeded, seed {:08x}", slot, st, seed);
}

static void framePinMtStates(uint8_t* base, std::uint64_t frame) {
    const std::uint64_t key = splitmix64(g_fight_seed.load() ^ frame);
    const FightDraws draws = takeFightDraws();
    g_draws_last_frame = {static_cast<std::uint16_t>(draws.game), static_cast<std::uint16_t>(draws.engine)};
    beginFightNumbers(key);
    std::uint32_t root = 0;
    if (!readWord(base, 0x010c3b60u, root) || root == 0u || !process().memory.isCommitted(root, 0x3ab8u)) return;
    const std::uint32_t states[2] = {tox2Read32(base, root + 0x271cu), tox2Read32(base, root + 0x3ab0u)};
    const std::uint32_t seed = static_cast<std::uint32_t>(key);
    int pinned = 0;
    for (std::uint32_t st : states) {
        if (writeMtState(base, st, seed)) pinned++;
    }
    State& s = state();
    if (s.pinLogFrame != frame) {
        s.pinLogFrame = frame;
        s.pinCount = 0;
    }
    s.pinCount++;
    if (s.enabled) logInfo("STATE SYNC: PIN frame {} count {} states {} seed {:08x}", frame, s.pinCount, pinned, seed);
}

// Step39 trace (TOX2_TRACE_UPD): call sites inside fn_000333c8 that call helpers.
const std::uint32_t kUpdSites[9] = {0x00033430u, 0x00033454u, 0x00033460u, 0x000334c0u, 0x000334dcu,
                                    0x00033504u, 0x00033518u, 0x0003352cu, 0x00033540u};
std::atomic<std::uint64_t> g_updSiteCalls[9];
thread_local std::uint32_t updInFn = 0u;
thread_local std::uint32_t updReadFrameTag = 0u;
thread_local std::uint64_t updReadLines = 0u;

bool updChainAddr(std::uint32_t a) {
    return a == 0x000333c8u || a == 0x009b46e8u || a == 0x009b4688u || a == 0x009b46a8u ||
           a == 0x009b4738u || a == 0x009b4748u || a == 0x009b44c8u || a == 0x00805decu || a == 0x00806788u ||
           a == 0x00805d70u || a == 0x00805ee4u || a == 0x008065e0u || a == 0x00805cbcu;
}
int updSiteIndex(std::uint32_t lr) {
    for (int i = 0; i < 9; i++) {
        if (kUpdSites[i] == lr) return i;
    }
    return -1;
}

constexpr std::uint32_t kP2ElemLoRel = 0x580u;    // slot 2 elems start at poolBase - 0x580 (fa80..ff80)
constexpr std::uint32_t kP2ElemHiRel = 0x1080u;   // slot 0 elems end at poolBase + 0x1080 (1000 + 0x80)
constexpr std::uint32_t kP2NodeLoRel = 0xb9800u;  // node block: poolBase - 0xb9800 ..
constexpr std::uint32_t kP2NodeHiRel = 0xb8a00u;  // .. poolBase - 0xb8a00 (0xfff46800..0xfff47600 rel)
constexpr std::uint64_t kP2Cap = 300000u;

std::atomic<std::uint64_t> g_p2Seq{0};
std::atomic<std::uint32_t> g_p2PoolBase{0};
std::atomic<std::uint32_t> g_p2Tick{0};

// Step70 (TOX2_SNAP_MEASURE): size of the state a rollback snapshot needs at a battle frame: committed
// guest RAM (4 KiB pages), every live PPU thread context and every live SPU thread (local store +
// context). The copy time is one flat memcpy of that total: pass 0 warms the pages, the best of passes
// 1..5 is reported. The PPU threads are counted by scanning the guest thread ids 0x01000000..0x0100003f.
void snapMeasure(std::uint64_t frame) {
    const std::uint64_t guestBytes = process().memory.committedBytes();
    std::uint64_t ppuCount = 0;
    for (std::uint32_t id = 0x01000000u; id < 0x01000040u; id++) {
        if (findThread(id) != nullptr) ppuCount++;
    }
    const std::uint64_t ppuBytes = ppuCount * sizeof(Tox2PpuContext);
    std::uint64_t spuBytes = 0;
    std::uint32_t spuCount = 0;
    spuSnapshotSize(spuBytes, spuCount);
    const std::uint64_t total = guestBytes + ppuBytes + spuBytes;
    const std::size_t n = static_cast<std::size_t>(total);
    std::vector<std::uint8_t> a(n, 0x5au);
    std::vector<std::uint8_t> b(n, 0u);
    std::uint64_t first = 0;
    std::uint64_t best = 0;
    for (int i = 0; i < 6; i++) {
        const auto t0 = std::chrono::steady_clock::now();
        std::memcpy(b.data(), a.data(), n);
        const auto t1 = std::chrono::steady_clock::now();
        const std::uint64_t us = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count());
        if (i == 0) first = us;
        if (i > 0 && (best == 0 || us < best)) best = us;
    }
    const std::uint8_t sink = b[n / 2u];
    logInfo("SNAP MEASURE frame {} guest {} MB ppu {} threads {} KB spu {} threads {} KB total {} MB memcpy first {} us best {} us sink {:02x}",
            frame, guestBytes >> 20, ppuCount, ppuBytes >> 10, spuCount, spuBytes >> 10, total >> 20, first, best, sink);
}

// Step71b (TOX2_DIRTY_MEASURE): dirty 4 KiB guest pages per battle frame and the cost of collecting them.
// Uses the OS write watch of the guest reservation (GuestMemory::collectWritesRuns, the same mechanism as
// collectWrites): the call returns the pages written since the previous call and resets their watch state,
// so each count is the set of pages written in one battle frame. Ranges: main [0x00010000, 0x10000000),
// user1m + user64k [0x20000000, 0x40000000), stacks [0xD0000000, 0xE0000000). The RSX local range
// [0xC0000000, 0xD0000000) is not included: the RSX frame builder collects it every frame itself.
// Frame 1 only clears the watch state (all pages written since the reservation); the statistics start at
// frame 2 and a summary line is logged every 100 frames.
#if TOX2_RSX_WRITE_WATCH
static void dirtyMeasure(State& s, std::uint64_t frame) {
    (void)s;
    static const std::uint32_t lo[3] = {0x00010000u, 0x20000000u, 0xD0000000u};
    static const std::uint32_t hi[3] = {0x10000000u, 0x40000000u, 0xE0000000u};
    static const char* const names[3] = {"main", "user", "stack"};
    static bool baselineDone = false;
    static std::uint64_t counted = 0, sum = 0, max = 0, maxFrame = 0, sumUs = 0, maxUs = 0, maxUsFrame = 0;
    static std::uint64_t regSum[3] = {0, 0, 0};
    static std::uint32_t maxRuns = 0;
    static std::vector<std::uint32_t> samples;
    static std::vector<std::uint64_t> usSamples;
    std::uint32_t r[3] = {0u, 0u, 0u};
    std::uint32_t runs = 0;
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 3; i++) {
        std::vector<std::uint32_t> part;
        std::uint32_t pruns = 0;
        if (process().memory.collectWritesRuns(lo[i], hi[i], part, pruns)) {
            r[i] = static_cast<std::uint32_t>(part.size());
            runs += pruns;
        } else {
            logWarn("DIRTY MEASURE: frame {} {} range collect failed", frame, names[i]);
        }
    }
    const std::uint64_t us = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
    const std::uint64_t total = static_cast<std::uint64_t>(r[0]) + r[1] + r[2];
    if (!baselineDone) {
        baselineDone = true;
        logInfo("DIRTY MEASURE: baseline frame {} pages {} (main {}, user {}, stack {}), collect {} us, {} runs (discarded)",
                frame, total, r[0], r[1], r[2], us, runs);
        return;
    }
    counted++;
    sum += total;
    if (total > max) {
        max = total;
        maxFrame = frame;
    }
    sumUs += us;
    if (us > maxUs) {
        maxUs = us;
        maxUsFrame = frame;
    }
    for (int i = 0; i < 3; i++) regSum[i] += r[i];
    if (runs > maxRuns) maxRuns = runs;
    samples.push_back(static_cast<std::uint32_t>(total < 0xffffffffull ? total : 0xffffffffull));
    usSamples.push_back(us);
    if (counted % 100u == 0u) {
        // 99th percentile, nearest rank: the ceil(0.99 n)-th smallest value.
        std::vector<std::uint32_t> sp = samples;
        std::sort(sp.begin(), sp.end());
        const std::uint64_t p99Pages = sp[(sp.size() * 99u + 99u) / 100u - 1u];
        std::vector<std::uint64_t> su = usSamples;
        std::sort(su.begin(), su.end());
        const std::uint64_t p99Us = su[(su.size() * 99u + 99u) / 100u - 1u];
        logInfo("DIRTY MEASURE: {} frames (to frame {}) avg {} pages/frame p99 {} max {} (frame {}) "
                "(regions avg main {}, user {}, stack {}); collect avg {} us p99 {} us max {} us (frame {}); "
                "max {} runs per collect",
                counted, frame, sum / counted, p99Pages, max, maxFrame, regSum[0] / counted, regSum[1] / counted,
                regSum[2] / counted, sumUs / counted, p99Us, maxUs, maxUsFrame, maxRuns);
    }
}
#endif

namespace {

// TOX2_TEST_MATCH=ROUNDS,HP: the made-up players of a test run fight whole Local VS matches, with rounds, the K.O. and
// the rematch prompt, at HP percent of their HP. For runs without a window, where the overlay does not start a match.
struct TestMatch {
    std::uint32_t rounds = 0;
    std::uint32_t hp_percent = 100;
};

const std::optional<TestMatch>& testMatch() {
    static const std::optional<TestMatch> wanted = []() -> std::optional<TestMatch> {
        const char* text = std::getenv("TOX2_TEST_MATCH");
        TestMatch match;
        if (text == nullptr || std::sscanf(text, "%u,%u", &match.rounds, &match.hp_percent) < 1) return std::nullopt;
        return match;
    }();
    return wanted;
}

}  // namespace

namespace {

// The enemy that stands hidden in the arena of a Versus duel has the level of the place where the player's save was
// made, and its HP and size follow from the level. Two PCs with different saves had a different one, so it gets the same
// round values on both; nothing in a duel depends on them.
void setArenaEnemy(std::uint8_t* base, std::uint32_t actor, std::uint32_t status) {
    constexpr std::uint32_t kHp = 1000;
    constexpr std::uint32_t kTp = 100;
    constexpr std::uint32_t kStat = 100;
    struct Values {
        std::uint32_t first;
        std::uint32_t count;
        std::uint32_t value;
    };
    // Level, HP, TP, their limits and the six stats; then the same limits and stats before and with equipment.
    constexpr std::array<Values, 11> kStatus = {{{0x0c, 1, 1},
                                                 {0x10, 1, kHp},
                                                 {0x14, 1, kTp},
                                                 {0x24, 1, kHp},
                                                 {0x28, 1, kTp},
                                                 {0x34, 6, kStat},
                                                 {0x6ef4, 1, kHp},
                                                 {0x6ef8, 1, kTp},
                                                 {0x6f04, 6, kStat},
                                                 {0x6f4c, 4, kStat},
                                                 {0x6f20, 1, std::bit_cast<std::uint32_t>(100.0f)}}};
    for (const Values& values : kStatus) {
        for (std::uint32_t i = 0; i < values.count; ++i) {
            tox2Write32(base, status + values.first + i * 4u, values.value);
        }
    }
    // The scale, and the two sizes that already have it in them.
    const float scale = std::bit_cast<float>(tox2Read32(base, actor + 0x180u));
    if (!(scale > 0.5f && scale < 2.0f)) return;
    for (const std::uint32_t size : {0x124u, 0x128u}) {
        const float scaled = std::bit_cast<float>(tox2Read32(base, actor + size));
        tox2Write32(base, actor + size, std::bit_cast<std::uint32_t>(std::round(scaled / scale)));
    }
    tox2Write32(base, actor + 0x180u, std::bit_cast<std::uint32_t>(1.0f));
}

// Elize's doll has the level of that place too; it gets hers. It floats at 120 + 15 * sin(pi * seconds) beside her, and
// its seconds count from the moment the game created it, so it starts from 0 seconds. It also starts at the place where
// it comes to rest: when two Elizes meet, the game puts both on the same spot and pushes them apart while it loads, and
// how far their dolls have followed depends on how long that takes.
void setDoll(std::uint8_t* base, std::uint32_t actor, std::uint32_t status) {
    // From her place on the ground to the middle of the doll's swing.
    constexpr std::array<float, 3> kBesideHer = {35.0f, 121.4f, 50.0f};
    const GuestMemory& memory = process().memory;
    const std::uint32_t owner = tox2Read32(base, actor + 0x540u);
    if (!memory.isCommitted(owner, 0x800u)) return;
    const std::uint32_t owner_status = tox2Read32(base, owner + 0x4cu);
    if (!memory.isCommitted(owner_status, 0x6fe0u)) return;
    // The first word and how many: level, HP and its limit, the six stats; the same before and with equipment.
    constexpr std::array<std::pair<std::uint32_t, std::uint32_t>, 7> kHers = {
            {{0x0c, 1}, {0x10, 1}, {0x24, 1}, {0x34, 6}, {0x6ef4, 1}, {0x6f04, 6}, {0x6f4c, 4}}};
    for (const auto& [first, count] : kHers) {
        for (std::uint32_t at = first; at < first + count * 4u; at += 4u) {
            tox2Write32(base, status + at, tox2Read32(base, owner_status + at));
        }
    }

    // Where a fighter's model stands: the matrix it is drawn with and the place that is computed from, 0 without one.
    struct Model {
        std::uint32_t node = 0;
        std::uint32_t place = 0;
    };
    const auto modelOf = [&](std::uint32_t fighter) {
        const std::uint32_t model = tox2Read32(base, fighter + 0x50u);
        if (!memory.isCommitted(model, 0x38u)) return Model{};
        const std::uint32_t node = tox2Read32(base, model + 0x34u);
        if (!memory.isCommitted(node, 0x9c8u)) return Model{};
        const std::uint32_t place = tox2Read32(base, node + 0x9c4u);
        return memory.isCommitted(place, 0xd0u) ? Model{.node = node, .place = place} : Model{};
    };
    const Model doll = modelOf(actor);
    const Model hers = modelOf(owner);
    if (doll.place == 0u || hers.place == 0u) return;
    tox2Write32(base, actor + 0x20u, 0u);
    tox2Write32(base, actor + 0x24u, 0u);
    for (std::uint32_t axis = 0; axis < 3; ++axis) {
        const float at = std::bit_cast<float>(tox2Read32(base, hers.place + 0x28u + axis * 4u)) + kBesideHer[axis];
        for (const std::uint32_t to : {doll.place + 0x28u, doll.node + 0x290u}) {
            tox2Write32(base, to + axis * 4u, std::bit_cast<std::uint32_t>(at));
        }
    }
}

// Everyone in the arena of a Versus duel who came with the save and not with the two players' picks.
void setOthersInArena(std::uint8_t* base, std::uint32_t table) {
    const std::array<ArenaRole, kArenaSlots> roles = rolesInArena(base, table);
    for (std::uint32_t slot = 0; slot < kArenaSlots; ++slot) {
        if (roles[slot] != ArenaRole::Enemy && roles[slot] != ArenaRole::Doll) continue;
        const std::uint32_t actor = table + slot * 0x800u;
        const std::uint32_t status = tox2Read32(base, actor + 0x4cu);
        if (!process().memory.isCommitted(status, 0x6fe0u)) continue;
        if (roles[slot] == ArenaRole::Enemy) {
            setArenaEnemy(base, actor, status);
        } else {
            setDoll(base, actor, status);
        }
    }
}

// The clocks a fighter carries that count its updates since the game created it, as a pointer in the actor and the
// place of the count behind it; the same time in seconds follows each count. The game needs a few updates more or fewer
// to load a fight, depending on what it still has from before, so two PCs begin the fight with different counts.
void setFighterClocks(std::uint8_t* base, std::uint32_t table) {
    struct Clock {
        std::uint32_t object;
        std::uint32_t count;
    };
    constexpr std::array<Clock, 6> kClocks = {
            {{0x58, 0x60}, {0x184, 0x20}, {0x26c, 0x20}, {0x3a0, 0x20}, {0x3a0, 0xa0}, {0x3f4, 0x20}}};
    // Two seconds, close to what a fight that loads quickly has reached by itself.
    constexpr std::uint32_t kUpdates = 120;
    constexpr float kSeconds = 2.0f;
    constexpr std::uint32_t kActionBefore = 2;
    for (std::uint32_t slot = 0; slot < kActorSlots; ++slot) {
        const std::uint32_t actor = table + slot * 0x800u;
        if (tox2Read32(base, actor) == 0u) continue;  // nobody there
        // A fight that loads quickly begins one action earlier; scripts can ask for the action before the current one.
        tox2Write32(base, actor + 0x18u, kActionBefore);
        for (const Clock& clock : kClocks) {
            const std::uint32_t object = tox2Read32(base, actor + clock.object);
            if (object == 0u || !process().memory.isCommitted(object + clock.count, 8u)) continue;
            // Not every fighter has every clock; the enemies keep other things in the same place.
            const std::uint32_t count = tox2Read32(base, object + clock.count);
            const float seconds = std::bit_cast<float>(tox2Read32(base, object + clock.count + 4u));
            if (count == 0u || count > 100000u || !(std::abs(seconds - static_cast<float>(count) / 60.0f) < 0.05f)) {
                continue;
            }
            tox2Write32(base, object + clock.count, kUpdates);
            tox2Write32(base, object + clock.count + 4u, std::bit_cast<std::uint32_t>(kSeconds));
        }
    }
}

}  // namespace

void stateHashActorHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor) {
    State& s = state();
    if (!s.harness) return;
    std::unique_lock<std::recursive_mutex> lock(s.mutex);
    const std::uint32_t pad = tox2Read32(base, actor + 0x30u);
    const bool inTable = s.tableBase != 0u && actor >= s.tableBase && actor < s.tableBase + 16u * 0x800u;
    bool tableLoaded = false;
    if (pad == 0u && !inTable) {
        if (s.tableBase == 0u) tableLoaded = true;
        s.tableBase = actor;
        tox2WatchLo = actor;
        tox2WatchHi = actor + 4u * 0x800u;
    }
    if (tableLoaded && s.syncBattle) pinGlobalMtStates(base, "actor-table load");
    if (tableLoaded) {
        g_file_waits = {};
        g_fight_file_waits = {};
        noteFightLoading();
    }
    // Step69 (TOX2_TRACE_P2): arm the part pool write watch at actor table load (pre-battle); it is
    // turned off when battle frame 2 starts below.
    if (s.traceP2 && s.tableBase != 0u && !s.battleStarted && g_p2PoolBase.load(std::memory_order_relaxed) == 0u) {
        const std::uint32_t pb = s.tableBase - 0x1af280u;
        tox2P2WatchLo = pb - kP2NodeLoRel;
        tox2P2WatchHi = pb - kP2NodeHiRel;
        tox2P2WatchElemLo = pb - kP2ElemLoRel;
        tox2P2WatchElemHi = pb + kP2ElemHiRel;
        g_p2PoolBase.store(pb, std::memory_order_relaxed);
        g_p2Tick.store(static_cast<std::uint32_t>(s.wxPreTicks), std::memory_order_relaxed);
        tox2P2WatchOn = 1u;
        logInfo("P2 WATCH armed tick {} tableBase {:08x} poolBase {:08x} nodes [{:08x},{:08x}) elems [{:08x},{:08x})",
                static_cast<std::uint32_t>(s.wxPreTicks), s.tableBase, pb, tox2P2WatchLo, tox2P2WatchHi,
                tox2P2WatchElemLo, tox2P2WatchElemHi);
    }
    if (!s.battleStarted) step17ProbeActorX(s, base, 0x00092280u, static_cast<std::uint32_t>(ctx->lr));
    if (!s.battleStarted && traceStep46On()) {
        const std::lock_guard<std::mutex> lock2(g_s46Mutex);
        S46Frame& f = g_s46Frames[0];
        f.pre92280++;
        f.pre92280ByActor[actor]++;
    }
    const bool isSlot0 = s.tableBase != 0u && actor == s.tableBase;
    if (!isSlot0 && traceStep46On() && s.battleStarted && s.frame >= 1u && s.frame <= kS46LastFrame &&
        s.tableBase != 0u && actor >= s.tableBase) {
        const std::uint32_t s46Delta = actor - s.tableBase;
        if ((s46Delta % 0x800u) == 0u && s46Delta / 0x800u < 16u) {
            const std::lock_guard<std::mutex> lock2(g_s46Mutex);
            g_s46Frames[s.frame].actorEntries[s46Delta / 0x800u]++;
        }
    }
    if (isSlot0) {
        if (!s.battleStarted) s.wxPreTicks++;
        if (s.traceP2) g_p2Tick.store(static_cast<std::uint32_t>(s.wxPreTicks), std::memory_order_relaxed);
        if (!s.battleStarted && s.drainGate) s65LogBoundary(base, static_cast<std::uint32_t>(s.wxPreTicks));
        if (!s.battleStarted && tox2S57On != 0u) s57Tick(s, ctx, base);
        if (s.frameClock && s.tableBase != 0u && s.frameTime) {
            // TOX2_FRAME_TIME: hold the timeline at frame 1 from actor-table load until
            // battle start, then count battle frames. Both runs see the same value at
            // the same battle frame.
            s.timelineFrame = s.battleStarted ? s.timelineFrame + 1u : 1u;
            g_timelineFrame.store(s.timelineFrame, std::memory_order_relaxed);
        } else if (s.frameClock && s.tableBase != 0u) {
            if (s.timelineFrame == 0u) {
                s.timelineFrame = 1u;
                if (s.enabled) logInfo("FRAME CLOCK: timeline start at actor table 0x{:x}", s.tableBase);
            } else {
                s.timelineFrame++;
            }
        }
        if (!s.battleStarted) {
            const bool begins = battleReady(base, s.tableBase);
            if (begins && s.netplay) {
                // This may wait for the other PC, and the threads that still load files need the lock meanwhile.
                const auto updates = static_cast<std::uint32_t>(s.wxPreTicks);
                lock.unlock();
                waitForFightStart(updates);
                lock.lock();
                setFighterClocks(base, s.tableBase);
                if (pvpLocalVsDuel()) setOthersInArena(base, s.tableBase);
            }
            if (begins) {
                if (s.traceTime) {
                    const std::uint32_t wxc = s.wx.load(std::memory_order_relaxed);
                    logInfo("WX PREBATTLE ticks {} writes {} x {:08x} val {:08x} table {:08x}", s.wxPreTicks,
                            s.wxCount.load(std::memory_order_relaxed), wxc,
                            wxc != 0u ? loadBe32Raw(base, wxc + 0x14u) : 0u, s.tableBase);
                }
                s.battleStarted = true;
                s.frame = 1u;
                resetFightValues();
                tox2S57WatchOn = 0u;
                tox2S64On = 0u;
                tox2DrainGateOn = 0u;
                if (tox2S57On != 0u) {
                    logInfo("TRACE S57: battle start at tick {} table {:08x}, pre-battle probe off", s.wxPreTicks, s.tableBase);
                    tox2S57WriteOn = 0u;
                    tox2S57On = 0u;
                }
                if (tickResetS47On() && s.tableBase != 0u) {
                    const std::uint32_t s47Base = s.tableBase - 0x1af280u;
                    if (process().memory.isCommitted(s47Base - 2912u, 8u)) {
                        const std::uint32_t s47OldCnt = tox2Read32(base, s47Base - 2912u);
                        const std::uint32_t s47OldFlt = tox2Read32(base, s47Base - 2908u);
                        tox2Write32(base, s47Base - 2912u, 0u);
                        tox2Write32(base, s47Base - 2908u, 0x00000000u);
                        logInfo("S47R battle start tick reset ea_cnt {:08x} ea_flt {:08x} old_cnt {:08x} old_flt {:08x} new_cnt {:08x} new_flt {:08x}",
                                s47Base - 2912u, s47Base - 2908u, s47OldCnt, s47OldFlt,
                                tox2Read32(base, s47Base - 2912u), tox2Read32(base, s47Base - 2908u));
                    } else {
                        logInfo("S47R battle start tick reset skipped: fields not committed table {:08x}", s.tableBase);
                    }
                }
                if (s.frameTime && s.timelineFrame == 0u) {
                    s.timelineFrame = 1u;
                    g_timelineFrame.store(1u, std::memory_order_relaxed);
                }
                g_traceFrame.store(1u, std::memory_order_relaxed);
                for (std::uint32_t k = 0; k < 4u; k++) {
                    std::uint32_t a350 = 0;
                    readWord(base, s.tableBase + k * 0x800u + 0x350u, a350);
                    s.prevAction350[k] = a350;
                }
                if (s.enabled) {
                    logInfo("STATE HASH: battle start at frame 1 (actors loaded, factions set) table 0x{:x} after {} updates",
                            s.tableBase, s.wxPreTicks);
                    logInfo("LOADING: {} updates with {} loader steps, {:.0f} ms together, longest {:.0f} ms, {} given up",
                            g_file_waits.updates, g_file_waits.steps, g_file_waits.total_ms, g_file_waits.longest_ms,
                            g_file_waits.given_up);
                    for (std::uint32_t k = 0; k < 4; k++) {
                        const std::uint32_t slot = s.tableBase + k * 0x800u;
                        logInfo("STATE HASH: battle start slot {} {}", k, actorDetail(base, slot));
                    }
                }
                if (traceStep46On()) flushStep46Frame(0, base, s.tableBase);
            }
        } else {
            const std::uint64_t previous = s.frame;
            s.frame++;
            g_traceFrame.store(s.frame, std::memory_order_relaxed);
            if (tox2P2WatchOn != 0u && s.frame >= 2u) {
                tox2P2WatchOn = 0u;
                logInfo("P2 WATCH off frame {}", s.frame);
            }
            flushThreadSwitchFrame(previous);
            if (traceStep46On() && s.frame <= kS46LastFrame) {
                std::uint32_t s46th = 0u;
                if (GuestThread* s46ct = currentThread()) s46th = s46ct->id();
                const std::uint32_t s46r13 = static_cast<std::uint32_t>(ctx->gpr[13]);
                std::string s46tr;
                for (std::uint32_t i = 0; i < 16u; i++) {
                    const std::uint32_t idx = (ctx->trace_pos - 1u - i) & (kTox2TraceSize - 1u);
                    s46tr += std::format(" {:08x}", static_cast<std::uint32_t>(ctx->trace[idx]));
                }
                GuestFrame s46frames[12]{};
                const std::size_t s46nframes = walkGuestStack(*ctx, base, s46frames, 12u);
                std::string s46chain;
                for (std::size_t i = 0; i < s46nframes; i++)
                    s46chain += std::format(" {:08x}/{:08x}", s46frames[i].lr, s46frames[i].function);
                {
                    const std::lock_guard<std::mutex> lock2(g_s46Mutex);
                    g_s46Frames[s.frame].actorEntries[0]++;
                }
                logInfo("S46B frame {} th {:08x} r13 {:08x} lr {:08x} sp {:08x} chain{} trace{}", s.frame, s46th,
                        s46r13, static_cast<std::uint32_t>(ctx->lr), static_cast<std::uint32_t>(ctx->gpr[1]), s46chain,
                        s46tr);
            }
            if (traceStep46On() && previous <= kS46LastFrame) flushStep46Frame(previous, base, s.tableBase);
        }
        if (s.snapMeasure && s.battleStarted && (s.frame == 1u || s.frame == 600u)) snapMeasure(s.frame);
#if TOX2_RSX_WRITE_WATCH
        if (s.dirtyMeasure && s.battleStarted) dirtyMeasure(s, s.frame);
#endif
        if (traceStep50On() && s.tableBase != 0u) s50RefreshTargets(base, s.tableBase);
        if (s.battleStarted && s.rngFramePin) {
            framePinMtStates(base, s.frame);
            voiceClockFrame(base, s.frame);
        }
        resolveGmtWatch(base);
        if (s.traceTime) {
            if (!s.battleStarted || s.frame <= 1u) {
                s.waitTally.clear();
            } else if (s.frame <= 26u) {
                emitWaitFrame(s, s.frame - 1u);
            }
        }
    }
    if (s.entries != nullptr) {
        std::int32_t slot = -1;
        if (s.tableBase != 0u && actor >= s.tableBase) {
            const std::uint32_t delta = actor - s.tableBase;
            if ((delta % 0x800u) == 0u && delta / 0x800u < 16u) slot = static_cast<std::int32_t>(delta / 0x800u);
        }
        const std::uint32_t curR13 = static_cast<std::uint32_t>(ctx->gpr[13]);
        const std::string eline = std::format("entry={} frame={} r13=0x{:08x} actor=0x{:08x} slot={}\n",
                                              ++s.entryCount, s.frame, curR13, actor, slot);
        std::fwrite(eline.data(), 1, eline.size(), s.entries);
        if (s.entryCount % 256u == 0u) std::fflush(s.entries);
    }
    std::int32_t actorSlot = -1;
    if (s.tableBase != 0u && actor >= s.tableBase) {
        const std::uint32_t delta = actor - s.tableBase;
        if ((delta % 0x800u) == 0u && delta / 0x800u < 16u) actorSlot = static_cast<std::int32_t>(delta / 0x800u);
    }
    if (s.enabled && s.battleStarted && s.frame >= 24u && s.frame <= 36u) {
        const std::uint32_t curPos = ctx->trace_pos;
        const std::uint32_t delta = curPos - s.prevWatchPos;
        std::string seq;
        const std::uint32_t first = (delta > kTox2TraceSize) ? curPos - kTox2TraceSize : s.prevWatchPos;
        for (std::uint32_t p = first; p != curPos; p++) {
            seq += std::format(" {:x}", ctx->trace[p & (kTox2TraceSize - 1u)]);
        }
        logInfo("WATCH frame {} slot {} pos {} delta {} entries{}", s.frame, actorSlot, curPos, delta, seq);
        s.prevWatchPos = curPos;
    }
    if (s.enabled && s.battleStarted && s.tableBase != 0u) {
        for (std::uint32_t k = 0; k < 4u; k++) {
            const std::uint32_t slot = s.tableBase + k * 0x800u;
            std::uint32_t a350 = 0, a358 = 0, a14 = 0, a19c = 0;
            if (!readWord(base, slot + 0x350u, a350)) continue;
            readWord(base, slot + 0x358u, a358);
            readWord(base, slot + 0x14u, a14);
            readWord(base, slot + 0x19cu, a19c);
            if (a350 != s.prevAction350[k]) {
                std::string tr;
                for (std::uint32_t i = 0; i < 64u; i++) {
                    const std::uint32_t idx = (ctx->trace_pos - 1u - i) & (kTox2TraceSize - 1u);
                    tr += std::format(" {:08x}", static_cast<std::uint32_t>(ctx->trace[idx]));
                }
                logInfo("ACTION CHANGE frame {} tf {} slot {} 350 {}->{} 358 {:x} 14 {:x} 19c {:x} at slot {} trace{}",
                        s.frame, s.timelineFrame, k, s.prevAction350[k], a350, a358, a14, a19c, actorSlot, tr);
                s.prevAction350[k] = a350;
            }
            (void)a14;
            (void)a19c;
        }
    }
    // -1: not set, so the netplay profile decides.
    static const int environmentLockMode = [] {
        const char* v = std::getenv("TOX2_SPU_FRAME_LOCK");
        int mode = 0;
        if (v == nullptr || v[0] == '\0') return -1;
        if (v[0] == '0') {
            mode = 0;
        } else if (std::strcmp(v, "all") == 0) {
            mode = 2;
        } else if (std::strcmp(v, "hold") == 0) {
            mode = 3;
        } else         if (std::strcmp(v, "holdall") == 0) {
            mode = 4;
        } else if (std::strcmp(v, "gate") == 0) {
            mode = 5;
        } else {
            mode = 1;
        }
        if (mode != 0) {
            static const char* names[] = {"off", "slot0/release", "all/release", "slot0/hold", "all/hold", "gate"};
            logInfo("SPU FRAME LOCK: mode {} ({})", mode, names[mode]);
        }
        return mode;
    }();
    constexpr int kGateMode = 5;
    const int frameLockMode = environmentLockMode >= 0 ? environmentLockMode : (s.netplay ? kGateMode : 0);
    const bool allSlots = frameLockMode == 2 || frameLockMode == 4;
    const bool holdLock = frameLockMode == 3 || frameLockMode == 4;
    if (s.battleStarted && frameLockMode != 0 && (isSlot0 || allSlots)) {
        const auto start = std::chrono::steady_clock::now();
        constexpr auto kTimeout = std::chrono::milliseconds(100);
        std::uint64_t loops = 0;
        bool drained = false;
        GuestLock& lock2 = guestLock();
        auto runningWorkers = [&] {
            std::string running;
            for (std::uint32_t id : {0x01000001u, 0x01000002u, 0x01000003u, 0x01000005u, 0x01000006u}) {
                if (frameLockMode == 5 && id == 0x01000006u) continue;
                GuestThread* t = findThread(id);
                if (t != nullptr && t->state() == ThreadState::Running) {
                    if (!running.empty()) running += ",";
                    running += std::format("0x{:x}:{}", id, t->name());
                }
            }
            return running;
        };
        auto renderParked = [&] {
            if (frameLockMode != 5) return true;
            return g_renderWaiting.load(std::memory_order_acquire);
        };
        auto workersIdle = [&] {
            return renderParked() && runningWorkers().empty() &&
                   allGuestThreadsWithNamePrefixBlocked("SpursTLGraphicsSpursHdlr");
        };
        auto spuIdle = [&] {
            return holdLock ? allSpuThreadsWithNamePrefixBlocked("SpursTLGraphics") : allSpuThreadsBlocked();
        };
        if (lock2.heldByCurrentThread()) {
            lock.unlock();
            bool gateArmedNow = false;
            if (frameLockMode == 5 && !g_renderGateActive.load(std::memory_order_relaxed)) {
                g_renderGateActive.store(true, std::memory_order_release);
                gateArmedNow = true;
            }
            if (holdLock) {
                for (;;) {
                    std::this_thread::sleep_for(std::chrono::microseconds(100));
                    loops++;
                    if (spuIdle()) {
                        drained = true;
                        break;
                    }
                    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - start);
                    if (elapsed >= kTimeout) break;
                }
            } else {
                lock2.unlock();
                for (;;) {
                    std::this_thread::sleep_for(std::chrono::microseconds(200));
                    bool quiet = spuIdle() && workersIdle();
                    if (quiet) {
                        std::this_thread::sleep_for(std::chrono::microseconds(500));
                        quiet = spuIdle() && workersIdle();
                    }
                    lock2.lock();
                    loops++;
                    // SPU threads can still finish or start while this thread waits for the lock.
                    if (quiet && spuIdle() && workersIdle()) {
                        drained = true;
                        break;
                    }
                    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - start);
                    if (elapsed >= kTimeout) break;
                    lock2.unlock();
                }
            }
            const long waitedUs = static_cast<long>(std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - start).count());
            if (!drained) {
                GuestThread* rw = findThread(0x01000006u);
                const char* rwState = rw == nullptr ? "missing" : (rw->state() == ThreadState::Running ? "running" :
                        (rw->state() == ThreadState::Blocked ? "blocked" : "other"));
                logWarn("SPU FRAME LOCK: frame {} slot {} timeout after {} us ({} loops); SPU running:{} PPU running:{}; "
                        "render waiting={} 0x06={}",
                        s.frame, actorSlot, waitedUs, loops,
                        runningSpuThreadNames(nullptr).empty() ? " none" : (" " + runningSpuThreadNames(nullptr)),
                        runningWorkers().empty() ? " none" : (" " + runningWorkers()),
                        g_renderWaiting.load(), rwState);
            } else if (isSlot0 && (s.frame <= 5u || s.frame % 100u == 0u)) {
                logInfo("SPU FRAME LOCK: mode {} frame {} drained in {} us ({} loops)", frameLockMode, s.frame,
                        waitedUs, loops);
            }
            lock.lock();
            if (gateArmedNow) logInfo("SPU FRAME LOCK: gate armed at frame {} table 0x{:x}", s.frame, s.tableBase);
        }
    }
    if (!isSlot0 || !s.battleStarted) return;
    static const char* resetMode = std::getenv("TOX2_PVP_RESET_ENEMIES");
    static const bool resetModeSet = resetMode != nullptr && resetMode[0] != '\0';
    static const bool resetEveryFrame = resetModeSet && resetMode[0] != '0' && std::strcmp(resetMode, "once") != 0;
    const bool resetEnemies = resetModeSet ? resetMode[0] != '0' : s.netplay.load();
    const bool resetOnce = resetEnemies && !resetEveryFrame;
    if (resetEnemies && (!resetOnce || s.frame == 1u)) resetEnemyPositions(base, s.tableBase);
    if (s.syncBattle && s.frame == 1u) {
        // Start the RNG call counters at frame 1: the pre-battle load uses the same generators
        // a run-dependent number of times.
        for (auto& kv : s.rng) {
            kv.second.callsA = 0;
            kv.second.callsB = 0;
            kv.second.callsC = 0;
        }
        for (std::uint32_t k = 0; k < 4u; k++) {
            const std::uint32_t slot = s.tableBase + k * 0x800u;
            std::uint32_t st = 0;
            if (readWord(base, slot + 0x4cu, st) && st != 0u && process().memory.isCommitted(st + 0x4cu, 4u)) {
                tox2Write32(base, st + 0x4cu, 50u);
            }
        }
        if (s.enabled) logInfo("STATE SYNC: reset status roll");
        if (!s.rngFramePin) pinGlobalMtStates(base, "battle frame 1");
    }
    static const std::uint32_t settleUs = [] {
        const char* v = std::getenv("TOX2_HASH_SETTLE_US");
        if (v == nullptr || v[0] == '\0' || v[0] == '0') return 0u;
        const unsigned long n = std::strtoul(v, nullptr, 10);
        if (n > 0) logInfo("STATE HASH: settle {} us before hash", n);
        return static_cast<std::uint32_t>(std::min<unsigned long>(n, 1000000ul));
    }();
    if (settleUs != 0u) {
        lock.unlock();
        std::this_thread::sleep_for(std::chrono::microseconds(settleUs));
        lock.lock();
    }
    callOrderFrame(ctx, s.frame);
    // A test match begins again instead (stateHashAutostartHook).
    if (!testMatch() && matchView().phase == MatchPhase::Leaving) noteMatchDecided();
    noteFightFrame(fightFrame(s, base));
    // Step71b: the hash, the dump and their log lines run only with a hash file; the netplay profile
    // (harness without enabled) stops here.
    if (!s.enabled) return;
    Hasher all;
    all.u64(s.frame);
    std::array<std::uint64_t, 16> slotHashes{};
    for (std::uint32_t k = 0; k < 16u; k++) {
        slotHashes[k] = hashActor(base, s.tableBase + k * 0x800u, s.tableBase);
        all.u64(slotHashes[k]);
    }
    const GlobalRngInfo ginfo = hashGlobalRng(base);
    const GlobalStateInfo gstate = hashGlobals(base, s.tableBase);
    all.u32(ginfo.valid ? 1u : 0u);
    all.u64(ginfo.hash);
    all.u32(gstate.a != 0u ? 1u : 0u);
    all.u64(gstate.ha);
    all.u32(gstate.b != 0u ? 1u : 0u);
    all.u64(gstate.hb);
    all.u32(gstate.c != 0u ? 1u : 0u);
    all.u64(gstate.hc);
    if (s.frame == 1u) {
        logInfo("STATE HASH: global rng valid={} root=0x{:x} rng=0x{:x} hash={:016x}", ginfo.valid, ginfo.root,
                ginfo.rng, ginfo.hash);
        logInfo("STATE HASH: slot status fields 4c {:08x} {:08x} {:08x} {:08x}",
                [&] { std::uint32_t v = 0, st = 0; readWord(base, s.tableBase + 0x4cu, st); if (st) readWord(base, st + 0x4cu, v); return v; }(),
                [&] { std::uint32_t v = 0, st = 0; readWord(base, s.tableBase + 0x84cu, st); if (st) readWord(base, st + 0x4cu, v); return v; }(),
                [&] { std::uint32_t v = 0, st = 0; readWord(base, s.tableBase + 0x104cu, st); if (st) readWord(base, st + 0x4cu, v); return v; }(),
                [&] { std::uint32_t v = 0, st = 0; readWord(base, s.tableBase + 0x184cu, st); if (st) readWord(base, st + 0x4cu, v); return v; }());
        logInfo("STATE HASH: global state a=0x{:x} b=0x{:x} c=0x{:x} hashes {:016x} {:016x} {:016x}", gstate.a,
                gstate.b, gstate.c, gstate.ha, gstate.hb, gstate.hc);
    }
    writeDump(s, base);
    const std::uint32_t curR13 = static_cast<std::uint32_t>(ctx->gpr[13]);
    if (s.rng.find(curR13) == s.rng.end()) s.rng.emplace(curR13, RngThread{});
    std::vector<std::uint32_t> keys;
    keys.reserve(s.rng.size());
    for (const auto& entry : s.rng) keys.push_back(entry.first);
    std::sort(keys.begin(), keys.end());
    Hasher rngAll;
    std::string detail;
    for (const std::uint32_t r13 : keys) {
        std::string d;
        const std::uint64_t rh = hashRng(base, r13, s.rng[r13], &d);
        rngAll.u64(rh);
        if (s.frame <= 2u || s.frame % 300u == 0u) detail += " " + d;
    }
    all.u64(rngAll.h);
    std::string timeDetail;
    if (s.frame == 1u) {
        for (std::uint32_t src = 0; src < 4u; src++) {
            s.lastTimeCallers[src].clear();
            for (const auto& kv : s.timeCallers[src]) s.lastTimeCallers[src][kv.first] = kv.second.count;
        }
    } else {
        for (std::uint32_t src = 0; src < 4u; src++) {
            for (const auto& kv : s.timeCallers[src]) {
                const auto it = s.lastTimeCallers[src].find(kv.first);
                const std::uint64_t prev = it == s.lastTimeCallers[src].end() ? 0u : it->second;
                const std::uint64_t delta = kv.second.count - prev;
                if (delta > 0u) {
                    timeDetail += std::format("frame={} time{} lr=0x{:08x} r13=0x{:08x} n={}", s.frame, src,
                                              static_cast<std::uint32_t>(kv.first >> 32),
                                              static_cast<std::uint32_t>(kv.first & 0xffffffffu), delta);
                    if (s.traceTime) {
                        timeDetail += std::format(" first=0x{:x} last=0x{:x}", kv.second.first, kv.second.last);
                    }
                    timeDetail += "\n";
                }
            }
            s.lastTimeCallers[src].clear();
            for (const auto& kv : s.timeCallers[src]) s.lastTimeCallers[src][kv.first] = kv.second.count;
        }
    }
    std::string updDetail;
    if (s.traceUpd) {
        for (std::uint32_t i = 0; i < 9u; i++) {
            const std::uint64_t cur = g_updSiteCalls[i].load(std::memory_order_relaxed);
            const std::uint64_t delta = cur - s.lastUpdSite[i];
            s.lastUpdSite[i] = cur;
            if (delta > 0u || s.frame <= 2u) {
                updDetail += std::format("frame={} UPD call={:08x} n={}\n", s.frame, kUpdSites[i], delta);
            }
        }
        for (const auto& kv : s.updCallers) {
            const auto it = s.lastUpdCallers.find(kv.first);
            const std::uint64_t prev = it == s.lastUpdCallers.end() ? 0u : it->second;
            const std::uint64_t delta = kv.second - prev;
            if (delta > 0u || s.frame <= 2u) {
                updDetail += std::format("frame={} UPD fn=000333c8 lr=0x{:08x} n={}\n", s.frame, kv.first, delta);
            }
        }
        s.lastUpdCallers.clear();
        for (const auto& kv : s.updCallers) s.lastUpdCallers[kv.first] = kv.second;
    }
    if (s.file != nullptr) {
        std::string line = std::format("frame={} hash={:016x} rng={:016x}", s.frame, all.h, rngAll.h);
        for (std::uint32_t k = 0; k < 16u; k++) line += std::format(" s{}={:016x}", k, slotHashes[k]);
        const MatchView match = matchView();
        line += std::format(" rules={:016x} match={}/{}/{}{}/{}{}", hashFightValues(), static_cast<int>(match.phase),
                            match.round, match.choice[0], match.choice[1], match.locked[0], match.locked[1]);
        line += std::format(" gmt={:016x} gsh={:016x} t0={} t1={} t2={} t3={}\n", ginfo.hash,
                            gstate.ha ^ gstate.hb ^ gstate.hc, s.timeCounts[0], s.timeCounts[1], s.timeCounts[2],
                            s.timeCounts[3]);
        std::fwrite(line.data(), 1, line.size(), s.file);
        if (s.stateHashNoPtr) {
            std::array<std::uint64_t, 16> pSlot{};
            std::uint32_t skipped = 0u;
            Hasher pAll;
            pAll.u64(s.frame);
            for (std::uint32_t k = 0; k < 16u; k++) {
                pSlot[k] = hashActor(base, s.tableBase + k * 0x800u, s.tableBase, true, &skipped);
                pAll.u64(pSlot[k]);
            }
            const GlobalRngInfo pGinfo = hashGlobalRng(base, true);
            const GlobalStateInfo pGstate = hashGlobals(base, s.tableBase, true);
            pAll.u32(pGinfo.valid ? 1u : 0u);
            pAll.u64(pGinfo.hash);
            pAll.u32(pGstate.a != 0u ? 1u : 0u);
            pAll.u64(pGstate.ha);
            pAll.u32(pGstate.b != 0u ? 1u : 0u);
            pAll.u64(pGstate.hb);
            pAll.u32(pGstate.c != 0u ? 1u : 0u);
            pAll.u64(pGstate.hc);
            Hasher pRng;
            for (const std::uint32_t r13 : keys) {
                if (s.rng.find(r13) == s.rng.end()) continue;
                pRng.u64(hashRng(base, r13, s.rng[r13], nullptr, true));
            }
            pAll.u64(pRng.h);
            std::string pline = std::format("NOPTR frame={} hash={:016x} rng={:016x} skip {}", s.frame, pAll.h,
                                            pRng.h, skipped);
            for (std::uint32_t k = 0; k < 16u; k++) pline += std::format(" s{}={:016x}", k, pSlot[k]);
            pline += std::format(" gmt={:016x} gsh={:016x}\n", pGinfo.hash,
                                 pGstate.ha ^ pGstate.hb ^ pGstate.hc);
            std::fwrite(pline.data(), 1, pline.size(), s.file);
        }
        if (!timeDetail.empty()) std::fwrite(timeDetail.data(), 1, timeDetail.size(), s.file);
        if (!updDetail.empty()) {
            std::fwrite(updDetail.data(), 1, updDetail.size(), s.file);
            std::fflush(s.file);
        }
        if (!detail.empty()) {
            const std::string dline = std::format("frame={} RNG{}\n", s.frame, detail);
            std::fwrite(dline.data(), 1, dline.size(), s.file);
        }
        if (s.frame <= 2u || s.frame % 60u == 0u) std::fflush(s.file);
        if (s.fields != nullptr) {
            std::string detailLine = std::format("frame={}", s.frame);
            for (std::uint32_t k = 0; k < 16u; k++) {
                detailLine += std::format(" s{}[{}]", k, actorDetail(base, s.tableBase + k * 0x800u));
            }
            detailLine += "\n";
            std::fwrite(detailLine.data(), 1, detailLine.size(), s.fields);
            if (s.frame <= 2u || s.frame % 60u == 0u) std::fflush(s.fields);
        }
    }
    if (s.frame == 1u) logInfo("STATE HASH: frame 1 hash {:016x} rng {:016x} base 0x{:x}", all.h, rngAll.h, s.tableBase);
    if (s.frame % 600u == 0u) logInfo("STATE HASH: frame {} hash {:016x}", s.frame, all.h);
    if (s.rngFramePin &&
        (s.frame % 60u == 0u ||
         (s.poolHash && (s.frame <= 20u || (s.frame <= 120u && s.frame % 10u == 0u) ||
                         (s.frame >= 990u && s.frame <= 1018u))))) {
        // Step33 desync check over slots 0 and 1: gameplay fields only (no pointers, no addresses).
        Hasher dh;
        auto f32 = [&](std::uint32_t addr) {
            std::uint32_t v = 0;
            readWord(base, addr, v);
            dh.u32(v);
        };
        for (std::uint32_t k = 0; k < 2u; k++) {
            const std::uint32_t slot = s.tableBase + k * 0x800u;
            f32(slot + 0x14u);                                  // state id
            std::uint32_t status = 0;
            readWord(base, slot + 0x4cu, status);
            if (status != 0u && process().memory.isCommitted(status, 0x18u)) {
                f32(status + 0x10u);                            // HP
                f32(status + 0x14u);                            // TP
            } else {
                dh.u32(0u);
                dh.u32(0u);
            }
            for (std::uint32_t off : {0xe8u, 0xecu, 0xf0u, 0x100u, 0x104u, 0x108u, 0x10cu}) f32(slot + off);
            f32(slot + 0x350u);                                 // current action
            f32(slot + 0x358u);
        }
        if (s.poolHash) {
            const PoolInfo ph = hashPools(base, s.tableBase);
            dh.u64(ph.hash);
            logInfo("POOL CHECK frame {} sum {:016x} off {:016x} val {:016x} nodes {} slots {} bad {}", s.frame,
                    ph.hash, ph.offHash, ph.valHash, ph.nodes, ph.slots, ph.bad);
            if (s.frame <= 120u) logPoolNodes(base, s.tableBase, s.frame);
        }
        logInfo("DESYNC CHECK frame {} sum {:016x}", s.frame, dh.h);
    }
}

namespace {

std::uint32_t effectiveTimeCaller(Tox2PpuContext* ctx) {
    const std::uint32_t lr = static_cast<std::uint32_t>(ctx->lr);
    std::uint32_t caller = lr;
    // Every in-battle mftb goes through fn_0080a1c0 -> fn_0080a298. fn_0080a1c0 saves its
    // return address at [sp + 0x80]; use that caller so the log names the real call site.
    if (lr == 0x0080a1d0u) {
        const std::uint32_t ea = static_cast<std::uint32_t>(ctx->gpr[1]) + 0x80u;
        if (process().memory.isCommitted(ea, 8)) {
            const std::uint32_t outer = static_cast<std::uint32_t>(tox2Read64(process().memory.base(), ea));
            if (outer != 0u) caller = outer;
        }
    }
    return caller;
}

}  // namespace

namespace {

void recordTimeCall(State& s, std::uint32_t source, std::uint32_t caller, std::uint32_t r13, std::uint64_t value) {
    s.timeCounts[source]++;
    s.waitTally[std::make_tuple(source, caller, r13)]++;
    const std::uint64_t key = (static_cast<std::uint64_t>(caller) << 32) | r13;
    TimeStat& st = s.timeCallers[source][key];
    if (st.frame != s.frame) {
        st.frame = s.frame;
        st.first = value;
    }
    st.last = value;
    st.count++;
}

void logTimeChain(Tox2PpuContext* ctx, State& s, std::uint32_t source, std::uint32_t caller,
                  std::uint32_t r13, std::uint64_t value) {
    if (s.timeChainLo == 0u || s.frame < s.timeChainLo || s.frame > s.timeChainHi) return;
    std::uint32_t chain[10] = {caller, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    const std::uint64_t sp0 = ctx->gpr[1];
    std::uint64_t sp = sp0;
    std::uint8_t* base = process().memory.base();
    int n = 1;
    for (; n < 10; n++) {
        if (sp == 0u || (sp & 0xfu) != 0u || sp > 0xffffffffull ||
            !process().memory.isCommitted(static_cast<std::uint32_t>(sp), 8u)) break;
        const std::uint64_t prev = tox2Read64(base, static_cast<std::uint32_t>(sp));
        if (prev <= sp || prev - sp > 0x100000u || (prev & 0xfu) != 0u || prev > 0xffffffffull) break;
        const std::uint32_t retEa = static_cast<std::uint32_t>(prev + 16u);
        if (!process().memory.isCommitted(retEa, 8u)) break;
        chain[n] = static_cast<std::uint32_t>(tox2Read64(base, retEa));
        sp = prev;
    }
    std::string c;
    for (int i = 0; i < n; i++) c += std::format(" {:08x}", chain[i]);
    logInfo("TIMECHAIN frame {} src {} lr 0x{:08x} r13=0x{:08x} val 0x{:016x} sp=0x{:08x} chain{}",
            s.frame, source, caller, r13, value, static_cast<std::uint64_t>(sp0), c);
}

// TOX2_FIXED_CLOCK: one virtual wait clock for both the mftb and the system_time wait sites.
// Value = timelineFrame base (one 60 Hz frame per count) + this thread's wait-site reads * step.
// It is monotonic, independent of wall time and of other threads, and the mftb and system_time
// values convert to each other exactly (same ticks, 79.8 MHz timebase).
std::uint64_t fixedWaitTicksLocked(State& s, std::uint32_t r13) {
    if (s.fixedWaitReset && (s.fixedWaitFrame != s.timelineFrame || s.fixedWaitBattle != s.battleStarted)) {
        s.fixedWaitReads.clear();
        s.fixedWaitFrame = s.timelineFrame;
        s.fixedWaitBattle = s.battleStarted;
    }
    const std::uint64_t n = ++s.fixedWaitReads[r13];
    return s.timelineFrame * (kTimebaseFrequency / 60u) + n * kFixedStepMftbTicks;
}

// Step61 (TOX2_TRACE_S57_WAIT): guest stack return-address chain for an S57Q wait-site read line.
std::string waitTraceChain(const Tox2PpuContext* ctx) {
    std::string out;
    std::uint8_t* base = process().memory.base();
    std::uint64_t sp = ctx->gpr[1];
    for (int n = 0; n < 8; n++) {
        if (sp == 0u || (sp & 0xfu) != 0u || sp > 0xffffffffull ||
            !process().memory.isCommitted(static_cast<std::uint32_t>(sp), 8u))
            break;
        const std::uint64_t prev = tox2Read64(base, static_cast<std::uint32_t>(sp));
        if (prev <= sp || prev - sp > 0x100000u || (prev & 0xfu) != 0u || prev > 0xffffffffull) break;
        const std::uint32_t retEa = static_cast<std::uint32_t>(prev + 16u);
        if (!process().memory.isCommitted(retEa, 8u)) break;
        out += std::format(" {:08x}", static_cast<std::uint32_t>(tox2Read64(base, retEa)));
        sp = prev;
    }
    return out;
}

// Step61 (TOX2_TRACE_S57_WAIT): one S57Q line per traced pre-battle wait-site read (mftb and system_time hooks).
void s57LogWaitRead(State& s, const Tox2PpuContext* ctx, std::uint32_t r13, std::uint32_t caller,
                    std::uint64_t v, bool fromSystemTime) {
    if (!s.enabled || !s.s57WaitTrace || tox2S57On == 0u || s.battleStarted) return;
    const std::uint32_t tick = static_cast<std::uint32_t>(s.wxPreTicks);
    const bool want = (r13 == 0x0121852cu && tick <= 2u) || (r13 == 0x01217060u && tick <= 4u);
    if (!want) return;
    std::uint64_t n = 0;
    const auto it = s.fixedWaitReads.find(r13);
    if (it != s.fixedWaitReads.end()) n = it->second;
    const std::string chain = waitTraceChain(ctx);
    logInfo("S57Q tick {} r13 {:08x} n {} {}caller {:08x} lr {:08x} v {:016x} r3 {:08x} r4 {:08x} r5 {:08x} r6 {:08x} chain{}",
            tick, r13, n, fromSystemTime ? "src ST " : "", caller, static_cast<std::uint32_t>(ctx->lr),
            static_cast<std::uint64_t>(v), static_cast<std::uint32_t>(ctx->gpr[3]), static_cast<std::uint32_t>(ctx->gpr[4]),
            static_cast<std::uint32_t>(ctx->gpr[5]), static_cast<std::uint32_t>(ctx->gpr[6]), chain);
}

}  // namespace

// Step63 (TOX2_TRACE_S57_WATCH): pre-battle write watch on [e+0xc] for the entries whose ready tick
// or binding differs between H1 and H2 in Step62.
//   S57X  every guest write that changes [e+0xc] of a watched entry: tick, thread, size, ea, old/new
//         word, writer fn/lr, r13, sp and the guest stack backchain.
//   S57N  first nonzero write per watched entry: tick, thread, owner o, o pool slot (chunk, item
//         index, slot), new c = [e+0xc] and the first 0x20 bytes at c.
constexpr std::uint32_t kS57WatchEs[] = {0x32f4968cu, 0x32f49700u, 0x32f49774u, 0x32f497e8u, 0x32f4a33cu,
                                         0x32f4a3b0u, 0x32f4af78u, 0x32f4a0f8u, 0x32f43c60u, 0x32f4a2c8u};
constexpr std::size_t kS57WatchCount = sizeof(kS57WatchEs) / sizeof(kS57WatchEs[0]);
constexpr bool s57WatchRangeOk() {
    for (const std::uint32_t e : kS57WatchEs) {
        if (e + 0xcu < TOX2_S57_WATCH_LO || e + 0x10u > TOX2_S57_WATCH_HI) return false;
    }
    return true;
}
static_assert(s57WatchRangeOk(), "Step63 watched entries must lie inside TOX2_S57_WATCH_LO..TOX2_S57_WATCH_HI");
constexpr std::uint64_t kS57WatchCap = 50000ull;
std::atomic<std::uint64_t> g_s57WatchSeq{0};
std::mutex g_s57WatchMutex;
bool g_s57WatchNonzero[kS57WatchCount] = {};

// o pool slot for the 0x16e0-stride instance pool: pool object at [0x010c08c0]+0xc84, stride
// [pool+0x28], align [pool+0x2c]; chunk list sentinel at pool+0x20 (next at [node+0]), chunks are in
// allocation order (oldest first); chunk data starts at chunk + ((align + 0x1b) & ~(align - 1)) and
// holds (0xfff0 - dataOff) / stride items. Returns the slot number, or -1 when o is not found.
int s57PoolSlot(const std::uint8_t* base, std::uint32_t o, int* chunkIdxOut, int* idxOut) {
    const std::uint32_t mgr = s57Raw32(base, 0x010c08c0u);
    if (mgr == 0u) return -1;
    const std::uint32_t pool = mgr + 0xc84u;
    const std::uint32_t stride = s57Raw32(base, pool + 0x28u);
    const std::uint32_t align = s57Raw32(base, pool + 0x2cu);
    if (stride == 0u || align == 0u || (align & (align - 1u)) != 0u) return -1;
    const std::uint32_t dataOff = (align + 0x1bu) & ~(align - 1u);
    if (dataOff >= 0xfff0u) return -1;
    const std::uint32_t perChunk = (0xfff0u - dataOff) / stride;
    if (perChunk == 0u) return -1;
    const std::uint32_t sentinel = pool + 0x20u;
    std::uint32_t chunks[128];
    std::size_t n = 0;
    for (std::uint32_t c = s57Raw32(base, sentinel); c != 0u && c != sentinel && n < 128; c = s57Raw32(base, c))
        chunks[n++] = c;
    for (std::size_t i = 0; i < n; i++) {
        const std::uint32_t data = chunks[i] + dataOff;
        if (o < data) continue;
        const std::uint32_t d = o - data;
        if (d % stride != 0u) continue;
        const std::uint32_t k = d / stride;
        if (k >= perChunk) continue;
        if (chunkIdxOut != nullptr) *chunkIdxOut = static_cast<int>(i);
        if (idxOut != nullptr) *idxOut = static_cast<int>(k);
        return static_cast<int>(i * perChunk + k);
    }
    return -1;
}

void s57WatchWrite(const std::uint8_t* base, std::uint32_t size, std::uint32_t ea, std::uint64_t value) {
    if (base == nullptr || size == 0u || size > 8u) return;
    State& s = state();
    if (!s.enabled || !s.s57WatchTrace || s.battleStarted) return;
    if (g_s57WatchSeq.load(std::memory_order_relaxed) >= kS57WatchCap) return;
    for (std::size_t i = 0; i < kS57WatchCount; i++) {
        const std::uint32_t tgt = kS57WatchEs[i] + 0xcu;
        const std::uint64_t lo = ea;
        const std::uint64_t hi = lo + size;
        if (hi <= tgt || lo >= static_cast<std::uint64_t>(tgt) + 4u) continue;
        const std::uint32_t oldWord = s57Raw32(base, tgt);
        std::uint32_t newWord = oldWord;
        for (std::uint32_t j = 0u; j < size; j++) {
            const std::uint64_t a = lo + j;
            if (a < tgt || a >= static_cast<std::uint64_t>(tgt) + 4u) continue;
            const std::uint8_t byte = static_cast<std::uint8_t>((value >> (8u * (size - 1u - j))) & 0xffu);
            const std::uint32_t shift = 8u * (3u - static_cast<std::uint32_t>(a - tgt));
            newWord = (newWord & ~(0xffu << shift)) | (static_cast<std::uint32_t>(byte) << shift);
        }
        if (newWord == oldWord) continue;
        const std::uint64_t n = g_s57WatchSeq.fetch_add(1u, std::memory_order_relaxed) + 1u;
        if (n > kS57WatchCap) return;
        std::uint32_t fn = 0, lr = 0, r13 = 0, sp = 0, th = 0;
        std::string chain;
        if (tox2CurCtx != nullptr) {
            fn = static_cast<std::uint32_t>(tox2CurCtx->trace[(tox2CurCtx->trace_pos - 1u) & (kTox2TraceSize - 1u)]);
            lr = static_cast<std::uint32_t>(tox2CurCtx->lr);
            r13 = static_cast<std::uint32_t>(tox2CurCtx->gpr[13]);
            sp = static_cast<std::uint32_t>(tox2CurCtx->gpr[1]);
            chain = waitTraceChain(tox2CurCtx);
        }
        if (GuestThread* ct = currentThread()) th = ct->id();
        const std::uint32_t tick = static_cast<std::uint32_t>(s.wxPreTicks);
        logInfo("S57X n {} tick {} e {:08x} tgt {:08x} sz {} ea {:08x} old {:08x} new {:08x} th {:08x} fn {:08x} lr {:08x} r13 {:08x} sp {:08x} chain{}",
                n, tick, kS57WatchEs[i], tgt, size, ea, oldWord, newWord, th, fn, lr, r13, sp, chain);
        if (newWord == 0u) continue;
        bool first = false;
        {
            const std::lock_guard<std::mutex> lock(g_s57WatchMutex);
            first = !g_s57WatchNonzero[i];
            g_s57WatchNonzero[i] = true;
        }
        if (!first) continue;
        const std::uint32_t e = kS57WatchEs[i];
        const std::uint32_t o = s57FindOwner(base, e);
        int chunkIdx = -1, idx = -1;
        const int slot = s57PoolSlot(base, o, &chunkIdx, &idx);
        std::string cw;
        for (std::uint32_t off = 0u; off < 0x20u; off += 4u) cw += std::format(" {:08x}", s57Raw32(base, newWord + off));
        logInfo("S57N tick {} e {:08x} o {:08x} opool {} ochunk {} oidx {} c {:08x} cw{} th {:08x}", tick, e, o, slot,
                chunkIdx, idx, newWord, cw, th);
    }
}

// Step69 (TOX2_TRACE_P2), part 1 of the P2 pair: range-filtered write watch on the part pool element
// block and on the pool node storage block, armed at actor table load and off when battle frame 2 starts.
// One line per changed 4-byte word with the writer fn/lr/chain (same fields as S57X).
std::uint32_t p2Raw32(const std::uint8_t* base, std::uint32_t ea) {
    std::uint32_t raw = 0;
    std::memcpy(&raw, base + ea, sizeof raw);
    return __builtin_bswap32(raw);
}

void p2Log(const std::uint8_t* base, char kind, std::uint32_t off, std::uint32_t woff, std::uint32_t size,
           std::uint32_t ea, std::uint32_t oldWord, std::uint32_t newWord) {
    (void)base;
    if (oldWord == newWord) return;
    const std::uint64_t n = g_p2Seq.fetch_add(1u, std::memory_order_relaxed) + 1u;
    if (n > kP2Cap) return;
    std::uint32_t fn = 0, lr = 0, r13 = 0, sp = 0, th = 0;
    std::string chain;
    if (tox2CurCtx != nullptr) {
        fn = static_cast<std::uint32_t>(tox2CurCtx->trace[(tox2CurCtx->trace_pos - 1u) & (kTox2TraceSize - 1u)]);
        lr = static_cast<std::uint32_t>(tox2CurCtx->lr);
        r13 = static_cast<std::uint32_t>(tox2CurCtx->gpr[13]);
        sp = static_cast<std::uint32_t>(tox2CurCtx->gpr[1]);
        chain = waitTraceChain(tox2CurCtx);
    }
    if (GuestThread* ct = currentThread()) th = ct->id();
    const std::uint32_t tick = g_p2Tick.load(std::memory_order_relaxed);
    logInfo("P2W n {} tick {} {} {:x} w {:02x} sz {} ea {:08x} old {:08x} new {:08x} th {:08x} fn {:08x} lr {:08x} r13 {:08x} sp {:08x} chain{}",
            n, tick, kind, off, woff, size, ea, oldWord, newWord, th, fn, lr, r13, sp, chain);
}

void p2WatchWrite(const std::uint8_t* base, std::uint32_t size, std::uint32_t ea, std::uint64_t value) {
    if (base == nullptr || size == 0u || size > 8u) return;
    if (g_p2Seq.load(std::memory_order_relaxed) >= kP2Cap) return;
    const std::uint32_t pb = g_p2PoolBase.load(std::memory_order_relaxed);
    if (pb == 0u) return;
    for (std::uint32_t j = 0u; j < size;) {
        const std::uint32_t aw = (ea + j) & ~3u;
        const std::uint32_t wrel = aw - pb;
        const bool elem = wrel < kP2ElemHiRel || wrel >= (0u - kP2ElemLoRel);
        const bool node = wrel >= (0u - kP2NodeLoRel) && wrel < (0u - kP2NodeHiRel);
        if (elem || node) {
            std::uint32_t newWord = 0u;
            for (std::uint32_t k = 0u; k < 4u; k++) {
                const std::uint32_t a = aw + k;
                std::uint32_t byte = 0u;
                if (a >= ea && a < ea + size) {
                    byte = static_cast<std::uint32_t>((value >> (8u * (size - 1u - (a - ea)))) & 0xffu);
                } else {
                    byte = base[a];
                }
                newWord = (newWord << 8) | byte;
            }
            const std::uint32_t oldWord = p2Raw32(base, aw);
            if (elem) p2Log(base, 'E', wrel & ~0x7fu, wrel & 0x7fu, size, aw, oldWord, newWord);
            else p2Log(base, 'N', wrel - (0u - kP2NodeLoRel), wrel & 3u, size, aw, oldWord, newWord);
        }
        j = (aw + 4u) - ea;
    }
}

void p2WatchVec(const std::uint8_t* base, std::uint32_t ea, Tox2U8x16 bytes) {
    if (base == nullptr) return;
    if (g_p2Seq.load(std::memory_order_relaxed) >= kP2Cap) return;
    const std::uint32_t pb = g_p2PoolBase.load(std::memory_order_relaxed);
    if (pb == 0u) return;
    for (std::uint32_t w = 0u; w < 4u; w++) {
        const std::uint32_t aw = ea + w * 4u;
        const std::uint32_t wrel = aw - pb;
        const bool elem = wrel < kP2ElemHiRel || wrel >= (0u - kP2ElemLoRel);
        const bool node = wrel >= (0u - kP2NodeLoRel) && wrel < (0u - kP2NodeHiRel);
        if (!elem && !node) continue;
        const std::uint32_t newWord = (static_cast<std::uint32_t>(bytes[w * 4u]) << 24) |
                                      (static_cast<std::uint32_t>(bytes[w * 4u + 1u]) << 16) |
                                      (static_cast<std::uint32_t>(bytes[w * 4u + 2u]) << 8) |
                                      static_cast<std::uint32_t>(bytes[w * 4u + 3u]);
        const std::uint32_t oldWord = p2Raw32(base, aw);
        if (elem) p2Log(base, 'E', wrel & ~0x7fu, wrel & 0x7fu, 16u, aw, oldWord, newWord);
        else p2Log(base, 'N', wrel - (0u - kP2NodeLoRel), wrel & 3u, 16u, aw, oldWord, newWord);
    }
}

// Step69 (TOX2_TRACE_P2), part 2: proof read at 1015. At fn_000dc2b4 entry in battle frames 1010..1017 log
// r3..r6; an argument that points into the element or node block gets its pool offset, and for an element
// its 8 watched words at that moment (match the elem offset against the POOLNODE lines).
void p2ProofEntry(Tox2PpuContext* ctx, const std::uint8_t* base) {
    State& s = state();
    if (!s.enabled || !s.traceP2 || !s.battleStarted || s.frame < 1010u || s.frame > 1017u || ctx == nullptr ||
        base == nullptr) {
        return;
    }
    const std::uint32_t pb = g_p2PoolBase.load(std::memory_order_relaxed);
    if (pb == 0u) return;
    static std::atomic<std::uint64_t> seq{0};
    const std::uint64_t n = seq.fetch_add(1u, std::memory_order_relaxed) + 1u;
    if (n > 20000u) return;
    std::uint32_t th = 0u;
    if (GuestThread* ct = currentThread()) th = ct->id();
    logInfo("P2D n {} frame {} tick {} th {:08x} lr {:08x} r3 {:08x} r4 {:08x} r5 {:08x} r6 {:08x} sp {:08x} chain{}", n,
            s.frame, g_p2Tick.load(std::memory_order_relaxed), th, static_cast<std::uint32_t>(ctx->lr),
            static_cast<std::uint32_t>(ctx->gpr[3]), static_cast<std::uint32_t>(ctx->gpr[4]),
            static_cast<std::uint32_t>(ctx->gpr[5]), static_cast<std::uint32_t>(ctx->gpr[6]),
            static_cast<std::uint32_t>(ctx->gpr[1]), waitTraceChain(ctx));
    for (std::uint32_t r = 3u; r <= 6u; r++) {
        const std::uint32_t v = static_cast<std::uint32_t>(ctx->gpr[r]);
        const std::uint32_t rel = v - pb;
        const bool elem = rel < kP2ElemHiRel || rel >= (0u - kP2ElemLoRel);
        const bool node = rel >= (0u - kP2NodeLoRel) && rel < (0u - kP2NodeHiRel);
        if (elem) {
            const std::uint32_t eoff = rel & ~0x7fu;
            std::string w;
            for (std::uint32_t off : {0x30u, 0x34u, 0x38u, 0x40u, 0x44u, 0x48u, 0x5cu, 0x68u}) {
                w += std::format(" {:08x}", p2Raw32(base, pb + eoff + off));
            }
            logInfo("P2D ARG n {} r{} {:08x} ELEM {:x} w {:02x} words{}", n, r, v, eoff, rel & 0x7fu, w);
        } else if (node) {
            logInfo("P2D ARG n {} r{} {:08x} NODE {:x}", n, r, v, rel - (0u - kP2NodeLoRel));
        }
    }
}

std::uint64_t stateHashMftbHook(Tox2PpuContext* ctx, std::uint64_t real) {
    if (ctx == nullptr) return real;
    State& s = state();
    if (!s.enabled && !s.frameClock) return real;  // code review: no lock when every clock/hash switch is off
    std::unique_lock<std::recursive_mutex> lock(s.mutex);
    const std::uint32_t r13 = static_cast<std::uint32_t>(ctx->gpr[13]);
    const std::uint32_t caller = effectiveTimeCaller(ctx);
    auto ret = [&](std::uint64_t v) -> std::uint64_t {
        if (s.enabled) recordTimeCall(s, 0, caller, r13, v);
        if (s.enabled) logTimeChain(ctx, s, 0, caller, r13, v);
        if (s.enabled) step48WaitLog(s, ctx, caller, r13, v);
        if (s.enabled) s50MftbLog(s, ctx, caller, r13, v);
        if (s.enabled) s56MftbLog(s, ctx, caller, r13, v);
        return v;
    };
    if (!s.frameClock) return ret(real);
    // The dt sites: fn_00893ea0 (returns elapsed dt) and fn_00893f9c (stores the timestamp) on
    // both frame loops, plus fn_003867d0's own dt. Wait loops stay on the real clock.
    const bool managerSite = caller == 0x00893ec0u || caller == 0x00893facu;
    const bool mainSite = r13 == 0x01217060u && managerSite;
    const bool workerSite = r13 == 0x01217bb8u && managerSite;
    const bool sceneSite = r13 == 0x01217060u && caller == 0x00386828u;
    // Wait loops and profiler helpers stay on the real clock unless TOX2_FIXED_CLOCK is on.
    const bool waitSite = caller == 0x00899df4u || caller == 0x00899c98u || caller == 0x0080de50u ||
                          caller == 0x0080debcu || caller == 0x0080dec8u;
    const bool otherSite = s.frameClockAll && !waitSite;
    if (s.fixedWaitClock && waitSite) {
        // TOX2_FIXED_CLOCK: each wait-site read adds one fixed step on the shared virtual wait clock,
        // so a busy-wait on the clock ends after a fixed number of reads.
        if (s.timelineFrame == 0u) return ret(real);
        const std::uint64_t v = fixedWaitTicksLocked(s, r13);
        s57LogWaitRead(s, ctx, r13, caller, v, false);
        return ret(v);
    }
    if (!mainSite && !workerSite && !sceneSite && !otherSite) {
        if (s.frameClockAll) s.otherClock.lastReal = real;
        return ret(real);
    }
    // Render/worker gate (TOX2_SPU_FRAME_LOCK=gate): park the 0x01000006 frame loop at its slot-0 dt
    // read while no submitted frame is waiting (submit counter q+0xc minus completed counter fo+0x124
    // is below 2), and run a pass when a submitted frame waits. The worker loop sets completed to the
    // latest submit, so a burst of submits shares one pass. Kept before the zeroClock/frame-time
    // early return: with TOX2_FRAME_TIME on the worker takes this path too.
    // Battle end: a park longer than any battle frame (kGateParkEndUs) turns the gate off. The next
    // slot-0 boundary arms it again.
    if (workerSite && caller == 0x00893ec0u && s.frame != 0u && g_renderGateActive.load(std::memory_order_acquire)) {
        constexpr std::uint64_t kGateParkEndUs = 500000u;
        auto parkStart = std::chrono::steady_clock::now();
        for (;;) {
            // The battle thread submits nothing while it waits for the other player of an online fight.
            if (waitingForOpponent().count() != 0) parkStart = std::chrono::steady_clock::now();
            const std::uint8_t* b = process().memory.base();
            const std::uint32_t fo = tox2Read32(b, 0x010c65b8u);
            const std::uint32_t q = tox2Read32(b, 0x010c65b4u);
            const std::uint32_t submitted = tox2Read32(b, q + 0x0cu);
            const std::uint32_t completed = tox2Read32(b, fo + 0x124u);
            const std::uint64_t parkedUs = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - parkStart).count());
            if (submitted - completed >= 2u) break;
            if (!g_renderGateActive.load(std::memory_order_acquire)) break;  // endFixedFight()
            if (parkedUs >= kGateParkEndUs) {
                g_renderGateActive.store(false, std::memory_order_release);
                logInfo("SPU FRAME LOCK: gate off: parked {} us with no frame submit (frame {} pending {})",
                        parkedUs, s.frame, submitted - completed);
                break;
            }
            g_renderWaiting.store(true, std::memory_order_release);
            lock.unlock();
            GuestLock& gl = guestLock();
            const bool held = gl.heldByCurrentThread();
            if (held) gl.unlock();
            std::this_thread::sleep_for(std::chrono::microseconds(200));
            if (held) gl.lock();
            lock.lock();
        }
        g_renderWaiting.store(false, std::memory_order_release);
    }
    static const bool preFreeze = [] {
        const char* v = std::getenv("TOX2_PREBATTLE_FREEZE");
        return v != nullptr && v[0] != '\0' && v[0] != '0';
    }();
    if (preFreeze && !s.battleStarted && s.tableBase != 0u) {
        // Hold all virtual clocks constant before the battle starts, so that load-time
        // frame-count differences cannot advance animation or object state.
        ClockDomain& d = mainSite ? s.mainClock : (workerSite ? s.workerClock : (sceneSite ? s.sceneClock : s.otherClock));
        if (!d.anchored) {
            d.base = d.lastReal != 0u ? d.lastReal : real;
            d.lastReal = real;
            d.anchored = true;
            logInfo("FRAME CLOCK: prebattle freeze anchor base=0x{:016x}", d.base);
        }
        return ret(d.base);
    }
    if (s.zeroClock) {
        // Pure frame clock: value depends only on the timeline frame, never on wall time.
        // TOX2_FRAME_TIME keeps the prebattle timeline continuous (start 0 at the actor
        // table) so prebattle stamps and battle stamps share the same scale.
        if (s.frameTime) {
            if (s.timelineFrame == 0u) return ret(real);
            return ret(s.timelineFrame * (kTimebaseFrequency / 60u));
        }
        if (s.frame == 0u) return ret(real);
        return ret(s.frame * (kTimebaseFrequency / 60u));
    }
    if (otherSite && !mainSite && !workerSite && !sceneSite) {
        if (s.timelineFrame == 0u) {
            s.otherClock.lastReal = real;
            return ret(real);
        }
        if (!s.otherClock.anchored) {
            s.otherClock.base = s.otherClock.lastReal != 0u ? s.otherClock.lastReal : real;
            s.otherClock.anchored = true;
            logInfo("FRAME CLOCK: other anchored base=0x{:016x} frame {} caller=0x{:08x}", s.otherClock.base,
                    s.timelineFrame, caller);
        }
        return ret(s.otherClock.base + s.timelineFrame * (kTimebaseFrequency / 60u));
    }
    ClockDomain& domain = mainSite ? s.mainClock : (workerSite ? s.workerClock : s.sceneClock);
    // The main and scene clocks start when the battle actor table first appears, so the intro
    // delay before battleReady is counted in frames, not wall time. The worker clock keeps its
    // battle-frame anchor.
    const std::uint64_t clockFrame = (mainSite || sceneSite) ? s.timelineFrame : s.frame;
    if (clockFrame == 0u) {
        // Keep the real clock before the timeline; remember the last timestamp the game stored.
        if ((mainSite && caller == 0x00893facu) || (workerSite && caller == 0x00893facu) || sceneSite) {
            domain.lastReal = real;
        } else if (domain.lastReal == 0u) {
            domain.lastReal = real;
        }
        return ret(real);
    }
    if (!domain.anchored) {
        domain.base = domain.lastReal != 0u ? domain.lastReal : real;
        domain.anchored = true;
        logInfo("FRAME CLOCK: {} anchored base=0x{:016x} frame {}", mainSite ? "main" : (workerSite ? "worker" : "scene"),
                domain.base, clockFrame);
    }
    constexpr std::uint64_t kTicksPerFrame = kTimebaseFrequency / 60u;  // measured 60.0 frames/s
    return ret(domain.base + clockFrame * kTicksPerFrame);
}

void stateHashTimeHook(Tox2PpuContext* ctx, std::uint32_t source, std::uint64_t value) {
    if (source >= 4u || ctx == nullptr) return;
    State& s = state();
    if (!s.enabled) return;
    const std::lock_guard<std::recursive_mutex> lock(s.mutex);
    const std::uint32_t r13 = static_cast<std::uint32_t>(ctx->gpr[13]);
    const std::uint32_t caller = source == 0u ? effectiveTimeCaller(ctx) : static_cast<std::uint32_t>(ctx->lr);
    recordTimeCall(s, source, caller, r13, value);
    logTimeChain(ctx, s, source, caller, r13, value);
    if (source == 1u || source == 2u) s50SysTimeLog(s, ctx, source, caller, r13, value);
    if (source == 1u || source == 2u) s56SysTimeLog(s, ctx, source, caller, r13, value);
    // TOX2_TRACE_TIME: identify the two usleep-loop threads (lr 0x008071c4) by their call chain.
    // Two logged calls per (frame, r13), frames 1-25.
    if (s.traceTime && source == 3u && caller == 0x008071c4u && s.battleStarted && s.frame >= 1u &&
        s.frame <= 25u) {
        const std::uint64_t key = (s.frame << 32) | r13;
        if (s.usleepLogged[key] < 2u) {
            s.usleepLogged[key]++;
            std::uint32_t chain[8] = {caller, 0, 0, 0, 0, 0, 0, 0};
            const std::uint64_t sp0 = ctx->gpr[1];
            std::uint64_t sp = sp0;
            std::uint8_t* base = process().memory.base();
            int n = 1;
            for (; n < 8; n++) {
                if (sp == 0u || (sp & 0xfu) != 0u || sp > 0xffffffffull ||
                    !process().memory.isCommitted(static_cast<std::uint32_t>(sp), 8u)) break;
                const std::uint64_t prev = tox2Read64(base, static_cast<std::uint32_t>(sp));
                if (prev <= sp || prev - sp > 0x100000u || (prev & 0xfu) != 0u || prev > 0xffffffffull) break;
                const std::uint32_t retEa = static_cast<std::uint32_t>(prev + 16u);
                if (!process().memory.isCommitted(retEa, 8u)) break;
                chain[n] = static_cast<std::uint32_t>(tox2Read64(base, retEa));
                sp = prev;
            }
            std::string c;
            for (int i = 0; i < n; i++) c += std::format(" {:08x}", chain[i]);
            logInfo("USLEEP SITE frame {} r13=0x{:08x} value={} sp=0x{:x} chain{}", s.frame, r13, value,
                    static_cast<std::uint64_t>(sp0), c);
        }
    }
}

std::uint64_t stateHashGuestSystemTimeHook(Tox2PpuContext* ctx, std::uint64_t hookedUs) {
    State& s = state();
    if (s.fixedWaitClock && ctx != nullptr) {
        const std::uint32_t caller = static_cast<std::uint32_t>(ctx->lr);
        if (caller == 0x0095512cu || caller == 0x009551d8u) {
            const std::uint32_t r13 = static_cast<std::uint32_t>(ctx->gpr[13]);
            std::uint64_t ticks = 0;
            {
                const std::lock_guard<std::recursive_mutex> lock(s.mutex);
                if (s.timelineFrame == 0u) return hookedUs;
                ticks = fixedWaitTicksLocked(s, r13);
                s57LogWaitRead(s, ctx, r13, caller, ticks, true);
            }
            return (ticks * 1000000ull) / kTimebaseFrequency;
        }
    }
    return hookedUs;
}

std::uint64_t stateHashSystemTimeHook(std::uint64_t realUs) {
    State& s = state();
    if (!s.frameTime) return realUs;
    std::uint64_t frame = 0;
    {
        const std::lock_guard<std::recursive_mutex> lock(s.mutex);
        frame = s.timelineFrame;
    }
    if (frame == 0u) return realUs;
    return (frame * 1000000ull) / 60ull;
}

void stateHashFlipHook(std::uint64_t flip) {
    State& s = state();
    if (!s.enabled) return;
    const std::lock_guard<std::recursive_mutex> lock(s.mutex);
    g_s57Flip.store(flip, std::memory_order_relaxed);
    if (s.file == nullptr) return;
    if (traceStep46On()) logInfo("S46P flip {} frame {}", flip, g_traceFrame.load(std::memory_order_relaxed));
    std::vector<std::uint32_t> keys;
    keys.reserve(s.rng.size());
    for (const auto& entry : s.rng) keys.push_back(entry.first);
    std::sort(keys.begin(), keys.end());
    std::string line = std::format("flip={}", flip);
    for (const std::uint32_t r13 : keys) {
        const RngThread& t = s.rng[r13];
        line += std::format(" r{:08x}={}/{}", r13, t.callsA, t.callsB);
    }
    line += "\n";
    std::fwrite(line.data(), 1, line.size(), s.file);
    if (flip % 60u == 0u) std::fflush(s.file);
}

namespace {

void beginTestMatch() {
    setPvpHpPercent(testMatch()->hp_percent);
    setPvpLocalVsBattle(true);
    setPvpLocalVsDuel(true);
    setMatchStarter([] {
        setPvpHideEnemies(true);
        requestPvpPlaceP2();
        requestPvpHpRefill();
        resetPvpScore();
        setPvpRounds(true);
        requestPvpRoundReset();
        logInfo("PVP AUTOSTART: test match on");
    });
    beginMatchFlow(false, testMatch()->rounds);
}

}  // namespace

void stateHashAutostartHook(uint8_t* base, uint32_t actor) {
    (void)base;
    (void)actor;
    static const bool enabled = [] {
        const char* v = std::getenv("TOX2_PVP_AUTOSTART");
        return v != nullptr && v[0] != '\0' && v[0] != '0';
    }();
    if (!enabled) return;
    // A test match nobody wants to repeat would leave the players standing there.
    if (testMatch() && matchView().phase == MatchPhase::Leaving) beginTestMatch();
    static bool done = false;
    if (done) return;
    done = true;
    setPvpFreeze(true);
    {
        static const bool hide = [] {
            const char* v = std::getenv("TOX2_PVP_HIDE");
            return v != nullptr && v[0] != '\0' && v[0] != '0';
        }();
        if (hide) {
            setPvpHideEnemies(true);
            logInfo("PVP AUTOSTART: hide enemies on");
        }
    }
    setPvpSideline(true);
    for (std::uint32_t slot = 0; slot < kPvpPartySlots; slot++) setPvpHostile(slot, slot == pvpPlayer2Slot());
    if (testMatch()) {
        beginTestMatch();
    } else {
        requestPvpHpRefill();
        resetPvpScore();
        setPvpRounds(true);
        setPvpRoundsToWin(2);
        requestPvpRoundReset();
    }
    if (!pvpCharactersOn()) {
        const bool ok = setPvpCharacters(true, "pvp-characters.bin");
        logInfo("PVP AUTOSTART: characters {}", ok ? "on" : "not loaded (pvp-characters.bin missing)");
    }
    logInfo("PVP AUTOSTART: match armed");
}

void stateHashThreadSwitchHook(std::uint32_t threadId, std::uint32_t r13, bool in) {
    if (!traceStep45On()) return;
    if (!state().enabled) return;
    const std::lock_guard<std::mutex> lock(g_threadSwitchMutex);
    const std::uint64_t frame = g_traceFrame.load(std::memory_order_relaxed);
    if (frame < 980u || frame > 1016u) return;
    g_threadSwitchEvents[frame].push_back({++g_threadSwitchSeq, threadId, r13, in});
}

std::uint64_t stateHashBattleFrame() { return g_traceFrame.load(std::memory_order_relaxed); }

std::chrono::steady_clock::time_point matchNow() {
    const std::uint64_t frame = g_timelineFrame.load(std::memory_order_relaxed);
    if (frame == 0u) return std::chrono::steady_clock::now();
    // Far later than any time of the real clock, so that everything noted before the fight counts as long ago.
    constexpr std::chrono::hours kStart{24 * 365 * 100};
    return std::chrono::steady_clock::time_point(kStart + std::chrono::microseconds(frame * 1000000u / 60u));
}

bool matchClockPending() { return state().frameClock && stateHashBattleFrame() == 0u; }

namespace {

// Puts what belongs to one battle back to how it was before the first one. The caller holds the state's mutex.
void forgetBattle(State& s) {
    s.battleStarted = false;
    s.frame = 0;
    s.timelineFrame = 0;
    s.tableBase = 0;
    s.wxPreTicks = 0;
    s.fixedWaitReads.clear();
    s.fixedWaitFrame = ~0ull;
    s.fixedWaitBattle = false;
    g_timelineFrame.store(0);
    g_traceFrame.store(0);
    g_s57PinEarlyDone.store(0);
    g_renderGateActive.store(false);
}

}  // namespace

void startFixedFight(std::uint64_t seed) {
    State& s = state();
    g_fight_seed.store(seed);
    {
        const std::lock_guard<std::recursive_mutex> lock(s.mutex);
        forgetBattle(s);
        s.frameClock = true;
        s.frameClockAll = true;
        s.zeroClock = true;
        s.frameTime = true;
        s.fixedWaitClock = true;
        s.fixedWaitReset = true;
        s.waveGate = true;
        s.waveIdleMask = kNetplayIdleMask;
        s.syncBattle = true;
        s.rngFramePin = true;
        s.entryKey = true;
        s.netplay = true;
        s.harness = true;
        g_s57PinOn.store(2u);
        g_fixed_fights.fetch_add(1u);
    }
    {
        const std::lock_guard<std::mutex> lock(g_drainGate.mutex);
        g_wave.live.clear();
    }
    tox2S64On = 1u;
    tox2DrainGateOn = 1u;
    tox2DetHooksOn = 1u;
    logInfo("NETPLAY: the next battle runs by its own frames");
}

void endFixedFight() {
    State& s = state();
    if (!s.netplay) return;
    stopVoiceClock();
    if (s.netplayFromEnvironment) {  // the switches stay on for the next battle
        startFixedFight();
        return;
    }
    const std::lock_guard<std::recursive_mutex> lock(s.mutex);
    s.netplay = false;
    s.harness = s.enabled;
    s.frameClock = false;
    s.frameClockAll = false;
    s.zeroClock = false;
    s.frameTime = false;
    s.fixedWaitClock = false;
    s.fixedWaitReset = false;
    s.waveGate = false;
    s.syncBattle = false;
    s.rngFramePin = false;
    s.entryKey = false;
    g_s57PinOn.store(0u);
    forgetBattle(s);
    tox2S64On = 0u;
    // tox2DrainGateOn and tox2DetHooksOn stay on: the loader may be between the two calls that hold back a file and let
    // it go again. Without the switches above, their hooks do nothing else.
    logInfo("NETPLAY: battles run by the PC's clock again");
}

bool fixedFight() { return state().netplay; }
FightFiles fightFiles() {
    const FileWaits& waits = g_fight_file_waits;
    return {.files = waits.files,
            .updates = waits.updates,
            .given_up = waits.given_up,
            .total_ms = waits.total_ms,
            .longest_ms = waits.longest_ms};
}

std::uint32_t fixedFightCount() { return g_fixed_fights.load(); }

}  // namespace tox2

extern "C" {
TOX2_TLS Tox2PpuContext* tox2CurCtx = nullptr;
TOX2_TLS bool tox2TraceReadOn = false;
uint32_t tox2WatchLo = 0;
uint32_t tox2WatchHi = 0;
uint32_t tox2TraceWriteAddr = 0;
uint32_t tox2S57On = 0;
uint32_t tox2S57WriteOn = 0;
uint32_t tox2S64On = 0;
uint32_t tox2DrainGateOn = 0;
extern "C" void tox2S57VecHook(const uint8_t* base, uint32_t ea) { tox2::s57Vec(base, ea); }
extern "C" void tox2S57EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) { tox2::s57Enter(ctx, base, addr); }
// Code review fix: 1 when TOX2_STATE_HASH is set (the only switch under which the new tox2Enter trace
// hooks can do work), else 0. Read once at load time so tox2Enter skips all new address lists with one load.
uint32_t tox2TraceHooksOn =
        [] { const char* v = std::getenv("TOX2_STATE_HASH"); return (v != nullptr && v[0] != '\0' && std::strcmp(v, "0") != 0) ? 1u : 0u; }();
// Step71b: 1 when the determinism harness runs (TOX2_STATE_HASH set or TOX2_NETPLAY on), else 0. tox2Enter
// uses it for the hooks the determinism switches need (RNG call hook, wave gate walk, drain gate), also
// without a hash file. Read once at load time.
uint32_t tox2DetHooksOn = [] {
    const char* h = std::getenv("TOX2_STATE_HASH");
    const char* n = std::getenv("TOX2_NETPLAY");
    const bool hashOn = h != nullptr && h[0] != '\0' && std::strcmp(h, "0") != 0;
    const bool netplay = n != nullptr && n[0] != '\0' && std::strcmp(n, "0") != 0;
    return (hashOn || netplay) ? 1u : 0u;
}();
uint32_t tox2S57WatchOn = 0;
uint32_t tox2P2WatchOn = 0;
uint32_t tox2P2WatchLo = 0;
uint32_t tox2P2WatchHi = 0;
uint32_t tox2P2WatchElemLo = 0;
uint32_t tox2P2WatchElemHi = 0;
extern "C" bool tox2LoadMoreFiles(const uint8_t* base) {
    using namespace tox2;
    using Milliseconds = std::chrono::duration<double, std::milli>;
    // With no file ready for this long, the next one waits for something the game itself has to do first.
    constexpr auto kLoadingPatience = std::chrono::seconds(3);
    constexpr auto kFightPatience = std::chrono::seconds(1);
    static FileWait wait;
    State& s = state();
    // The game's main thread is the one that sets both values.
    if (!s.netplay || s.tableBase == 0u) return false;
    const bool fighting = s.battleStarted;
    // Each side leaves the arena on its own.
    if (fighting && matchView().phase == MatchPhase::Leaving) return false;
    if (wait.another(missingFiles(base), FileWait::Clock::now(), fighting ? kFightPatience : kLoadingPatience)) {
        // The loader's threads need the guest lock, which this releases.
        sleepGuestThread(std::chrono::milliseconds(1), fighting ? "a file in a fight" : "loading a fight");
        return true;
    }
    const double ms = Milliseconds(wait.waited()).count();
    FileWaits& waits = fighting ? g_fight_file_waits : g_file_waits;
    if (fighting && wait.steps() == 1) return false;
    waits.files += static_cast<std::uint32_t>(wait.files());
    waits.steps += wait.steps();
    ++waits.updates;
    waits.total_ms += ms;
    waits.longest_ms = std::max(waits.longest_ms, ms);
    if (wait.gaveUp()) ++waits.given_up;
    if (fighting) {
        logInfo("FILES: battle frame {}: {} files, {} loader steps, {:.1f} ms{}", s.frame, wait.files(), wait.steps(),
                ms, wait.gaveUp() ? ", given up" : "");
    } else if (wait.steps() > 1 && s.enabled) {
        logInfo("LOADING: update {}: {} loader steps, {:.0f} ms{}", s.wxPreTicks, wait.steps(), ms,
                wait.gaveUp() ? ", given up" : "");
    }
    return false;
}

extern "C" void tox2DrainGateHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    tox2::drainGateHook(ctx, base, addr);
}
extern "C" void tox2S57WatchHook(const uint8_t* base, uint32_t size, uint32_t ea, uint64_t value) {
    tox2::s57WatchWrite(base, size, ea, value);
}
extern "C" void tox2P2WatchHook(const uint8_t* base, uint32_t size, uint32_t ea, uint64_t value) {
    tox2::p2WatchWrite(base, size, ea, value);
}
extern "C" void tox2P2VecHook(const uint8_t* base, uint32_t ea, Tox2U8x16 bytes) {
    tox2::p2WatchVec(base, ea, bytes);
}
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

// Step51/52: size-16 vector loads (lvx) go here with both halves of the vector.
void tox2TraceReadVrHook(uint32_t ea, uint64_t hi, uint64_t lo) {
    if (tox2Step56TraceOn != 0u) {
        if (tox2::g_s56Active) {
            tox2::s56ReadInput(16u, ea, hi, lo);
            return;
        }
        if (tox2::g_s56Armed) return;
    }
    if (tox2Step54TraceOn != 0u) {
        if (tox2::g_s54Active) {
            tox2::s54ReadInput(16u, ea, hi, lo);
            return;
        }
        if (tox2::g_s54Armed) return;
    }
    if (tox2Step52TraceOn != 0u) {
        if (tox2::g_s52Active) {
            tox2::s52ReadInput(16u, ea, hi, lo);
            return;
        }
        if (tox2::g_s52Armed) return;
    }
    if (tox2Step51TraceOn != 0u) {
        if (tox2::g_s51Active) {
            tox2::s51ReadInput(16u, ea, hi, lo);
            return;
        }
        if (tox2::g_s51Armed) return;
    }
    tox2TraceReadHook(16u, ea, hi);
}

// Trace only (TOX2_TRACE_TIME): every guest read of the VM step at ip 0x342a0218 in context
// 0x302e36c8, except the VM context block itself.
void tox2TraceReadHook(uint32_t size, uint32_t ea, uint64_t value) {
    if (tox2Step56TraceOn != 0u) {
        if (tox2::g_s56Active) {
            tox2::s56ReadInput(size, ea, value, 0u);
            return;
        }
        if (tox2::g_s56Armed) return;
    }
    if (tox2Step54TraceOn != 0u) {
        if (tox2::g_s54Active) {
            tox2::s54ReadInput(size, ea, value, 0u);
            return;
        }
        if (tox2::g_s54Armed) return;
    }
    if (tox2Step52TraceOn != 0u) {
        if (tox2::g_s52Active) {
            tox2::s52ReadInput(size, ea, value, 0u);
            return;
        }
        if (tox2::g_s52Armed) return;
    }
    if (tox2Step51TraceOn != 0u) {
        if (tox2::g_s51Active) {
            tox2::s51ReadInput(size, ea, value, 0u);
            return;
        }
        if (tox2::g_s51Armed) return;
    }
    if (tox2Step50TraceOn != 0u) tox2::s50ReadInput(size, ea, value);
    if (tox2UpdReadOn) {
        using tox2::updChainAddr;
        using tox2::updInFn;
        using tox2::updReadFrameTag;
        using tox2::updReadLines;
        (void)updChainAddr;
        tox2::State& su = tox2::state();
        if (su.enabled && su.traceUpd && su.battleStarted) {
            if (tox2::updReadFrameTag != static_cast<std::uint32_t>(su.frame)) {
                tox2::updReadFrameTag = static_cast<std::uint32_t>(su.frame);
                tox2::updReadLines = 0u;
            }
            if (tox2::updReadLines < 40000u) {
                tox2::updReadLines++;
                std::uint32_t lr = 0u;
                if (tox2CurCtx != nullptr) lr = static_cast<std::uint32_t>(tox2CurCtx->lr);
                const std::lock_guard<std::recursive_mutex> lock(su.mutex);
                tox2::logInfo("UPDREAD frame {} seq {} in {:08x} lr {:08x} sz {} ea {:08x} val {:016x}", su.frame,
                              tox2::updReadLines, tox2::updInFn, lr, size, ea, value);
            }
        }
        return;
    }
    if (tox2::g_s50ReadArmed) return;
    if (tox2::g_step45ReadActive) {
        const std::uint64_t frame = tox2::stateHashBattleFrame();
        const bool stop = tox2CurCtx == nullptr || frame < 985u || frame > 992u ||
                          tox2CurCtx->gpr[1] >= tox2::g_step45EntrySp;
        if (stop) {
            tox2::g_step45ReadActive = false;
            tox2TraceReadOn = false;
        } else {
            const std::uint32_t head = tox2::g_step45ReadHead++;
            tox2::Step45Read& r = tox2::g_step45Reads[head % tox2::kStep45ReadRing];
            r.frame = frame;
            r.lr = static_cast<std::uint32_t>(tox2CurCtx->lr);
            r.ip = tox2CurCtx->trace[(tox2CurCtx->trace_pos - 1u) & (kTox2TraceSize - 1u)];
            r.size = size;
            r.ea = ea;
            r.value = value;
        }
        return;
    }
    if (tox2::g_s48ReadArmed) {
        const std::uint64_t fr = tox2::stateHashBattleFrame();
        if (tox2::g_s48ReadFrame != fr) {
            tox2::g_s48ReadFrame = fr;
            tox2::g_s48ReadLines = 0u;
        }
        const std::uint32_t off = tox2::step48ObjOff(ea);
        if (off != 0xffffffffu && tox2::g_s48ReadLines < 60000u) {
            tox2::g_s48ReadLines++;
            std::uint32_t lr = 0u, ip = 0u, th = 0u;
            if (tox2CurCtx != nullptr) {
                lr = static_cast<std::uint32_t>(tox2CurCtx->lr);
                ip = tox2CurCtx->trace[(tox2CurCtx->trace_pos - 1u) & (kTox2TraceSize - 1u)];
            }
            if (tox2::GuestThread* ct = tox2::currentThread()) th = ct->id();
            tox2::State& sr = tox2::state();
            const std::lock_guard<std::recursive_mutex> lock(sr.mutex);
            tox2::logInfo("S48CR frame {} th {:08x} lr {:08x} ip {:08x} ea {:08x} off {:02x} sz {} val {:016x}", fr, th, lr, ip,
                          ea, off, size, value);
        }
        return;
    }
    if (!tox2TraceReadOn) return;
    tox2::State& s = tox2::state();
    if (!s.enabled || !s.traceTime) return;
    if (ea - s.vrVm < 0x100u) return;
    tox2TraceReadOn = false;
    {
        const std::lock_guard<std::recursive_mutex> lock(s.mutex);
        tox2::logInfo("VRD frame {} vm {:08x} seq {} sz {} ea {:08x} val {:016x}", s.frame, s.vrVm, s.vrSeq++, size, ea, value);
    }
    tox2TraceReadOn = true;
}

// Step45 trace (TOX2_TRACE_S45): function entries arm and stop the writer read trace.
extern "C" void tox2Step45EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    (void)base;
    if (!tox2::traceStep45On() || ctx == nullptr) return;
    const std::uint64_t frame = tox2::stateHashBattleFrame();
    if (frame < 985u || frame > 992u) {
        if (tox2::g_step45ReadActive) {
            tox2::g_step45ReadActive = false;
            tox2TraceReadOn = false;
        }
        return;
    }
    if (tox2::g_step45ReadActive && ctx->gpr[1] >= tox2::g_step45EntrySp) {
        tox2::g_step45ReadActive = false;
        tox2TraceReadOn = false;
    }
    if (addr == 0x00016784u) {
        tox2::g_step45ReadActive = true;
        tox2::g_step45EntrySp = ctx->gpr[1];
        tox2::g_step45ReadHead = 0;
        tox2TraceReadOn = true;
    }
}

// Step46 trace (TOX2_TRACE_S46): fn_00016784 entry count per frame with caller lr and chain.
extern "C" void tox2Step46EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    if (addr != 0x00016784u || ctx == nullptr) return;
    const std::uint64_t frame = tox2::stateHashBattleFrame();
    if (frame > tox2::kS46LastFrame) return;
    const std::uint32_t lr = static_cast<std::uint32_t>(ctx->lr);
    bool firstLr = false;
    {
        const std::lock_guard<std::mutex> lock(tox2::g_s46Mutex);
        tox2::S46Frame& f = tox2::g_s46Frames[frame];
        f.fn16784++;
        f.fn16784ByLr[lr]++;
        std::uint32_t& seen = f.fn16784Sample[lr];
        if (seen == 0u) {
            seen = 1u;
            firstLr = true;
        }
    }
    if (!firstLr) return;
    std::uint32_t th = 0u;
    if (tox2::GuestThread* ct = tox2::currentThread()) th = ct->id();
    const std::uint32_t r13 = static_cast<std::uint32_t>(ctx->gpr[13]);
    tox2::GuestFrame frames[12]{};
    const bool savedRead = tox2TraceReadOn;
    tox2TraceReadOn = false;
    const std::size_t nframes = tox2::walkGuestStack(*ctx, base, frames, 12u);
    tox2TraceReadOn = savedRead;
    std::string chain;
    for (std::size_t i = 0; i < nframes; i++) chain += std::format(" {:08x}/{:08x}", frames[i].lr, frames[i].function);
    std::string tr;
    for (std::uint32_t i = 0; i < 12u; i++) {
        const std::uint32_t idx = (ctx->trace_pos - 1u - i) & (kTox2TraceSize - 1u);
        tr += std::format(" {:08x}", static_cast<std::uint32_t>(ctx->trace[idx]));
    }
    tox2::State& s = tox2::state();
    const std::lock_guard<std::recursive_mutex> lock(s.mutex);
    tox2::logInfo("S46F frame {} th {:08x} r13 {:08x} lr {:08x} sp {:08x} chain{} trace{}", frame, th, r13, lr,
                  static_cast<std::uint32_t>(ctx->gpr[1]), chain, tr);
}

// Step48 trace (TOX2_TRACE_S48): arm the read hook for the clock-object read trace (frames 985..1016).
extern "C" void tox2Step48EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    (void)ctx;
    (void)base;
    (void)addr;
    const std::uint64_t frame = tox2::stateHashBattleFrame();
    const bool on = frame >= tox2::kS48Lo && frame <= tox2::kS48Hi;
    if (on) {
        // Re-arm on every entry: the updater hook clears the shared flag when it enters a
        // function outside its chain, and clock-object readers live outside that chain too.
        tox2::g_s48ReadArmed = true;
        tox2TraceReadOn = true;
    } else if (tox2::g_s48ReadArmed) {
        tox2::g_s48ReadArmed = false;
        tox2TraceReadOn = false;
    }
}

// Step50 trace (TOX2_TRACE_S50): arm the read hook for the slot-0 position/matrix input trace (frames 1010..1016).
extern "C" void tox2Step50EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    (void)ctx;
    (void)base;
    (void)addr;
    const std::uint64_t frame = tox2::stateHashBattleFrame();
    const bool on = frame >= tox2::kS50Lo && frame <= tox2::kS50Hi;
    if (on) {
        tox2::g_s50ReadArmed = true;
        tox2TraceReadOn = true;
    } else if (tox2::g_s50ReadArmed) {
        tox2::g_s50ReadArmed = false;
        tox2TraceReadOn = false;
    }
}

// Step51 trace (TOX2_TRACE_S51): one capture from each fn_0008108c entry (thread 01000000) to its return.
extern "C" void tox2Step51EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    if (!tox2::traceStep51On() || ctx == nullptr) return;
    const std::uint64_t frame = tox2::stateHashBattleFrame();
    const bool inRange = frame >= tox2::kS51Lo && frame <= tox2::kS51Hi;
    std::uint32_t th = 0u;
    if (tox2::GuestThread* ct = tox2::currentThread()) th = ct->id();
    if (tox2::g_s51Active && (!inRange || frame != tox2::g_s51EntryFrame || ctx->gpr[1] >= tox2::g_s51EntrySp)) {
        tox2::logInfo("S51CALL end frame {} call {} th {:08x} events {} writes {}", frame, tox2::g_s51Call, th,
                      tox2::g_s51Events, tox2::g_s51Writes);
        tox2::g_s51Active = false;
        tox2TraceReadOn = false;
    }
    tox2::g_s51Armed = inRange;
    if (!inRange) return;
    if (addr == 0x0008108cu && th == 0x01000000u) {
        {
            tox2::State& s51 = tox2::state();
            if (s51.tableBase != 0u) tox2::s50RefreshTargets(base, s51.tableBase);
        }
        tox2::g_s51Call = tox2::g_s51CallSeq.fetch_add(1u, std::memory_order_relaxed) + 1u;
        tox2::g_s51Active = true;
        tox2::g_s51EntrySp = ctx->gpr[1];
        tox2::g_s51EntryFrame = frame;
        tox2::g_s51Seq = 0;
        tox2::g_s51Events = 0;
        tox2::g_s51Writes = 0;
        tox2::g_s51CapHit = false;
        tox2::logInfo("S51CALL start frame {} call {} th {:08x} lr {:08x} r13 {:08x} sp {:08x}", frame, tox2::g_s51Call,
                      th, static_cast<std::uint32_t>(ctx->lr), static_cast<std::uint32_t>(ctx->gpr[13]),
                      static_cast<std::uint32_t>(ctx->gpr[1]));
        tox2TraceReadOn = true;
    }
}

// Step52 trace (TOX2_TRACE_S52): per-call capture of fn_000dc2b4 (writer of actor+0xf4..0xfc).
extern "C" void tox2Step52EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    if (!tox2::traceStep52On() || ctx == nullptr) return;
    const std::uint64_t frame = tox2::stateHashBattleFrame();
    const bool inRange = frame >= tox2::kS52Lo && frame <= tox2::kS52Hi;
    std::uint32_t th = 0u;
    if (tox2::GuestThread* ct = tox2::currentThread()) th = ct->id();
    if (tox2::g_s52Active) {
        if (inRange) tox2::s52ArgLog(base, addr, ctx, frame);
        if (!inRange || frame != tox2::g_s52EntryFrame || addr == 0x000dc2b4u ||
            ctx->gpr[1] >= tox2::g_s52EntrySp) {
            tox2::s52Close(frame, !inRange ? "frame" : (addr == 0x000dc2b4u ? "new_call" : "enter_sp"));
        }
    }
    tox2::g_s52Armed = inRange;
    if (!inRange) return;
    if (addr == 0x000dc2b4u && th == 0x01000000u) {
        {
            tox2::State& s52 = tox2::state();
            if (s52.tableBase != 0u) tox2::s50RefreshTargets(base, s52.tableBase);
        }
        tox2::g_s52Call = tox2::g_s52CallSeq.fetch_add(1u, std::memory_order_relaxed) + 1u;
        tox2::g_s52Active = true;
        tox2::g_s52EntrySp = ctx->gpr[1];
        tox2::g_s52EntryFrame = frame;
        tox2::g_s52Seq = 0;
        tox2::g_s52Events = 0;
        tox2::g_s52Writes = 0;
        tox2::g_s52ActorMask = 0;
        tox2::g_s52CapHit = false;
        tox2::g_s52Base = base;
        tox2::logInfo("S52CALL start frame {} call {} th {:08x} lr {:08x} r13 {:08x} sp {:08x} r3 {:08x} r4 {:08x} r5 {:08x} r6 {:08x} f1 {:016x}",
                      frame, tox2::g_s52Call, th, static_cast<std::uint32_t>(ctx->lr),
                      static_cast<std::uint32_t>(ctx->gpr[13]), static_cast<std::uint32_t>(ctx->gpr[1]),
                      static_cast<std::uint32_t>(ctx->gpr[3]), static_cast<std::uint32_t>(ctx->gpr[4]),
                      static_cast<std::uint32_t>(ctx->gpr[5]), static_cast<std::uint32_t>(ctx->gpr[6]),
                      ctx->fpr[1].u64);
        tox2TraceReadOn = true;
    }
}

// Step54 trace (TOX2_TRACE_S54): part writer chain capture (fn_000333c8 callers and chain).
extern "C" void tox2Step54EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    if (!tox2::traceStep54On() || ctx == nullptr) return;
    const std::uint64_t frame = tox2::stateHashBattleFrame();
    const bool inRange = frame >= tox2::kS54Lo && frame <= tox2::kS54Hi;
    std::uint32_t th = 0u;
    if (tox2::GuestThread* ct = tox2::currentThread()) th = ct->id();
    if (tox2::g_s54Active) {
        const bool returned = ctx->gpr[1] >= tox2::g_s54EntrySp;
        if (!inRange || frame != tox2::g_s54EntryFrame || returned) {
            tox2::s54Close(frame, !inRange ? "frame" : (returned ? "sp" : "frame"));
        } else {
            tox2::s54ArgLog(base, addr, ctx, frame, th);
            return;
        }
    }
    tox2::g_s54Armed = inRange;
    if (!inRange) return;
    if (!((tox2::s54IsCaller(addr) || addr == 0x000333c8u) && th == 0x01000000u)) return;
    {
        tox2::State& s54 = tox2::state();
        if (s54.tableBase != 0u) tox2::s50RefreshTargets(base, s54.tableBase);
    }
    tox2::g_s54Call = tox2::g_s54CallSeq.fetch_add(1u, std::memory_order_relaxed) + 1u;
    tox2::g_s54Active = true;
    tox2::g_s54EntrySp = ctx->gpr[1];
    tox2::g_s54EntryFrame = frame;
    tox2::g_s54Seq = 0;
    tox2::g_s54Events = 0;
    tox2::g_s54Writes = 0;
    tox2::g_s54CapHit = false;
    tox2::g_s54Base = base;
    tox2::logInfo("S54CALL start frame {} call {} th {:08x} addr {:08x} lr {:08x} r13 {:08x} sp {:08x} r3 {:08x} r4 {:08x} r5 {:08x} r6 {:08x} f1 {:016x} f2 {:016x}",
                  frame, tox2::g_s54Call, th, addr, static_cast<std::uint32_t>(ctx->lr),
                  static_cast<std::uint32_t>(ctx->gpr[13]), static_cast<std::uint32_t>(ctx->gpr[1]),
                  static_cast<std::uint32_t>(ctx->gpr[3]), static_cast<std::uint32_t>(ctx->gpr[4]),
                  static_cast<std::uint32_t>(ctx->gpr[5]), static_cast<std::uint32_t>(ctx->gpr[6]),
                  ctx->fpr[1].u64, ctx->fpr[2].u64);
    tox2::s54ArgLog(base, addr, ctx, frame, th);
    tox2TraceReadOn = true;
}

// Step39 trace (TOX2_TRACE_UPD): node-update chain fn_000333c8 and helpers, entry counts, inputs, reads.
// Step56 trace (TOX2_TRACE_S56): actor bbox writer chain (frames 0..1; call-wide capture frame 1).
// Nonzero while a fn_00036054 call capture is open. The call macros call tox2Step56ReturnHook after a call
// returns; the capture closes when the root fn_00036054 returns (ret == its LR at entry).
TOX2_TLS int tox2Step56RetArmed = 0;
extern "C" void tox2Step56ReturnHook(Tox2PpuContext* ctx, uint32_t ret) {
    if (tox2Step56RetArmed == 0) return;
    if (ctx == nullptr || !tox2::g_s56Active) return;
    if (ret != tox2::g_s56RootLr) return;
    const std::uint64_t frame = tox2::g_traceFrame.load(std::memory_order_relaxed);
    tox2::s56Close(frame, "ret");
}
extern "C" void tox2Step56EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    if (!tox2::traceStep56On() || ctx == nullptr) return;
    const std::uint64_t frame = tox2::g_traceFrame.load(std::memory_order_relaxed);
    const bool inRange = frame >= tox2::kS56Lo && frame <= tox2::kS56Hi;
    std::uint32_t th = 0u;
    if (tox2::GuestThread* ct = tox2::currentThread()) th = ct->id();
    if (tox2::g_s56Active) {
        const bool returned = ctx->gpr[1] >= tox2::g_s56EntrySp;
        if (!inRange || frame != tox2::g_s56EntryFrame || returned || addr == 0x00036054u) {
            tox2::s56Close(frame, !inRange ? "frame" : (returned ? "sp" : (addr == 0x00036054u ? "new_call" : "frame")));
        } else {
            tox2::s56ArgLog(base, addr, ctx, frame, th);
            return;
        }
    }
    tox2::g_s56Armed = inRange;
    if (!inRange) return;
    tox2::s56EntryLog(base, addr, ctx, frame, th);
    const bool capRange = frame >= tox2::kS56CapLo && frame <= tox2::kS56CapHi;
    if (!capRange || addr != 0x00036054u || th != 0x01000000u) return;
    {
        tox2::State& s56 = tox2::state();
        if (s56.tableBase != 0u) tox2::s50RefreshTargets(base, s56.tableBase);
    }
    tox2::s56ResolveRng(base);
    tox2::g_s56Call = tox2::g_s56CallSeq.fetch_add(1u, std::memory_order_relaxed) + 1u;
    tox2::g_s56Active = true;
    tox2::g_s56EntrySp = ctx->gpr[1];
    tox2::g_s56RootLr = static_cast<std::uint32_t>(ctx->lr);
    tox2Step56RetArmed = 1;
    tox2::g_s56EntryFrame = frame;
    tox2::g_s56Seq = 0;
    tox2::g_s56Events = 0;
    tox2::g_s56Writes = 0;
    tox2::g_s56CapHit = false;
    tox2::logInfo("S56CALL start frame {} call {} th {:08x} addr {:08x} lr {:08x} r13 {:08x} sp {:08x} r3 {:08x} r4 {:08x} r5 {:08x} r6 {:08x} f1 {:016x} f2 {:016x}",
                  frame, tox2::g_s56Call, th, addr, static_cast<std::uint32_t>(ctx->lr),
                  static_cast<std::uint32_t>(ctx->gpr[13]), static_cast<std::uint32_t>(ctx->gpr[1]),
                  static_cast<std::uint32_t>(ctx->gpr[3]), static_cast<std::uint32_t>(ctx->gpr[4]),
                  static_cast<std::uint32_t>(ctx->gpr[5]), static_cast<std::uint32_t>(ctx->gpr[6]),
                  ctx->fpr[1].u64, ctx->fpr[2].u64);
    tox2::s56ArgLog(base, addr, ctx, frame, th);
    tox2TraceReadOn = true;
}
extern "C" void tox2UpdTraceHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    tox2::State& s = tox2::state();
    if (!s.traceUpd) return;
    if (tox2UpdReadOn && !tox2::updChainAddr(addr)) {
        tox2UpdReadOn = false;
        tox2TraceReadOn = false;
    }
    if (!tox2::updChainAddr(addr)) return;
    tox2::updInFn = addr;
    const std::uint32_t lr = static_cast<std::uint32_t>(ctx->lr);
    if (addr == 0x000333c8u) {
        {
            const std::lock_guard<std::recursive_mutex> lock(s.mutex);
            s.updCallers[lr]++;
        }
        if (s.battleStarted && s.updReadLo != 0u && s.frame >= s.updReadLo && s.frame <= s.updReadHi) {
            tox2UpdReadOn = true;
            tox2TraceReadOn = true;
        }
        if (s.battleStarted && s.file != nullptr && s.updInLo != 0u && s.frame >= s.updInLo &&
            s.frame <= s.updInHi) {
            const std::uint32_t obj = static_cast<std::uint32_t>(ctx->gpr[3]);
            const std::uint32_t vec = static_cast<std::uint32_t>(ctx->gpr[4]);
            auto raw = [&](std::uint32_t ea) -> std::uint32_t {
                if (!tox2::process().memory.isCommitted(ea, 4u)) return 0xdeadbeefu;
                return tox2::loadBe32Raw(base, ea);
            };
            std::string line = std::format("frame={} UPDIN lr=0x{:08x} obj=0x{:08x} vec=0x{:08x} f1={:016x}", s.frame,
                                           lr, obj, vec, ctx->fpr[1].u64);
            for (std::uint32_t off = 0x28u; off <= 0x4cu; off += 4u) {
                line += std::format(" o{:02x}={:08x}", off, raw(obj + off));
            }
            for (std::uint32_t off : {0x58u, 0x5cu, 0x68u}) line += std::format(" o{:02x}={:08x}", off, raw(obj + off));
            for (std::uint32_t off = 0u; off < 0x40u; off += 4u) {
                line += std::format(" v{:02x}={:08x}", off, raw(vec + off));
            }
            line += "\n";
            const std::lock_guard<std::recursive_mutex> lock(s.mutex);
            std::fwrite(line.data(), 1, line.size(), s.file);
        }
        return;
    }
    const int idx = tox2::updSiteIndex(lr);
    if (idx >= 0) tox2::g_updSiteCalls[idx].fetch_add(1u, std::memory_order_relaxed);
}

// Trace only (TOX2_TRACE_TIME): every guest write that overlaps x+0x14, frames 1-20;
// and step19 writes overlapping the armed command word [cmd+8] before battle.
void tox2TraceWriteHook(const uint8_t* base, uint32_t size, uint32_t ea, uint64_t value) {
    tox2::State& s = tox2::state();
    if (!s.enabled) return;
    if (tox2S57WriteOn != 0u) tox2::s57Write(base, size, ea, value);
    // Step56 (TOX2_TRACE_S56): last-writer table for frames 0..1, and call-wide write log.
    if (tox2::traceStep56On() && tox2CurCtx != nullptr) {
        const std::uint32_t s56Fn = tox2CurCtx->trace_pos != 0u
            ? static_cast<std::uint32_t>(tox2CurCtx->trace[(tox2CurCtx->trace_pos - 1u) & (kTox2TraceSize - 1u)])
            : 0u;
        const std::uint32_t s56Lr = static_cast<std::uint32_t>(tox2CurCtx->lr);
        const std::uint32_t s56R13 = static_cast<std::uint32_t>(tox2CurCtx->gpr[13]);
        std::uint32_t s56Th = 0u;
        if (tox2::GuestThread* ct = tox2::currentThread()) s56Th = ct->id();
        const std::uint64_t s56Frame = tox2::g_traceFrame.load(std::memory_order_relaxed);
        const std::uint64_t s56Sp = tox2CurCtx->gpr[1];
        if (s56Th == 0x01000000u && !(ea >= s56Sp - 0x400u && ea < s56Sp + 0x2000u))
            tox2::s56LastWriterUpdate(s56Frame, ea, size, s56Fn, s56Lr, s56R13, s56Th);
        if (tox2::g_s56Active && s56Frame >= tox2::kS56CapLo && s56Frame <= tox2::kS56CapHi &&
            !tox2::s56WriteCapped(s56Frame)) {
            const std::uint32_t aligned = ea & ~3u;
            const std::uint32_t oldWord = tox2::loadBe32Raw(base, aligned);
            std::uint32_t newWord = oldWord;
            for (std::uint32_t i = 0; i < size && i < 8u; i++) {
                const std::uint64_t a = static_cast<std::uint64_t>(ea) + i;
                if (a < aligned || a >= static_cast<std::uint64_t>(aligned) + 4u) continue;
                const std::uint8_t byte = static_cast<std::uint8_t>((value >> (8u * (size - 1u - i))) & 0xffu);
                const std::uint32_t slot = static_cast<std::uint32_t>(a - aligned);
                const std::uint32_t wshift = 8u * (3u - slot);
                newWord = (newWord & ~(0xffu << wshift)) | (static_cast<std::uint32_t>(byte) << wshift);
            }
            const std::uint32_t sp = static_cast<std::uint32_t>(tox2CurCtx->gpr[1]);
            std::int32_t rel = static_cast<std::int32_t>(ea);
            const std::uint32_t poolBase = tox2::g_s50PoolBase.load(std::memory_order_relaxed);
            if (poolBase != 0u && ea >= poolBase - 0x10000u && ea < poolBase + 0x40000u)
                rel = static_cast<std::int32_t>(ea - poolBase);
            else if (s.tableBase != 0u && ea >= s.tableBase && ea < s.tableBase + 0x800u)
                rel = static_cast<std::int32_t>(ea - s.tableBase);
            tox2::g_s56Events++;
            tox2::g_s56Writes++;
            tox2::g_s56Total.fetch_add(1u, std::memory_order_relaxed);
            tox2::logInfo("S56WR frame {} call {} seq {} th {:08x} lr {:08x} fn {:08x} r13 {:08x} sp {:08x} ea {:08x} off {} sz {} old {:08x} new {:08x} val {:016x}",
                          s56Frame, tox2::g_s56Call, ++tox2::g_s56Seq, s56Th, s56Lr, s56Fn, s56R13, sp, ea, rel, size,
                          oldWord, newWord, value);
        }
    }
    // Step54 (TOX2_TRACE_S54): last-writer table for frames 985..1016, and call-wide write log.
    if (tox2::traceStep54On() && tox2CurCtx != nullptr) {
        const std::uint32_t s54Fn = tox2CurCtx->trace_pos != 0u
            ? static_cast<std::uint32_t>(tox2CurCtx->trace[(tox2CurCtx->trace_pos - 1u) & (kTox2TraceSize - 1u)])
            : 0u;
        const std::uint32_t s54Lr = static_cast<std::uint32_t>(tox2CurCtx->lr);
        const std::uint32_t s54R13 = static_cast<std::uint32_t>(tox2CurCtx->gpr[13]);
        std::uint32_t s54Th = 0u;
        if (tox2::GuestThread* ct = tox2::currentThread()) s54Th = ct->id();
        if (s.battleStarted) tox2::s54LastWriterUpdate(s.frame, ea, size, s54Fn, s54Lr, s54R13, s54Th);
        if (tox2::g_s54Active) {
            const std::uint32_t aligned = ea & ~3u;
            const std::uint32_t oldWord = tox2::loadBe32Raw(base, aligned);
            std::uint32_t newWord = oldWord;
            for (std::uint32_t i = 0; i < size && i < 8u; i++) {
                const std::uint64_t a = static_cast<std::uint64_t>(ea) + i;
                if (a < aligned || a >= static_cast<std::uint64_t>(aligned) + 4u) continue;
                const std::uint8_t byte = static_cast<std::uint8_t>((value >> (8u * (size - 1u - i))) & 0xffu);
                const std::uint32_t slot = static_cast<std::uint32_t>(a - aligned);
                const std::uint32_t wshift = 8u * (3u - slot);
                newWord = (newWord & ~(0xffu << wshift)) | (static_cast<std::uint32_t>(byte) << wshift);
            }
            const std::uint32_t sp = static_cast<std::uint32_t>(tox2CurCtx->gpr[1]);
            std::int32_t rel = static_cast<std::int32_t>(ea);
            const std::uint32_t poolBase = tox2::g_s50PoolBase.load(std::memory_order_relaxed);
            if (poolBase != 0u && ea >= poolBase - 0x10000u && ea < poolBase + 0x40000u)
                rel = static_cast<std::int32_t>(ea - poolBase);
            else if (s.tableBase != 0u && ea >= s.tableBase && ea < s.tableBase + 0x800u)
                rel = static_cast<std::int32_t>(ea - s.tableBase);
            const std::uint64_t seq = ++tox2::g_s54Seq;
            tox2::g_s54Events++;
            tox2::g_s54Total.fetch_add(1u, std::memory_order_relaxed);
            tox2::g_s54Writes++;
            tox2::logInfo("S54WR frame {} call {} seq {} th {:08x} lr {:08x} fn {:08x} r13 {:08x} sp {:08x} ea {:08x} off {} sz {} old {:08x} new {:08x} val {:016x}",
                          s.frame, tox2::g_s54Call, seq, s54Th, s54Lr, s54Fn, s54R13, sp, ea, rel, size, oldWord,
                          newWord, value);
        }
    }
    // Step52 (TOX2_TRACE_S52): last-writer table for frames 990..1014, and call-wide write log.
    if (tox2::traceStep52On() && tox2CurCtx != nullptr) {
        const std::uint32_t s52Fn = tox2CurCtx->trace_pos != 0u
            ? static_cast<std::uint32_t>(tox2CurCtx->trace[(tox2CurCtx->trace_pos - 1u) & (kTox2TraceSize - 1u)])
            : 0u;
        const std::uint32_t s52Lr = static_cast<std::uint32_t>(tox2CurCtx->lr);
        const std::uint32_t s52R13 = static_cast<std::uint32_t>(tox2CurCtx->gpr[13]);
        std::uint32_t s52Th = 0u;
        if (tox2::GuestThread* ct = tox2::currentThread()) s52Th = ct->id();
        if (s.battleStarted) tox2::s52LastWriterUpdate(s.frame, ea, size, s52Fn, s52Lr, s52R13, s52Th);
        if (tox2::g_s52Active) {
            const std::uint32_t aligned = ea & ~3u;
            const std::uint32_t oldWord = tox2::loadBe32Raw(base, aligned);
            std::uint32_t newWord = oldWord;
            for (std::uint32_t i = 0; i < size && i < 8u; i++) {
                const std::uint64_t a = static_cast<std::uint64_t>(ea) + i;
                if (a < aligned || a >= static_cast<std::uint64_t>(aligned) + 4u) continue;
                const std::uint8_t byte = static_cast<std::uint8_t>((value >> (8u * (size - 1u - i))) & 0xffu);
                const std::uint32_t slot = static_cast<std::uint32_t>(a - aligned);
                const std::uint32_t wshift = 8u * (3u - slot);
                newWord = (newWord & ~(0xffu << wshift)) | (static_cast<std::uint32_t>(byte) << wshift);
            }
            const std::uint32_t sp = static_cast<std::uint32_t>(tox2CurCtx->gpr[1]);
            std::int32_t rel = static_cast<std::int32_t>(ea);
            if (s.tableBase != 0u && ea >= s.tableBase && ea < s.tableBase + 0x800u)
                rel = static_cast<std::int32_t>(ea - s.tableBase);
            const std::uint64_t seq = ++tox2::g_s52Seq;
            tox2::g_s52Events++;
            tox2::g_s52Total.fetch_add(1u, std::memory_order_relaxed);
            tox2::g_s52Writes++;
            tox2::logInfo("S52WR frame {} call {} seq {} th {:08x} lr {:08x} fn {:08x} r13 {:08x} sp {:08x} ea {:08x} off {} sz {} old {:08x} new {:08x} val {:016x}",
                          s.frame, tox2::g_s52Call, seq, s52Th, s52Lr, s52Fn, s52R13, sp, ea, rel, size, oldWord,
                          newWord, value);
            if (s52Lr == 0x00046260u && s.tableBase != 0u) {
                const std::uint32_t actorBase = s.tableBase;
                if (ea >= actorBase + 0xf4u && ea < actorBase + 0xf8u) tox2::g_s52ActorMask |= 1u;
                else if (ea >= actorBase + 0xf8u && ea < actorBase + 0xfcu) tox2::g_s52ActorMask |= 2u;
                else if (ea >= actorBase + 0xfcu && ea < actorBase + 0x100u) tox2::g_s52ActorMask |= 4u;
                if (tox2::g_s52ActorMask == 7u) {
                    tox2::s52DumpStack(base, s.frame, "writer", sp, 0x200u);
                    tox2::s52Close(s.frame, "writes_done");
                }
            }
        }
    }
    // Step48 (TOX2_TRACE_S48): writes into the captured host-time clock object fields.
    if (tox2::traceStep48On() && tox2CurCtx != nullptr && s.battleStarted && s.frame >= tox2::kS48Lo &&
        s.frame <= tox2::kS48Hi) {
        const std::uint32_t off = tox2::step48ObjOff(ea);
        if (off != 0xffffffffu && tox2::g_s48CwSeq.load(std::memory_order_relaxed) < 500000u) {
            const std::uint32_t ip = tox2CurCtx->trace[(tox2CurCtx->trace_pos - 1u) & (kTox2TraceSize - 1u)];
            const std::uint32_t lr = static_cast<std::uint32_t>(tox2CurCtx->lr);
            std::uint32_t th = 0u;
            if (tox2::GuestThread* ct = tox2::currentThread()) th = ct->id();
            const std::uint64_t n = tox2::g_s48CwSeq.fetch_add(1u, std::memory_order_relaxed) + 1u;
            const std::lock_guard<std::recursive_mutex> lock(s.mutex);
            tox2::logInfo("S48CW n {} frame {} th {:08x} lr {:08x} ip {:08x} ea {:08x} off {:02x} sz {} val {:016x}", n,
                          s.frame, th, lr, ip, ea, off, size, value);
        }
    }
    // Step50 (TOX2_TRACE_S50): writes to slot 0 position (pos+0x28..0x34, s0.p) and node matrix
    // (node+0x260..0x2c0, s0.m), frames 1010..1016, with the inputs recorded before the write.
    if (tox2::traceStep50On() && tox2CurCtx != nullptr && s.battleStarted && s.tableBase != 0u &&
        s.frame >= tox2::kS50Lo && s.frame <= tox2::kS50Hi) {
        std::uint32_t node = tox2::g_s50Node.load(std::memory_order_relaxed);
        std::uint32_t pos = tox2::g_s50Pos.load(std::memory_order_relaxed);
        if (node == 0u && pos == 0u) {
            tox2::s50RefreshTargets(base, s.tableBase);
            node = tox2::g_s50Node.load(std::memory_order_relaxed);
            pos = tox2::g_s50Pos.load(std::memory_order_relaxed);
        }
        const std::uint64_t lo = ea;
        const std::uint64_t hi = lo + size;
        int kind = -1;
        if (node != 0u && lo < static_cast<std::uint64_t>(node) + 0x2c0u && hi > node + 0x260u) kind = 0;
        else if (pos != 0u && lo < static_cast<std::uint64_t>(pos) + 0x34u && hi > pos + 0x28u) kind = 1;
        if (kind >= 0) {
            const std::uint32_t aligned = ea & ~3u;
            const std::uint32_t oldWord = tox2::loadBe32Raw(base, aligned);
            std::uint32_t newWord = oldWord;
            for (std::uint32_t i = 0; i < size && i < 8u; i++) {
                const std::uint64_t a = lo + i;
                if (a < aligned || a >= static_cast<std::uint64_t>(aligned) + 4u) continue;
                const std::uint8_t byte = static_cast<std::uint8_t>((value >> (8u * (size - 1u - i))) & 0xffu);
                const std::uint32_t slot = static_cast<std::uint32_t>(a - aligned);
                const std::uint32_t wshift = 8u * (3u - slot);
                newWord = (newWord & ~(0xffu << wshift)) | (static_cast<std::uint32_t>(byte) << wshift);
            }
            const std::uint32_t lr = static_cast<std::uint32_t>(tox2CurCtx->lr);
            const std::uint32_t ip = tox2CurCtx->trace_pos != 0u
                ? static_cast<std::uint32_t>(tox2CurCtx->trace[(tox2CurCtx->trace_pos - 1u) & (kTox2TraceSize - 1u)]) : 0u;
            const std::uint32_t r13 = static_cast<std::uint32_t>(tox2CurCtx->gpr[13]);
            const std::uint32_t sp = static_cast<std::uint32_t>(tox2CurCtx->gpr[1]);
            std::uint32_t th = 0u;
            if (tox2::GuestThread* ct = tox2::currentThread()) th = ct->id();
            std::uint32_t hist[16] = {};
            for (std::uint32_t h = 0u; h < 16u; h++) {
                const std::uint32_t back = h + 20u;
                hist[h] = tox2CurCtx->trace_pos >= back
                    ? static_cast<std::uint32_t>(tox2CurCtx->trace[(tox2CurCtx->trace_pos - back) & (kTox2TraceSize - 1u)])
                    : 0u;
            }
            const std::uint32_t rel = kind == 0 ? ea - node : ea - pos;
            const std::uint64_t n = tox2::g_s50WrSeq.fetch_add(1u, std::memory_order_relaxed) + 1u;
            if (n <= 20000u) {
                const std::lock_guard<std::recursive_mutex> lock(s.mutex);
                tox2::logInfo("S50W n {} frame {} th {:08x} lr {:08x} ip {:08x} r13 {:08x} sp {:08x} tgt {} off {:04x} ea {:08x} size {} old {:08x} new {:08x} val {:016x} hist {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x}",
                    n, s.frame, th, lr, ip, r13, sp, kind == 0 ? "m" : "p", rel, ea, size, oldWord, newWord, value,
                    hist[0], hist[1], hist[2], hist[3], hist[4], hist[5], hist[6], hist[7],
                    hist[8], hist[9], hist[10], hist[11], hist[12], hist[13], hist[14], hist[15]);
                const std::uint64_t total = tox2::g_s50EventCount;
                const std::uint64_t first = total > tox2::kS50Ring ? total - tox2::kS50Ring + 1u : 1u;
                std::uint32_t emitted = 0u;
                for (std::uint64_t q = first; q <= total; q++) {
                    const tox2::S50Event& e = tox2::g_s50Events[(q - 1u) % tox2::kS50Ring];
                    if (e.frame != s.frame || e.seq != q) continue;
                    emitted++;
                }
                std::uint32_t skip = emitted > tox2::kS50Emit ? emitted - tox2::kS50Emit : 0u;
                std::uint32_t idx = 0u;
                for (std::uint64_t q = first; q <= total; q++) {
                    const tox2::S50Event& e = tox2::g_s50Events[(q - 1u) % tox2::kS50Ring];
                    if (e.frame != s.frame || e.seq != q) continue;
                    if (skip != 0u) {
                        skip--;
                        continue;
                    }
                    tox2::logInfo("S50R w {} i {} kind {} frame {} seq {} fn {:08x} lr {:08x} r13 {:08x} sp {:08x} ea {:08x} off {} sz {} val {:016x}",
                        n, ++idx, tox2::s50KindName(e.kind), e.frame, e.seq, e.fn, e.lr, e.r13, e.sp, e.ea,
                        static_cast<std::int32_t>(e.off), e.size, e.value);
                }
            }
        }
    }
    // Step51 (TOX2_TRACE_S51): writes to slot 0 position/matrix during an armed fn_0008108c call.
    if (tox2::traceStep51On() && tox2::g_s51Active && tox2CurCtx != nullptr && s.battleStarted &&
        s.tableBase != 0u) {
        std::uint32_t node = tox2::g_s50Node.load(std::memory_order_relaxed);
        std::uint32_t pos = tox2::g_s50Pos.load(std::memory_order_relaxed);
        if (node == 0u && pos == 0u) {
            tox2::s50RefreshTargets(base, s.tableBase);
            node = tox2::g_s50Node.load(std::memory_order_relaxed);
            pos = tox2::g_s50Pos.load(std::memory_order_relaxed);
        }
        const std::uint64_t lo = ea;
        const std::uint64_t hi = lo + size;
        int kind = -1;
        if (node != 0u && lo < static_cast<std::uint64_t>(node) + 0x2c0u && hi > node + 0x260u) kind = 0;
        else if (pos != 0u && lo < static_cast<std::uint64_t>(pos) + 0x34u && hi > pos + 0x28u) kind = 1;
        if (kind >= 0) {
            const std::uint32_t aligned = ea & ~3u;
            const std::uint32_t oldWord = tox2::loadBe32Raw(base, aligned);
            std::uint32_t newWord = oldWord;
            for (std::uint32_t i = 0; i < size && i < 8u; i++) {
                const std::uint64_t a = lo + i;
                if (a < aligned || a >= static_cast<std::uint64_t>(aligned) + 4u) continue;
                const std::uint8_t byte = static_cast<std::uint8_t>((value >> (8u * (size - 1u - i))) & 0xffu);
                const std::uint32_t slot = static_cast<std::uint32_t>(a - aligned);
                const std::uint32_t wshift = 8u * (3u - slot);
                newWord = (newWord & ~(0xffu << wshift)) | (static_cast<std::uint32_t>(byte) << wshift);
            }
            const std::uint32_t lr = static_cast<std::uint32_t>(tox2CurCtx->lr);
            const std::uint32_t ip = tox2CurCtx->trace_pos != 0u
                ? static_cast<std::uint32_t>(tox2CurCtx->trace[(tox2CurCtx->trace_pos - 1u) & (kTox2TraceSize - 1u)]) : 0u;
            const std::uint32_t r13 = static_cast<std::uint32_t>(tox2CurCtx->gpr[13]);
            const std::uint32_t sp = static_cast<std::uint32_t>(tox2CurCtx->gpr[1]);
            std::uint32_t th = 0u;
            if (tox2::GuestThread* ct = tox2::currentThread()) th = ct->id();
            const std::uint32_t rel = kind == 0 ? ea - node : ea - pos;
            tox2::s51WriteEvent(s.frame, th, lr, ip, r13, sp, kind == 0 ? 'm' : 'p', rel, ea, size, oldWord, newWord,
                                value, base);
        }
    }
    // Step46 (TOX2_TRACE_S46): writes to the pool tick counter (rel -2912) and seconds (rel -2908).
    // Battle frames 1..986 log every write overlapping the two fields (S46WT); before battle start
    // (frame 0) every write of the target writer lr 0001683c/ip 000a7640, plus any write overlapping
    // the fields once the table is known, logs as S46PW. The per-frame flush is in stateHashActorHook.
    if (tox2::traceStep46On() && tox2CurCtx != nullptr) {
        const bool s46Battle = s.battleStarted && s.tableBase != 0u && s.frame >= 1u &&
                               s.frame <= tox2::kS46LastFrame;
        const bool s46Pre = !s.battleStarted;
        if (s46Battle || s46Pre) {
            const std::uint32_t s46Ip = tox2CurCtx->trace[(tox2CurCtx->trace_pos - 1u) & (kTox2TraceSize - 1u)];
            const std::uint32_t s46Lr = static_cast<std::uint32_t>(tox2CurCtx->lr);
            const bool s46Writer = s46Lr == 0x0001683cu && s46Ip == 0x000a7640u;
            const std::uint32_t s46PoolBase = s.tableBase != 0u ? (s.tableBase - 0x1af280u) : 0u;
            const std::int32_t s46Rel = s46PoolBase != 0u ? static_cast<std::int32_t>(ea - s46PoolBase) : 0;
            const std::int32_t s46End = s46Rel + static_cast<std::int32_t>(size);
            const bool hitCnt = s46PoolBase != 0u && s46Rel < -2908 && s46End > -2912;
            const bool hitFlt = s46PoolBase != 0u && s46Rel < -2904 && s46End > -2908;
            if (hitCnt || hitFlt || (s46Pre && s46Writer)) {
                const std::uint32_t aligned = ea & ~3u;
                const std::uint32_t oldWord = tox2::loadBe32Raw(base, aligned);
                std::uint32_t newWord = oldWord;
                for (std::uint32_t i = 0; i < size && i < 8u; i++) {
                    const std::uint64_t a = static_cast<std::uint64_t>(ea) + i;
                    if (a < aligned || a >= static_cast<std::uint64_t>(aligned) + 4u) continue;
                    const std::uint8_t byte = static_cast<std::uint8_t>((value >> (8u * (size - 1u - i))) & 0xffu);
                    const std::uint32_t slot = static_cast<std::uint32_t>(a - aligned);
                    const std::uint32_t wshift = 8u * (3u - slot);
                    newWord = (newWord & ~(0xffu << wshift)) | (static_cast<std::uint32_t>(byte) << wshift);
                }
                const std::uint32_t r13 = static_cast<std::uint32_t>(tox2CurCtx->gpr[13]);
                const std::uint32_t s46Obj = static_cast<std::uint32_t>(tox2CurCtx->gpr[31]);
                std::uint32_t th = 0u;
                if (tox2::GuestThread* ct = tox2::currentThread()) th = ct->id();
                const std::uint64_t s46Frame = s46Battle ? s.frame : 0u;
                {
                    const std::lock_guard<std::mutex> lock(tox2::g_s46Mutex);
                    tox2::S46Frame& f = tox2::g_s46Frames[s46Frame];
                    if (hitCnt) {
                        f.cntWrites++;
                        if (s46Writer) f.cntWriter++;
                        f.lastVal = newWord;
                        f.lastOld = oldWord;
                        f.lastIp = s46Ip;
                        f.lastLr = s46Lr;
                        f.lastTh = th;
                    }
                    if (hitFlt) f.fltWrites++;
                    if (s46Pre) {
                        f.preWrites++;
                        if (s46Writer) {
                            f.writerWrites++;
                            f.writerEa[aligned]++;
                            f.writerLast[aligned] = newWord;
                        }
                    }
                }
                if (s46Battle) {
                    const std::lock_guard<std::recursive_mutex> lock(s.mutex);
                    tox2::logInfo("S46WT frame {} th {:08x} r13 {:08x} lr {:08x} ip {:08x} ea {:08x} rel {} size {} hitcnt {} hitflt {} old {:08x} new {:08x} val {:016x}",
                                  s.frame, th, r13, s46Lr, s46Ip, ea, s46Rel, size, hitCnt ? 1 : 0, hitFlt ? 1 : 0,
                                  oldWord, newWord, value);
                } else {
                    const std::uint64_t n = tox2::g_s46PreSeq.fetch_add(1u, std::memory_order_relaxed) + 1u;
                    if (n <= 400000u) {
                        const std::lock_guard<std::recursive_mutex> lock(s.mutex);
                        tox2::logInfo("S46PW n {} th {:08x} r13 {:08x} lr {:08x} ip {:08x} ea {:08x} rel {} obj {:08x} objoff {} size {} hitcnt {} hitflt {} old {:08x} new {:08x} val {:016x}",
                                      n, th, r13, s46Lr, s46Ip, ea, s46Rel, s46Obj,
                                      static_cast<std::int32_t>(ea - s46Obj), size, hitCnt ? 1 : 0, hitFlt ? 1 : 0,
                                      oldWord, newWord, value);
                    }
                }
            }
        }
    }
    // Step30 (TOX2_TRACE_RNG): every write that overlaps the gmt-covered MT state ranges,
    // battle frames 1-400: frame, writer lr/ip/r13, address, old -> new 32-bit word.
    if (tox2GmtWatch != 0u && s.battleStarted && s.frame >= 1u && s.frame <= 400u) {
        const std::uint64_t lo = ea;
        const std::uint64_t hi = lo + size;
        int which = -1;
        for (int i = 0; i < 2; i++) {
            if (lo < static_cast<std::uint64_t>(tox2GmtHi[i]) && hi > tox2GmtLo[i]) {
                which = i;
                break;
            }
        }
        if (which >= 0) {
            static std::atomic<std::uint64_t> gmtSeq{0};
            const std::uint64_t n = gmtSeq.fetch_add(1u, std::memory_order_relaxed) + 1u;
            const std::uint32_t aligned = ea & ~3u;
            const std::uint32_t oldWord = tox2::loadBe32Raw(base, aligned);
            std::uint32_t newWord = oldWord;
            for (std::uint32_t i = 0; i < size && i < 8u; i++) {
                const std::uint64_t a = lo + i;
                if (a < aligned || a >= static_cast<std::uint64_t>(aligned) + 4u) continue;
                const std::uint8_t byte = static_cast<std::uint8_t>((value >> (8u * (size - 1u - i))) & 0xffu);
                const std::uint32_t slot = static_cast<std::uint32_t>(a - aligned);
                const std::uint32_t wshift = 8u * (3u - slot);
                newWord = (newWord & ~(0xffu << wshift)) | (static_cast<std::uint32_t>(byte) << wshift);
            }
            std::uint32_t lr = 0u, ip = 0u, r13 = 0u;
            if (tox2CurCtx != nullptr) {
                lr = static_cast<std::uint32_t>(tox2CurCtx->lr);
                ip = tox2CurCtx->trace[(tox2CurCtx->trace_pos - 1u) & (kTox2TraceSize - 1u)];
                r13 = static_cast<std::uint32_t>(tox2CurCtx->gpr[13]);
            }
            if (n <= 500000u) {
                const std::lock_guard<std::recursive_mutex> lock(s.mutex);
                tox2::logInfo("GMTWR n {} frame {} rng {} off {:04x} ea {:08x} size {} lr {:08x} ip {:08x} r13 {:08x} old {:08x} new {:08x} val {:016x} pin {}",
                              n, s.frame, which, ea - tox2GmtLo[which], ea, size, lr, ip, r13, oldWord, newWord, value,
                              tox2::tox2GmtInPin ? 1 : 0);
            }
        }
    }
    // Step38b/39 (TOX2_TRACE_PART): every write into the linked-part pool, battle frames 990..1018.
    // The pool base is relative to the actor table: poolBase = tableBase - 0x1af280; observed node
    // lists sit from poolBase - 0x10000 to poolBase + 0x40000.
    static const bool tracePart = [] {
        const char* v = std::getenv("TOX2_TRACE_PART");
        return v != nullptr && v[0] != ' ' && v[0] != '0';
    }();
    const std::uint32_t partPoolBase = s.tableBase - 0x1af280u;
    if (tracePart && s.battleStarted && s.tableBase != 0u && s.frame >= 990u && s.frame <= 1018u &&
        ea >= partPoolBase - 0x10000u && ea < partPoolBase + 0x40000u) {
        const std::uint32_t aligned = ea & ~3u;
        const std::uint32_t oldWord = tox2::loadBe32Raw(base, aligned);
        std::uint32_t newWord = oldWord;
        for (std::uint32_t i = 0; i < size && i < 8u; i++) {
            const std::uint64_t a = static_cast<std::uint64_t>(ea) + i;
            if (a < aligned || a >= static_cast<std::uint64_t>(aligned) + 4u) continue;
            const std::uint8_t byte = static_cast<std::uint8_t>((value >> (8u * (size - 1u - i))) & 0xffu);
            const std::uint32_t slot = static_cast<std::uint32_t>(a - aligned);
            const std::uint32_t wshift = 8u * (3u - slot);
            newWord = (newWord & ~(0xffu << wshift)) | (static_cast<std::uint32_t>(byte) << wshift);
        }
        std::uint32_t lr = 0u, ip = 0u, th = 0u;
        std::uint32_t hist[4] = {};
        if (tox2CurCtx != nullptr) {
            lr = static_cast<std::uint32_t>(tox2CurCtx->lr);
            ip = tox2CurCtx->trace[(tox2CurCtx->trace_pos - 1u) & (kTox2TraceSize - 1u)];
            for (std::uint32_t h = 0u; h < 4u; h++) {
                const std::uint32_t back = h + 20u;
                hist[h] = tox2CurCtx->trace_pos >= back
                    ? tox2CurCtx->trace[(tox2CurCtx->trace_pos - back) & (kTox2TraceSize - 1u)] : 0u;
            }
            tox2::GuestThread* ct = tox2::currentThread();
            if (ct != nullptr) th = ct->id();
        }
        static std::atomic<std::uint64_t> partSeq{0};
        const std::uint64_t n = partSeq.fetch_add(1u, std::memory_order_relaxed) + 1u;
        if (n <= 400000u) {
            const std::lock_guard<std::recursive_mutex> lock(s.mutex);
            tox2::logInfo("PARTWR n {} frame {} th {:08x} lr {:08x} ip {:08x} ea {:08x} rel {} size {} old {:08x} new {:08x} val {:016x} hist {:08x} {:08x} {:08x} {:08x}",
                          n, s.frame, th, lr, ip, ea, static_cast<std::int32_t>(ea - partPoolBase), size, oldWord, newWord, value,
                          hist[0], hist[1], hist[2], hist[3]);
        }
    }
    // Step45 (TOX2_TRACE_S45): pool writes of the fn_00016784 callback writer (lr 0001683c),
    // frames 985..992, with the guest call stack and the last reads of the writer function.
    if (tox2::traceStep45On() && s.battleStarted && s.tableBase != 0u && s.frame >= 985u && s.frame <= 992u &&
        tox2CurCtx != nullptr) {
        const std::uint32_t s45PoolBase = s.tableBase - 0x1af280u;
        const std::uint32_t s45Lr = static_cast<std::uint32_t>(tox2CurCtx->lr);
        if (s45Lr == 0x0001683cu && ea >= s45PoolBase - 0x10000u && ea < s45PoolBase + 0x40000u) {
            const std::uint32_t aligned = ea & ~3u;
            const std::uint32_t oldWord = tox2::loadBe32Raw(base, aligned);
            std::uint32_t newWord = oldWord;
            for (std::uint32_t i = 0; i < size && i < 8u; i++) {
                const std::uint64_t a = static_cast<std::uint64_t>(ea) + i;
                if (a < aligned || a >= static_cast<std::uint64_t>(aligned) + 4u) continue;
                const std::uint8_t byte = static_cast<std::uint8_t>((value >> (8u * (size - 1u - i))) & 0xffu);
                const std::uint32_t slot = static_cast<std::uint32_t>(a - aligned);
                const std::uint32_t wshift = 8u * (3u - slot);
                newWord = (newWord & ~(0xffu << wshift)) | (static_cast<std::uint32_t>(byte) << wshift);
            }
            const std::uint32_t ip = tox2CurCtx->trace[(tox2CurCtx->trace_pos - 1u) & (kTox2TraceSize - 1u)];
            const std::uint32_t r13 = static_cast<std::uint32_t>(tox2CurCtx->gpr[13]);
            std::uint32_t th = 0u;
            if (tox2::GuestThread* ct = tox2::currentThread()) th = ct->id();
            const std::uint64_t n = tox2::g_step45WriteSeq.fetch_add(1u, std::memory_order_relaxed) + 1u;
            const bool savedRead = tox2TraceReadOn;
            tox2TraceReadOn = false;
            tox2::GuestFrame frames[12]{};
            const std::size_t nframes = tox2::walkGuestStack(*tox2CurCtx, base, frames, 12u);
            tox2TraceReadOn = savedRead;
            std::string chain;
            for (std::size_t i = 0; i < nframes; i++) {
                chain += std::format(" {:08x}/{:08x}", frames[i].lr, frames[i].function);
            }
            std::string recent;
            for (std::uint32_t i = 0; i < 8u && i < tox2CurCtx->trace_pos; i++) {
                const std::uint32_t idx = (tox2CurCtx->trace_pos - 1u - i) & (kTox2TraceSize - 1u);
                recent += std::format(" {:08x}", static_cast<std::uint32_t>(tox2CurCtx->trace[idx]));
            }
            const std::lock_guard<std::recursive_mutex> lock(s.mutex);
            tox2::logInfo("S45WR n {} frame {} th {:08x} r13 {:08x} lr {:08x} ip {:08x} ea {:08x} rel {} size {} old {:08x} new {:08x} val {:016x} sp {:08x} chain{} trace{}",
                          n, s.frame, th, r13, s45Lr, ip, ea, static_cast<std::int32_t>(ea - s45PoolBase), size,
                          oldWord, newWord, value, static_cast<std::uint32_t>(tox2CurCtx->gpr[1]), chain, recent);
            const std::uint32_t total = tox2::g_step45ReadHead;
            const std::uint32_t firstRead = total > tox2::kStep45ReadRing ? total - tox2::kStep45ReadRing : 0u;
            for (std::uint32_t i = firstRead; i < total; i++) {
                const tox2::Step45Read& r = tox2::g_step45Reads[i % tox2::kStep45ReadRing];
                const std::string norm = (r.ea >= s45PoolBase - 0x10000u && r.ea < s45PoolBase + 0x40000u)
                    ? std::format("p{}", static_cast<std::int32_t>(r.ea - s45PoolBase))
                    : std::format("g{:08x}", r.ea);
                tox2::logInfo("S45RD w {} frame {} th {:08x} r13 {:08x} i {} lr {:08x} ip {:08x} sz {} ea {:08x} norm {} val {:016x}",
                              n, r.frame, th, r13, i, r.lr, r.ip, r.size, r.ea, norm, r.value);
            }
        }
    }
    // Step35 (TOX2_TRACE_POSE): every PPU write that overlaps slot 0's model matrix
    // (node+0x260..0x2c0) or its position object (pos+0..0x60), battle frames <= 1030.
    static const bool tracePose = [] {
        const char* v = std::getenv("TOX2_TRACE_POSE");
        return v != nullptr && v[0] != '\0' && v[0] != '0';
    }();
    if (tracePose && s.battleStarted && s.frame <= 1030u && s.tableBase != 0u) {
        thread_local std::uint32_t cFrame = 0u, cNode = 0u, cPos = 0u, cModel = 0u;
        if (cFrame != s.frame) {
            cFrame = s.frame;
            cNode = 0u;
            cPos = 0u;
            cModel = s.tableBase;  // slot 0 actor object
            std::uint32_t model = 0u, node = 0u, pos = 0u;
            if (tox2::process().memory.isCommitted(s.tableBase + 0x50u, 4u) &&
                (model = tox2::loadBe32Raw(base, s.tableBase + 0x50u)) != 0u &&
                tox2::process().memory.isCommitted(model + 0x34u, 4u) &&
                (node = tox2::loadBe32Raw(base, model + 0x34u)) != 0u &&
                tox2::process().memory.isCommitted(node + 0x9c4u, 4u)) {
                cNode = node;
                pos = tox2::loadBe32Raw(base, node + 0x9c4u);
                if (pos != 0u && tox2::process().memory.isCommitted(pos + 0x60u, 1u)) cPos = pos;
            }
        }
        const std::uint64_t lo = ea;
        const std::uint64_t hi = lo + size;
        int kind = -1;
        std::uint32_t baseOff = 0u;
        if (cNode != 0u && lo < static_cast<std::uint64_t>(cNode) + 0x2c0u && hi > cNode + 0x260u) {
            kind = 0;
            baseOff = cNode;
        } else if (cPos != 0u && lo < static_cast<std::uint64_t>(cPos) + 0x60u && hi > cPos) {
            kind = 1;
            baseOff = cPos;
        } else if (cModel != 0u && lo < static_cast<std::uint64_t>(cModel) + 0x110u && hi > cModel + 0xf4u) {
            kind = 2;
            baseOff = cModel;
        } else if (cModel != 0u && lo < static_cast<std::uint64_t>(cModel) + 0x18u && hi > cModel + 0x10u) {
            kind = 3;
            baseOff = cModel;
        } else if (cModel != 0u && lo < static_cast<std::uint64_t>(cModel) + 0x54u && hi > cModel + 0x50u) {
            kind = 4;
            baseOff = cModel;
        }
        if (kind >= 0) {
            const std::uint32_t aligned = ea & ~3u;
            const std::uint32_t oldWord = tox2::loadBe32Raw(base, aligned);
            std::uint32_t newWord = oldWord;
            for (std::uint32_t i = 0; i < size && i < 8u; i++) {
                const std::uint64_t a = lo + i;
                if (a < aligned || a >= static_cast<std::uint64_t>(aligned) + 4u) continue;
                const std::uint8_t byte = static_cast<std::uint8_t>((value >> (8u * (size - 1u - i))) & 0xffu);
                const std::uint32_t slot = static_cast<std::uint32_t>(a - aligned);
                const std::uint32_t wshift = 8u * (3u - slot);
                newWord = (newWord & ~(0xffu << wshift)) | (static_cast<std::uint32_t>(byte) << wshift);
            }
            std::uint32_t lr = 0u, ip = 0u, r13 = 0u, th = 0u;
            std::uint32_t hist[16] = {};
            if (tox2CurCtx != nullptr) {
                lr = static_cast<std::uint32_t>(tox2CurCtx->lr);
                ip = tox2CurCtx->trace[(tox2CurCtx->trace_pos - 1u) & (kTox2TraceSize - 1u)];
                for (std::uint32_t h = 0u; h < 16u; h++) {
                    const std::uint32_t back = h + 20u;
                    hist[h] = tox2CurCtx->trace_pos >= back
                        ? tox2CurCtx->trace[(tox2CurCtx->trace_pos - back) & (kTox2TraceSize - 1u)] : 0u;
                }
                r13 = static_cast<std::uint32_t>(tox2CurCtx->gpr[13]);
                tox2::GuestThread* ct = tox2::currentThread();
                if (ct != nullptr) th = ct->id();
            }
            const std::lock_guard<std::recursive_mutex> lock(s.mutex);
            tox2::logInfo("POSEWR frame {} kind {} th {:08x} lr {:08x} ip {:08x} r13 {:08x} off {:04x} ea {:08x} size {} old {:08x} new {:08x} val {:016x} hist {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x}",
                          s.frame, kind, th, lr, ip, r13, ea - baseOff, ea, size, oldWord, newWord, value,
                          hist[0], hist[1], hist[2], hist[3], hist[4], hist[5], hist[6], hist[7],
                          hist[8], hist[9], hist[10], hist[11], hist[12], hist[13], hist[14], hist[15]);
        }
    }
    if (!s.traceTime) return;
    if (s.battleStarted && (s.frame < 1u || s.frame > 20u)) return;
    const std::uint64_t lo = ea;
    const std::uint64_t hi = lo + size;
    std::uint32_t lr = 0u;
    std::uint32_t ip = 0u;
    std::uint32_t hasCtx = 0u;
    bool ctxRead = false;
    auto readCtx = [&]() {
        if (ctxRead) return;
        ctxRead = true;
        if (tox2CurCtx != nullptr) {
            lr = static_cast<std::uint32_t>(tox2CurCtx->lr);
            ip = tox2CurCtx->trace[(tox2CurCtx->trace_pos - 1u) & (kTox2TraceSize - 1u)];
            hasCtx = 1u;
        }
    };
    auto mergeWord = [&](std::uint32_t target, std::uint32_t oldWord) {
        std::uint32_t newWord = oldWord;
        for (std::uint32_t i = 0; i < size && i < 8u; i++) {
            const std::uint64_t a = lo + i;
            if (a < target || a >= static_cast<std::uint64_t>(target) + 4u) continue;
            const std::uint8_t byte = static_cast<std::uint8_t>((value >> (8u * (size - 1u - i))) & 0xffu);
            const std::uint32_t slot = static_cast<std::uint32_t>(a - target);
            const std::uint32_t wshift = 8u * (3u - slot);
            newWord = (newWord & ~(0xffu << wshift)) | (static_cast<std::uint32_t>(byte) << wshift);
        }
        return newWord;
    };
    if (!s.battleStarted && s.tableBase != 0u &&
        ea >= 0x30200000u && ea < 0x30400000u) {
        const std::uint32_t aligned = ea & ~3u;
        const std::uint32_t old32 = tox2::loadBe32Raw(base, aligned);
        const std::uint32_t new32 = mergeWord(aligned, old32);
        const std::uint32_t oldNext = tox2::loadBe32Raw(base, aligned + 4u);
        readCtx();
        const std::lock_guard<std::recursive_mutex> lock(s.mutex);
        static constexpr std::size_t kStep20Cap = 2000000u;
        if (s.step20Writes.size() < kStep20Cap) {
            if (s.step20Writes.capacity() == 0u) s.step20Writes.reserve(65536u);
            s.step20Writes.push_back({static_cast<std::uint32_t>(s.wxPreTicks), ea, size, lr, ip, old32, new32, hasCtx, oldNext, value});
            static constexpr std::size_t kStep22Cap = 1000000u;
            if (s.step22Writes.size() < kStep22Cap) {
                if (s.step22Writes.capacity() == 0u) s.step22Writes.reserve(65536u);
                tox2::Step22Write w22;
                w22.tick = static_cast<std::uint32_t>(s.wxPreTicks);
                w22.ea = ea;
                w22.size = size;
                w22.lr = lr;
                w22.ip = ip;
                w22.value = value;
                const tox2::Step22Cur& c = tox2::g_step22Cur;
                w22.curVm = c.vm;
                w22.curFn = c.fn;
                w22.curLr = c.lr;
                w22.curBase = c.base;
                w22.curIp = c.ip;
                w22.curOp = static_cast<std::uint32_t>(c.b[0]) | (static_cast<std::uint32_t>(c.b[1]) << 8);
                w22.curOp |= static_cast<std::uint32_t>(c.b[2]) << 16;
                w22.curOp |= static_cast<std::uint32_t>(c.b[3]) << 24;
                // Step24: 8-byte aligned window old/new value around the write.
                const std::uint32_t a8 = ea & ~7u;
                w22.old8 = (static_cast<std::uint64_t>(tox2::loadBe32Raw(base, a8)) << 32) |
                           tox2::loadBe32Raw(base, a8 + 4u);
                w22.new8 = w22.old8;
                for (std::uint32_t i = 0; i < size && i < 8u; i++) {
                    const std::uint32_t a = ea + i;
                    if (a < a8 || a >= a8 + 8u) continue;
                    const std::uint8_t byte = static_cast<std::uint8_t>((value >> (8u * (size - 1u - i))) & 0xffu);
                    const std::uint32_t shift = 8u * (7u - (a - a8));
                    w22.new8 = (w22.new8 & ~(static_cast<std::uint64_t>(0xffu) << shift)) |
                               (static_cast<std::uint64_t>(byte) << shift);
                }
                s.step22Writes.push_back(w22);
            } else {
                s.step22Overflow++;
            }
        } else {
            s.step20Overflow++;
        }
    }
    const std::uint32_t x = s.wx.load(std::memory_order_relaxed);
    if (x != 0u) {
        const std::uint32_t target = x + 0x14u;
        if (lo < static_cast<std::uint64_t>(target) + 4u && hi > target) {
            const std::uint32_t oldWord = tox2::loadBe32Raw(base, target);
            const std::uint32_t newWord = mergeWord(target, oldWord);
            readCtx();
            const std::optional<std::uint32_t> tid = tox2::currentGuestThreadId();
            const std::uint64_t n = s.wxCount.fetch_add(1u, std::memory_order_relaxed) + 1u;
            const bool pre = !s.battleStarted;
            const std::uint64_t preTick = pre ? s.wxPreTicks : 0u;
            const std::lock_guard<std::recursive_mutex> lock(s.mutex);
            tox2::logInfo("WXWR n {} frame {} x {:08x} size {} ea {:08x} lr {:08x} ip {:08x} ctx {} tid {:08x} old {:08x} new {:08x} val {:016x} pre {}",
                          n, s.frame, x, size, ea, lr, ip, hasCtx, tid.value_or(0u), oldWord, newWord, value, preTick);
            if (n == 1u && s.step20Have) {
                std::string dump;
                for (int i = 0; i < 13; i++) {
                    dump += std::format(" {:02x}:{:08x}", 4 * i, s.step20Words[static_cast<std::size_t>(i)]);
                }
                tox2::logInfo("STEP20 R5 tick {} lr {:08x} r5 {:08x} dump{}", s.step20Tick, s.step20Lr, s.step20R5, dump);
                const std::uint32_t target = s.step20R5 + 0x14u;
                std::uint64_t shown = 0u;
                for (std::size_t i = 0; i < s.step20ScanEnd; i++) {
                    const tox2::Step20Write& w = s.step20Writes[i];
                    const std::uint64_t wlo = w.ea;
                    const std::uint64_t whi = wlo + w.size;
                    if (wlo < static_cast<std::uint64_t>(target) + 4u && whi > target) {
                        const std::uint32_t aligned = w.ea & ~3u;
                        const std::uint32_t oldWord = aligned == target ? w.oldWord : w.oldNext;
                        std::uint32_t newWord = oldWord;
                        for (std::uint32_t i = 0; i < w.size && i < 8u; i++) {
                            const std::uint64_t a = static_cast<std::uint64_t>(w.ea) + i;
                            if (a < target || a >= static_cast<std::uint64_t>(target) + 4u) continue;
                            const std::uint8_t byte = static_cast<std::uint8_t>((w.value >> (8u * (w.size - 1u - i))) & 0xffu);
                            const std::uint32_t slot = static_cast<std::uint32_t>(a - target);
                            const std::uint32_t wshift = 8u * (3u - slot);
                            newWord = (newWord & ~(0xffu << wshift)) | (static_cast<std::uint32_t>(byte) << wshift);
                        }
                        tox2::logInfo("STEP20 W n {} tick {} size {} ea {:08x} lr {:08x} ip {:08x} ctx {} old {:08x} new {:08x} val {:016x}",
                                      ++shown, w.tick, w.size, w.ea, w.lr, w.ip, w.hasCtx, oldWord, newWord, w.value);
                    }
                }
                tox2::logInfo("STEP20 DONE target {:08x} matched {} scanned {} overflow {}", target, shown, s.step20ScanEnd, s.step20Overflow);
                // Step21: the size-8 write to target is the VM handler's stack shuffle. Name the op that
                // did it, its script base/ip/opcode bytes, the stack it saw, and the writes that filled it.
                std::size_t wIdx = s.step20ScanEnd;
                for (std::size_t i = 0; i < s.step20ScanEnd; i++) {
                    const tox2::Step20Write& w = s.step20Writes[i];
                    if (w.ip == 0x003e9d64u && w.size == 8u && w.ea <= target && target < w.ea + 8u) wIdx = i;
                }
                if (wIdx < s.step20ScanEnd) {
                    const tox2::Step20Write& w = s.step20Writes[wIdx];
                    const std::uint32_t callVm = s.step20CallVm;
                    tox2::logInfo("STEP21 WRITE idx {} tick {} ea {:08x} size {} lr {:08x} ip {:08x} val {:016x} old {:08x} new {:08x}",
                                  wIdx, w.tick, w.ea, w.size, w.lr, w.ip, w.value, w.oldWord, w.newWord);
                    std::size_t match = s.step21Ops.size();
                    for (std::size_t i = 0; i < s.step21Ops.size(); i++) {
                        const tox2::Step21Op& o = s.step21Ops[i];
                        if (o.fn != 0x003e9d64u || o.tick != w.tick || o.vm != callVm || o.sp == 0u) continue;
                        const std::uint32_t cnt = static_cast<std::uint32_t>(o.bytes[1] & 0x0fu);
                        if (cnt >= 2u && w.ea == o.sp + ((cnt - 1u) << 3)) match = i;
                    }
                    auto bytesHex = [](const tox2::Step21Op& o) {
                        std::string h;
                        for (int i = 0; i < 12; i++) h += std::format("{:02x}", o.bytes[i]);
                        return h;
                    };
                    auto opLine = [&](const char* tag, const tox2::Step21Op& o) {
                        tox2::logInfo("{} seq {} tick {} fn {:08x} vm {:08x} lr {:08x} base {:08x} ip {:08x} off {:08x} sp {:08x} ret {:08x} wait {:08x} desc {:08x} bytes {} slots {} {:016x} {:016x} {:016x} {:016x} {:016x} {:016x} {:016x} {:016x}",
                                      tag, o.seq, o.tick, o.fn, o.vm, o.lr, o.base, o.ip, o.ip - o.base, o.sp, o.ret, o.wait, o.desc,
                                      bytesHex(o), o.slotOk, o.slots[0], o.slots[1], o.slots[2], o.slots[3], o.slots[4], o.slots[5], o.slots[6], o.slots[7]);
                    };
                    if (match < s.step21Ops.size()) {
                        const tox2::Step21Op& m = s.step21Ops[match];
                        opLine("STEP21 OP", m);
                        int shownPrev = 0;
                        for (std::size_t k = match; k > 0u && shownPrev < 40; k--) {
                            const tox2::Step21Op& o = s.step21Ops[k - 1u];
                            if (o.vm != m.vm) continue;
                            if (m.seq - o.seq > 400u) break;
                            opLine("STEP21 PREV", o);
                            shownPrev++;
                        }
                    }
                    const std::uint64_t handle = (static_cast<std::uint64_t>(s.step20Words[6]) << 32) | s.step20Words[7];
                    std::uint32_t table = 0u, fnAddr = 0u;
                    if (tox2::process().memory.isCommitted(0x10b8808u, 4u)) table = tox2Read32(base, 0x10b8808u);
                    const std::uint32_t h = static_cast<std::uint32_t>(handle & 0xffffffull);
                    if (table != 0u && tox2::process().memory.isCommitted(table + h * 4u, 4u)) fnAddr = tox2Read32(base, table + h * 4u);
                    tox2::logInfo("STEP21 CALL r5 {:08x} arg0 {:08x} arg1 {:08x} arg2 {:08x} slot3 {:016x} handle {:06x} table {:08x} fn {:08x}",
                                  s.step20R5, s.step20Words[1], s.step20Words[3], s.step20Words[5], handle, h, table, fnAddr);
                    // Step22: every write overlapping the duel VM's [vm+0x108c] from table load to now.
                    {
                        const std::uint32_t slot = callVm + 0x108cu;
                        const std::uint64_t slo = slot;
                        const std::uint64_t shi = slo + 4u;
                        std::uint32_t lastIdx = 0xffffffffu;
                        std::uint32_t shown22 = 0u;
                        std::uint32_t other22 = 0u;
                        for (std::size_t i = 0; i < s.step22Writes.size(); i++) {
                            const tox2::Step22Write& r = s.step22Writes[i];
                            const std::uint64_t rlo = r.ea;
                            const std::uint64_t rhi = rlo + r.size;
                            if (rlo >= shi || rhi <= slo) continue;
                            const std::uint32_t idx = static_cast<std::uint32_t>(i);
                            lastIdx = idx;
                            shown22++;
                            if (r.curVm != 0u && r.curVm != callVm) other22++;
                            if (r.curVm == 0u) {
                                tox2::logInfo("STEP22 W idx {} tick {} n {} size {} ea {:08x} val {:016x} lr {:08x} ip {:08x} writer native ctx {}",
                                              idx, r.tick, shown22, r.size, r.ea, r.value, r.lr, r.ip, r.curVm == 0u ? 0 : 1);
                            } else {
                                tox2::logInfo("STEP22 W idx {} tick {} n {} size {} ea {:08x} val {:016x} lr {:08x} ip {:08x} curvm {:08x} curfn {:08x} curlr {:08x} curoff {:08x} curop {:08x} vmrole {}",
                                              idx, r.tick, shown22, r.size, r.ea, r.value, r.lr, r.ip, r.curVm, r.curFn, r.curLr,
                                              r.curIp - r.curBase, r.curOp, r.curVm == callVm ? "duel" : "other");
                            }
                        }
                        tox2::logInfo("STEP22 SLOT vm {:08x} slot {:08x} v {:016x} now {:08x} writes {} total {} other {} overflow {}",
                                      callVm, slot, match < s.step21Ops.size() ? s.step21Ops[match].slots[0] : 0ull,
                                      tox2Read32(base, slot), shown22, s.step22Writes.size(), other22, s.step22Overflow);
                        if (lastIdx != 0xffffffffu) {
                            const tox2::Step22Write& r = s.step22Writes[lastIdx];
                            if (r.curVm == 0u) {
                                tox2::logInfo("STEP22 LAST idx {} tick {} size {} ea {:08x} val {:016x} lr {:08x} ip {:08x} writer native",
                                              lastIdx, r.tick, r.size, r.ea, r.value, r.lr, r.ip);
                            } else {
                                tox2::logInfo("STEP22 LAST idx {} tick {} size {} ea {:08x} val {:016x} lr {:08x} ip {:08x} curvm {:08x} curfn {:08x} curlr {:08x} curoff {:08x} curop {:08x} vmrole {}",
                                              lastIdx, r.tick, r.size, r.ea, r.value, r.lr, r.ip, r.curVm, r.curFn, r.curLr,
                                              r.curIp - r.curBase, r.curOp, r.curVm == callVm ? "duel" : "other");
                            }
                        }
                    }
                    int shownS = 0;
                    std::vector<std::string> sLines;
                    for (std::size_t i = 0; i <= wIdx; i++) {
                        const tox2::Step20Write& r = s.step20Writes[i];
                        const std::uint64_t rlo = r.ea;
                        const std::uint64_t rhi = rlo + r.size;
                        if (r.tick + 2u < w.tick) continue;
                        if (rlo < static_cast<std::uint64_t>(s.step20R5) || rhi > static_cast<std::uint64_t>(s.step20R5) + 0x40u) continue;
                        sLines.push_back(std::format("STEP21 S idx {} tick {} size {} ea {:08x} lr {:08x} ip {:08x} val {:016x}", i, r.tick, r.size, r.ea, r.lr, r.ip, r.value));
                    }
                    for (std::size_t i = sLines.size() > 60u ? sLines.size() - 60u : 0u; i < sLines.size(); i++) {
                        tox2::logInfo("{}", sLines[i]);
                        shownS++;
                    }
                    (void)shownS;
                }
            }
        }
    }
    const std::uint32_t cmdWatch = s.wxCmdWatch.load(std::memory_order_relaxed);
    if (!s.battleStarted && cmdWatch != 0u && s.wxPreTicks <= 37u &&
        lo < static_cast<std::uint64_t>(cmdWatch) + 4u && hi > cmdWatch) {
        const std::uint32_t oldWord = tox2::loadBe32Raw(base, cmdWatch);
        const std::uint32_t newWord = mergeWord(cmdWatch, oldWord);
        readCtx();
        const std::optional<std::uint32_t> tid = tox2::currentGuestThreadId();
        const std::uint64_t n = s.wxCmdCount.fetch_add(1u, std::memory_order_relaxed) + 1u;
        const std::lock_guard<std::recursive_mutex> lock(s.mutex);
        tox2::logInfo("CMDWR n {} tick {} size {} ea {:08x} target {:08x} lr {:08x} ip {:08x} ctx {} tid {:08x} old {:08x} new {:08x} val {:016x}",
                      n, s.wxPreTicks, size, ea, cmdWatch, lr, ip, hasCtx, tid.value_or(0u), oldWord, newWord, value);
    }
}

void tox2StateWriteWatch(uint32_t ea, uint32_t value) {
    tox2::State& s = tox2::state();
    if (!s.enabled || s.tableBase == 0u) return;
    const std::uint32_t rel = ea - s.tableBase;
    if (rel >= 4u * 0x800u) return;
    const std::uint32_t slot = rel >> 11;
    const std::uint32_t off = rel & 0x7ffu;
    if (off < 0x2a4u || off >= 0x2d4u) return;
    std::uint32_t fn = 0;
    if (tox2CurCtx != nullptr) {
        fn = tox2CurCtx->trace[(tox2CurCtx->trace_pos - 1u) & (kTox2TraceSize - 1u)];
    }
    float f;
    std::memcpy(&f, &value, sizeof f);
    static std::unordered_map<std::uint64_t, std::uint32_t> seen;
    const std::uint64_t key = (static_cast<std::uint64_t>(fn) << 32) | (static_cast<std::uint64_t>(slot) << 16) | off;
    const std::uint32_t n = seen[key]++;
    if (n >= 6u && s.frame > 3u) return;
    const std::lock_guard<std::recursive_mutex> lock(s.mutex);
    tox2::logInfo("WRITE WATCH frame {} fn {:08x} slot {} off {:x} val {:.4f} n {}", s.frame, fn, slot, off,
                  static_cast<double>(f), n);
}
}  // extern "C"

// Frame 25-35 trace (TOX2_TRACE_RNG=1): logs each entry of the battle-action functions and each
// global RNG draw in that window, with the actor the last traced entry was given (r3).
static bool traceRngOn() {
    static const bool on = [] {
        const char* v = std::getenv("TOX2_TRACE_RNG");
        return v != nullptr && v[0] == '1';
    }();
    return on;
}
static std::uint32_t traceLastFn = 0;
static std::uint32_t traceLastA = 0;

static std::uint32_t traceSlot(const char* tag, std::uint32_t v, std::uint32_t tableBase) {
    if (tableBase != 0u && v >= tableBase && v - tableBase < 16u * 0x800u && (v - tableBase) % 0x800u == 0u) {
        return (v - tableBase) / 0x800u;
    }
    (void)tag;
    return 0xffffu;
}

extern "C" void tox2TraceEnter(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    if (!traceRngOn()) return;
    tox2::State& s = tox2::state();
    if (!s.enabled || s.frame < 25u || s.frame > 35u) return;
    const std::lock_guard<std::recursive_mutex> lock(s.mutex);
    const std::uint32_t a = static_cast<std::uint32_t>(ctx->gpr[3]);
    const std::uint32_t r4 = static_cast<std::uint32_t>(ctx->gpr[4]);
    const std::uint32_t r5 = static_cast<std::uint32_t>(ctx->gpr[5]);
    const std::uint32_t r6 = static_cast<std::uint32_t>(ctx->gpr[6]);
    traceLastFn = addr;
    traceLastA = a;
    std::string f;
    if (tox2::process().memory.isCommitted(a, 0x400u)) {
        const std::uint32_t slot = traceSlot("r3", a, s.tableBase);
        f = std::format(" slot {} p30 {} p34 {} p14 {:x} p29 {:x} p194 {:x} p330 {:x} p350 {:x} p358 {:x}", slot,
                        tox2Read32(base, a + 0x30u), tox2Read32(base, a + 0x34u), tox2Read32(base, a + 0x14u),
                        tox2Read8(base, a + 0x29u), tox2Read32(base, a + 0x194u), tox2Read32(base, a + 0x330u),
                        tox2Read32(base, a + 0x350u), tox2Read32(base, a + 0x358u));
        const std::uint32_t p350 = tox2Read32(base, a + 0x350u);
        f += std::format(" s350 {} s3 {} s4 {} s5 {} s6 {}", traceSlot("p350", p350, s.tableBase),
                         traceSlot("r3", a, s.tableBase), traceSlot("r4", r4, s.tableBase),
                         traceSlot("r5", r5, s.tableBase), traceSlot("r6", r6, s.tableBase));
        if (addr == 0x003e9d64u) {
            const std::uint32_t g = tox2Read32(base, 0x10af8e0u);
            std::uint32_t cur = 0;
            std::uint32_t g0 = 0, g1 = 0, h = 0;
            if (g != 0u && tox2::process().memory.isCommitted(g, 12u)) {
                g0 = tox2Read32(base, g);
                g1 = tox2Read32(base, g + 4u);
                if (g0 == 0u ? g1 != 0u
                             : (tox2::process().memory.isCommitted(g0, 4u) && tox2Read32(base, g0) == g1)) {
                    h = tox2Read32(base, g + 8u);
                    if (h != 0u && tox2::process().memory.isCommitted(h, 0x90u)) {
                        const std::uint32_t self = tox2Read32(base, h + 0x8cu);
                        if (self != 0u && tox2::process().memory.isCommitted(self, 4u)) cur = tox2Read32(base, self);
                    }
                }
            }
            f += std::format(" cur {:08x} s{}", cur, traceSlot("cur", cur, s.tableBase));
        }
        if (addr == 0x000b8e3cu || addr == 0x004262bcu) {
            const std::uint32_t ptr = tox2Read32(base, a + 0xcu);
            if (tox2::process().memory.isCommitted(ptr, 8u)) {
                const std::uint32_t id = tox2Read32(base, ptr);
                const std::uint32_t arg = tox2Read32(base, ptr + 4u);
                f += std::format(" c0c {:08x} id {:08x} arg {:08x}", ptr, id, arg);
            } else {
                f += std::format(" c0c {:08x} uncommitted", ptr);
            }
        }
    }
    std::uint32_t chain[4] = {static_cast<std::uint32_t>(ctx->lr), 0, 0, 0};
    std::uint64_t sp = ctx->gpr[1];
    for (int depth = 1; depth < 4; depth++) {
        const std::uint64_t prev = tox2Read64(base, static_cast<std::uint32_t>(sp));
        if (prev <= sp || prev - sp > 0x100000u || (prev & 0xfu) != 0) break;
        chain[depth] = static_cast<std::uint32_t>(tox2Read64(base, static_cast<std::uint32_t>(prev + 16u)));
        sp = prev;
    }
    tox2::logInfo("TRACE ENTER frame {} fn {:08x} actor {:08x} a4 {:x} r5 {:08x} r6 {:08x}{} lr {:08x} chain {:08x} {:08x} {:08x}",
                  s.frame, addr, a, r4, r5, r6, f, chain[0], chain[1], chain[2], chain[3]);
}

// Trace only: called by the enemy-AI skip wrapper when it skips an actor.
extern "C" void tox2TraceSkipActor(uint32_t actor) {
    if (!traceRngOn()) return;
    tox2::State& s = tox2::state();
    if (!s.enabled || s.frame < 25u || s.frame > 35u) return;
    const std::lock_guard<std::recursive_mutex> lock(s.mutex);
    tox2::logInfo("TRACE SKIP ACTOR frame {} actor {:08x} slot {}", s.frame, actor,
                  traceSlot("actor", actor, s.tableBase));
}

// Trace only: called by the fn_003e9d64 wrapper after the generated step body returns.
extern "C" void tox2TraceVmExit(uint8_t* base, uint32_t vm) {
    tox2TraceReadOn = false;
    if (base == nullptr) return;
    tox2::State& s = tox2::state();
    if (!s.enabled || !s.traceTime || !s.battleStarted) return;
    if (s.frame < 15u || s.frame > 22u || vm != 0x302e36c8u) return;
    const std::lock_guard<std::recursive_mutex> lock(s.mutex);
    auto w = [&](std::uint32_t off) { return (off & 3u) == 0u ? tox2Read32(base, vm + off) : 0u; };
    tox2::logInfo("VMX frame {} r3={:x} f0={:x} flag={:x} pc14={:x} w20={:x} w24={:x} w30={:x} t {} {} {} {}", s.frame,
                  vm, w(0xf0u), w(0xacu), w(0x14u), w(0x20u), w(0x24u), w(0x30u), s.timeCounts[0], s.timeCounts[1],
                  s.timeCounts[2], s.timeCounts[3]);
}

// Step38 trace (TOX2_TRACE_DC): fn_000dc2b4 and its callees, frames 1012-1014.
static thread_local bool dcActive = false;
static thread_local std::uint8_t* dcBase = nullptr;
static thread_local std::uint64_t dcSeq = 0;
static thread_local std::uint32_t dcFrame = 0;
static thread_local std::uint32_t dcPendingFn = 0;
static thread_local std::uint32_t dcPendingLr = 0;
static thread_local std::uint32_t dcPendingR3 = 0;
static thread_local std::uint32_t dcPendingSeq = 0;
static thread_local std::uint32_t dcPendingFrame = 0;
static thread_local std::uint64_t dcLines = 0;

static bool dcTraceOn() {
    static const bool on = [] {
        const char* v = std::getenv("TOX2_TRACE_DC");
        return v != nullptr && v[0] == '1';
    }();
    return on;
}

static std::string dcFmtF32(const std::uint8_t* base, std::uint32_t ea) {
    if (ea == 0u || (ea & 3u) != 0u || !tox2::process().memory.isCommitted(ea, 4u)) return "na";
    const std::uint32_t w = tox2Read32(base, ea);
    float f;
    std::memcpy(&f, &w, 4);
    return std::format("{:08x}({})", w, f);
}

static std::string dcVec3(const std::uint8_t* base, std::uint32_t ea) {
    return std::format("[{} {} {}]", dcFmtF32(base, ea), dcFmtF32(base, ea + 4u), dcFmtF32(base, ea + 8u));
}

static std::string dcU32(const std::uint8_t* base, std::uint32_t ea) {
    if (ea == 0u || (ea & 3u) != 0u || !tox2::process().memory.isCommitted(ea, 4u)) return "na";
    return std::format("{:08x}", tox2Read32(base, ea));
}

// Step29 trace: result of each traced fn_9b47d8 call, read from r3 when the call returns.
TOX2_TLS int tox2RngPostArmed = 0;
static std::uint32_t rngPostLr = 0;
static std::uint32_t rngPostR13 = 0;
static std::uint32_t rngPostFrame = 0;
static std::uint64_t rngPostSeq = 0;

// Step67 (TOX2_TRACE_S67): main-thread rng call trace in battle frames 1..1020.
//   S67R   fn_009b47d8 entry: seq, frame, tick (battle-start tick), lr, r3, r4, stack chain a1..a4 (S57Q walk).
//   S67RET fn_009b47d8 return: seq, res (r3 at return).
//   S67A / S67B: fn_009872a0 / fn_009b5d68 entry: seq, frame, lr.
constexpr std::uint64_t kS67Cap = 5000ull;
static std::uint64_t g_s67Seq = 0;
static std::uint64_t g_s67AbSeq = 0;
static thread_local std::uint64_t s67PostSeq = 0;

static void s67Chain(const Tox2PpuContext* ctx, const std::uint8_t* base, std::uint32_t out[4]) {
    out[0] = out[1] = out[2] = out[3] = 0u;
    std::uint32_t n = 0;
    std::uint64_t sp = ctx->gpr[1];
    for (int depth = 0; depth < 4; depth++) {
        if (sp == 0u || (sp & 0xfu) != 0u || sp > 0xffffffffull ||
            !tox2::process().memory.isCommitted(static_cast<std::uint32_t>(sp), 8u))
            break;
        const std::uint64_t prev = tox2Read64(base, static_cast<std::uint32_t>(sp));
        if (prev <= sp || prev - sp > 0x100000u || (prev & 0xfu) != 0u || prev > 0xffffffffull) break;
        const std::uint32_t retEa = static_cast<std::uint32_t>(prev + 16u);
        if (!tox2::process().memory.isCommitted(retEa, 8u)) break;
        out[n++] = static_cast<std::uint32_t>(tox2Read64(base, retEa));
        sp = prev;
    }
}

// Step71c (netplay, no trace env): the pre-battle entry draws of the placement block, logged once each.
// Entry = the placement draw lr 0009ad98 and the lr 004262f0 draw (a4 0x0a) right after it; at most four
// entries per battle. Slot by range (Claude 22:03): 0x5a (90) first = slot 2, 0x5a second = slot 3,
// 0xc8 (200) = slot 1, 0x96 (150) = slot 0. A 0x0a draw carries the slot of the entry draw before it.
static thread_local std::uint64_t g_entrySeq = 0;
static thread_local std::uint64_t g_entryPending = 0;
static thread_local std::uint32_t g_entryTick = 0, g_entryLr = 0, g_entryA4 = 0;
static thread_local std::uint32_t g_entry5aCount = 0;
static thread_local int g_entrySlot = -1;
static thread_local bool g_entryWasBattle = false;

extern "C" void tox2RngPostCall(Tox2PpuContext* ctx) {
    if (tox2S57On != 0u && tox2::g_s57RngOn) {
        --tox2RngPostArmed;
        tox2::s57RngPost(ctx);
        return;
    }
    if (tox2RngPostArmed <= 0) return;
    --tox2RngPostArmed;
    if (tox2RngPostArmed > 0) return;
    if (g_entryPending != 0u) {
        const std::uint64_t n = g_entryPending;
        g_entryPending = 0u;
        const std::uint32_t res = static_cast<std::uint32_t>(ctx->gpr[3]);
        std::string slot;
        if (g_entrySlot >= 0) {
            if (g_entryLr == 0x0009ad98u)
                slot = std::format(" slot{} ({} entry draw)", g_entrySlot,
                                   g_entryA4 == 0x5au ? (g_entrySlot == 2 ? "1st 0x5a" : "2nd 0x5a")
                                                      : (g_entryA4 == 0xc8u ? "0xc8" : "0x96"));
            else
                slot = std::format(" slot{} (0x0a draw after the entry draw)", g_entrySlot);
        }
        tox2::logInfo("ENTRY: n {} tick {} lr {:08x} a4 {:08x} res {:08x} ({}){}", n, g_entryTick, g_entryLr,
                      g_entryA4, res, static_cast<std::int32_t>(res), slot);
        return;
    }
    if (dcPendingFn != 0u) {
        const std::uint32_t fn = dcPendingFn;
        dcPendingFn = 0u;
        if (tox2::state().enabled && dcTraceOn() && dcBase != nullptr) {
            const std::lock_guard<std::recursive_mutex> lock(tox2::state().mutex);
            const std::uint32_t g3 = static_cast<std::uint32_t>(ctx->gpr[3]);
            const std::uint32_t lr = static_cast<std::uint32_t>(ctx->lr);
            std::string extra;
            switch (fn) {
                case 0x0047f948u:
                case 0x009b4708u:
                    extra = "res-f1";
                    break;
                case 0x009b46a8u:
                    extra = std::format("outR3 {:08x} vecRets {} argR3 {:08x} vecArg {}", g3, dcVec3(dcBase, g3),
                                        dcPendingR3, dcVec3(dcBase, dcPendingR3));
                    break;
                case 0x009b44e8u:
                    extra = std::format("vecRets {}", dcVec3(dcBase, g3));
                    break;
                case 0x00480f4cu:
                    extra = std::format("vecRets {}", dcVec3(dcBase, g3));
                    break;
                case 0x00046240u:
                    extra = std::format("actor+f4 {} +f8 {} +fc {} +100 {} +104 {} +108 {} +10c {}",
                                        dcFmtF32(dcBase, g3 + 0xf4u), dcFmtF32(dcBase, g3 + 0xf8u),
                                        dcFmtF32(dcBase, g3 + 0xfcu), dcFmtF32(dcBase, g3 + 0x100u),
                                        dcFmtF32(dcBase, g3 + 0x104u), dcFmtF32(dcBase, g3 + 0x108u),
                                        dcFmtF32(dcBase, g3 + 0x10cu));
                    break;
                default:
                    extra = std::format("res {:08x} ({})", g3, static_cast<std::int32_t>(g3));
                    break;
            }
            tox2::logInfo("DCRET frame {} seq {} fn {:08x} lr {:08x} entrylr {:08x} {} f1 {}", dcPendingFrame,
                          dcPendingSeq, fn, lr, dcPendingLr, extra, ctx->fpr[1].f64);
        }
        return;
    }
    if (s67PostSeq != 0u) {
        const std::uint64_t n67 = s67PostSeq;
        s67PostSeq = 0u;
        const tox2::State& st67 = tox2::state();
        if (st67.enabled && st67.s67Trace) {
            const std::lock_guard<std::recursive_mutex> lock(tox2::state().mutex);
            const std::uint32_t res67 = static_cast<std::uint32_t>(ctx->gpr[3]);
            tox2::logInfo("S67RET n {} res {:08x}", n67, res67);
        }
        return;
    }
    if (!tox2::state().enabled || !traceRngOn()) return;
    const std::lock_guard<std::recursive_mutex> lock(tox2::state().mutex);
    const std::uint32_t res = static_cast<std::uint32_t>(ctx->gpr[3]);
    tox2::logInfo("TRACE RNG CALL seq {} frame {} lr 0x{:08x} r13 0x{:08x} result {} 0x{:08x}", rngPostSeq,
                  rngPostFrame, rngPostLr, rngPostR13, static_cast<std::int32_t>(res), res);
}


extern "C" void tox2RngHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    tox2::State& s = tox2::state();
    if (!s.harness) return;
    const std::lock_guard<std::recursive_mutex> lock(s.mutex);
    const std::uint32_t r13 = static_cast<std::uint32_t>(ctx->gpr[13]);
    tox2::RngThread& t = s.rng[r13];
    if (addr == 0x009872a0u) {
        t.callsA++;
        // Step67 (TOX2_TRACE_S67): main-thread fn_009872a0 calls in battle frames 1..1020.
        if (s.s67Trace && s.battleStarted && s.frame >= 1u && s.frame <= 1020u) {
            const tox2::GuestThread* ct = tox2::currentThread();
            const std::uint32_t th = ct != nullptr ? ct->id() : 0u;
            if (th == 0x01000000u) {
                const std::uint64_t n = ++g_s67AbSeq;
                if (n <= kS67Cap)
                    tox2::logInfo("S67A n {} frame {} lr {:08x}", n, s.frame, static_cast<std::uint32_t>(ctx->lr));
            }
        }
    } else if (addr == 0x009b47d8u) {
        t.callsC++;
        const std::uint32_t caller = static_cast<std::uint32_t>(ctx->lr);
        // Step60 (TOX2_S57_PIN=2): pin before the first draw of the pre-arm placement block.
        // Step71b: the early pin no longer needs the S57 trace (TOX2_NETPLAY turns it on without TOX2_TRACE_S57).
        if (!s.battleStarted && caller == 0x004262f0u &&
            tox2::g_s57PinOn.load(std::memory_order_relaxed) == 2u &&
            tox2::g_s57PinEarlyDone.exchange(1u, std::memory_order_relaxed) == 0u) {
            tox2::s57PinMtStates(base, "early first lr 004262f0 draw");
        }
        // Step67 (TOX2_TRACE_S67): main-thread fn_009b47d8 calls in battle frames 1..1020.
        if (s.s67Trace && s.battleStarted && s.frame >= 1u && s.frame <= 1020u) {
            const tox2::GuestThread* ct = tox2::currentThread();
            const std::uint32_t th = ct != nullptr ? ct->id() : 0u;
            if (th == 0x01000000u) {
                const std::uint64_t n = ++g_s67Seq;
                if (n <= kS67Cap) {
                    std::uint32_t chain[4];
                    s67Chain(ctx, base, chain);
                    tox2::logInfo("S67R n {} frame {} tick {} lr {:08x} r3 {:08x} r4 {:08x} chain {:08x} {:08x} {:08x} {:08x}",
                                  n, s.frame, static_cast<std::uint32_t>(s.wxPreTicks), caller,
                                  static_cast<std::uint32_t>(ctx->gpr[3]), static_cast<std::uint32_t>(ctx->gpr[4]),
                                  chain[0], chain[1], chain[2], chain[3]);
                    s67PostSeq = n;
                    tox2RngPostArmed = 1;
                }
            }
        }
        static std::unordered_map<std::uint32_t, std::uint64_t> seen;
        const std::uint64_t n = seen[caller]++;
        if (s.enabled && n < 4u)
            tox2::logInfo("GLOBAL RNG: fn_9b47d8 lr 0x{:08x} frame {} r13 0x{:08x} n {}", caller, s.frame, r13, n);
        // Step29: battle frames 1-200, one line per call with frame, caller lr and result (logged on return).
        if (traceRngOn() && s.frame >= 1u && s.frame <= 200u) {
            static std::uint64_t seq = 0;
            rngPostSeq = ++seq;
            rngPostLr = caller;
            rngPostR13 = r13;
            rngPostFrame = s.frame;
            tox2RngPostArmed = 1;
        }
        if (tox2S57On != 0u && !s.battleStarted) {
            const std::uint64_t seq = tox2::g_s57RSeq.fetch_add(1u, std::memory_order_relaxed) + 1u;
            if (seq <= tox2::kS57RCap) {
                tox2::g_s57RngOn = true;
                tox2::g_s57RngSeq = seq;
                tox2::g_s57RngLr = caller;
                tox2::g_s57RngR13 = r13;
                tox2::g_s57RngTick = static_cast<std::uint32_t>(s.wxPreTicks);
                tox2::g_s57RngA3 = static_cast<std::uint32_t>(ctx->gpr[3]);
                tox2::g_s57RngA4 = static_cast<std::uint32_t>(ctx->gpr[4]);
                tox2::g_s57RngListN = 0u;
                if (caller == 0x000d4aecu) {
                    const std::uint32_t sp = static_cast<std::uint32_t>(ctx->gpr[1]);
                    tox2::g_s57RngB94 = tox2::s57Raw32(base, sp + 0x94u);
                    tox2::g_s57RngB98 = tox2::s57Raw32(base, sp + 0x98u);
                    if (tox2::g_s57PinOn.load(std::memory_order_relaxed) != 0u) {
                        const std::uint32_t cnt = tox2::g_s57RngB98 >= tox2::g_s57RngB94
                                                      ? (tox2::g_s57RngB98 - tox2::g_s57RngB94) >> 2
                                                      : 0u;
                        tox2::g_s57RngListN = cnt < 16u ? cnt : 16u;
                        for (std::uint32_t i = 0; i < tox2::g_s57RngListN; i++)
                            tox2::g_s57RngList[i] = tox2::s57Raw32(base, tox2::g_s57RngB94 + i * 4u);
                    }
                }
                tox2RngPostArmed = 1;
            }
        }
        // Step72 (TOX2_ENTRY_KEY): slot of a pre-battle entry draw (lr 0009ad98) from its range, then
        // reseed the fn_9b47d8 MT19937 state per slot so the entry draw and the 0x0a draw after it do
        // not depend on the arrival order. The entry state resets when the battle starts.
        if (s.battleStarted != g_entryWasBattle) {
            g_entryWasBattle = s.battleStarted;
            if (s.battleStarted) {
                g_entry5aCount = 0;
                g_entrySlot = -1;
                g_entryPending = 0;
                g_entrySeq = 0;
            }
        }
        if (!s.battleStarted && caller == 0x0009ad98u) {
            const std::uint32_t a4 = static_cast<std::uint32_t>(ctx->gpr[4]);
            int slot = -1;
            if (a4 == 0xc8u) slot = 1;
            else if (a4 == 0x96u) slot = 0;
            else if (a4 == 0x5au) slot = g_entry5aCount++ == 0u ? 2 : 3;
            g_entrySlot = slot;
            if (slot >= 0 && s.entryKey) tox2::entryKeySeed(base, static_cast<std::uint32_t>(slot));
        }
        // Step71c: netplay entry-draw log (no trace env needed). Skipped when another post hook is armed.
        if (s.netplay && !s.battleStarted && tox2RngPostArmed == 0 &&
            (caller == 0x0009ad98u ||
             (caller == 0x004262f0u && static_cast<std::uint32_t>(ctx->gpr[4]) == 0x0au))) {
            g_entryPending = ++g_entrySeq;
            g_entryLr = caller;
            g_entryA4 = static_cast<std::uint32_t>(ctx->gpr[4]);
            g_entryTick = static_cast<std::uint32_t>(s.wxPreTicks);
            tox2RngPostArmed = 1;
        }
    } else {
        t.callsB++;
        // Step67 (TOX2_TRACE_S67): main-thread fn_009b5d68 calls in battle frames 1..1020.
        if (s.s67Trace && s.battleStarted && s.frame >= 1u && s.frame <= 1020u) {
            const tox2::GuestThread* ct = tox2::currentThread();
            const std::uint32_t th = ct != nullptr ? ct->id() : 0u;
            if (th == 0x01000000u) {
                const std::uint64_t n = ++g_s67AbSeq;
                if (n <= kS67Cap)
                    tox2::logInfo("S67B n {} frame {} lr {:08x}", n, s.frame, static_cast<std::uint32_t>(ctx->lr));
            }
        }
    }
}

extern "C" void tox2DcTraceHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    if (addr == 0x000dc2b4u) tox2::p2ProofEntry(ctx, base);
    if (!dcTraceOn()) return;
    tox2::State& s = tox2::state();
    if (!s.enabled || !s.battleStarted) return;
    const std::uint32_t lr = static_cast<std::uint32_t>(ctx->lr);
    const std::uint32_t g3 = static_cast<std::uint32_t>(ctx->gpr[3]);
    const std::uint32_t g4 = static_cast<std::uint32_t>(ctx->gpr[4]);
    const std::uint32_t g5 = static_cast<std::uint32_t>(ctx->gpr[5]);
    const std::uint32_t g6 = static_cast<std::uint32_t>(ctx->gpr[6]);
    if (addr == 0x000dc2b4u) {
        if (s.frame < 1012u || s.frame > 1014u) return;
        if (dcLines > 400000u) return;
        const std::lock_guard<std::recursive_mutex> lock(s.mutex);
        dcActive = true;
        dcBase = base;
        dcFrame = static_cast<std::uint32_t>(s.frame);
        ++dcSeq;
        auto slotOf = [&](std::uint32_t p) -> std::string {
            if (s.tableBase != 0u && p >= s.tableBase && p < s.tableBase + 0x800u * 16u &&
                ((p - s.tableBase) % 0x800u) == 0u) {
                return std::to_string((p - s.tableBase) / 0x800u);
            }
            return "?";
        };
        tox2::logInfo("DCE frame {} seq {} fn 000dc2b4 lr {:08x} r1 {:08x} r3 {:08x}(slot {}) r4 {:08x}(slot {}) r5 {:08x} r6 {:08x} r7 {:08x} r8 {:08x} r9 {:08x} r10 {:08x} f1 {} f2 {}",
                      s.frame, dcSeq, lr, static_cast<std::uint32_t>(ctx->gpr[1]), g3, slotOf(g3), g4, slotOf(g4),
                      g5, g6, static_cast<std::uint32_t>(ctx->gpr[7]), static_cast<std::uint32_t>(ctx->gpr[8]),
                      static_cast<std::uint32_t>(ctx->gpr[9]), static_cast<std::uint32_t>(ctx->gpr[10]),
                      ctx->fpr[1].f64, ctx->fpr[2].f64);
        ++dcLines;
        const std::uint32_t g0a4 = (tox2::process().memory.isCommitted(0x10afad4u, 4u)) ? tox2Read32(base, 0x10afad4u) : 0u;
        const std::uint32_t p38 = (g0a4 != 0u && tox2::process().memory.isCommitted(g0a4 + 0x38u, 4u)) ? tox2Read32(base, g0a4 + 0x38u) : 0u;
        const std::uint32_t p64 = (g0a4 != 0u && tox2::process().memory.isCommitted(g0a4 + 0x64u, 4u)) ? tox2Read32(base, g0a4 + 0x64u) : 0u;
        tox2::logInfo("DCEG frame {} seq {} [10afad4] {:08x} [+38] {:08x} [+38+40] {} [+64] {:08x} [+64+3c] {} [10afacc] {} [10afafc] {}",
                      s.frame, dcSeq, g0a4, p38, dcU32(base, p38 + 0x40u), p64, dcFmtF32(base, p64 + 0x3cu),
                      dcFmtF32(base, 0x10afaccu), dcFmtF32(base, 0x10afafcu));
        for (int k = 0; k < 2; k++) {
            const std::uint32_t a = k == 0 ? g3 : g4;
            tox2::logInfo("DCEA frame {} seq {} which r{} actor {:08x} +30 {} +3c {} +40 {} +50 {} +260 {} +27c {:08x} +48c {}",
                          s.frame, dcSeq, k == 0 ? 3 : 4, a, dcVec3(base, a + 0x30u), dcFmtF32(base, a + 0x3cu),
                          dcFmtF32(base, a + 0x40u), dcU32(base, a + 0x50u), dcU32(base, a + 0x260u),
                          tox2::process().memory.isCommitted(a + 0x27cu, 4u) ? tox2Read32(base, a + 0x27cu) : 0u,
                          dcU32(base, a + 0x48cu));
        }
        ++dcLines;
        return;
    }
    if (!dcActive) return;
    if (s.frame != dcFrame || dcLines > 400000u) {
        if (s.frame != dcFrame) dcActive = false;
        return;
    }
    if (addr == 0x0005a844u) {
        if (lr == 0x000dc600u) dcActive = false;
        return;
    }
    const std::lock_guard<std::recursive_mutex> lock(s.mutex);
    std::string extra;
    switch (addr) {
        case 0x009b46a8u:
        case 0x009b4708u:
            extra = std::format("outArg {:08x} vecA {} vecB {}", g3, dcVec3(base, g4), dcVec3(base, g5));
            break;
        case 0x0047f948u:
            extra = std::format("vec {}", dcVec3(base, g3));
            break;
        case 0x009b44e8u:
        case 0x00480f4cu:
            extra = std::format("vecA {} vecB {}", dcVec3(base, g3), dcVec3(base, g4));
            break;
        case 0x00046240u:
            extra = std::format("vec {} actor+f4 {} +100 {} +108 {}", dcVec3(base, g4), dcFmtF32(base, g3 + 0xf4u),
                                dcFmtF32(base, g3 + 0x100u), dcFmtF32(base, g3 + 0x108u));
            break;
        case 0x00046734u:
            extra = std::format("actor {:08x} +50 {:08x}", g3, tox2::process().memory.isCommitted(g3 + 0x50u, 4u) ? tox2Read32(base, g3 + 0x50u) : 0u);
            break;
        case 0x00044c7cu:
            extra = std::format("actor {:08x} idx {} +27c {:08x}", g3, g4,
                                tox2::process().memory.isCommitted(g3 + 0x27cu, 4u) ? tox2Read32(base, g3 + 0x27cu) : 0u);
            break;
        case 0x00033b54u:
            extra = std::format("a {:08x} b {:08x} vecA30 {} vecB30 {} +5c(a) {} +68(b) {}", g3, g4, dcVec3(base, g3 + 0x30u),
                                dcVec3(base, g4 + 0x30u), dcFmtF32(base, g3 + 0x5cu), dcFmtF32(base, g4 + 0x68u));
            break;
        case 0x00042b04u:
        case 0x000422f8u:
        case 0x00053be8u:
        case 0x00053eacu:
            extra = std::format("r3 {:08x} r4 {:08x} r5 {:08x}", g3, g4, g5);
            break;
        default:
            extra = std::format("actor {:08x} +30 {} +260 {} +27c {:08x}", g3, dcVec3(base, g3 + 0x30u), dcU32(base, g3 + 0x260u),
                                tox2::process().memory.isCommitted(g3 + 0x27cu, 4u) ? tox2Read32(base, g3 + 0x27cu) : 0u);
            break;
    }
    tox2::logInfo("DCC frame {} seq {} fn {:08x} lr {:08x} r3 {:08x} r4 {:08x} r5 {:08x} r6 {:08x} f1 {} {}",
                  s.frame, dcSeq, addr, lr, g3, g4, g5, g6, ctx->fpr[1].f64, extra);
    ++dcLines;
    if (tox2RngPostArmed == 0) {
        dcPendingFn = addr;
        dcPendingLr = lr;
        dcPendingR3 = g3;
        dcPendingSeq = static_cast<std::uint32_t>(dcSeq);
        dcPendingFrame = static_cast<std::uint32_t>(s.frame);
        tox2RngPostArmed = 1;
    }
}

// Step32 trace (TOX2_TRACE_RNG=1): per-frame entry counts and order of the two r2 consumers,
// fn_14b368 (selector) and fn_6dd578 (TaskWorkGadgetAnimation), frames 1-400.
static std::uint64_t dispCurFrame = 0;
static std::uint64_t dispNextFrame = 1;
static std::uint32_t dispSelCount = 0;
static std::uint32_t dispGadCount = 0;
static std::uint8_t dispFirst = 0;
static std::uint8_t dispLast = 0;
static std::uint32_t dispAlt = 0;

static void dispReset() {
    dispSelCount = 0;
    dispGadCount = 0;
    dispFirst = 0;
    dispLast = 0;
    dispAlt = 0;
}

static void dispFlush(std::uint64_t frame) {
    tox2::logInfo("TRACE DISP frame {} sel {} gad {} first {} alt {}", frame, dispSelCount, dispGadCount,
                  static_cast<unsigned>(dispFirst), dispAlt);
}

extern "C" void tox2DispatchTraceHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    (void)ctx;
    (void)base;
    if (!traceRngOn()) return;
    tox2::State& s = tox2::state();
    if (!s.enabled) return;
    const std::lock_guard<std::recursive_mutex> lock(s.mutex);
    if (dispNextFrame > 400u) return;
    const std::uint64_t frame = s.frame;
    if (frame != dispCurFrame) {
        if (dispCurFrame != 0) {
            dispFlush(dispCurFrame);
            dispNextFrame = dispCurFrame + 1u;
        }
        while (dispNextFrame < frame) {
            dispReset();
            dispFlush(dispNextFrame);
            dispNextFrame++;
        }
        dispReset();
        dispCurFrame = frame;
    }
    if (frame < 1u || frame > 400u) return;
    const std::uint8_t kind = (addr == 0x0014b368u) ? 1u : 2u;
    if (dispFirst == 0u) dispFirst = kind;
    if (dispLast != 0u && dispLast != kind) dispAlt++;
    dispLast = kind;
    if (kind == 1u) dispSelCount++; else dispGadCount++;
}
