#pragma once

// The time the rules of a fight go by: cooldowns, the revive after a K.O., how long a combo lasts.
//
// Normally this is the PC's clock. A fight that has to run the same way twice (online, or in a replay) cannot use it,
// because no two runs take the same time. With the frame clock of core/state_hash.h on, it counts the fight's frames
// instead, 60 to a second, and stands still while the fight does.

#include <chrono>

namespace tox2 {

std::chrono::steady_clock::time_point matchNow();

// True while the frame clock is on but the fight's first frame is still to come: matchNow() is the PC's clock until
// then, so nothing that has to be the same in two runs may be timed yet.
bool matchClockPending();

}  // namespace tox2
