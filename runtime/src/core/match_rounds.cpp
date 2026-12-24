#include "core/match_rounds.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <mutex>

#include "core/fight_state.h"
#include "core/guest_fighter.h"
#include "core/log.h"
#include "core/match_clock.h"
#include "core/threads.h"
#include "hle/select_pads.h"
#include "tox2/ppu.h"
#include "tox2/round_poses.h"

namespace tox2 {
namespace {

constexpr std::uint32_t kActorSize = 0x800;
constexpr std::uint32_t kActorAction = 0x14;
constexpr std::uint32_t kActorStatus = 0x4c;
constexpr std::uint32_t kActorMotion = 0x25c;
constexpr std::uint32_t kStatusCharacter = 0x08;
constexpr std::uint32_t kStatusHp = 0x10;

struct Match {
    std::mutex mutex;  // the fight's thread advances the flow, the overlay begins and ends it and reads its view
    MatchFlow flow;
    bool training = false;
    std::uint32_t rounds_to_win = 2;
};

Match& match() {
    static Match instance;
    // Kept: the overlay may begin the match before the battle's first frame, and beginning it sets everything.
    [[maybe_unused]] static const bool tracked = trackFightValue(instance.flow, FightScope::Kept);
    return instance;
}

std::atomic<void (*)()> g_starter{nullptr};

// What the two players' actors show in this battle frame. Set before either of them is updated.
struct Pose {
    std::uint32_t actor = 0;
    std::uint32_t pose = kTox2NoPose;
};
std::array<Pose, 2>& poses() {
    static auto& shown = fightValue<std::array<Pose, 2>>();
    return shown;
}

// Training sets never end: nobody reaches this many round wins.
constexpr std::uint32_t kTrainingRoundsToWin = 99;

std::uint32_t statusOf(const std::uint8_t* base, std::uint32_t actors, std::uint32_t slot) {
    return tox2Read32(base, actors + slot * kActorSize + kActorStatus);
}

bool onFeet(const std::uint8_t* base, std::uint32_t actors, std::uint32_t slot) {
    constexpr std::uint32_t kStanding = 3;
    const std::uint32_t status = statusOf(base, actors, slot);
    return status != 0 && tox2Read32(base, status + kStatusHp) != 0 &&
           tox2Read32(base, actors + slot * kActorSize + kActorAction) == kStanding;
}

std::uint32_t poseNumber(RoundPose pose) {
    switch (pose) {
        case RoundPose::None: break;
        case RoundPose::Winner: return kTox2WinnerPose;
        case RoundPose::Tired: return kTox2TiredPose;
    }
    return kTox2NoPose;
}

// Whether Yuri is in the second of his two intros, which has a line of its own (RaeveinFG, 2026-12-22).
bool yuriPlaysSecondTaunt(const std::uint8_t* base, std::uint32_t actors) {
    constexpr std::uint32_t kLudger = 9;  // he fights in Ludger's place
    constexpr std::uint32_t kSecondTaunt = 72;
    if (!yuriActive()) return false;
    for (const std::uint32_t slot : {pvpPlayer1Slot(), pvpPlayer2Slot()}) {
        const std::uint32_t status = statusOf(base, actors, slot);
        if (status != 0 && tox2Read32(base, status + kStatusCharacter) == kLudger &&
            tox2Read32(base, actors + slot * kActorSize + kActorMotion) == kSecondTaunt) {
            return true;
        }
    }
    return false;
}

const char* phaseName(MatchPhase phase) {
    switch (phase) {
        case MatchPhase::Off: return "off";
        case MatchPhase::Settle: return "the fighters appear";
        case MatchPhase::Round: return "ROUND";
        case MatchPhase::Fight: return "FIGHT!";
        case MatchPhase::Open: return "the players fight";
        case MatchPhase::Ko: return "K.O.";
        case MatchPhase::StandUp: return "back to the starts";
        case MatchPhase::Victory: return "the winner poses";
        case MatchPhase::Prompt: return "rematch?";
        case MatchPhase::Leaving: return "leaving the battle";
    }
    return "?";
}

}  // namespace

void setMatchStarter(void (*start)()) { g_starter.store(start); }

void beginMatchFlow(bool training, std::uint32_t rounds_to_win) {
    Match& m = match();
    const std::lock_guard lock(m.mutex);
    m.training = training;
    m.rounds_to_win = rounds_to_win;
    m.flow.begin(training);
}

void cutMatchShort() {
    Match& m = match();
    const std::lock_guard lock(m.mutex);
    m.flow.cutShort();
}

void endMatchFlow() {
    Match& m = match();
    const std::lock_guard lock(m.mutex);
    m.flow.end();
    setPvpTpHold(false);
}

void setRoundPose(std::size_t player, std::uint32_t actor, RoundPose pose) {
    poses()[player] = {.actor = actor, .pose = poseNumber(pose)};
}

MatchView matchView() {
    Match& m = match();
    const std::lock_guard lock(m.mutex);
    return m.flow.view();
}

void advanceMatchFlow(const std::uint8_t* base, std::uint32_t actors) {
    // The frame clock starts with the first counted frame; before that, matchNow() is still the PC's clock.
    if (matchClockPending()) return;
    Match& m = match();
    MatchOrders orders;
    MatchView view;
    MatchPhase before;
    bool training;
    std::uint32_t rounds_to_win;
    {
        const std::lock_guard lock(m.mutex);
        before = m.flow.view().phase;
        if (before == MatchPhase::Off) return;
        orders = m.flow.advance(
                {.now = matchNow(),
                 .rounds_to_win = pvpRoundsToWin(),
                 .score = {pvpScore(0), pvpScore(1)},
                 .on_feet = {onFeet(base, actors, pvpPlayer1Slot()), onFeet(base, actors, pvpPlayer2Slot())},
                 .forfeit = takePvpForfeit(),
                 .second_taunt = yuriPlaysSecondTaunt(base, actors),
                 .pads = sampleSelectPads()});
        view = m.flow.view();
        training = m.training;
        rounds_to_win = m.rounds_to_win;
    }
    if (orders.start) {
        if (void (*start)() = g_starter.load(); start != nullptr) start();
        // The match starts as best of 3 (the trainer's default); Local VS plays what its rules page set, and Training
        // never ends a set.
        setPvpRoundsToWin(training ? kTrainingRoundsToWin : rounds_to_win);
        setPvpLocalVsBattle(false);
    }
    if (orders.place_both) requestPvpPlaceBoth();
    if (orders.revive_downed) requestPvpReviveDowned();
    if (orders.reset_score) resetPvpScore();
    if (orders.reset_round) requestPvpRoundReset();
    const std::array<std::uint32_t, 2> slots{pvpPlayer1Slot(), pvpPlayer2Slot()};
    for (std::size_t player = 0; player < 2; ++player) {
        setRoundPose(player, actors + slots[player] * kActorSize, view.poses[player]);
    }
    // The taunt at "ROUND 1" gives TP back: TP stays as it was until the players fight.
    setPvpTpHold(view.holds_tp);
    if (view.phase != before) logInfo("MATCH: {} (round {})", phaseName(view.phase), view.round);
}

}  // namespace tox2

std::uint32_t tox2RoundPose(std::uint32_t actor) {
    for (const tox2::Pose& shown : tox2::poses()) {
        if (shown.actor == actor) return shown.pose;
    }
    return kTox2NoPose;
}
