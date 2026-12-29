// Wrappers around the game's three random number functions, see tox2/fight_random.h. TOX2_ENTER keeps the calls that
// end here visible to the traces.

#include "tox2/fight_random.h"
#include "tox2/ppu.h"

// fn_00800f30(f1 = least, f2 = most) draws a fraction.
TOX2_PPU_FUNC(fn_00813490_generated);
TOX2_PPU_FUNC(fn_00813490) {
    if (!tox2FightDraws(ctx)) TOX2_TAIL(fn_00813490_generated);
    TOX2_ENTER(0x00813490u);
    ctx->fpr[1].f64 = tox2FightFraction(ctx, ctx->fpr[1].f64, ctx->fpr[2].f64);
}

// fn_0080129c(r3 = least, r4 = most) draws a whole number.
TOX2_PPU_FUNC(fn_008137fc_generated);
TOX2_PPU_FUNC(fn_008137fc) {
    if (!tox2FightDraws(ctx)) TOX2_TAIL(fn_008137fc_generated);
    TOX2_ENTER(0x008137fcu);
    ctx->gpr[3] = (uint64_t)(int64_t)tox2FightNumber(ctx, (int32_t)ctx->gpr[3], (int32_t)ctx->gpr[4]);
}

// fn_009872a0() is the C library's rand(): 30 random bits. Each thread has its own state, which goes on from the start
// of the program.
TOX2_PPU_FUNC(fn_00999808_generated);
TOX2_PPU_FUNC(fn_00999808) {
    if (!tox2FightDraws(ctx)) TOX2_TAIL(fn_00999808_generated);
    TOX2_ENTER(0x00999808u);
    ctx->gpr[3] = tox2FightDraw(ctx) & 0x3fffffffu;
}
