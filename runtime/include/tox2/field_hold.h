#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Whether the field may start something of its own. It goes on behind the Versus pages, and two things there took the
// game away from a match: an enemy that ran into the waiting party started its battle, and the duel picked on the page
// ran inside that battle, with its enemies; Ludger's phone rang by itself, the duel began on top of the call, and the
// screen stayed black afterwards. The overlay holds both on the renderer's thread; the wrappers in
// runtime/src/ppu_overrides/field_hold.c ask on the game's thread.
bool tox2FieldHeld(void);
void tox2HoldField(bool held);

// Whether a touch of the party by an enemy counts: not while the field is held, and not in the first three seconds
// after the enemies have come back, when one can stand right on the party.
bool tox2EnemiesMayTouch(void);
void tox2ProtectParty(void);

// Asked when the game is about to put out the enemies of a map; back says that the party returns to it from a battle.
// False in Versus: the enemy that is hidden in the arena is the only one the game loads then
// (RaeveinFG, 2026-12-25).
bool tox2EnemiesMayCome(const char* map, bool back);
// Those of `map` stood on the field already when Versus was picked, and have been taken away.
void tox2EnemiesTakenAway(const char* map);
// What to put out on `map` once Versus is left, for whoever goes on with the story: its first exam counts five fights.
// -1 for nothing, else the word `back` that was refused.
int tox2EnemiesLeftOut(const char* map);

#ifdef __cplusplus
}
#endif
