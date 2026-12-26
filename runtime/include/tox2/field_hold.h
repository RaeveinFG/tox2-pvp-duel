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

// Whether enemies stand on the field. In Versus the one that is hidden in the arena is the only enemy the game loads
// (RaeveinFG, 2026-12-25).
bool tox2FieldHasEnemies(void);

#ifdef __cplusplus
}
#endif
