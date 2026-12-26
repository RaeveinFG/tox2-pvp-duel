#include "core/match_flow.h"

#include <type_traits>

namespace tox2 {

namespace {

using std::chrono::milliseconds;

constexpr milliseconds kSettle{1000};  // the match's start needs both fighters in place
constexpr milliseconds kRoundBanner{1500};
constexpr milliseconds kFightBanner{800};
constexpr milliseconds kKoBanner{2000};
// The taunt starts a little into the banner, when both fighters are in place, and is held long enough for
// the game to read it as a press.
constexpr milliseconds kTauntFrom{400};
constexpr milliseconds kTauntUntil{700};
// After a round: every victory pose has made its point by then. The loser stands up within a second.
constexpr milliseconds kWinnerPose{3200};
constexpr milliseconds kOutOfBreath{2000};
constexpr milliseconds kStandUpAtMost{6000};
constexpr milliseconds kTrainingStandUp{1500};
constexpr milliseconds kIntroLine{3000};
// The words of the one who was knocked out: over the banner and on until they are about to stand.
constexpr milliseconds kKoLine{4000};

}  // namespace

void MatchFlow::begin(bool training) {
    state_ = {};
    state_.phase = MatchPhase::Settle;
    state_.training = training;
}

void MatchFlow::cutShort() {
    if (state_.phase != MatchPhase::Off) enter(MatchPhase::Leaving, state_.now);
}

void MatchFlow::end() { state_ = {}; }

void MatchFlow::enter(MatchPhase phase, TimePoint now) {
    state_.phase = phase;
    state_.since = now;
}

MatchOrders MatchFlow::advance(const MatchInput& input) {
    // A rollback copies the state byte by byte.
    static_assert(std::is_trivially_copyable_v<State>);
    MatchOrders orders;
    if (state_.phase == MatchPhase::Off) return orders;
    state_.now = input.now;
    if (state_.fresh) {
        state_.fresh = false;
        state_.since = input.now;
    }
    const auto in_phase = input.now - state_.since;
    if (state_.phase == MatchPhase::Settle) {
        if (in_phase < kSettle) return orders;
        orders.start = true;  // sets the score to 0:0
        enter(state_.training ? MatchPhase::Open : MatchPhase::Round, input.now);
        return orders;
    }
    if (state_.training) {
        advanceTraining(input, orders);
        return orders;
    }
    state_.forfeit = state_.forfeit || input.forfeit;
    const std::uint32_t score = input.score[0] + input.score[1];
    if (state_.phase != MatchPhase::Prompt && state_.phase != MatchPhase::Leaving && score != state_.score) {
        const bool round_won = score > state_.score;
        if (round_won) state_.winner = input.score[1] > state_.won[1] ? 1 : 0;
        state_.knocked_out = round_won && !state_.forfeit;
        state_.ko_at = input.now;
        state_.score = score;
        state_.won = input.score;
        state_.decided = input.score[0] >= input.rounds_to_win || input.score[1] >= input.rounds_to_win;
        // A score that went back is a new set.
        enter(round_won ? MatchPhase::Ko : MatchPhase::Round, input.now);
        return orders;
    }
    switch (state_.phase) {
        case MatchPhase::Round:
            // Only in round 1: every other round would wear the joke out.
            if (state_.score == 0 && !state_.line_shown && input.second_taunt) {
                state_.line_shown = true;
                state_.line_at = input.now;
            }
            if (in_phase >= kRoundBanner) enter(MatchPhase::Fight, input.now);
            break;
        case MatchPhase::Fight:
            if (in_phase >= kFightBanner) enter(MatchPhase::Open, input.now);
            break;
        case MatchPhase::Ko:
            if (in_phase < kKoBanner) break;
            if (state_.decided && state_.forfeit) {
                enter(MatchPhase::Leaving, input.now);
                break;
            }
            // The loser lies until both are back at their starts, then stands up at full HP (as by Recall) and is out
            // of breath, while the winner poses (RaeveinFG, 2026-12-23).
            orders.place_both = true;
            orders.revive_downed = true;
            state_.loser_up = false;
            enter(state_.decided ? MatchPhase::Victory : MatchPhase::StandUp, input.now);
            break;
        case MatchPhase::Victory:
            // The rematch question would cover the winner.
            if (in_phase < kWinnerPose) break;
            state_.choice = {};
            state_.locked = {};
            state_.inputs = {};  // buttons still down from the fight act only after a new press
            enter(MatchPhase::Prompt, input.now);
            break;
        case MatchPhase::StandUp: {
            if (!state_.loser_up && input.on_feet[1 - state_.winner]) {
                state_.loser_up = true;
                state_.loser_up_at = input.now;
            }
            const bool rested = state_.loser_up && input.now - state_.loser_up_at >= kOutOfBreath;
            if ((in_phase >= kWinnerPose && rested) || in_phase >= kStandUpAtMost) enter(MatchPhase::Round, input.now);
            break;
        }
        case MatchPhase::Prompt: advancePrompt(input, orders); break;
        case MatchPhase::Off:
        case MatchPhase::Settle:
        case MatchPhase::Open:
        case MatchPhase::Leaving: break;
    }
    return orders;
}

void MatchFlow::advanceTraining(const MatchInput& input, MatchOrders& orders) {
    const std::uint32_t score = input.score[0] + input.score[1];
    if (score != state_.score) {
        state_.score = score;
        state_.stand_up_due = true;
        state_.stand_up_at = input.now + kTrainingStandUp;
    }
    if (state_.stand_up_due && input.now >= state_.stand_up_at) {
        state_.stand_up_due = false;
        orders.revive_downed = true;
    }
}

void MatchFlow::advancePrompt(const MatchInput& input, MatchOrders& orders) {
    for (std::size_t player = 0; player < 2; ++player) {
        for (const SelectAction action : state_.inputs[player].update(input.pads[player], input.now)) {
            if (action == SelectAction::Accept) {
                state_.locked[player] = true;
            } else if (action == SelectAction::Back) {
                state_.locked[player] = false;
            } else if (!state_.locked[player]) {
                state_.choice[player] ^= 1;
            }
        }
    }
    if (!state_.locked[0] || !state_.locked[1]) return;
    if (state_.choice[0] != 0 || state_.choice[1] != 0) {
        enter(MatchPhase::Leaving, input.now);
        return;
    }
    orders.reset_score = true;
    orders.reset_round = true;
    orders.place_both = true;
    orders.revive_downed = true;
    state_.score = 0;
    state_.won = {};
    state_.decided = false;
    state_.line_shown = false;
    enter(MatchPhase::Round, input.now);
}

MatchView MatchFlow::view() const {
    MatchView view;
    view.phase = state_.phase;
    view.round = state_.score + 1;
    view.forfeited = state_.forfeit;
    view.choice = state_.choice;
    view.locked = state_.locked;
    const auto in_phase = state_.now - state_.since;
    switch (state_.phase) {
        case MatchPhase::Round:
            // The set's intro. Before every round it would be too much (RaeveinFG, 2026-12-23).
            view.taunting = state_.score == 0 && in_phase >= kTauntFrom && in_phase < kTauntUntil;
            [[fallthrough]];
        case MatchPhase::Fight: view.holds_tp = true; [[fallthrough]];
        case MatchPhase::Settle:
        case MatchPhase::StandUp:
        case MatchPhase::Victory:
        case MatchPhase::Prompt: view.holds_pads = true; break;
        case MatchPhase::Ko: view.holds_pads = !state_.decided; break;
        case MatchPhase::Off:
        case MatchPhase::Open:
        case MatchPhase::Leaving: break;
    }
    view.holds_hp =
            state_.phase != MatchPhase::Off && state_.phase != MatchPhase::Settle && state_.phase != MatchPhase::Open;
    if (state_.phase == MatchPhase::StandUp || state_.phase == MatchPhase::Victory ||
        state_.phase == MatchPhase::Prompt) {
        view.poses[state_.winner] = RoundPose::Winner;
        view.poses[1 - state_.winner] = RoundPose::Tired;
    }
    // Training has no rounds and holds nothing.
    if (state_.training) view.holds_pads = view.holds_hp = false;
    view.intro_line = state_.line_shown && state_.now - state_.line_at < kIntroLine;
    const bool after_round = state_.phase == MatchPhase::Ko || state_.phase == MatchPhase::StandUp ||
                             state_.phase == MatchPhase::Victory;
    if (after_round && state_.knocked_out && state_.now - state_.ko_at < kKoLine) view.ko_line = 1 - state_.winner;
    return view;
}

}  // namespace tox2
