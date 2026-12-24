#pragma once

// Runs a Local VS match (core/match_flow.h) inside the fight: once per battle frame it gives the flow the score, the
// fighters and the pads, and carries out what the flow asks for. The overlay asks for a match and draws its view.

#include <cstddef>
#include <cstdint>

#include "core/match_flow.h"

namespace tox2 {

// Switches the 1v1 rules on. The overlay library, which core cannot call, registers it.
void setMatchStarter(void (*start)());

// A Versus battle has been asked for. The match starts by itself a moment after the fighters have appeared.
void beginMatchFlow(bool training, std::uint32_t rounds_to_win);
// The match cannot go on: straight to MatchPhase::Leaving. Nothing when there is none.
void cutMatchShort();
// The Versus battle is over.
void endMatchFlow();

// What the overlay draws and what the pads have to hold back. Any thread.
MatchView matchView();

// One battle frame. The fight's thread calls it before the rules of that frame, which take the flow's requests.
// `actors` is the address of the first party member's actor.
void advanceMatchFlow(const std::uint8_t* base, std::uint32_t actors);

// What the actor of a player (0 or 1) shows from now on. advanceMatchFlow() sets it in every battle frame of a match.
void setRoundPose(std::size_t player, std::uint32_t actor, RoundPose pose);

}  // namespace tox2
