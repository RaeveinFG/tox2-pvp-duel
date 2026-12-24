// Wrappers around the functions that read the settings, the bonuses and the story's flags of the loaded save, see
// tox2/duel_answers.h.

#include "tox2/duel_answers.h"
#include "tox2/ppu.h"

// fn_001d789c(r3 = the settings) returns the difficulty.
TOX2_PPU_FUNC(fn_001d789c_generated);
TOX2_PPU_FUNC(fn_001d789c) {
    if (!tox2DuelAsks(ctx)) TOX2_TAIL(fn_001d789c_generated);
    TOX2_ENTER(0x001d789cu);
    ctx->gpr[3] = tox2DuelDifficulty();
}

// fn_001d79f8(r3 = the settings) returns the setting at +0x54, which is off in a new game. With it on, a fighter of the
// party reads its pad in states that otherwise leave it out.
TOX2_PPU_FUNC(fn_001d79f8_generated);
TOX2_PPU_FUNC(fn_001d79f8) {
    if (!tox2DuelAsks(ctx)) TOX2_TAIL(fn_001d79f8_generated);
    TOX2_ENTER(0x001d79f8u);
    ctx->gpr[3] = 0;
}

// fn_00214a80(r3 = the party, r4 = number) returns whether a bonus was bought for this game. A duel has none.
TOX2_PPU_FUNC(fn_00214a80_generated);
TOX2_PPU_FUNC(fn_00214a80) {
    if (!tox2DuelAsks(ctx)) TOX2_TAIL(fn_00214a80_generated);
    TOX2_ENTER(0x00214a80u);
    ctx->gpr[3] = 0;
}

// fn_003b0fac(r3 = number) returns whether a flag of the story is set.
TOX2_PPU_FUNC(fn_003b0fac_generated);
TOX2_PPU_FUNC(fn_003b0fac) {
    bool set = false;
    if (!tox2DuelAsks(ctx) || !tox2DuelStoryFlag((uint32_t)ctx->gpr[3], &set)) TOX2_TAIL(fn_003b0fac_generated);
    TOX2_ENTER(0x003b0facu);
    ctx->gpr[3] = set ? 1u : 0u;
}
