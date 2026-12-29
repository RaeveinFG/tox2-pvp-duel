// The pictures of the buttons in the game's own menus. Texts name them by a symbol, and one of two functions says which
// one to draw: fn_00485300(symbol, to) and fn_0048696c(symbol, to), the same code twice, with 1 in r3 when it is
// another one than asked for. "Confirm" and "back" are fixed on circle and cross there, as on a Japanese console, and
// most help lines name circle and cross themselves. All four change places here together with the buttons
// (cellPadGetData). The symbols of the fight's buttons go by the player's own settings and are left alone.

#include "tox2/menu_buttons.h"
#include "tox2/ppu.h"

// Numbers in the game's list of symbols (IconSystemData.ICOSYSB).
enum { kConfirm = 0x1f, kBack = 0x81, kCircle = 1, kCross = 4 };

// The symbol to draw for this one; 0 leaves it to the game.
static uint32_t exchanged(const Tox2PpuContext* ctx) {
    const uint32_t symbol = (uint32_t)ctx->gpr[3];
    if (symbol != kConfirm && symbol != kCircle && symbol != kBack && symbol != kCross) return 0;
    if (!tox2MenuButtonsExchanged()) return 0;
    return symbol == kConfirm || symbol == kCircle ? kCross : kCircle;
}

static void answer(Tox2PpuContext* ctx, uint8_t* base, uint32_t symbol) {
    tox2Write32(base, (uint32_t)ctx->gpr[4], symbol);
    ctx->gpr[3] = 1;
}

TOX2_PPU_FUNC(fn_0048ef40_generated);
TOX2_PPU_FUNC(fn_0048ef40) {
    const uint32_t symbol = exchanged(ctx);
    if (symbol == 0) TOX2_TAIL(fn_0048ef40_generated);
    TOX2_ENTER(0x0048ef40u);
    answer(ctx, base, symbol);
}

TOX2_PPU_FUNC(fn_004905f4_generated);
TOX2_PPU_FUNC(fn_004905f4) {
    const uint32_t symbol = exchanged(ctx);
    if (symbol == 0) TOX2_TAIL(fn_004905f4_generated);
    TOX2_ENTER(0x004905f4u);
    answer(ctx, base, symbol);
}
