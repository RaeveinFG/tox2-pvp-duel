// Plays whole Local VS matches through MatchFlow, one step per battle frame. Also what the rules remember from frame to
// frame (core/fight_state.h), how long an update waits for files (core/file_wait.h), and who is who in the arena
// (core/arena_roles.h).

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <optional>
#include <string>
#include <vector>

#include "core/arena_roles.h"
#include "core/fight_state.h"
#include "core/file_wait.h"
#include "core/match_flow.h"

namespace {

using namespace std::chrono_literals;
using tox2::FileWait;
using tox2::MatchFlow;
using tox2::MatchInput;
using tox2::MatchOrders;
using tox2::MatchPhase;
using tox2::MatchView;
using tox2::RoundPose;

int g_passed = 0;
int g_failed = 0;

#define CHECK(condition)                                               \
    do {                                                               \
        if (condition) {                                               \
            ++g_passed;                                                \
        } else {                                                       \
            ++g_failed;                                                \
            std::printf("FAILED line %d: %s\n", __LINE__, #condition); \
        }                                                              \
    } while (false)

// A game that carries out what the flow asks for: a knocked-out fighter lies until the flow stands them up.
struct Game {
    MatchFlow flow;
    MatchInput input{.now = MatchFlow::TimePoint(1000h)};
    int frame = 0;
    int starts = 0;
    int placed = 0;
    int revived = 0;
    int round_resets = 0;
    int stand_up_frames = 30;  // how long a fighter takes to stand up
    int down = 0;              // the player who was knocked out last
    std::optional<int> standing_at;
    std::vector<MatchPhase> phases;

    explicit Game(bool training = false, std::uint32_t rounds_to_win = 2) {
        flow.begin(training);
        input.rounds_to_win = rounds_to_win;
        input.on_feet = {true, true};
        phases.push_back(flow.view().phase);
    }

    MatchView step() {
        ++frame;
        input.now = MatchFlow::TimePoint(1000h) + std::chrono::microseconds(frame * 1'000'000LL / 60);
        if (standing_at && frame >= *standing_at) {
            standing_at.reset();
            input.on_feet[down] = true;
        }
        const MatchOrders orders = flow.advance(input);
        input.forfeit = false;
        if (orders.start || orders.reset_score) input.score = {};
        starts += orders.start ? 1 : 0;
        placed += orders.place_both ? 1 : 0;
        round_resets += orders.reset_round ? 1 : 0;
        if (orders.revive_downed) {
            ++revived;
            if (!input.on_feet[down]) standing_at = frame + stand_up_frames;
        }
        const MatchView view = flow.view();
        if (view.phase != phases.back()) phases.push_back(view.phase);
        return view;
    }

    MatchView steps(int count) {
        MatchView view = flow.view();
        for (int i = 0; i < count; ++i) view = step();
        return view;
    }

    // Steps until the phase is reached and returns how many frames that took, or -1.
    int until(MatchPhase phase, int limit = 2000) {
        for (int i = 0; i < limit; ++i) {
            if (flow.view().phase == phase) return i;
            step();
        }
        return -1;
    }

    void knockOut(int loser) {
        ++input.score[1 - loser];
        input.on_feet[loser] = false;
        down = loser;
    }

    void press(int player, bool accept) {
        (accept ? input.pads[player].accept : input.pads[player].back) = true;
        step();
        input.pads[player] = {};
        step();
    }
};

void testRound() {
    Game game;
    CHECK(game.flow.view().holds_pads);
    CHECK(game.until(MatchPhase::Round) == 61);  // the first step starts the clock, 1 s later the match is on
    CHECK(game.starts == 1);
    CHECK(game.flow.view().round == 1);
    int taunt_frames = 0;
    int frames = 0;
    while (game.flow.view().phase == MatchPhase::Round && frames < 200) {
        const MatchView view = game.step();
        ++frames;
        taunt_frames += view.taunting ? 1 : 0;
        if (view.phase == MatchPhase::Round) CHECK(view.holds_pads && view.holds_tp && view.holds_hp);
    }
    CHECK(frames == 90);  // 1.5 s
    CHECK(taunt_frames == 18);
    CHECK(game.flow.view().phase == MatchPhase::Fight);
    CHECK(game.until(MatchPhase::Open) == 48);  // 0.8 s
    CHECK(!game.flow.view().holds_pads && !game.flow.view().holds_tp && !game.flow.view().holds_hp);
    game.steps(3600);
    CHECK(game.flow.view().phase == MatchPhase::Open);
    CHECK(game.starts == 1 && game.placed == 0 && game.revived == 0);
}

void testSetAndRematch() {
    Game game;
    game.until(MatchPhase::Open);
    game.knockOut(1);
    MatchView view = game.step();
    CHECK(view.phase == MatchPhase::Ko && view.holds_pads);
    CHECK(game.until(MatchPhase::StandUp) == 120);
    CHECK(game.placed == 1 && game.revived == 1);
    // The winner's pose takes 3.2 s; the loser stands after half a second and has their breath back 2 s later.
    CHECK(game.until(MatchPhase::Round) == 192);
    CHECK(game.flow.view().round == 2);
    for (int i = 0; i < 90; ++i) CHECK(!game.step().taunting);  // the taunt is the intro of the set
    CHECK(game.flow.view().phase == MatchPhase::Fight);
    game.until(MatchPhase::Open);
    game.knockOut(0);
    game.step();
    game.stand_up_frames = 200;
    game.until(MatchPhase::StandUp);
    CHECK(game.until(MatchPhase::Round) == 200 + 120);
    CHECK(game.flow.view().round == 3);
    game.until(MatchPhase::Open);
    // The deciding round: the pads are free during K.O., then both are back at their starts, then the prompt comes up.
    game.knockOut(0);
    view = game.step();
    CHECK(view.phase == MatchPhase::Ko && !view.holds_pads);
    CHECK(game.until(MatchPhase::Victory) == 120);
    CHECK(game.flow.view().holds_pads);
    CHECK(game.placed == 3 && game.revived == 3);
    CHECK(game.until(MatchPhase::Prompt) == 192);
    CHECK(game.flow.view().holds_pads);
    // A button still held from the fight does not answer.
    game.input.pads[0].accept = true;
    game.steps(120);
    CHECK(!game.flow.view().locked[0]);
    game.input.pads[0] = {};
    game.step();
    game.press(0, true);
    CHECK(game.flow.view().locked[0] && !game.flow.view().locked[1]);
    game.press(0, false);
    CHECK(!game.flow.view().locked[0]);
    game.press(0, true);
    game.press(1, true);
    CHECK(game.flow.view().phase == MatchPhase::Round);
    CHECK(game.flow.view().round == 1);
    CHECK(game.round_resets == 1 && game.placed == 4 && game.revived == 4);
    CHECK(game.starts == 1);
    int taunt_frames = 0;
    for (int i = 0; i < 60; ++i) taunt_frames += game.step().taunting ? 1 : 0;
    CHECK(taunt_frames == 18);  // a new set has its intro again
    CHECK((game.phases == std::vector<MatchPhase>{MatchPhase::Settle, MatchPhase::Round, MatchPhase::Fight,
                                                  MatchPhase::Open, MatchPhase::Ko, MatchPhase::StandUp,
                                                  MatchPhase::Round, MatchPhase::Fight, MatchPhase::Open,
                                                  MatchPhase::Ko, MatchPhase::StandUp, MatchPhase::Round,
                                                  MatchPhase::Fight, MatchPhase::Open, MatchPhase::Ko,
                                                  MatchPhase::Victory, MatchPhase::Prompt, MatchPhase::Round}));
    // The second set runs as the first one did.
    game.until(MatchPhase::Open);
    game.knockOut(1);
    game.until(MatchPhase::Round);
    CHECK(game.flow.view().round == 2);
}

// After every round the winner poses and the loser is out of breath, after the last one until the rematch is decided.
void testPoses() {
    using Poses = std::array<RoundPose, 2>;
    constexpr Poses kNobody{};
    Game game;
    const auto playedUntil = [&game](MatchPhase phase, Poses poses) {
        for (int i = 0; i < 2000 && game.flow.view().phase != phase; ++i) {
            CHECK(game.flow.view().poses == poses);
            game.step();
        }
        CHECK(game.flow.view().phase == phase);
    };
    playedUntil(MatchPhase::Open, kNobody);
    game.knockOut(1);
    game.step();
    playedUntil(MatchPhase::StandUp, kNobody);
    playedUntil(MatchPhase::Round, {RoundPose::Winner, RoundPose::Tired});
    playedUntil(MatchPhase::Open, kNobody);
    game.knockOut(0);
    game.step();
    playedUntil(MatchPhase::StandUp, kNobody);
    playedUntil(MatchPhase::Round, {RoundPose::Tired, RoundPose::Winner});
    playedUntil(MatchPhase::Open, kNobody);
    game.knockOut(1);
    game.step();
    playedUntil(MatchPhase::Victory, kNobody);
    playedUntil(MatchPhase::Prompt, {RoundPose::Winner, RoundPose::Tired});
    CHECK((game.steps(300).poses == Poses{RoundPose::Winner, RoundPose::Tired}));
    game.press(0, true);
    game.press(1, true);
    // The new set: the winners of the old one count no longer.
    playedUntil(MatchPhase::Open, kNobody);
    game.knockOut(0);
    game.step();
    playedUntil(MatchPhase::StandUp, kNobody);
    playedUntil(MatchPhase::Round, {RoundPose::Tired, RoundPose::Winner});
    game.flow.cutShort();
    CHECK(game.flow.view().poses == kNobody);

    Game training(true);
    training.until(MatchPhase::Open);
    training.knockOut(0);
    for (int i = 0; i < 600; ++i) CHECK(training.step().poses == kNobody);
}

void testNoRematch() {
    Game game;
    for (int round = 0; round < 2; ++round) {
        game.until(MatchPhase::Open);
        game.knockOut(1);
        game.step();
    }
    game.until(MatchPhase::Prompt);
    game.step();
    game.input.pads[1].down = true;
    game.step();
    CHECK(game.flow.view().choice[1] == 1 && game.flow.view().choice[0] == 0);
    game.input.pads[1] = {};
    game.step();
    game.press(1, true);
    CHECK(game.flow.view().phase == MatchPhase::Prompt);
    game.press(0, true);
    MatchView view = game.flow.view();
    CHECK(view.phase == MatchPhase::Leaving && !view.holds_pads && !view.forfeited);
    CHECK(game.round_resets == 0);
    game.steps(600);
    CHECK(game.flow.view().phase == MatchPhase::Leaving);
    game.flow.end();
    CHECK(game.flow.view().phase == MatchPhase::Off);
    game.step();
    CHECK(game.flow.view().phase == MatchPhase::Off);
}

void testForfeit() {
    Game game(false, 3);
    game.until(MatchPhase::Open);
    // A forfeit gives the other player all points of the set at once.
    game.input.forfeit = true;
    game.input.score = {0, 3};
    CHECK(game.step().phase == MatchPhase::Ko);
    CHECK(game.until(MatchPhase::Leaving) == 120);
    CHECK(game.flow.view().forfeited);
}

// The connection to the other player is lost in the middle of a round.
void testCutShort() {
    Game game;
    game.until(MatchPhase::Open);
    game.flow.cutShort();
    CHECK(game.flow.view().phase == MatchPhase::Leaving && !game.flow.view().forfeited);
    game.steps(300);
    CHECK(game.flow.view().phase == MatchPhase::Leaving && !game.flow.view().holds_pads);
    game.flow.end();
    game.flow.cutShort();  // no match, nothing to leave
    CHECK(game.flow.view().phase == MatchPhase::Off);
}

void testStandUpLimit() {
    Game game;
    game.until(MatchPhase::Open);
    game.stand_up_frames = 100000;
    game.knockOut(0);
    game.step();
    game.until(MatchPhase::StandUp);
    CHECK(game.until(MatchPhase::Round) == 360);
}

void testIntroLine() {
    Game game;
    game.until(MatchPhase::Round);
    game.steps(30);
    CHECK(!game.flow.view().intro_line);
    game.input.second_taunt = true;
    CHECK(game.step().intro_line);
    game.input.second_taunt = false;
    CHECK(game.steps(179).intro_line);
    CHECK(!game.step().intro_line);
    // Only in round 1.
    game.knockOut(0);
    game.step();
    game.until(MatchPhase::Round);
    game.input.second_taunt = true;
    CHECK(!game.steps(30).intro_line);
}

void testKoLine() {
    Game game;
    game.until(MatchPhase::Open);
    CHECK(!game.flow.view().ko_line);
    game.knockOut(0);
    CHECK(game.step().ko_line == 0u);
    CHECK(game.steps(239).ko_line == 0u);
    CHECK(!game.step().ko_line);
    game.until(MatchPhase::Open);
    // The last round too, but nobody who gives up is knocked out.
    game.knockOut(1);
    CHECK(game.step().ko_line == 1u);
    game.until(MatchPhase::Open);
    game.input.forfeit = true;
    game.knockOut(1);
    CHECK(!game.step().ko_line);
}

void testTraining() {
    Game game(true);
    CHECK(!game.flow.view().holds_pads);
    CHECK(game.until(MatchPhase::Open) == 61);
    CHECK(game.starts == 1);
    game.knockOut(1);
    CHECK(game.step().phase == MatchPhase::Open);
    game.steps(89);
    CHECK(game.revived == 0);
    game.step();
    CHECK(game.revived == 1);
    CHECK(game.placed == 0);
    game.steps(1000);
    CHECK(game.revived == 1);
    CHECK((game.phases == std::vector<MatchPhase>{MatchPhase::Settle, MatchPhase::Open}));
}

// Whatever still flies when a round is decided takes no HP until the next one is open, nor while the battle is left.
void testNothingHurtsBetweenRounds() {
    Game game;
    CHECK(!game.flow.view().holds_hp);
    game.until(MatchPhase::Open);
    const auto hurtsAgainAfter = [&game] {
        int frames = 0;
        for (; game.step().holds_hp && frames < 1000; ++frames) {
        }
        return frames;
    };
    game.knockOut(1);
    // K.O. 2 s, the winner's pose 3.2 s, ROUND 1.5 s, FIGHT! 0.8 s
    CHECK(hurtsAgainAfter() >= 450);
    CHECK(game.flow.view().phase == MatchPhase::Open);
    game.flow.cutShort();
    CHECK(game.flow.view().phase == MatchPhase::Leaving && game.flow.view().holds_hp);

    Game training(true);
    training.until(MatchPhase::Open);
    training.knockOut(0);
    for (int i = 0; i < 300; ++i) CHECK(!training.step().holds_hp);
}

// The match stands still while the fight's clock does.
void testStandstill() {
    Game game;
    game.until(MatchPhase::Round);
    MatchInput input = game.input;
    for (int i = 0; i < 1000; ++i) game.flow.advance(input);
    CHECK(game.flow.view().phase == MatchPhase::Round);
    CHECK(game.until(MatchPhase::Fight) == 90);
}

// Each value starts afresh when its scope says so, and a copy brings all of them back, also into a program that knows
// more of them than it did when the copy was made.
void testFightState() {
    struct Timer {
        std::uint32_t frames = 0;
        float share = 1.0f;
    };
    static auto& timers = tox2::fightValue<std::array<Timer, 2>>();
    static std::atomic<int> score{3};
    static auto& learned = tox2::battleValue<int>(7);
    static int of_the_game = 11;
    static const bool tracked = tox2::trackFightValue(score, tox2::FightScope::Fight) &&
                                tox2::trackFightValue(of_the_game, tox2::FightScope::Kept);
    CHECK(tracked);
    const auto play = [](std::uint32_t frames, int points, int fact, int kept) {
        timers[1] = {.frames = frames, .share = 0.5f};
        score = points;
        learned = fact;
        of_the_game = kept;
    };
    const auto holds = [](std::uint32_t frames, int points, int fact, int kept) {
        return timers[1].frames == frames && timers[1].share == (frames == 0 ? 1.0f : 0.5f) && score == points &&
               learned == fact && of_the_game == kept;
    };
    CHECK(holds(0, 3, 7, 11));
    const std::uint64_t start = tox2::hashFightValues();
    play(9, 4, 8, 12);
    CHECK(tox2::hashFightValues() != start);
    tox2::resetFightValues();
    CHECK(holds(0, 3, 8, 12));
    play(9, 4, 8, 12);
    tox2::resetBattleValues();
    CHECK(holds(0, 3, 7, 12));
    CHECK(tox2::hashFightValues() == start);  // kept values are not part of it

    play(20, 5, 9, 13);
    std::vector<std::byte> copy;
    tox2::saveFightValues(copy);
    const std::uint64_t saved = tox2::hashFightValues();
    static auto& late = tox2::fightValue<int>(2);
    play(21, 6, 10, 14);
    late = 5;
    tox2::loadFightValues(copy);
    CHECK(holds(20, 5, 9, 13));
    CHECK(late == 2);
    late = 5;
    tox2::saveFightValues(copy);
    tox2::resetBattleValues();
    CHECK(late == 2 && tox2::hashFightValues() != saved);
    tox2::loadFightValues(copy);
    CHECK(holds(20, 5, 9, 13) && late == 5);
}

// Counts the loader steps of one update, each `per_step` long, while `files` come one after the other, each after
// `steps_each` steps. `stuck` more never come.
std::uint32_t stepsOfUpdate(FileWait& wait, FileWait::Clock::time_point& now, std::size_t files, int steps_each,
                            std::size_t stuck = 0, FileWait::Clock::duration per_step = 1ms) {
    std::uint32_t steps = 1;
    int left = steps_each;
    while (wait.another(files + stuck, now, 100ms)) {
        ++steps;
        now += per_step;
        if (files > 0 && --left == 0) {
            --files;
            left = steps_each;
        }
    }
    return steps;
}

void testFileWait() {
    FileWait wait;
    FileWait::Clock::time_point now{};
    // Most updates need no file: one step, no wait.
    CHECK(stepsOfUpdate(wait, now, 0, 1) == 1);
    CHECK(wait.steps() == 1 && wait.files() == 0 && wait.waited() == 0ms && !wait.gaveUp());

    // Goes on until the last file is there, however long all of them take together.
    CHECK(stepsOfUpdate(wait, now, 3, 60) == 181);
    CHECK(wait.steps() == 181 && wait.files() == 3 && wait.waited() == 180ms && !wait.gaveUp());

    // A file that never comes costs the patience once.
    CHECK(stepsOfUpdate(wait, now, 2, 5, 1) == 111);
    CHECK(wait.gaveUp() && wait.files() == 2 && wait.waited() == 110ms);
    CHECK(stepsOfUpdate(wait, now, 0, 1, 1) == 1);
    CHECK(!wait.gaveUp() && wait.files() == 0);

    // The files that are asked for after it are waited for again.
    CHECK(stepsOfUpdate(wait, now, 2, 5, 1) == 11);
    CHECK(!wait.gaveUp() && wait.files() == 2 && wait.waited() == 10ms);

    // When it does come later, nothing is ignored any more.
    CHECK(stepsOfUpdate(wait, now, 0, 1) == 1);
    CHECK(stepsOfUpdate(wait, now, 1, 7) == 8);
    CHECK(!wait.gaveUp() && wait.files() == 1);
}

void testArenaRoles() {
    using tox2::ArenaRole;
    constexpr std::uint32_t kFighter = 0x010548c0;
    constexpr std::uint32_t kTeepo = 0x01054ca0;
    const auto roles = [](std::initializer_list<std::uint32_t> classes) {
        std::array<std::uint32_t, tox2::kArenaSlots> table{};
        std::copy(classes.begin(), classes.end(), table.begin());
        const auto all = tox2::arenaRoles(table);
        return std::vector<ArenaRole>(all.begin(), all.begin() + 5);
    };
    constexpr ArenaRole kNobody = ArenaRole::Nobody;
    constexpr ArenaRole kPlayer = ArenaRole::Player;
    constexpr ArenaRole kEnemy = ArenaRole::Enemy;
    constexpr ArenaRole kDoll = ArenaRole::Doll;
    CHECK(roles({}) == std::vector({kNobody, kNobody, kNobody, kNobody, kNobody}));
    CHECK(roles({kFighter, kFighter, kFighter}) == std::vector({kPlayer, kPlayer, kEnemy, kNobody, kNobody}));
    // Elize as player 2, then as player 1.
    CHECK(roles({kFighter, kFighter, kTeepo, kFighter}) == std::vector({kPlayer, kPlayer, kDoll, kEnemy, kNobody}));
    CHECK(roles({kFighter, kTeepo, kFighter, kFighter}) == std::vector({kPlayer, kDoll, kPlayer, kEnemy, kNobody}));
    // An empty slot in between changes nothing.
    CHECK(roles({kFighter, kFighter, 0, kFighter}) == std::vector({kPlayer, kPlayer, kNobody, kEnemy, kNobody}));
}

}  // namespace

int main() {
    testArenaRoles();
    testFightState();
    testFileWait();
    testRound();
    testSetAndRematch();
    testPoses();
    testNoRematch();
    testForfeit();
    testCutShort();
    testStandUpLimit();
    testIntroLine();
    testKoLine();
    testTraining();
    testNothingHurtsBetweenRounds();
    testStandstill();
    std::printf("match flow tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
