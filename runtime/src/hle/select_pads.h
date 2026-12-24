#pragma once

#include <array>

#include "input/select_input.h"

namespace tox2 {

// What the pads of players 1 and 2 hold, as directions, confirm and back for a menu. In an online fight both come from
// the match, so both PCs see the same.
std::array<SelectSample, 2> sampleSelectPads();

// What this PC's player holds during an online fight, on whichever controller they use. Their fighter gets the same
// buttons, so a page that listens here has to hold them back from the fight (setPadHeldByOverlay).
SelectSample sampleOwnPad();

}  // namespace tox2
