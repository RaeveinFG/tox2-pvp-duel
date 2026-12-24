#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "tox2/ppu_context.h"

#ifdef __cplusplus
extern "C" {
#endif

// What the battle asks the loaded save about. The difficulty decides how much damage each further element of a Power
// Combo adds, the bonuses bought for a new game double gauges or raise the HP limit, and flags of the story open the
// second page of artes and the links. Two players have two saves, so in a Versus duel the same answers come from here,
// whatever save is loaded: those of the save the rules of Versus were made with.
//
// The wrappers in runtime/src/ppu_overrides/duel_answers.c ask here. Only the battle and the fighters' records get
// these answers (ctx->lr says who asks). The field and its menus go on with the save.
bool tox2DuelAsks(const Tox2PpuContext* ctx);

// The difficulty of a duel: 0 is the first one in the game's list.
uint32_t tox2DuelDifficulty(void);

// Whether a duel has the story's flag `flag` set. False for one that is not listed: that one is the save's to answer.
bool tox2DuelStoryFlag(uint32_t flag, bool* set);

#ifdef __cplusplus
}
#endif
