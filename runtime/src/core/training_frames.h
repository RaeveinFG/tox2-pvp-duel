#pragma once

// Reads both fighters of a training fight from the game, frame by frame, for the displays and for the dummy. Nothing is
// written into the game's memory, so two PCs that train together stay equal whatever their players look at.

#include <array>
#include <cstddef>
#include <cstdint>

#include "core/frame_meter.h"
#include "core/training_displays.h"
#include "core/training_dummy.h"
#include "net/net_packet.h"

namespace tox2 {

// Once per battle frame, with the two players' actors (0 when there is no duel).
void trainingFrame(const std::uint8_t* base, std::uint32_t player1, std::uint32_t player2);

// What the displays show, as it is now; empty outside training. Any thread.
FrameMeter frameMeter();
// What each player's attacks did.
std::array<AttackData, 2> attackData();
// A hit took this much HP from player 0 or 1. Main guest thread.
void noteTrainingDamage(std::size_t player, std::uint32_t damage);
// What each player holds and held.
std::array<InputHistory, 2> inputHistory();
// The players went back to their starts: what they did before is over. The best combos stay.
void clearFrameMeter();

// What the game gets from both pads in a frame of the fight. Main guest thread.
void noteTrainingInput(std::uint32_t player, const net::NetPad& pad);
// The fighters as the dummy sees them. Main guest thread.
DummySight dummySight();

}  // namespace tox2
