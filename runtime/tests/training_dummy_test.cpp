// Tests of the training dummy (core/training_dummy.h) and of the training displays (core/training_displays.h).

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "core/training_displays.h"
#include "core/training_dummy.h"
#include "core/versus_rules.h"
#include "input/pad_buttons.h"

using namespace tox2;
using net::NetPad;
using Guard = DummyRules::Guard;
using Dodge = DummyRules::Dodge;
using Playback = DummyRules::Playback;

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

constexpr std::uint16_t kSquare = padButtonBit(PadButton::Square), kCross = padButtonBit(PadButton::Cross),
                        kCircle = padButtonBit(PadButton::Circle), kSelect = padButtonBit(PadButton::Select);
constexpr std::uint32_t kStand = 3u, kGuarding = 0xau, kBackstep = 0x10u, kAirRecovery = 0x1cu;
constexpr std::uint32_t number(ActorAction action) { return static_cast<std::uint32_t>(action); }
constexpr std::uint32_t kAttack = number(ActorAction::Attack), kHitStun = number(ActorAction::HitStun),
                        kBlocking = number(ActorAction::BlockingHit);

struct Dummy {
    TrainingDummy dummy;
    DummyRules rules;
    DummySight sight{.action = kStand, .opponent = kStand};

    NetPad frame() { return dummy.frame(rules, sight); }
    bool guards() { return (frame().buttons & kSquare) != 0; }
    // How many of `count` frames the dummy holds guard in.
    int guarded(int count) {
        int frames = 0;
        for (int i = 0; i < count; ++i) frames += guards();
        return frames;
    }
    void hit() {
        ++sight.hit;
        sight.action = kHitStun;
    }
    // Shows it moves: each pad for one frame, after one frame of nothing.
    void show(int slot, const std::vector<NetPad>& pads) {
        dummy.startRecording(slot);
        dummy.recordFrame({}, sight);
        for (const NetPad& pad : pads) dummy.recordFrame(pad, sight);
        dummy.stopRecording();
    }
    // The next frames' pads as letters: x Cross, o Circle, # guard, < > the stick, . nothing.
    std::string plays(int count) {
        std::string text;
        for (int i = 0; i < count; ++i) {
            const NetPad pad = frame();
            text += (pad.buttons & kCross) != 0    ? 'x'
                    : (pad.buttons & kCircle) != 0 ? 'o'
                    : (pad.buttons & kSquare) != 0 ? '#'
                    : pad.left_x < 0x40            ? '<'
                    : pad.left_x > 0xc0            ? '>'
                                                   : '.';
        }
        return text;
    }
};

void testStands() {
    Dummy test;
    bool idle = true;
    for (int i = 0; i < 1000; ++i) idle = idle && test.frame() == NetPad{};
    CHECK(idle);
}

void testGuard() {
    Dummy test;
    test.rules.guard = Guard::Always;
    CHECK(test.guarded(500) == 500);
    test.rules.guard = Guard::AfterHit;
    CHECK(test.guarded(500) == 0);
    test.hit();
    CHECK(test.guarded(200) == 90);
    // A blocked hit does not make it longer, another one that hurts does.
    test.hit();
    test.guarded(60);
    test.sight.action = kBlocking;
    CHECK(test.guarded(100) == 30);
    test.hit();
    test.guarded(60);
    test.hit();
    CHECK(test.guarded(200) == 90);
}

void testRandomGuard() {
    Dummy test;
    test.rules.guard = Guard::Random;
    int guarded = 0, open = 0, mixed = 0;
    for (int string = 0; string < 400; ++string) {
        CHECK(test.guarded(40) <= 30);
        CHECK(!test.guards());  // nothing to guard between two strings
        // Three attacks with a short way between them.
        int frames = 0;
        for (int i = 0; i < 3; ++i) {
            test.sight.opponent = kAttack;
            frames += test.guarded(20);
            test.sight.opponent = kStand;
            frames += test.guarded(5);
        }
        ++(frames == 75 ? guarded : frames == 0 ? open : mixed);
    }
    CHECK(mixed == 0);
    CHECK(guarded > 140 && open > 140);
}

void testJumpsAndAirTech() {
    Dummy test;
    test.rules.jumps = true;
    int up = 0;
    for (int i = 0; i < 900; ++i) {
        const NetPad pad = test.frame();
        if (pad.left_y == 0) {
            ++up;
            CHECK((pad.buttons & kSquare) != 0);
        }
    }
    CHECK(up == 10 * 12);
    test.hit();
    up = 0;
    for (int i = 0; i < 89; ++i) up += test.frame().left_y == 0;
    CHECK(up == 0);

    test.rules = {.air_tech = true};
    test.hit();
    test.sight.action = number(ActorAction::Launched);
    CHECK(test.guarded(40) == 0);
    test.sight.airborne = true;
    CHECK(test.guarded(200) == 100);  // tapped, two frames down and two up
    CHECK(test.guarded(400) == 60);   // it gives up six seconds after the hit
}

void testDodge() {
    Dummy test;
    test.rules = {.dodge = Dodge::AfterHit, .dodge_count = 2};
    test.sight.away_left = true;
    CHECK(test.guarded(100) == 0);
    test.hit();
    CHECK(test.guarded(20) == 0);
    test.sight.action = kStand;
    std::string flicks;
    for (int i = 0; i < 12; ++i) {
        const NetPad pad = test.frame();
        CHECK((pad.buttons & kSquare) != 0);
        flicks += pad.left_x == 0 ? '<' : '.';
    }
    CHECK(flicks.find("<<<...") != std::string::npos);
    // The first step back shows, then the second one is asked for.
    test.sight.action = kBackstep;
    CHECK(test.guarded(15) == 0);
    test.sight.action = 9u;
    CHECK(test.guarded(6) == 6);
    test.sight.action = kBackstep;
    CHECK(test.guarded(15) == 0);
    test.sight.action = 9u;
    CHECK(test.guarded(60) == 0);
    // Without a step it gives up.
    test.hit();
    test.guarded(10);
    test.sight.action = kStand;
    CHECK(test.guarded(100) == 48);

    test.rules.dodge = Dodge::AfterGuard;
    test.hit();
    test.guarded(5);
    test.sight.action = kStand;
    CHECK(test.guarded(20) == 0);
    test.sight.action = kBlocking;
    test.guarded(5);
    test.sight.action = kGuarding;
    test.sight.away_left = false;
    int right = 0;
    for (int i = 0; i < 12; ++i) right += test.frame().left_x == 0xff;
    CHECK(right == 6);
}

void testRecording() {
    Dummy test;
    CHECK(test.dummy.recorded(0) == 0 && !test.dummy.take());
    test.dummy.startRecording(1);
    CHECK((test.dummy.take() == DummyTake{.slot = 1, .frames = 0}));
    // The button that asked for it is still down, and that is not a move.
    CHECK(test.dummy.recordFrame({.buttons = kCross}, test.sight) == NetPad{});
    CHECK(test.dummy.recordFrame({.buttons = kCross}, test.sight) == NetPad{});
    CHECK(test.dummy.recordFrame({}, test.sight) == NetPad{});
    CHECK(test.dummy.recordFrame({.left_x = 0x90}, test.sight) == NetPad{});  // a stick at rest
    CHECK(test.dummy.take()->frames == 0);
    CHECK((test.dummy.recordFrame({.buttons = kCircle}, test.sight) == NetPad{.buttons = kCircle}));
    test.dummy.recordFrame({}, test.sight);
    CHECK((test.dummy.recordFrame({.buttons = kCross | kSelect}, test.sight) == NetPad{.buttons = kCross}));
    CHECK(test.dummy.take()->frames == 3);
    test.dummy.stopRecording();
    CHECK(!test.dummy.take() && test.dummy.recorded(1) == 3 && test.dummy.recorded(0) == 0);

    // Nothing done: the old one stays.
    test.dummy.startRecording(1);
    test.dummy.recordFrame({}, test.sight);
    test.dummy.stopRecording();
    CHECK(test.dummy.recorded(1) == 3);
    // No slot like that.
    test.dummy.startRecording(kDummySlots);
    test.dummy.startRecording(-1);
    CHECK(!test.dummy.take() && test.dummy.recorded(-1) == 0 && test.dummy.recorded(kDummySlots) == 0);

    // It ends by itself.
    test.dummy.startRecording(0);
    test.dummy.recordFrame({}, test.sight);
    for (int i = 0; i < TrainingDummy::kLongest; ++i) test.dummy.recordFrame({.buttons = kCross}, test.sight);
    CHECK(!test.dummy.take() && test.dummy.recorded(0) == TrainingDummy::kLongest);
    CHECK(test.dummy.recordFrame({.buttons = kCross}, test.sight) == NetPad{});
}

void testPlayback() {
    Dummy test;
    test.show(0, {{.buttons = kCross}, {}, {.left_x = 0x00}, {.buttons = kCircle}});
    CHECK(test.plays(8) == "........");
    test.rules.playback = Playback::Loop;
    CHECK(test.plays(10) == "x.<ox.<ox.");
    // A hit breaks it off; it begins again once the dummy can act.
    test.hit();
    CHECK(test.plays(5) == ".....");
    test.sight.action = kStand;
    CHECK(test.plays(4) == "x.<o");

    // As an answer: right in the first frame in which the dummy can act, and once.
    test.rules = {.guard = Guard::Always, .playback = Playback::AfterGuard};
    CHECK(test.plays(4) == "####");
    test.sight.action = kBlocking;
    CHECK(test.plays(4) == "####");
    // The guard comes down first: the game would not see a button that goes down meanwhile.
    test.sight.action = kGuarding;
    CHECK(test.plays(2) == "..");
    test.sight.action = kStand;
    CHECK(test.plays(6) == "x.<o##");
    // It does not wait for ever.
    test.sight.action = kBlocking;
    test.plays(3);
    test.sight.action = kGuarding;
    CHECK(test.plays(24) == "....................x.<o");
    test.hit();
    test.plays(3);
    test.sight.action = kStand;
    CHECK(test.plays(3) == "###");  // it was hit and did not guard

    test.rules = {.playback = Playback::AfterHit};
    test.sight.action = kStand;
    test.plays(3);
    test.hit();
    test.plays(3);
    test.sight.action = kStand;
    CHECK(test.plays(6) == "x.<o..");
    // Through the air: after the recovery.
    test.hit();
    test.sight.action = number(ActorAction::Launched);
    test.plays(3);
    test.sight.action = kAirRecovery;
    CHECK(test.plays(3) == "...");
    test.sight.action = kStand;
    CHECK(test.plays(6) == "x.<o..");

    test.rules.playback = Playback::GettingUp;
    test.hit();
    test.plays(3);
    test.sight.action = kStand;
    CHECK(test.plays(3) == "...");
    for (const ActorAction action : {ActorAction::Launched, ActorAction::LyingDown, ActorAction::GettingUp}) {
        test.sight.action = number(action);
        CHECK(test.plays(3) == "...");
    }
    test.sight.action = kStand;
    CHECK(test.plays(6) == "x.<o..");
}

void testMirrored() {
    Dummy test;
    test.sight.away_left = true;
    test.show(0, {{.left_x = 0x00}, {.left_x = 0xff, .right_x = 0x10}, {.left_x = 0x80, .left_y = 0x00}});
    test.rules.playback = Playback::Loop;
    CHECK(test.plays(3) == "<>.");
    test.sight.away_left = false;
    CHECK(test.plays(2) == "><");
    const NetPad up = test.frame();
    CHECK(up.left_x == 0x80 && up.left_y == 0x00);
    test.frame();
    CHECK(test.frame().right_x == 0xef);
    // Which way is asked once per playback: changing sides in the middle of a move is part of the move.
    test.sight.away_left = true;
    test.frame();
    CHECK(test.plays(3) == "<>.");
}

void testSlots() {
    Dummy test;
    test.rules = {.playback = Playback::Loop, .slot = 2};
    CHECK(test.plays(3) == "...");  // nothing in it
    test.rules.slot = kDummySlots;
    CHECK(test.plays(3) == "...");
    test.show(0, {{.buttons = kCross}});
    test.show(2, {{.buttons = kCircle}});
    const std::string played = test.plays(600);
    const auto first = std::ranges::count(played, 'x');
    CHECK(first > 220 && first < 380 && std::ranges::count(played, 'o') == 600 - first);
    test.rules.slot = 2;
    CHECK(test.plays(3) == "ooo");
    // A new fight keeps them.
    test.dummy.rest();
    CHECK(test.dummy.recorded(0) == 1 && test.dummy.recorded(1) == 0 && test.dummy.recorded(2) == 1);
}

void testPads() {
    restTrainingDummy();
    const DummySight sight{.action = kStand, .opponent = kStand};
    const auto pads = [&](NetPad held, int delay = 0, bool dummy = true) {
        return trainingPads(held, dummy, {.guard = Guard::Always}, sight, delay);
    };
    CHECK(pads({.buttons = kCross}).player.buttons == kCross && pads({}).dummy.buttons == kSquare);
    CHECK(pads({}, 0, false).dummy == NetPad{});
    // Four frames later.
    for (int i = 0; i < 10; ++i) pads({});
    std::string seen;
    for (int i = 0; i < 10; ++i) {
        seen += pads({.buttons = i == 2 ? kCross : std::uint16_t{0}}, 4).player.buttons == kCross ? 'x' : '.';
    }
    CHECK(seen == "......x...");

    // While the player shows the dummy its moves, their own fighter waits.
    recordDummy(0);
    CHECK(dummyTake().has_value());
    pads({});
    const TrainingPads both = pads({.buttons = kCircle});
    CHECK(both.player == NetPad{} && both.dummy.buttons == kCircle);
    CHECK(pads({}).dummy == NetPad{});
    // Select ends it and is no press for the game before it is up again.
    CHECK(pads({.buttons = kSelect}).player == NetPad{});
    CHECK(!dummyTake() && dummyRecorded(0) == 2);
    CHECK(pads({.buttons = kSelect | kCross}).player.buttons == kCross);
    pads({});
    CHECK(pads({.buttons = kSelect}).player.buttons == kSelect);
    // Another opponent ends it too.
    recordDummy(1);
    pads({}, 0, false);
    CHECK(!dummyTake() && dummyRecorded(1) == 0);
    recordDummy(1);
    stopDummyRecording();
    CHECK(!dummyTake());
    // R1 opens a panel of the game. With L1 it is no menu, and some fighters have it as a button of their own.
    constexpr std::uint16_t kL1 = padButtonBit(PadButton::L1), kR1 = padButtonBit(PadButton::R1);
    for (const bool own : {false, true}) {
        const auto shown = [&](std::uint16_t buttons) {
            DummySight dummy = sight;
            dummy.own_r1 = own;
            recordDummy(1);
            trainingPads({}, true, {}, dummy, 0);
            const NetPad moved = trainingPads({.buttons = buttons}, true, {}, dummy, 0).dummy;
            stopDummyRecording();
            return moved.buttons;
        };
        CHECK(shown(kR1 | kCross) == (own ? kR1 | kCross : kCross) && shown(kL1 | kR1) == (kL1 | kR1));
    }
    restTrainingDummy();
    CHECK(dummyRecorded(0) == 2);
}

void testCombo() {
    ComboCounter counter;
    const auto frame = [&](int hits, int lost) { counter.frame(hits, lost, 2000); };
    CHECK(counter.data() == AttackData{});
    frame(0, 0);
    frame(1, 100);
    frame(1, 0);
    frame(3, 240);  // two at once
    CHECK((counter.data() == AttackData{.last = 240, .damage = 340, .percent = 17, .hits = 3, .best_damage = 340}));
    // What was done stays until the next combo.
    frame(0, 0);
    CHECK(counter.data().damage == 340);
    // A blocked hit is no combo.
    frame(0, 5);
    CHECK((counter.data() == AttackData{.last = 5, .damage = 340, .percent = 17, .hits = 3, .best_damage = 340}));
    frame(1, 90);
    CHECK((counter.data() == AttackData{.last = 90, .damage = 90, .percent = 5, .hits = 1, .best_damage = 340}));
    // Over and begun again within one frame.
    frame(4, 410);
    frame(1, 70);
    CHECK((counter.data() == AttackData{.last = 70, .damage = 70, .percent = 4, .hits = 1, .best_damage = 500}));
    // Nobody's HP known yet.
    counter = {};
    counter.frame(1, 10, 0);
    CHECK(counter.data().percent == 0);
}

void testInputs() {
    InputHistory history;
    CHECK(history.size() == 0);
    for (int i = 0; i < 5; ++i) history.frame({});
    CHECK(history.size() == 1 && (history.entry(0) == InputEntry{.frames = 5}));
    history.frame({.buttons = kCross});
    history.frame({.buttons = kCross});
    history.frame({.buttons = kCross, .left_x = 0xff});
    CHECK(history.size() == 3 && history.entry(0).left == 6 && history.entry(0).buttons == kCross);
    CHECK(history.entry(1).left == 5 && history.entry(1).frames == 2 && history.entry(2).frames == 5);

    // The eight ways, a little off their axis too.
    const auto way = [](std::uint8_t x, std::uint8_t y) {
        InputHistory one;
        one.frame({.left_x = x, .left_y = y, .right_x = x, .right_y = y});
        CHECK(one.entry(0).left == one.entry(0).right);
        return static_cast<int>(one.entry(0).left);
    };
    CHECK(way(0x80, 0x00) == 8 && way(0xff, 0x80) == 6 && way(0x80, 0xff) == 2 && way(0x00, 0x80) == 4);
    CHECK(way(0x00, 0x00) == 7 && way(0xff, 0x00) == 9 && way(0x00, 0xff) == 1 && way(0xff, 0xff) == 3);
    CHECK(way(0xa0, 0x00) == 8 && way(0xff, 0x60) == 6 && way(0xe0, 0x30) == 9);
    CHECK(way(0x90, 0x78) == 5 && way(0x80, 0x50) == 5);

    // Only the newest stay, and a long hold does not count for ever.
    for (int i = 0; i < 100; ++i) history.frame({.buttons = static_cast<std::uint16_t>(i + 1)});
    CHECK(history.size() == InputHistory::kEntries);
    CHECK(history.entry(0).buttons == 100 && history.entry(InputHistory::kEntries - 1).buttons == 87);
    for (int i = 0; i < 5000; ++i) history.frame({});
    CHECK(history.entry(0).frames == 999 && history.entry(1).buttons == 100);
}

}  // namespace

int main() {
    testStands();
    testGuard();
    testRandomGuard();
    testJumpsAndAirTech();
    testDodge();
    testRecording();
    testPlayback();
    testMirrored();
    testSlots();
    testPads();
    testCombo();
    testInputs();
    std::printf("training dummy tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
