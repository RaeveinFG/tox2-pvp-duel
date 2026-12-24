#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "tox2/ppu_context.h"

#ifdef __cplusplus
extern "C" {
#endif

// The random numbers of a fight that runs by its own frames (startFixedFight()). The game draws everything from the
// same few generators: the damage of a hit, and also when an effect throws its next spark. Effects run from the moment
// the scene is loaded, which is not the same battle frame on every PC. One spark more on one of two PCs, and the next
// hit did other damage there.
//
// During such a fight the numbers come from here instead. Each place in the program that asks for one has a sequence of
// its own in every battle frame, so what one place draws cannot change what another one gets. The sequences follow
// from the fight's seed, the frame and the place. That counts for the thread that runs the fight; every other thread
// has a generator of its own.
//
// The wrappers in runtime/src/ppu_overrides/fight_random.c ask here. The place is the one the game's function was
// called from (ctx->lr).

// Whether random numbers come from here at the moment.
bool tox2FightDraws(const Tox2PpuContext* ctx);

// The next number for the place that asks. All 32 bits are random.
uint32_t tox2FightDraw(const Tox2PpuContext* ctx);

// The same as a fraction from `least` up to `most`, which is not included.
double tox2FightFraction(const Tox2PpuContext* ctx, double least, double most);

// The same as a whole number from `least` to `most`, both included.
int32_t tox2FightNumber(const Tox2PpuContext* ctx, int32_t least, int32_t most);

#ifdef __cplusplus
}
#endif
