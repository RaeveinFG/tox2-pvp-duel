#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Whether the game gets circle for cross and cross for circle now: where cross confirms (setEnterButtonAssign() in
// input/pad_buttons.h), as long as no fighters run. Then the pictures of the two have to change places as well.
bool tox2MenuButtonsExchanged(void);

#ifdef __cplusplus
}
#endif
