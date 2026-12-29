#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Whether the battle actor at `actor` is a hidden Local VS enemy whose body must not push the fighters. Read by the
// guest function wrapper in runtime/src/ppu_overrides/body_push.c. Always false outside a Local VS duel, and with
// the environment variable TOX2_PVP_HIDDEN_PUSH=1, which brings the push back for comparison.
bool tox2HiddenEnemyBody(uint32_t actor);

// The hidden enemies of the current battle: the actor table's address and one bit per table slot. The battle's actor
// hook sets it every frame.
void tox2SetHiddenEnemyBodies(uint32_t table, uint32_t slots);

// Whether `a` and `b` are the two players of a Local VS duel, in either order.
bool tox2DuelPlayers(uint32_t a, uint32_t b);

// Whether a duel player doing `action` (actor +0x14) keeps their place against the other one doing `other_action`: an
// attacker does while the other is being hit.
bool tox2HoldsGround(uint32_t action, uint32_t other_action);

// Ends the turn that the model of duel player `index` (0 or 1) had for the picture of this frame, see
// tox2ShowThrownTurn(). The actor, whose body then has to go where the model stands without it; 0 without a turn.
uint32_t tox2HideThrownTurn(uint8_t* base, uint32_t index);

// How far the body push moved a duel player, so that the AC refill can tell being pushed from walking.
// tox2AddPlayerPush adds one push; tox2TakePlayerPush gives the sum (x, z) since the last call and starts over.
void tox2AddPlayerPush(uint32_t actor, float x, float z);
void tox2TakePlayerPush(uint32_t actor, float push[2]);

#ifdef __cplusplus
}
#endif
