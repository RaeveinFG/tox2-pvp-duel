#pragma once

// The course of a Local VS match between the fighters' first frame and the end of the battle: ROUND n and FIGHT!, the
// K.O. and the way back to the starts, the rematch prompt, and the decision to leave.
//
// Only the decisions, without the game: match_rounds.h feeds it once per battle frame and carries out what it asks for,
// and the overlay draws its view. It goes by the match's clock and by the pads the fight itself reads. So both sides of
// an online match take every step at the same battle frame, and a rollback can copy the whole state.

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>

#include "input/select_input.h"

namespace tox2 {

enum class MatchPhase : std::uint8_t {
    Off,      // no match
    Settle,   // the fighters have just appeared; the match starts a moment later
    Round,    // "ROUND n"; before the first round both fighters taunt
    Fight,    // "FIGHT!"
    Open,     // the players fight
    Ko,       // "K.O."
    StandUp,  // both are back at their starts; the winner poses, the loser stands up and gets their breath back
    Victory,  // the same after the last round, before the rematch question covers it
    Prompt,   // rematch?
    Leaving,  // no rematch, or a forfeit: the battle is to be left
};

struct MatchInput {
    std::chrono::steady_clock::time_point now;
    std::uint32_t rounds_to_win = 2;
    std::array<std::uint32_t, 2> score{};
    std::array<bool, 2> on_feet{};  // the player has HP and stands
    bool forfeit = false;           // a player gave the set up since the last step
    bool second_taunt = false;      // Yuri plays the one of his two intros that has a line
    std::array<SelectSample, 2> pads{};
};

// What the game has to do after a step.
struct MatchOrders {
    bool start = false;          // switch the 1v1 rules on
    bool place_both = false;     // both players to their starts
    bool revive_downed = false;  // a knocked-out player stands up at full HP
    bool reset_score = false;
    bool reset_round = false;  // both players full again
};

// What a fighter shows while the rules hold the pads.
enum class RoundPose : std::uint8_t {
    None,
    Winner,  // one of the fighter's victory poses
    Tired,   // out of breath, once they stand
};

struct MatchView {
    MatchPhase phase = MatchPhase::Off;
    std::uint32_t round = 1;
    bool holds_pads = false;  // the game sees both pads without a press ...
    bool taunting = false;    // ... or only the taunt button held on both
    bool holds_tp = false;    // the taunt gives TP, which the round's start must not
    bool holds_hp = false;    // a round is decided and the next is not open: what is still in the air takes no HP
    bool intro_line = false;  // Yuri's line is up
    std::optional<std::uint32_t> ko_line;  // the player who was knocked out, while their words are up
    bool forfeited = false;
    std::array<RoundPose, 2> poses{};
    std::array<int, 2> choice{};   // rematch prompt: 0 Yes, 1 No
    std::array<bool, 2> locked{};  // rematch prompt: the player has confirmed
};

class MatchFlow {
public:
    using TimePoint = std::chrono::steady_clock::time_point;

    // A Versus battle has been asked for. Training has no rounds: a knocked-out fighter stands up after a pause.
    void begin(bool training);
    // Straight to Leaving, whatever the score.
    void cutShort();
    void end();

    MatchOrders advance(const MatchInput& input);
    MatchView view() const;

private:
    struct State {
        MatchPhase phase = MatchPhase::Off;
        bool training = false;
        bool fresh = true;        // `since` is not set yet
        TimePoint since{};        // when the phase began
        TimePoint now{};          // the last step's time
        std::uint32_t score = 0;  // rounds played in this set, as last seen
        std::array<std::uint32_t, 2> won{};
        std::uint32_t winner = 0;  // of the last round: player 0 or 1
        bool loser_up = false;     // the loser of that round is back on their feet ...
        TimePoint loser_up_at{};   // ... since then
        bool decided = false;
        bool forfeit = false;
        bool line_shown = false;
        TimePoint line_at{};
        bool knocked_out = false;   // the last round ended by a K.O. ...
        TimePoint ko_at{};          // ... at this time
        bool stand_up_due = false;  // Training
        TimePoint stand_up_at{};
        std::array<int, 2> choice{};
        std::array<bool, 2> locked{};
        std::array<SelectInput, 2> inputs{};
    };

    void enter(MatchPhase phase, TimePoint now);
    void advanceTraining(const MatchInput& input, MatchOrders& orders);
    void advancePrompt(const MatchInput& input, MatchOrders& orders);

    State state_;
};

}  // namespace tox2
