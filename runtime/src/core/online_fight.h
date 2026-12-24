#pragma once

// Connects an online match (net/online_match.h) to the fight the game runs.
//
// From the first battle frame on, the game gets the pads of both players from the match: one set each time it reads
// them ("tick"), so that both copies of the game see the same presses in the same frame. At every battle frame the two
// sides compare a hash of the fight.
//
// The frame counter and the fixed clocks of core/state_hash.h are what make the two fights equal in the first place, so
// they have to be on (startFixedFight()).
//
// Unless it says otherwise, a function belongs to the game's main thread, which calls it with the guest lock held.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/fight_record.h"
#include "core/training_options.h"
#include "net/net_packet.h"
#include "net/online_match.h"

namespace tox2 {

// The connection to the other player's PC. The Versus menu opens it, the fights use it, and it stays open from one
// fight to the next. All three can be called from any thread.
//
// Closes the connection there may be and opens a new one. Nothing when that fails; `error` says why.
// To try a bad line at home: TOX2_NET_LINE=delay=40,jitter=10,loss=5,double=1, see net/line_simulator.h.
std::shared_ptr<net::OnlineMatch> openOnlineMatch(net::OnlineMatch::Options options, std::string& error);
// Nothing when there is none. It stays there after the match ended, with the reason in its status.
std::shared_ptr<net::OnlineMatch> onlineMatch();
// Tells the other side that this one leaves.
void closeOnlineMatch();

// Starts what the environment asks for, to test without the menu:
//   TOX2_NET_HOST=[ADDRESS:]PORT   waits there for the other player, as player 1
//   TOX2_NET_JOIN=ADDRESS:PORT     joins that host, as player 2
//   TOX2_NET_DELAY=TICKS           input delay; without it the line decides
//   TOX2_TEST_PADS=A,B             made-up players 1 and 2; the same numbers always play the same fight, 0 stands
//                                  still. Also works without a match, to compare an online fight with one on a single
//                                  PC. Two who train together also change the settings now and then.
//   TOX2_TEST_PADS=@FILE           plays a fight's report again, see core/fight_record.h. Set on both sides, the fight
//                                  starts as soon as they are connected.
//   TOX2_TEST_REMATCH=TIMES        how often the made-up players want a rematch
void startOnlineFromEnvironment();

// Says what the next fight is, for its report. Any thread.
void describeFight(std::string about);

// The setup of the fight whose report is to be played again, as describeFight() got it. Empty without one. Any thread.
std::string recordedSetup();

// The game loads a fight: its actors exist, its first frame is still to come. Both players hold nothing until then, as
// the two sides do not load equally fast.
void noteFightLoading();

// Everything of the fight is loaded, after `updates` updates of its fighters. Waits until the other side is as far, so
// both see the first frame at about the same time. Neither side may update its fighters while it waits or to catch up
// with the other one's count: parts of the game count from the moment the loading ended.
void waitForFightStart(std::uint32_t updates);

// The fight reached its next frame, in this state.
void noteFightFrame(FightFrame frame);

// The match is decided, on both sides in the same frame. From here on each side leaves the battle by itself, so the two
// games no longer run in step. Both players hold nothing.
void noteMatchDecided();

// The battle is gone: the pads are this PC's own again. Any thread.
void noteFightOver();

// Writes the report about a running online fight, because the program is about to end. Returns when it is written, or
// after half a second without a frame. Any thread but the game's.
void saveFightReport();

// Whether the pads of players 1 and 2 come from here instead of from this PC's ports. Any thread.
bool fightPadsActive();

// The game is about to read the pads for a frame of a fight that runs by its own frames: waits for the moment that
// frame is due. Such a fight has a clock that stands still between two frames, so the game's own wait for it ends at
// once. TOX2_FIGHT_PACE=off lets a test run as fast as the PC can.
void paceFightFrame();

// The game is about to read all pads: goes on to the next tick. `own` is what this PC's player holds now. In an online
// fight this waits until the other player's pad for the tick has arrived.
void advanceFightPads(const net::NetPad& own);

// What player 0 or 1 holds in the current tick. Any thread.
net::NetPad fightPad(std::size_t player);

// Which of the two this PC's player is while an online fight runs.
std::optional<std::size_t> onlinePlayer();

// Whether this PC plays a duel with another one, from its start to the way back to the lobby. The rules of the duel are
// the same on both, so nothing on this PC alone may change them. Any thread.
bool onlineDuelRuns();

// Two players who train together (pvpTrainingTogether()): this PC's player changes something about the session. Both
// PCs carry it out in the same frame, a moment later. Any thread.
void sendTrainingCommand(const TrainingCommand& command);
// What has been carried out, for a notice on the screen.
struct TrainingChange {
    std::size_t player = 0;  // who wanted it, 0 or 1
    std::string text;        // "Max AC: 8"
};
// Everything since the last call, in order. Any thread.
std::vector<TrainingChange> takeTrainingChanges();

// For how long the game has been waiting for the other player, 0 when it is not. Any thread.
std::chrono::milliseconds waitingForOpponent();

// The last time the game waited for the other player; `until` is now while it still waits. Nothing in the fight moves
// meanwhile. Any thread.
struct OpponentWait {
    std::chrono::steady_clock::time_point from;
    std::chrono::steady_clock::time_point until;
};
OpponentWait lastWaitForOpponent();

// How the connection does during an online fight, for the line at the bottom of the screen.
struct ConnectionView {
    std::optional<float> ping_ms;  // to the other PC and back; nothing until it was measured
    std::uint32_t delay = 0;       // frames from a press to its effect; the game chooses them by the ping
    // How long the fight has just stood still because the other player's buttons came too late, 0 otherwise. It stays
    // for a moment, as nobody could read it in a single frame.
    std::chrono::milliseconds lag{};
};
// Nothing outside an online fight. Any thread.
std::optional<ConnectionView> connectionView();

}  // namespace tox2
