// Wrappers around the enemy AI entry points called on a battle actor (r3 = actor pointer).
// With Hide on in PvP, a hidden enemy is frozen and must not act or draw: it does not reach
// fn_00073220 (the per-actor action picker, first RNG draw) or fn_00072830 (called from it).
// Both functions get the actor in r3 at entry. fn_00073220 returns a value the caller compares
// with 0 (stored at actor + 0x358), so the skip returns 0; fn_00072830's return is ignored and
// returning 0 is harmless. The wrapper returns before the generated prologue runs, so no
// callee-saved register has been spilled yet and the early return is ABI-safe. R3 is the actor
// argument, read before it is overwritten. Keyed on slot index inside tox2PvpSkipEnemyAi.
//
// fn_003e9d64 is the script VM step of the slot's script thread (r3 = VM context, not the actor).
// The current actor comes from the engine global at 0x10af8e0, the same chain fn_000c63f0(0x7fffffff)
// returns: g = [0x10af8e0], obj = [g], id = [g+4]; if (obj == 0 ? id != 0 : [obj] == id) then
// h = [g+8], self = [h+0x8c], actor = [self]. With Hide on in PvP, a hidden slot's VM step is
// skipped before it runs an opcode (so it draws no RNG), and the yield word [vm + 0xf0] is set
// to 1 so fn_003e5a28's step loop exits instead of spinning on a step that never sets it.

#include "tox2/ppu.h"
#include "tox2/pvp_ai_skip.h"

#define TOX2_PVP_ENEMY_AI(entry)                              \
    TOX2_PPU_FUNC(fn_##entry##_generated);                    \
    TOX2_PPU_FUNC(fn_##entry) {                               \
        const uint32_t actor = (uint32_t)ctx->gpr[3];         \
        if (tox2PvpSkipEnemyAi(actor)) {                      \
            tox2TraceSkipActor(actor);                        \
            ctx->gpr[3] = 0;                                  \
            return;                                           \
        }                                                     \
        TOX2_TAIL(fn_##entry##_generated);                    \
    }

TOX2_PVP_ENEMY_AI(00073220)  // per-actor action picker (first RNG draw)
// fn_00072830, the second AI step called from fn_00073220, is wrapped in versus_combo.c, which skips it the same way.

static uint32_t pvpVmCurrentActor(const uint8_t* base) {
    const uint32_t g = tox2Read32(base, 0x10af8e0u);
    if (g == 0u) return 0u;
    const uint32_t obj = tox2Read32(base, g);
    const uint32_t id = tox2Read32(base, g + 4u);
    if (obj == 0u ? id == 0u : tox2Read32(base, obj) != id) return 0u;
    const uint32_t h = tox2Read32(base, g + 8u);
    if (h == 0u) return 0u;
    const uint32_t self = tox2Read32(base, h + 0x8cu);
    return self != 0u ? tox2Read32(base, self) : 0u;
}

TOX2_PPU_FUNC(fn_003e9d64_generated);
TOX2_PPU_FUNC(fn_003e9d64) {
    const uint32_t actor = pvpVmCurrentActor(base);
    if (tox2PvpSkipEnemyAi(actor)) {
        tox2TraceSkipActor(actor);
        tox2Write32(base, (uint32_t)ctx->gpr[3] + 0xf0u, 1u);
        return;
    }
    const uint32_t vm = (uint32_t)ctx->gpr[3];
    fn_003e9d64_generated(ctx, base);
    tox2TraceVmExit(base, vm);
}
