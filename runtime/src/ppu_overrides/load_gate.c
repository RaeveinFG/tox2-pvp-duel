#include "tox2/load_gate.h"
#include "tox2/ppu.h"

TOX2_PPU_FUNC(fn_007e60c0_generated);

// One step of the game's file loader. It takes nothing and returns nothing.
TOX2_PPU_FUNC(fn_007e60c0) {
    const uint64_t lr = ctx->lr;
    fn_007e60c0_generated(ctx, base);
    while (tox2LoadMoreFiles(base)) {
        ctx->lr = lr;
        fn_007e60c0_generated(ctx, base);
    }
}
