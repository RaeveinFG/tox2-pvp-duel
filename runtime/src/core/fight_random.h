#pragma once

// The host's side of tox2/fight_random.h. Both functions belong to the thread that runs the fight.

#include <cstdint>

namespace tox2 {

// The next battle frame, or a new part of the load, begins: every place starts a new sequence, which follows from
// `key`.
void beginFightNumbers(std::uint64_t key);

// How many random numbers the fight's thread drew since the last call.
struct FightDraws {
    std::uint32_t game = 0;    // for the game's own code: the same on both PCs
    std::uint32_t engine = 0;  // for the engine below it: effects and sounds, which may differ
};
FightDraws takeFightDraws();

}  // namespace tox2
