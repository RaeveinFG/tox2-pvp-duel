#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Whether the game must measure a fighter's body as if it stood in the middle of the arena, which gives the same size
// to the last digit wherever the fighter is. True while two PCs run the same fight. Read by the guest function wrapper
// in runtime/src/ppu_overrides/body_size.c.
bool tox2MeasureAtOrigin(void);

#ifdef __cplusplus
}
#endif
