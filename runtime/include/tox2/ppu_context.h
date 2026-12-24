#pragma once

// Contract between generated PPU code and the runtime: types, the CPU context, runtime hooks, and
// the small inline helpers that emitted code calls. Generated code is C23; the runtime is C++26,
// so this header compiles as both (it is wrapped in extern "C" for C++). Only <stdint.h> and
// <stddef.h> are included; clang builtins replace the C library string and math headers so that
// each generated translation unit parses little and the header can be checked with -ffreestanding.
//
// Naming: functions camelCase, types PascalCase, constants kPascalCase (as enumerators), macros
// TOX2_*. The generated code adds address-derived identifiers that deliberately do not follow the
// table: fn_%08x (functions), imp_%08x (import trampolines), L_%08x (labels), and the semantics
// harness uses case_<name>. A module other than the main executable has its functions and
// trampolines prefixed with the module's symbol prefix (libsre_fn_%08x).
//
// Guest memory: `base` points at a flat, big-endian guest address space. The runtime must reserve
// 4 GiB + kTox2GuestGuardSize bytes so that an unaligned access at the top of the 32-bit space
// stays inside the allocation. All guest accesses go through tox2Read*/tox2Write* (any alignment).
//
// Vector registers: host lane i holds big-endian element (n - 1 - i), i.e. the whole 16-byte
// register is byte-reversed relative to guest memory (RPCS3 PPUInterpreter / PPUThread.h `v128`
// byte reversal; XenonRecomp `XenonUtils/ppc_context.h` does the same). Element-wise operations
// then need no index mapping; use the TOX2_VR_* accessors for big-endian element numbers.
//
// Condition register: one byte (0 or 1) per CR bit, bit 4*field + {0 lt, 1 gt, 2 eq, 3 so/un}, as
// in RPCS3 `cr_bits` and XenonRecomp `PPCCRRegister`. XER is unpacked the same way.
//
// HLE boundary: there is no per-import function. Each import is an index into the generated
// kTox2PpuImports table (stub address, FNID, module, name); emitted code calls TOX2_HLE(index) and
// the runtime resolves (module, FNID) to an implementation. A module's trampolines call
// TOX2_HLE_IMPORT with a pointer into that module's own import table, so the indices of two images
// never collide.

#include <stddef.h>
#include <stdint.h>

#include "compiler.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TOX2_FORCEINLINE static inline __attribute__((always_inline))

// 1 compiles the traces of the netplay harness (TOX2_TRACE_*, runtime/src/core/state_hash.cpp) into every guest read,
// write and call. Each of them costs a check while it is off, and together they make the program more than three times
// as big. Only a build that needs one of these traces has them: cmake -DTOX2_HARNESS_TRACES=ON.
#ifndef TOX2_HARNESS_TRACES
#define TOX2_HARNESS_TRACES 0
#endif

enum Tox2PpuLimits {
#if TOX2_HARNESS_TRACES
    kTox2TraceSize = 1024,
#else
    kTox2TraceSize = 64,
#endif
    kTox2DcbzLine = 128,
    kTox2PreemptBudget = 4096,
    kTox2GuestGuardSize = 0x10000
};

enum Tox2SyncKind { kTox2SyncHeavy = 0, kTox2SyncLight = 1, kTox2SyncEieio = 2, kTox2SyncIsync = 3 };

typedef uint8_t Tox2U8x16 __attribute__((vector_size(16)));
typedef int8_t Tox2S8x16 __attribute__((vector_size(16)));
typedef uint16_t Tox2U16x8 __attribute__((vector_size(16)));
typedef int16_t Tox2S16x8 __attribute__((vector_size(16)));
typedef uint32_t Tox2U32x4 __attribute__((vector_size(16)));
typedef int32_t Tox2S32x4 __attribute__((vector_size(16)));
typedef uint64_t Tox2U64x2 __attribute__((vector_size(16)));
typedef float Tox2F32x4 __attribute__((vector_size(16)));

// The explicit alignment keeps 16 inside the MSVC STL's #pragma pack(8) templates (std::array, std::optional, ...);
// a bare vector_size type is capped to 8 there, and the vector loads on its elements then fault.
typedef union __attribute__((aligned(16))) Tox2Vr {
    Tox2U8x16 u8;
    Tox2S8x16 s8;
    Tox2U16x8 u16;
    Tox2S16x8 s16;
    Tox2U32x4 u32;
    Tox2S32x4 s32;
    Tox2U64x2 u64;
    Tox2F32x4 f32;
} Tox2Vr;

// Big-endian element i of a register (see the lane layout note above).
#define TOX2_VR_B(v, i) ((v).u8[15 - (i)])
#define TOX2_VR_SB(v, i) ((v).s8[15 - (i)])
#define TOX2_VR_H(v, i) ((v).u16[7 - (i)])
#define TOX2_VR_SH(v, i) ((v).s16[7 - (i)])
#define TOX2_VR_W(v, i) ((v).u32[3 - (i)])
#define TOX2_VR_SW(v, i) ((v).s32[3 - (i)])
#define TOX2_VR_F(v, i) ((v).f32[3 - (i)])
#define TOX2_VR_D(v, i) ((v).u64[1 - (i)])

// Both views are needed: fctiwz/stfiwx/fneg operate on the bit pattern.
typedef union Tox2Fpr {
    double f64;
    uint64_t u64;
} Tox2Fpr;

typedef struct Tox2PpuContext {
    uint64_t gpr[32];
    Tox2Fpr fpr[32];
    Tox2Vr vr[32];
    uint8_t cr[32];
    uint64_t lr, ctr;
    uint8_t xer_so, xer_ov, xer_ca, xer_count;
    uint32_t fpscr;
    uint32_t vrsave;
    uint8_t vscr_nj, vscr_sat;        // NJ defaults to 1 (RPCS3 PPUThread.h `nj = true`); SAT is sticky
    uint32_t jump_target, jump_site;  // dynamic transfers (input of tox2Dispatch)
    uint32_t reserve_addr;
    uint64_t reserve_value;
    uint64_t reserve_version;  // reservation stripe version at lwarx/ldarx
    uint8_t reserve_valid;
    int32_t preempt_budget;
    uint32_t trace_pos;
    uint32_t trace[kTox2TraceSize];
    void* runtime;  // owned by the runtime (thread object)
} Tox2PpuContext;

static_assert(sizeof(Tox2Vr) == 16, "Tox2Vr must be 16 bytes");
static_assert(alignof(Tox2Vr) == 16, "Tox2Vr must be 16-byte aligned");
static_assert(sizeof(Tox2Fpr) == 8, "Tox2Fpr must be 8 bytes");
static_assert((kTox2TraceSize & (kTox2TraceSize - 1)) == 0, "trace ring size must be a power of two");
static_assert(offsetof(Tox2PpuContext, vr) % 16 == 0, "vr[] must stay 16-byte aligned");

typedef void Tox2PpuFunc(Tox2PpuContext* __restrict ctx, uint8_t* __restrict base);
typedef struct Tox2FuncMapping {
    uint32_t guest;
    Tox2PpuFunc* host;
} Tox2FuncMapping;
typedef struct Tox2ImportInfo {
    uint32_t stub;
    uint32_t fnid;
    const char* module;
    const char* name;
} Tox2ImportInfo;

// A function export of a module: the guest address of its descriptor {entry, toc}.
typedef struct Tox2ExportInfo {
    uint32_t opd;
    uint32_t fnid;
    const char* module;
} Tox2ExportInfo;

#define TOX2_PPU_FUNC(name) TOX2_NOINLINE void name(Tox2PpuContext* __restrict ctx, uint8_t* __restrict base)

// Runtime hooks, implemented by the runtime.
void tox2Dispatch(Tox2PpuContext* __restrict ctx, uint8_t* __restrict base);  // target = jump_target
void tox2UnknownTarget(Tox2PpuContext* ctx, uint8_t* base, uint32_t target, uint32_t site);
void tox2RegisterFuncs(const Tox2FuncMapping* mappings, uint32_t count);
Tox2PpuFunc* tox2Lookup(uint32_t addr);  // nullptr when unknown
void tox2HleCall(Tox2PpuContext* ctx, uint8_t* base, uint32_t import_index);
// Import call from the trampoline of a module other than the main executable; `import` points into
// that module's own import table.
void tox2HleCallImport(Tox2PpuContext* ctx, uint8_t* base, const Tox2ImportInfo* import);
void tox2Syscall(Tox2PpuContext* ctx, uint8_t* base, uint32_t site);  // number read from r11
void tox2Yield(Tox2PpuContext* ctx, uint8_t* base);
void tox2PadReadHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr);
void tox2ActorWatchHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr);
void tox2StateProbeHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr);
void tox2DcTraceHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr);
// Trace only (TOX2_TRACE_UPD): node-update chain fn_000333c8 counts, inputs and reads.
void tox2UpdTraceHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr);
// Trace only (TOX2_TRACE_S45): nonzero when the writer read and thread-switch trace is enabled.
extern uint32_t tox2Step45TraceOn;
void tox2Step45EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr);
// Trace only (TOX2_TRACE_S46): fn_00016784 entry count per frame with caller (frames 1..986).
extern uint32_t tox2Step46TraceOn;
void tox2Step46EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr);
// Trace only (TOX2_TRACE_S48): host-time wait reads and clock-object read/write trace (frames 985..1016).
extern uint32_t tox2Step48TraceOn;
void tox2Step48EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr);
// Trace only (TOX2_TRACE_S50): slot-0 position/matrix write and input-read trace (frames 1010..1016).
extern uint32_t tox2Step50TraceOn;
void tox2Step50EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr);
// Trace only (TOX2_TRACE_S51): fn_0008108c call-wide capture (frames 1013..1015).
extern uint32_t tox2Step51TraceOn;
void tox2Step51EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr);
// Trace only (TOX2_TRACE_S52): fn_000dc2b4 call-wide capture (frames 1012..1014).
extern uint32_t tox2Step52TraceOn;
void tox2Step52EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr);
// Trace only (TOX2_TRACE_S54): fn_000333c8 part writer chain call-wide capture (frames 990..1016).
extern uint32_t tox2Step54TraceOn;
void tox2Step54EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr);
// Trace only (TOX2_TRACE_S56): actor bbox writer chain capture (frames 0..1: setup + first battle frame).
extern uint32_t tox2Step56TraceOn;
void tox2Step56EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr);
void tox2StageNameHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr);
void tox2HitRollHook(Tox2PpuContext* ctx, uint8_t* base);
void tox2HitEffectsHook(Tox2PpuContext* ctx, uint8_t* base);
void tox2FunctionTraceHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr);
// Research trace (TOX2_TRACE_FUNCTIONS=<addr>,<addr>,...): one bit per 4-byte code address; null while it is off.
extern const uint32_t* tox2_function_trace_bits;
void tox2RngHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr);
// Trace only (TOX2_TRACE_RNG): per-frame counts/order of fn_14b368 and fn_6dd578 (step32).
void tox2DispatchTraceHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr);
// Trace only (TOX2_TRACE_RNG): called after a call returns while a traced fn_9b47d8 call is in flight.
void tox2RngPostCall(Tox2PpuContext* ctx);
// Trace only (TOX2_TRACE_S56): called after a call returns while a fn_00036054 call capture is open.
void tox2Step56ReturnHook(Tox2PpuContext* ctx, uint32_t ret);
void tox2TraceEnter(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr);
void tox2TraceSkipActor(uint32_t actor);
void tox2TraceVmExit(uint8_t* base, uint32_t vm);
[[noreturn]] void tox2Unhandled(Tox2PpuContext* ctx, uint8_t* base, uint32_t site, uint32_t word);
[[noreturn]] void tox2Trap(Tox2PpuContext* ctx, uint8_t* base, uint32_t site);
uint32_t tox2Lwarx(Tox2PpuContext* ctx, uint8_t* base, uint32_t ea);
uint64_t tox2Ldarx(Tox2PpuContext* ctx, uint8_t* base, uint32_t ea);
bool tox2Stwcx(Tox2PpuContext* ctx, uint8_t* base, uint32_t ea, uint32_t value);
bool tox2Stdcx(Tox2PpuContext* ctx, uint8_t* base, uint32_t ea, uint64_t value);
// Same arguments and value order as tox2WriteN, but the store goes through the reservation table: it bumps the stripe
// version of the line and wakes the waiters on it, like an SPU PUT. For the few plain stores that an SPU waits on
// (see docs/spu.md); a plain tox2WriteN is invisible to a sleeping waiter. Any alignment; a store that is not
// naturally aligned is split into byte stores.
void tox2NotifyWrite8(uint8_t* base, uint32_t ea, uint8_t value);
void tox2NotifyWrite16(uint8_t* base, uint32_t ea, uint16_t value);
void tox2NotifyWrite32(uint8_t* base, uint32_t ea, uint32_t value);
void tox2NotifyWrite64(uint8_t* base, uint32_t ea, uint64_t value);
void tox2Dcbz(Tox2PpuContext* ctx, uint8_t* base, uint32_t ea);
uint64_t tox2Mftb(Tox2PpuContext* ctx);
uint64_t tox2Mffs(Tox2PpuContext* ctx);                                    // FPSCR image in the low 32 bits
void tox2Mtfsf(Tox2PpuContext* ctx, uint32_t field_mask, uint64_t value);  // bit 0x80 >> i = field i
void tox2Mtfsb(Tox2PpuContext* ctx, uint32_t bit, uint32_t value);

// Defined by generated code (ppu_tables.c).
extern const Tox2FuncMapping kTox2PpuFuncMappings[];
extern const uint32_t kTox2PpuFuncMappingCount;
extern const Tox2ImportInfo kTox2PpuImports[];
extern const uint32_t kTox2PpuImportCount;
extern const char kTox2PpuExecutableSha256[];

// Trace only (TOX2_TRACE_TIME): per-thread flag set around the VM step at a traced ip.
#ifdef __cplusplus
extern thread_local bool tox2TraceReadOn;
#else
extern _Thread_local bool tox2TraceReadOn;
#endif
void tox2TraceReadHook(uint32_t size, uint32_t ea, uint64_t value);
void tox2TraceReadVrHook(uint32_t ea, uint64_t hi, uint64_t lo);
// Trace only (TOX2_TRACE_TIME): target word watched for writes (0 = off).
extern uint32_t tox2TraceWriteAddr;
// Trace only (TOX2_TRACE_RNG): nonzero while the gmt-covered ranges tox2GmtLo/Hi are watched (step30).
extern uint32_t tox2GmtWatch;
extern uint32_t tox2GmtLo[2];
extern uint32_t tox2GmtHi[2];
// Trace only (TOX2_TRACE_UPD): nonzero when the node-update chain trace is enabled.
extern uint32_t tox2UpdTraceOn;
// Trace only (TOX2_TRACE_UPD): per-thread flag, read trace armed inside the node-update chain.
#ifdef __cplusplus
extern thread_local bool tox2UpdReadOn;
#else
extern _Thread_local bool tox2UpdReadOn;
#endif
void tox2TraceWriteHook(const uint8_t* base, uint32_t size, uint32_t ea, uint64_t value);
// Trace only (TOX2_TRACE_S57): pre-battle probe switches (defined by the state hash / stubbed).
extern uint32_t tox2S57On;
extern uint32_t tox2S57WriteOn;
void tox2S57VecHook(const uint8_t* base, uint32_t ea);
void tox2S57EnterHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr);
// Trace only (TOX2_TRACE_S64): pre-battle fn_007d2584 pop / fn_007e22fc request trace; nonzero gates the
// fn_00c29614 walk entry hook above.
extern uint32_t tox2S64On;
// Pre-battle drain gate (TOX2_DRAIN_GATE): nonzero gates the fn_007d2584 entry hook (gate scope) and
// the fn_007d5468 entry hook (restore scope).
extern uint32_t tox2DrainGateOn;
void tox2DrainGateHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr);
// Trace only (TOX2_TRACE_S57_WATCH): pre-battle write watch on [e+0xc] of the Step62 differing entries.
// The watched entries (plus their [e+0xc] word) lie inside LO..HI; the inline writers call the hook
// only for stores in this range. state_hash.cpp checks kS57WatchEs against these bounds at compile time.
#define TOX2_S57_WATCH_LO 0x32f43000u
#define TOX2_S57_WATCH_HI 0x32f4b000u
extern uint32_t tox2S57WatchOn;
void tox2S57WatchHook(const uint8_t* base, uint32_t size, uint32_t ea, uint64_t value);
// Code review fix: 1 when TOX2_STATE_HASH is set (the only switch under which the new tox2Enter trace
// hooks can do work), else 0. tox2Enter skips every new address list with this one load when off.
extern uint32_t tox2TraceHooksOn;
// Step71b: 1 when the determinism harness runs (TOX2_STATE_HASH set or TOX2_NETPLAY on), else 0. tox2Enter
// uses it for the hooks the determinism switches need (RNG call hook, wave gate walk, drain gate), also
// without a hash file. Read once at load time so a run without the harness skips them with one load.
extern uint32_t tox2DetHooksOn;
// Step69 trace (TOX2_TRACE_P2): part pool write watch (actor table load .. battle frame 1). Two windows:
// pool node block [Lo,Hi) and part element block [ElemLo,ElemHi); armed at actor table load, 0 = off.
extern uint32_t tox2P2WatchOn;
extern uint32_t tox2P2WatchLo;
extern uint32_t tox2P2WatchHi;
extern uint32_t tox2P2WatchElemLo;
extern uint32_t tox2P2WatchElemHi;
void tox2P2WatchHook(const uint8_t* base, uint32_t size, uint32_t ea, uint64_t value);
void tox2P2VecHook(const uint8_t* base, uint32_t ea, Tox2U8x16 bytes);

// Guest memory. Addresses are uint32_t (the guest address space is 32-bit); every access is
// big-endian and may be unaligned.
TOX2_FORCEINLINE uint8_t tox2Read8(const uint8_t* base, uint32_t ea) {
    uint8_t v = base[ea];
#if TOX2_HARNESS_TRACES
    if (__builtin_expect(tox2TraceReadOn, 0)) tox2TraceReadHook(1u, ea, v);
#endif
    return v;
}

TOX2_FORCEINLINE uint16_t tox2Read16(const uint8_t* base, uint32_t ea) {
    uint16_t v;
    __builtin_memcpy(&v, base + ea, sizeof v);
    v = __builtin_bswap16(v);
#if TOX2_HARNESS_TRACES
    if (__builtin_expect(tox2TraceReadOn, 0)) tox2TraceReadHook(2u, ea, v);
#endif
    return v;
}

TOX2_FORCEINLINE uint32_t tox2Read32(const uint8_t* base, uint32_t ea) {
    uint32_t v;
    __builtin_memcpy(&v, base + ea, sizeof v);
    v = __builtin_bswap32(v);
#if TOX2_HARNESS_TRACES
    if (__builtin_expect(tox2TraceReadOn, 0)) tox2TraceReadHook(4u, ea, v);
#endif
    return v;
}

TOX2_FORCEINLINE uint64_t tox2Read64(const uint8_t* base, uint32_t ea) {
    uint64_t v;
    __builtin_memcpy(&v, base + ea, sizeof v);
    v = __builtin_bswap64(v);
#if TOX2_HARNESS_TRACES
    if (__builtin_expect(tox2TraceReadOn, 0)) tox2TraceReadHook(8u, ea, v);
#endif
    return v;
}

TOX2_FORCEINLINE void tox2Write8(uint8_t* base, uint32_t ea, uint8_t value) {
#if TOX2_HARNESS_TRACES
    if (__builtin_expect(tox2S57WatchOn != 0u && ea - TOX2_S57_WATCH_LO < TOX2_S57_WATCH_HI - TOX2_S57_WATCH_LO, 0))
        tox2S57WatchHook(base, 1u, ea, value);
    if (__builtin_expect(tox2P2WatchOn != 0u && (ea + 0u - tox2P2WatchLo < tox2P2WatchHi - tox2P2WatchLo || ea + 0u - tox2P2WatchElemLo < tox2P2WatchElemHi - tox2P2WatchElemLo), 0))
        tox2P2WatchHook(base, 1u, ea, value);
    if (__builtin_expect(tox2TraceWriteAddr != 0u || tox2GmtWatch != 0u || tox2S57WriteOn != 0u, 0)) tox2TraceWriteHook(base, 1u, ea, value);
#endif
    base[ea] = value;
}

TOX2_FORCEINLINE void tox2Write16(uint8_t* base, uint32_t ea, uint16_t value) {
#if TOX2_HARNESS_TRACES
    if (__builtin_expect(tox2S57WatchOn != 0u && ea - TOX2_S57_WATCH_LO < TOX2_S57_WATCH_HI - TOX2_S57_WATCH_LO, 0))
        tox2S57WatchHook(base, 2u, ea, value);
    if (__builtin_expect(tox2P2WatchOn != 0u && (ea + 1u - tox2P2WatchLo < tox2P2WatchHi - tox2P2WatchLo || ea + 1u - tox2P2WatchElemLo < tox2P2WatchElemHi - tox2P2WatchElemLo), 0))
        tox2P2WatchHook(base, 2u, ea, value);
    if (__builtin_expect(tox2TraceWriteAddr != 0u || tox2GmtWatch != 0u || tox2S57WriteOn != 0u, 0)) tox2TraceWriteHook(base, 2u, ea, value);
#endif
    value = __builtin_bswap16(value);
    __builtin_memcpy(base + ea, &value, sizeof value);
}

#ifdef __cplusplus
#define TOX2_TLS thread_local
#else
#define TOX2_TLS _Thread_local
#endif
extern TOX2_TLS Tox2PpuContext* tox2CurCtx;
// Trace only (TOX2_TRACE_RNG): in-flight count under a traced fn_9b47d8 call; 0 = idle.
extern TOX2_TLS int tox2RngPostArmed;
// Trace only (TOX2_TRACE_S56): nonzero while a fn_00036054 call capture is open.
extern TOX2_TLS int tox2Step56RetArmed;
extern uint32_t tox2WatchLo;
extern uint32_t tox2WatchHi;
void tox2StateWriteWatch(uint32_t ea, uint32_t value);

TOX2_FORCEINLINE void tox2Write32(uint8_t* base, uint32_t ea, uint32_t value) {
#if TOX2_HARNESS_TRACES
    uint32_t woff = ea - tox2WatchLo;
    if (woff < tox2WatchHi - tox2WatchLo) tox2StateWriteWatch(ea, value);
    if (__builtin_expect(tox2S57WatchOn != 0u && ea - TOX2_S57_WATCH_LO < TOX2_S57_WATCH_HI - TOX2_S57_WATCH_LO, 0))
        tox2S57WatchHook(base, 4u, ea, value);
    if (__builtin_expect(tox2P2WatchOn != 0u && (ea + 3u - tox2P2WatchLo < tox2P2WatchHi - tox2P2WatchLo || ea + 3u - tox2P2WatchElemLo < tox2P2WatchElemHi - tox2P2WatchElemLo), 0))
        tox2P2WatchHook(base, 4u, ea, value);
    if (__builtin_expect(tox2TraceWriteAddr != 0u || tox2GmtWatch != 0u || tox2S57WriteOn != 0u, 0)) tox2TraceWriteHook(base, 4u, ea, value);
#endif
    value = __builtin_bswap32(value);
    __builtin_memcpy(base + ea, &value, sizeof value);
}

TOX2_FORCEINLINE void tox2Write64(uint8_t* base, uint32_t ea, uint64_t value) {
#if TOX2_HARNESS_TRACES
    if (__builtin_expect(tox2S57WatchOn != 0u && ea - TOX2_S57_WATCH_LO < TOX2_S57_WATCH_HI - TOX2_S57_WATCH_LO, 0))
        tox2S57WatchHook(base, 8u, ea, value);
    if (__builtin_expect(tox2P2WatchOn != 0u && (ea + 7u - tox2P2WatchLo < tox2P2WatchHi - tox2P2WatchLo || ea + 7u - tox2P2WatchElemLo < tox2P2WatchElemHi - tox2P2WatchElemLo), 0))
        tox2P2WatchHook(base, 8u, ea, value);
    if (__builtin_expect(tox2TraceWriteAddr != 0u || tox2GmtWatch != 0u || tox2S57WriteOn != 0u, 0)) tox2TraceWriteHook(base, 8u, ea, value);
#endif
    value = __builtin_bswap64(value);
    __builtin_memcpy(base + ea, &value, sizeof value);
}

// lvx/stvx semantics: the low four address bits are ignored.
TOX2_FORCEINLINE Tox2Vr tox2ReadVr(const uint8_t* base, uint32_t ea) {
    Tox2U8x16 raw;
    __builtin_memcpy(&raw, base + (ea & ~15u), sizeof raw);
#if TOX2_HARNESS_TRACES
    if (__builtin_expect(tox2TraceReadOn, 0)) {
        uint64_t hi = 0;
        uint64_t lo = 0;
        for (int i = 0; i < 8; i++) hi = (hi << 8) | raw[i];
        for (int i = 8; i < 16; i++) lo = (lo << 8) | raw[i];
        tox2TraceReadVrHook(ea & ~15u, hi, lo);
    }
#endif
    Tox2Vr v;
    v.u8 = __builtin_shufflevector(raw, raw, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0);
    return v;
}

TOX2_FORCEINLINE void tox2WriteVr(uint8_t* base, uint32_t ea, Tox2Vr value) {
    Tox2U8x16 raw = __builtin_shufflevector(value.u8, value.u8, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0);
#if TOX2_HARNESS_TRACES
    if (__builtin_expect(tox2P2WatchOn != 0u && ((ea & ~15u) - tox2P2WatchLo < tox2P2WatchHi - tox2P2WatchLo ||
                                                 (ea & ~15u) - tox2P2WatchElemLo < tox2P2WatchElemHi - tox2P2WatchElemLo), 0))
        tox2P2VecHook(base, ea & ~15u, raw);
#endif
    __builtin_memcpy(base + (ea & ~15u), &raw, sizeof raw);
#if TOX2_HARNESS_TRACES
    if (__builtin_expect(tox2S57WriteOn != 0u, 0)) tox2S57VecHook(base, ea & ~15u);
#endif
}

// Words are given in big-endian element order (w0 is element 0).
TOX2_FORCEINLINE Tox2Vr tox2VrFromBeWords(uint32_t w0, uint32_t w1, uint32_t w2, uint32_t w3) {
    Tox2U32x4 lanes = {w3, w2, w1, w0};
    Tox2Vr v;
    v.u32 = lanes;
    return v;
}

TOX2_FORCEINLINE uint32_t tox2VrBeWord(Tox2Vr v, uint32_t i) { return v.u32[3 - (i & 3)]; }

// Condition register and XER.
TOX2_FORCEINLINE void tox2SetCrField(Tox2PpuContext* ctx, uint32_t field, uint32_t nibble) {
    uint8_t* bits = &ctx->cr[4 * field];
    bits[0] = (nibble >> 3) & 1;
    bits[1] = (nibble >> 2) & 1;
    bits[2] = (nibble >> 1) & 1;
    bits[3] = nibble & 1;
}

TOX2_FORCEINLINE uint32_t tox2GetCrField(const Tox2PpuContext* ctx, uint32_t field) {
    const uint8_t* bits = &ctx->cr[4 * field];
    return ((uint32_t)bits[0] << 3) | ((uint32_t)bits[1] << 2) | ((uint32_t)bits[2] << 1) | bits[3];
}

TOX2_FORCEINLINE void tox2CmpS(Tox2PpuContext* ctx, uint32_t field, int64_t a, int64_t b) {
    uint8_t* bits = &ctx->cr[4 * field];
    bits[0] = a < b;
    bits[1] = a > b;
    bits[2] = a == b;
    bits[3] = ctx->xer_so;
}

TOX2_FORCEINLINE void tox2CmpU(Tox2PpuContext* ctx, uint32_t field, uint64_t a, uint64_t b) {
    uint8_t* bits = &ctx->cr[4 * field];
    bits[0] = a < b;
    bits[1] = a > b;
    bits[2] = a == b;
    bits[3] = ctx->xer_so;
}

// Rc=1 in 64-bit mode: CR0 from the signed 64-bit result (RPCS3 `ppu_cr_set<s64>`).
TOX2_FORCEINLINE void tox2Record(Tox2PpuContext* ctx, uint64_t r) { tox2CmpS(ctx, 0, (int64_t)r, 0); }

TOX2_FORCEINLINE uint32_t tox2Mfcr(const Tox2PpuContext* ctx) {
    uint32_t r = 0;
    for (uint32_t i = 0; i < 32; i++) r |= (uint32_t)(ctx->cr[i] & 1) << (31 - i);
    return r;
}

// crm bit 0x80 >> f selects field f.
TOX2_FORCEINLINE void tox2Mtcrf(Tox2PpuContext* ctx, uint32_t crm, uint32_t value) {
    for (uint32_t f = 0; f < 8; f++) {
        if (crm & (0x80u >> f)) tox2SetCrField(ctx, f, (value >> (28 - 4 * f)) & 15);
    }
}

TOX2_FORCEINLINE uint64_t tox2Mfxer(const Tox2PpuContext* ctx) {
    return ((uint64_t)(ctx->xer_so & 1) << 31) | ((uint64_t)(ctx->xer_ov & 1) << 30) |
           ((uint64_t)(ctx->xer_ca & 1) << 29) | (ctx->xer_count & 0x7f);
}

TOX2_FORCEINLINE void tox2Mtxer(Tox2PpuContext* ctx, uint64_t value) {
    ctx->xer_so = (value >> 31) & 1;
    ctx->xer_ov = (value >> 30) & 1;
    ctx->xer_ca = (value >> 29) & 1;
    ctx->xer_count = value & 0x7f;
}

// OV = ov; SO is sticky.
TOX2_FORCEINLINE void tox2SetOv(Tox2PpuContext* ctx, bool ov) {
    ctx->xer_ov = ov;
    ctx->xer_so = ctx->xer_so | ctx->xer_ov;
}

// Function entry and loop back edges: the only places where the runtime may preempt.
TOX2_FORCEINLINE void tox2Loop(Tox2PpuContext* ctx, uint8_t* base) {
    if (--ctx->preempt_budget < 0) tox2Yield(ctx, base);
}

TOX2_FORCEINLINE void tox2Enter(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr) {
    tox2CurCtx = ctx;
    ctx->trace[ctx->trace_pos & (kTox2TraceSize - 1)] = addr;
    ctx->trace_pos++;
    // Pad probe: only function entries inside the pad module's watched range pay for the call;
    // the hook itself filters to the entry accessor and the entry field accessors.
    if (addr - 0x007b1f68u < 0x2ec8u) {
        tox2PadReadHook(ctx, base, addr);
    }
    // Actor watch: the per-actor frame update is a single function, so an exact address
    // match is enough. (The tick above it carries no entry macro in its generated body,
    // so it can never reach a hook.)
    if (addr == 0x00092280u) {
        tox2ActorWatchHook(ctx, base, addr);
    }
#if TOX2_HARNESS_TRACES
    if (__builtin_expect(tox2TraceHooksOn != 0u, 0)) {
        // Step38 trace (TOX2_TRACE_DC): fn_000dc2b4 and its callees.
        if (addr == 0x000dc2b4u || addr == 0x0005a844u || addr == 0x00046240u || addr == 0x009b46a8u ||
            addr == 0x009b4688u || addr == 0x009b4708u || addr == 0x009b44e8u || addr == 0x0047f948u ||
            addr == 0x00480f4cu || addr == 0x00046734u || addr == 0x00044cd4u || addr == 0x00044c7cu ||
            addr == 0x000169c4u || addr == 0x00035b84u || addr == 0x00035b90u || addr == 0x00033b54u ||
            addr == 0x00042b04u || addr == 0x000422f8u || addr == 0x00053be8u || addr == 0x00053eacu) {
            tox2DcTraceHook(ctx, base, addr);
        }
        if (addr == 0x00081908u || addr == 0x00081a1cu || addr == 0x000815d0u || addr == 0x003e9d64u ||
            addr == 0x003e5a28u || addr == 0x003f4110u || addr == 0x000b9334u ||
            addr == 0x003e5e4cu || addr == 0x003e5fd4u || addr == 0x003e609cu || addr == 0x003e623cu || addr == 0x003e6378u ||
            addr == 0x003e6420u || addr == 0x003e665cu || addr == 0x003e6a54u) {
            tox2StateProbeHook(ctx, base, addr);
        }
    }
#endif
    // Stage names: the game's snprintf stub, which builds the battle arena name (BTL_%03d) and map names.
    if (addr == 0x009b4408u) {
        tox2StageNameHook(ctx, base, addr);
    }
    // Hit effects: the game's random range function, called from the hit code's effect roll (return 0x88190).
    if (addr == 0x009b47d8u && ctx->lr == 0x00088190u) {
        tox2HitRollHook(ctx, base);
    }
    // Hit effects of one hit (r3 the actor hit, r4 the hit): marks back hits for the Versus damage rule.
    if (addr == 0x00087d04u) {
        tox2HitEffectsHook(ctx, base);
    }
    // Research trace of chosen functions (TOX2_TRACE_FUNCTIONS); one load and a branch while it is off.
    if (tox2_function_trace_bits != NULL && addr < 0x01000000u &&
        (tox2_function_trace_bits[addr >> 7] >> ((addr >> 2) & 31u) & 1u)) {
        tox2FunctionTraceHook(ctx, base, addr);
    }
#if TOX2_HARNESS_TRACES
    if (__builtin_expect(tox2TraceHooksOn != 0u, 0)) {
        // Frame 25-35 trace of the battle-action path (TOX2_TRACE_RNG=1).
        if (addr == 0x00073220u || addr == 0x00072830u || addr == 0x00083958u ||
            addr == 0x0008d8c4u || addr == 0x000b8e3cu || addr == 0x0005376cu || addr == 0x00089060u ||
            addr == 0x004262bcu || addr == 0x003e9d64u || addr == 0x003f4110u) {
            tox2TraceEnter(ctx, base, addr);
        }
        // Step32 trace: entry counts and order of the two r2 consumers.
        if (addr == 0x0014b368u || addr == 0x006dd578u) {
            tox2DispatchTraceHook(ctx, base, addr);
        }
        // Step39 trace: node-update chain entry counts, inputs and reads (TOX2_TRACE_UPD).
        if (__builtin_expect(tox2UpdTraceOn != 0u, 0)) {
            tox2UpdTraceHook(ctx, base, addr);
        }
        // Step45 trace: arm and stop the writer read trace at function entries (TOX2_TRACE_S45).
        if (__builtin_expect(tox2Step45TraceOn != 0u, 0)) {
            tox2Step45EnterHook(ctx, base, addr);
        }
        // Step46 trace: fn_00016784 entry count per frame with caller lr (TOX2_TRACE_S46).
        if (__builtin_expect(tox2Step46TraceOn != 0u, 0)) {
            tox2Step46EnterHook(ctx, base, addr);
        }
        // Step48 trace: arm the clock-object read trace (TOX2_TRACE_S48).
        if (__builtin_expect(tox2Step48TraceOn != 0u, 0)) {
            tox2Step48EnterHook(ctx, base, addr);
        }
        // Step50 trace: arm the read trace for the slot-0 position/matrix input trace (TOX2_TRACE_S50).
        if (__builtin_expect(tox2Step50TraceOn != 0u, 0)) {
            tox2Step50EnterHook(ctx, base, addr);
        }
        // Step51 trace: per-call capture inside fn_0008108c (TOX2_TRACE_S51).
        if (__builtin_expect(tox2Step51TraceOn != 0u, 0)) {
            tox2Step51EnterHook(ctx, base, addr);
        }
        // Step52 trace: per-call capture inside fn_000dc2b4 (TOX2_TRACE_S52).
        if (__builtin_expect(tox2Step52TraceOn != 0u, 0)) {
            tox2Step52EnterHook(ctx, base, addr);
        }
        // Step54 trace: part writer chain capture around fn_000333c8 (TOX2_TRACE_S54).
        if (__builtin_expect(tox2Step54TraceOn != 0u, 0)) {
            tox2Step54EnterHook(ctx, base, addr);
        }
        // Step57 trace (TOX2_TRACE_S57, S57 v2): placement window arm (fn_000d5d00, fn_000d4120),
        // placement call lines (fn_000d4120) and window end at the first fn_00092280 entry.
        if (__builtin_expect(tox2S57On != 0u, 0)) {
            if (addr == 0x000d5d00u || addr == 0x000d4120u || addr == 0x00092280u ||
                addr == 0x006dcc64u || addr == 0x007cdfe4u) {
                tox2S57EnterHook(ctx, base, addr);
            }
        }
        // Step56 trace: actor bbox writer chain and first split (TOX2_TRACE_S56, frames 0..1).
        if (__builtin_expect(tox2Step56TraceOn != 0u, 0)) {
            if (addr == 0x00048848u || addr == 0x00036054u || addr == 0x00048340u || addr == 0x000483acu ||
                addr == 0x000333c8u || addr == 0x009b4738u || addr == 0x009b4748u || addr == 0x00805decu ||
                addr == 0x00806788u || addr == 0x009b47d8u || addr == 0x009872a0u || addr == 0x009b5d68u ||
                addr == 0x0001d324u || addr == 0x00092280u) {
                tox2Step56EnterHook(ctx, base, addr);
            }
        }
    }
#endif
    if (__builtin_expect(tox2DetHooksOn != 0u, 0)) {
        // Step71b determinism harness (TOX2_STATE_HASH or TOX2_NETPLAY): per-thread RNG call counts and
        // the S57 pin (tox2RngHook), also without a hash file.
        if (addr == 0x009872a0u || addr == 0x009b47d8u || addr == 0x009b5d68u) {
            tox2RngHook(ctx, base, addr);
        }
        // Wave gate walk entries fn_00c29614 (TOX2_WAVE_GATE): tox2S57EnterHook -> s57Enter -> s66WalkEvent.
        // (Step64 trace TOX2_TRACE_S64 logs the same entries inside s57Enter.)
        if (__builtin_expect(tox2S64On != 0u, 0)) {
            if (addr == 0x00c29614u) tox2S57EnterHook(ctx, base, addr);
        }
        // Wave gate / drain gate (TOX2_WAVE_GATE, TOX2_DRAIN_GATE): fn_007d2584 gate, fn_007d5468 restore.
        if (__builtin_expect(tox2DrainGateOn != 0u, 0)) {
            if (addr == 0x007d2584u || addr == 0x007d5468u) tox2DrainGateHook(ctx, base, addr);
        }
    }
    tox2Loop(ctx, base);
}

// Emitted code names its parameters `ctx` and `base`; the macros rely on that.
#define TOX2_ENTER(addr) tox2Enter(ctx, base, (addr))
#define TOX2_LOOP(site)      \
    do {                     \
        (void)(site);        \
        tox2Loop(ctx, base); \
    } while (0)
#if TOX2_HARNESS_TRACES
#define TOX2_TRACE_CALL() \
    if (__builtin_expect(tox2RngPostArmed != 0, 0)) tox2RngPostArmed++
#define TOX2_TRACE_RETURN(ret)                                            \
    if (__builtin_expect(tox2RngPostArmed != 0, 0)) tox2RngPostCall(ctx); \
    if (__builtin_expect(tox2Step56RetArmed != 0, 0)) tox2Step56ReturnHook(ctx, (uint32_t)(ret))
#else
#define TOX2_TRACE_CALL() (void)0
#define TOX2_TRACE_RETURN(ret) (void)0
#endif
#define TOX2_CALL(fn, ret)      \
    do {                        \
        ctx->lr = (ret);        \
        TOX2_TRACE_CALL();      \
        fn(ctx, base);          \
        TOX2_TRACE_RETURN(ret); \
    } while (0)
// The target is evaluated before LR is written (bclrl may target LR itself).
#define TOX2_CALL_DYN(site, target, ret)       \
    do {                                       \
        uint32_t tox2_t_ = (uint32_t)(target); \
        ctx->lr = (ret);                       \
        ctx->jump_site = (site);               \
        ctx->jump_target = tox2_t_;            \
        TOX2_TRACE_CALL();                     \
        tox2Dispatch(ctx, base);               \
        TOX2_TRACE_RETURN(ret);                \
    } while (0)
// The block keeps a label directly in front of a tail call from taking the attribute (C23 parses
// "L: __attribute__((musttail)) return" as a label attribute and rejects it).
#define TOX2_TAIL(fn)                       \
    do {                                    \
        TOX2_MUSTTAIL return fn(ctx, base); \
    } while (0)
#define TOX2_TAIL_DYN(site, target)                   \
    do {                                              \
        ctx->jump_site = (site);                      \
        ctx->jump_target = (uint32_t)(target);        \
        TOX2_MUSTTAIL return tox2Dispatch(ctx, base); \
    } while (0)
#define TOX2_HLE(index) tox2HleCall(ctx, base, (index))
#define TOX2_HLE_IMPORT(table, index) tox2HleCallImport(ctx, base, &(table)[(index)])
#define TOX2_SYSCALL(site) tox2Syscall(ctx, base, (site))
// sync, lwsync, eieio and isync. The empty asm takes `base` as an input and clobbers memory: an opaque call
// without `base` would not order accesses through the `__restrict` guest pointer. Only the heavy sync needs a
// host fence, since SPU threads run in parallel with PPU threads and observe guest memory.
#define TOX2_SYNC(kind)                                                        \
    do {                                                                       \
        __asm__ __volatile__("" : : "r"(base) : "memory");                     \
        if ((kind) == kTox2SyncHeavy) __atomic_thread_fence(__ATOMIC_SEQ_CST); \
    } while (0)
#define TOX2_TRAP(site) tox2Trap(ctx, base, (site))
#define TOX2_UNHANDLED(site, word) tox2Unhandled(ctx, base, (site), (word))

#ifdef __cplusplus
}  // extern "C"
#endif
