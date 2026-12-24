#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Whether the battle AI of `actor` must not run: Hide is on, PvP is on and the actor is a hidden,
// frozen enemy slot. The runtime updates the slot base and the per-slot mask every battle frame
// (keyed on slot index, not pointer); the guest AI wrappers (runtime/src/ppu_overrides/pvp_enemy_ai.c)
// read it on the game's thread. Without the runtime nothing is skipped.
bool tox2PvpSkipEnemyAi(uint32_t actor);

// Whether fn_00081c84 (the overlap test of two actors' body-part lists, called only from the pair
// loop fn_000dcc28 before fn_000dc2b4) must return 0 for `actor`: PvP mode, Hide on, `actor` is a
// hidden frozen enemy slot, and the PvP hidden-push skip is on (TOX2_PVP_HIDDEN_PUSH unset or 0 =
// hidden enemy bodies do not push, 1 = old behaviour). Without the runtime it returns false.
bool tox2PvpSkipHiddenPush(uint32_t actor);

#ifdef __cplusplus
}
#endif
