// Tests of the frame meter's counting (core/frame_meter.h).

#include <array>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>

#include "core/frame_meter.h"
#include "core/versus_rules.h"

using namespace tox2;

namespace {

int g_passed = 0;
int g_failed = 0;

void check(bool ok, const char* what, int line) {
    if (ok) {
        ++g_passed;
    } else {
        ++g_failed;
        std::printf("FAILED line %d: %s\n", line, what);
    }
}
#define CHECK(condition) check((condition), #condition, __LINE__)

constexpr std::uint32_t kStand = 3u, kGuard = 0xau, kStepping = 0xfu, kSlash = 0x4d5u, kThrust = 0x4d9u;

// Two fighters whose actions run on by themselves, one frame at a time.
struct Fight {
    FrameMeter meter;
    std::array<FighterFrame, 2> now{FighterFrame{.action = kStand, .action_frame = 100},
                                    FighterFrame{.action = kStand, .action_frame = 100}};

    void act(int player, std::uint32_t action, std::uint32_t attack = 0) {
        now[player] = {.action = action, .action_frame = 0, .attack = attack};
    }
    void act(int player, ActorAction action, std::uint32_t attack = 0) {
        act(player, static_cast<std::uint32_t>(action), attack);
    }
    void frames(int count, float speed = 1.0f) {
        for (int i = 0; i < count; ++i) {
            meter.frame(now, speed);
            for (FighterFrame& fighter : now) ++fighter.action_frame;
        }
    }
    // One frame of the attack's first action, then the attack: `before` frames, `active` that can hit, `after`.
    void attack(int player, std::uint32_t attack, int before, int active, int after) {
        act(player, ActorAction::AttackStart, attack);
        frames(1);
        act(player, ActorAction::Attack, attack);
        frames(before);
        now[player].hits = true;
        frames(active);
        now[player].hits = false;
        frames(after);
    }
};

// The row as letters: what each cell since the last start from the left shows.
std::string row(const FrameMeter& meter, int player) {
    std::string text;
    for (int i = 0; i < meter.count(); ++i) {
        constexpr std::string_view kLetters = ".SARHD";
        text += kLetters[static_cast<std::size_t>(meter.cell(player, i).state)];
    }
    return text;
}
std::string many(char letter, int count) { return std::string(static_cast<std::size_t>(count), letter); }

void testMiss() {
    Fight fight;
    fight.frames(200);
    CHECK(fight.meter.count() == 0);
    CHECK(fight.meter.numbers(0) == FrameNumbers{});
    fight.attack(0, kSlash, 12, 6, 33);
    CHECK(!fight.meter.numbers(0).over);
    fight.act(0, kStand);
    fight.frames(1);
    const FrameNumbers miss{.attack = kSlash, .first_active = 14, .lands = 0, .active = 6, .total = 52, .over = true};
    CHECK(fight.meter.numbers(0) == miss);
    CHECK(fight.meter.numbers(1) == FrameNumbers{});
    CHECK(row(fight.meter, 0) == many('S', 13) + many('A', 6) + many('R', 33));
    CHECK(row(fight.meter, 1) == many('.', 52));
    CHECK(!fight.meter.advantage(0) && !fight.meter.advantage(1));
    // What happened stays while nothing goes on.
    fight.frames(500);
    CHECK(fight.meter.count() == 52);
    CHECK(fight.meter.numbers(0) == miss);
}

// Player 1 hits in the attack's 16th frame. Player 2 goes into the reaction a frame later; two frames after that the
// game runs at 40 % for four frames. Taken from Ludger's first slash, 55 frames on the screen and 52 when it misses.
void hitOnce(Fight& fight, int stun) {
    fight.act(0, ActorAction::AttackStart, kSlash);
    fight.frames(1);
    fight.act(0, ActorAction::Attack, kSlash);
    fight.frames(12);
    fight.now[0].hits = true;
    fight.frames(3);
    fight.act(1, ActorAction::HitStun);
    ++fight.now[1].action_frame;
    fight.frames(2);
    fight.frames(4, 0.4f);
    fight.now[0].hits = false;
    fight.frames(33);
    fight.act(0, kStand);
    fight.frames(stun - 36);
    fight.act(1, kStand);
    fight.frames(1);
}

void testHit() {
    Fight fight;
    hitOnce(fight, 41);
    // Measured in the game's own time the same attack is as long as when it misses.
    const FrameNumbers hit{.attack = kSlash, .first_active = 14, .lands = 16, .active = 6, .total = 52, .over = true};
    CHECK(fight.meter.numbers(0) == hit);
    CHECK(row(fight.meter, 0) == many('S', 13) + many('A', 6) + many('R', 33) + many('.', 5));
    CHECK(row(fight.meter, 1) == many('.', 16) + many('H', 41));
    CHECK(fight.meter.advantage(0) == 5 && fight.meter.advantage(1) == -5);

    // A pause of up to kPause frames is part of the picture.
    fight.frames(9);
    fight.attack(1, kThrust, 4, 1, 4);
    CHECK(fight.meter.count() == 57 + 10 + 10);
    CHECK(row(fight.meter, 1).substr(57) == many('.', 10) + "SSSSSARRRR");
    CHECK(fight.meter.advantage(0) == 5);  // of the last contact
    // After a longer one it starts from the left.
    fight.act(1, kStand);
    fight.frames(FrameMeter::kPause + 1);
    CHECK(fight.meter.count() == 77);
    fight.attack(1, kThrust, 4, 1, 4);
    CHECK(row(fight.meter, 1) == "SSSSSARRRR" && row(fight.meter, 0) == many('.', 10));
}

void testPunished() {
    Fight fight;
    fight.act(1, kGuard);
    fight.frames(30);
    fight.act(0, ActorAction::AttackStart, kSlash);
    fight.frames(1);
    fight.act(0, ActorAction::Attack, kSlash);
    fight.now[0].hits = true;
    fight.frames(1);
    fight.now[0].hits = false;
    fight.act(1, ActorAction::BlockingHit);
    fight.frames(10);
    fight.act(1, kGuard);
    fight.frames(12);
    fight.act(0, kStand);
    CHECK(!fight.meter.advantage(0));
    fight.frames(1);
    CHECK(fight.meter.advantage(0) == -12 && fight.meter.advantage(1) == 12);
    CHECK(fight.meter.numbers(0).lands == 2 && fight.meter.numbers(0).first_active == 2);
    CHECK(row(fight.meter, 1) == ".." + many('H', 10) + many('.', 12));
}

void testString() {
    Fight fight;
    // Three attacks, the first and the third the same, each cutting the one before short; the second hits twice.
    fight.attack(0, kSlash, 12, 3, 5);
    fight.attack(0, kThrust, 9, 2, 6);
    fight.now[0].hits = true;
    fight.frames(2);
    fight.now[0].hits = false;
    fight.frames(1);
    const FrameNumbers second{.attack = kThrust, .first_active = 11, .lands = 0, .active = 4, .total = 21};
    CHECK(fight.meter.numbers(0) == second);
    // What had looked like recovery was the way to the second hit.
    CHECK(row(fight.meter, 0) == many('S', 13) + "AAA" + many('R', 5) + many('S', 10) + "AA" + many('S', 6) + "AAR");
    fight.attack(0, kSlash, 12, 3, 5);
    fight.attack(0, kSlash, 4, 1, 1);
    CHECK(fight.meter.numbers(0).total == 7 && fight.meter.numbers(0).first_active == 6);

    // The same action from its start again counts as well.
    fight.act(0, ActorAction::Attack, kSlash);
    fight.frames(3);
    CHECK(fight.meter.numbers(0).total == 3 && fight.meter.numbers(0).first_active == 0);
}

void testNoAdvantageInAString() {
    Fight fight;
    fight.act(0, ActorAction::AttackStart, kSlash);
    fight.frames(1);
    fight.act(0, ActorAction::Attack, kSlash);
    fight.frames(5);
    fight.act(1, ActorAction::HitStun);
    fight.frames(8);
    fight.act(0, ActorAction::AttackStart, kThrust);
    fight.frames(1);
    fight.act(0, ActorAction::Attack, kThrust);
    fight.frames(12);
    fight.act(1, kStand);
    fight.frames(5);
    fight.act(0, kStand);
    fight.frames(2);
    CHECK(!fight.meter.advantage(0));  // the second one missed
    CHECK(fight.meter.numbers(0).attack == kThrust && fight.meter.numbers(0).lands == 0);
}

void testKnockdown() {
    Fight fight;
    fight.act(0, ActorAction::AttackStart, kSlash);
    fight.frames(1);
    fight.act(0, ActorAction::Attack, kSlash);
    fight.frames(9);
    fight.act(1, ActorAction::LaunchReaction);
    fight.frames(1);
    fight.act(1, ActorAction::Launched);
    fight.frames(14);
    fight.act(0, kStand);  // the attacker can act again here, 25 frames after the start
    fight.frames(10);
    fight.act(1, ActorAction::LyingDown);
    fight.frames(30);
    fight.act(1, ActorAction::GettingUp);
    fight.frames(20);
    fight.act(1, ActorAction::GettingUpLate);
    fight.frames(15);
    CHECK(!fight.meter.advantage(0));
    fight.act(1, kStand);
    fight.frames(1);
    // Falling, lying and getting up are no new hits.
    CHECK(fight.meter.advantage(0) == 75);
    CHECK(fight.meter.numbers(0).lands == 10);

    // A hit on the ground is.
    fight.act(1, ActorAction::LyingDown);
    fight.frames(10);
    fight.now[1].action_frame = 0;
    fight.frames(5);
    fight.act(1, kStand);
    fight.frames(1);
    CHECK(fight.meter.advantage(0) == 5);
}

void testAirRecovery() {
    Fight fight;
    fight.act(0, ActorAction::AttackStart, kSlash);
    fight.frames(3);
    fight.act(1, ActorAction::Launched);
    fight.frames(10);
    fight.act(1, 0x1cu);
    fight.frames(8);
    fight.act(0, kStand);
    fight.frames(4);
    fight.act(1, kStand);
    fight.frames(1);
    // It is over when the fighter can act, not when it begins.
    CHECK(fight.meter.advantage(0) == 4);
    CHECK(row(fight.meter, 1) == "..." + many('H', 22));
}

void testShotsAndSteps() {
    Fight fight;
    // An arte whose shot flies on after it.
    fight.attack(0, kSlash, 5, 0, 10);
    CHECK(fight.meter.numbers(0).first_active == 0 && row(fight.meter, 0) == many('S', 16));
    fight.act(0, kStand);
    fight.act(1, kStepping);
    fight.now[0].shot = true;
    fight.now[1].untouchable = true;
    fight.frames(4);
    fight.now[0].shot = false;
    fight.now[1].untouchable = false;
    fight.frames(3);
    CHECK(row(fight.meter, 0) == many('S', 16) + many('.', 7) && row(fight.meter, 1) == many('.', 16) + many('D', 7));
    CHECK(fight.meter.cell(0, 19).shot && !fight.meter.cell(0, 20).shot && !fight.meter.cell(1, 19).shot);
    CHECK(fight.meter.cell(1, 19).untouchable && !fight.meter.cell(1, 20).untouchable);
    // The shot hits: nothing of the attacker's runs then.
    fight.act(1, ActorAction::HitStun);
    fight.frames(20);
    fight.act(1, kStand);
    fight.frames(1);
    CHECK(fight.meter.numbers(0).lands == 0 && fight.meter.advantage(0) == 20);
}

void testSlowFrames() {
    Fight fight;
    // Half speed for 20 frames: ten cells.
    fight.act(0, ActorAction::Attack, kSlash);
    fight.frames(5);
    fight.frames(20, 0.5f);
    fight.frames(5);
    CHECK(fight.meter.count() == 20 && fight.meter.numbers(0).total == 20);
    // What one hit leaves over does not lengthen the next attack.
    fight.frames(4, 0.4f);
    fight.attack(0, kThrust, 9, 2, 6);
    CHECK(fight.meter.numbers(0).total == 18);
    // An attack that starts while the game is slow still counts from its start.
    fight.act(0, ActorAction::AttackStart, kSlash);
    fight.frames(1, 0.4f);
    fight.act(0, ActorAction::Attack, kSlash);
    fight.frames(1, 0.4f);
    fight.frames(8);
    CHECK(fight.meter.numbers(0).attack == kSlash && fight.meter.numbers(0).total == 8);
    // Nothing counts while the game's time stands still.
    const int cells = fight.meter.count();
    fight.frames(30, 0.0f);
    CHECK(fight.meter.count() == cells && fight.meter.numbers(0).total == 8);
}

void testAroundTheEnd() {
    Fight fight;
    for (int i = 0; i < 40; ++i) fight.attack(0, kSlash, 3, 2, 4);
    CHECK(fight.meter.count() == 400);
    // The last two rounds are there, the oldest first.
    std::string rounds;
    for (int i = 400 - 2 * FrameMeter::kCells; i < 400; ++i) {
        rounds += fight.meter.cell(0, i).state == FrameState::Active ? 'A' : '-';
    }
    CHECK(rounds.substr(0, 20) == "----AA--------AA----" && rounds.substr(220) == rounds.substr(0, 20));
}

void testBothHit() {
    Fight fight;
    fight.act(0, ActorAction::AttackStart, kSlash);
    fight.act(1, ActorAction::AttackStart, kThrust);
    fight.frames(10);
    fight.act(0, ActorAction::HitStun);
    fight.act(1, ActorAction::HitStun);
    fight.frames(12);
    fight.act(0, kStand);
    fight.frames(6);
    fight.act(1, kStand);
    fight.frames(1);
    CHECK(fight.meter.advantage(0) == 6 && fight.meter.advantage(1) == -6);
    CHECK(fight.meter.numbers(0).lands == 10 && fight.meter.numbers(1).lands == 10);
    CHECK(fight.meter.numbers(0).over && fight.meter.numbers(0).total == 10);
}

}  // namespace

int main() {
    testMiss();
    testHit();
    testPunished();
    testString();
    testNoAdvantageInAString();
    testKnockdown();
    testAirRecovery();
    testShotsAndSteps();
    testSlowFrames();
    testAroundTheEnd();
    testBothHit();
    std::printf("frame meter tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
