// Keeps hidden enemies out of the way of a fighter that runs by itself.
//
// fn_000759a0 (r3 = actor, r5 = goal) bends a run around every body between the fighter and its goal. fn_000f5dac
// (r3 = map) counts the bodies near each spot of the arena, from which the AI picks the spots it runs to. A hidden
// enemy only loses height, so for both it still stands in the middle of the arena. Both ask fn_0005b834 (r3 = actor)
// whether a body is out of the fight; everywhere else a hidden enemy has to stay alive, or the battle would end.
//
// Whoever is out of the fight can't recover from a fall either. That is how a mystic arte keeps the opponent down, see
// tox2RecoveryIsShut().

#include "tox2/body_push.h"
#include "tox2/ppu.h"
#include "tox2/pvp_ai_skip.h"
#include "tox2/versus_combo.h"

static TOX2_TLS int g_runs_planned = 0;

TOX2_PPU_FUNC(fn_0005c3fc_generated);
TOX2_PPU_FUNC(fn_0005c3fc) {
    if (tox2RecoveryIsShut()) {
        ctx->gpr[3] = 1;
        return;
    }
    if (g_runs_planned > 0) {
        const uint32_t actor = (uint32_t)ctx->gpr[3];
        if (tox2HiddenEnemyBody(actor) || tox2PvpSkipHiddenPush(actor)) {
            ctx->gpr[3] = 1;
            return;
        }
    }
    TOX2_TAIL(fn_0005c3fc_generated);
}

TOX2_PPU_FUNC(fn_00072ef4_generated);
TOX2_PPU_FUNC(fn_00072ef4) {
    g_runs_planned++;
    fn_00072ef4_generated(ctx, base);
    g_runs_planned--;
}

TOX2_PPU_FUNC(fn_000f6274_generated);
TOX2_PPU_FUNC(fn_000f6274) {
    g_runs_planned++;
    fn_000f6274_generated(ctx, base);
    g_runs_planned--;
}
