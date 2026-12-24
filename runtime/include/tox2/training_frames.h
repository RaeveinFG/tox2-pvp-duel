#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Notes which attacks can hit in this battle frame. `battle` is the battle system, whose list the game goes through
// once a frame to find hits. Asked by the guest function wrapper in runtime/src/ppu_overrides/versus_combo.c.
void tox2NoteAttacksOut(const uint8_t* base, uint32_t battle);

#ifdef __cplusplus
}
#endif
