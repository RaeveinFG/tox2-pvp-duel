// Artes by a motion and a button (core/arte_commands.h).

#include "core/arte_commands.h"

#include <cstdio>
#include <deque>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "core/versus_rules.h"
#include "input/pad_buttons.h"

namespace {

using tox2::ArteCommands;
using tox2::CommandPad;
using tox2::PadButton;
using tox2::net::NetPad;

int g_passed = 0;
int g_failed = 0;

#define CHECK(condition)                                                \
    do {                                                                \
        if (condition) {                                                \
            ++g_passed;                                                 \
        } else {                                                        \
            ++g_failed;                                                 \
            std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
        }                                                               \
    } while (false)

// The stick at a digit of a number pad, for a fighter whose opponent is on the right.
NetPad stick(char digit, bool right = true) {
    constexpr int kFar = 120, kSlanted = 85;
    const int value = digit - '0';
    const int column = (value - 1) % 3 - 1, row = (value - 1) / 3 - 1;
    const int far = column != 0 && row != 0 ? kSlanted : kFar;
    NetPad pad;
    pad.left_x = static_cast<std::uint8_t>(0x80 + column * far * (right ? 1 : -1));
    pad.left_y = static_cast<std::uint8_t>(0x80 - row * far);
    return pad;
}

// Plays the digits, `each` frames long, and then presses the button in the middle of the stick's last direction.
// Returns what the game gets in that frame.
NetPad play(CommandPad& reader, std::string_view digits, PadButton button, const ArteCommands& commands, int each = 3,
            bool right = true) {
    reader.frame({}, right, commands);
    for (const char digit : digits) {
        for (int i = 0; i < each; ++i) reader.frame(stick(digit, right), right, commands);
    }
    NetPad pad = stick(digits.back(), right);
    pad.buttons = tox2::padButtonBit(button);
    return reader.frame(pad, right, commands);
}

ArteCommands on(std::size_t place, std::string_view text) {
    ArteCommands commands;
    commands[place] = tox2::commandFromText(text);
    return commands;
}

void testText() {
    CHECK(tox2::commandFromText("236a") == (tox2::ArteCommand{3, tox2::CommandButton::Arte}));
    CHECK(tox2::commandFromText("22n") == (tox2::ArteCommand{0, tox2::CommandButton::Attack}));
    CHECK(tox2::commandText({3, tox2::CommandButton::Arte}) == "236a");
    for (const std::string_view text : {"236a", "46n", "22g"})
        CHECK(tox2::commandText(*tox2::commandFromText(text)) == text);
    CHECK(!tox2::commandFromText("236"));
    CHECK(!tox2::commandFromText("a"));
    CHECK(!tox2::commandFromText(""));
    CHECK(!tox2::commandFromText("999a"));
    CHECK(tox2::motionDigits(tox2::kArteMotions).empty());
}

// Every motion starts its arte, looking either way, and the arte's own buttons come out for kPressed frames.
void testEveryMotion() {
    for (std::size_t motion = 0; motion < tox2::kArteMotions; ++motion) {
        for (const bool right : {true, false}) {
            for (std::size_t place = 0; place < tox2::kArtePlaces; ++place) {
                ArteCommands commands;
                commands[place] = {static_cast<std::uint8_t>(motion), tox2::CommandButton::Attack};
                std::string_view digits = tox2::motionDigits(motion);
                CommandPad reader;
                const NetPad wanted = tox2::motionPad(place, right);
                if (motion == 0) digits = "252";  // the stick is let go in between
                CHECK(play(reader, digits, PadButton::Circle, commands, 3, right) == wanted);
                NetPad held = stick(digits.back(), right);
                held.buttons = tox2::padButtonBit(PadButton::Circle);
                for (int i = 1; i < CommandPad::kPressed; ++i) CHECK(reader.frame(held, right, commands) == wanted);
                // The button that ended the motion does nothing more, until it is pressed again.
                CHECK(reader.frame(held, right, commands).buttons == 0);
                CHECK(reader.frame({}, right, commands) == NetPad{});
                NetPad alone;
                alone.buttons = held.buttons;
                CHECK(reader.frame(alone, right, commands) == alone);
            }
        }
    }
}

void testNothingElseChanges() {
    CommandPad reader;
    const ArteCommands commands = on(3, "236n");
    // Without a motion, with the wrong button, or with one that is not on any arte, the pad goes through.
    CHECK(play(reader, "6", PadButton::Circle, commands).buttons == tox2::padButtonBit(PadButton::Circle));
    CHECK(play(reader, "236", PadButton::Cross, commands).buttons == tox2::padButtonBit(PadButton::Cross));
    CommandPad other;  // what lies between is ignored, so the motion before would still count
    CHECK(play(other, "214", PadButton::Circle, commands).buttons == tox2::padButtonBit(PadButton::Circle));
    CHECK(play(reader, "236", PadButton::Circle, {}).buttons == tox2::padButtonBit(PadButton::Circle));
    // Too slow.
    CHECK(play(reader, "236", PadButton::Circle, commands, 14).buttons == tox2::padButtonBit(PadButton::Circle));
    // Held down once without letting go is not twice.
    CHECK(play(reader, "52", PadButton::Circle, on(0, "22n")).buttons == tox2::padButtonBit(PadButton::Circle));
    // L1 belongs to the arte's own buttons.
    CommandPad fresh;
    for (const char digit : std::string_view("236")) fresh.frame(stick(digit), true, commands);
    NetPad with_l1 = stick('6');
    with_l1.buttons = tox2::padButtonBit(PadButton::Circle) | tox2::padButtonBit(PadButton::L1);
    CHECK(fresh.frame(with_l1, true, commands) == with_l1);
}

void testSkippedDiagonal() {
    CommandPad reader;
    CHECK(play(reader, "26", PadButton::Circle, on(5, "236n")) == tox2::motionPad(5, true));
}

// Every arte has one motion and one button. Another button does what it always does, and the arte button nothing.
void testButtons() {
    const auto buttonOf = [](char letter) {
        return tox2::padButtonBit(letter == 'n'   ? PadButton::Circle
                                  : letter == 'g' ? PadButton::Square
                                                  : PadButton::Cross);
    };
    // What the game gets for the button after the motion, on `place` 6.
    const auto ends = [&](std::string_view stick_way, std::string_view command, char letter, std::uint32_t ready) {
        CommandPad reader;
        const ArteCommands commands = on(6, command);
        for (const char digit : stick_way) {
            for (int i = 0; i < 3; ++i) reader.frame(stick(digit), stick(digit), true, commands, true, ready);
        }
        NetPad pad = stick(stick_way.back());
        pad.buttons = buttonOf(letter);
        return reader.frame(pad, pad, true, commands, true, ready);
    };
    constexpr std::uint32_t kAll = tox2::kEveryArtePlace;
    for (const std::string_view digits : {"236", "214", "28", "46", "646", "623", "421", "412364", "632146"}) {
        for (const char own : std::string_view("ang")) {
            const std::string command = std::string(digits) + own;
            for (const char pressed : std::string_view("ang")) {
                NetPad plain = stick(digits.back());
                plain.buttons = pressed == 'a' ? 0 : buttonOf(pressed);
                CHECK(ends(digits, command, pressed, kAll) == (own == pressed ? tox2::motionPad(6, true) : plain));
                // An arte that cannot start is no arte: the attack is an attack.
                CHECK(ends(digits, command, pressed, kAll & ~(1u << 6)) == plain);
            }
        }
    }
    // Two artes with the same motion.
    ArteCommands commands = on(3, "236a");
    commands[4] = tox2::commandFromText("236n");
    commands[5] = tox2::commandFromText("236g");
    for (const auto& [letter, place] : {std::pair{'a', 3}, std::pair{'n', 4}, std::pair{'g', 5}}) {
        CommandPad reader;
        for (const char digit : std::string_view("236")) reader.frame(stick(digit), stick(digit), true, commands, true);
        NetPad pad = stick('6');
        pad.buttons = buttonOf(letter);
        CHECK(reader.frame(pad, pad, true, commands, true) == tox2::motionPad(static_cast<std::size_t>(place), true));
    }
}

// The twelve artes she has here, and the eight more that she gets.
constexpr std::array<std::string_view, 20> kArtes{
        "46n",     "236n",    "236g",    "214n", "214a",     "28n",  "28a",      "623n",    "421n",    "646n",
        "412364a", "632146a", "412364n", "421a", "2363214a", "623a", "2141236a", "236236a", "236236g", "22g"};

ArteCommands allOfThem() {
    ArteCommands commands;
    for (std::size_t place = 0; place < kArtes.size(); ++place) commands[place] = tox2::commandFromText(kArtes[place]);
    return commands;
}

// What comes of the slips a player can make. The cases and their results were worked out on 2026-12-25.
void testFreshMotions() {
    const ArteCommands commands = allOfThem();
    // Each step is a direction, the button pressed with it, if any, and how many frames it is held (3 when left out).
    // Gives the arte of the last press, empty for none.
    const auto comes = [&](std::string_view steps, bool right = true) {
        CommandPad reader;
        for (int i = 0; i < 3; ++i) reader.frame({}, {}, right, commands, true);  // she stands
        std::string_view arte;
        std::size_t at = 0;
        while (at < steps.size()) {
            const char direction = steps[at++];
            char button = 0;
            if (at < steps.size() && std::string_view("ang").contains(steps[at])) button = steps[at++];
            int frames = 0;
            while (at < steps.size() && steps[at] != ' ') frames = frames * 10 + (steps[at++] - '0');
            ++at;
            for (int frame = 0; frame < (frames == 0 ? 3 : frames); ++frame) {
                NetPad pad = stick(direction, right);
                if (button == 'a') pad.buttons = tox2::padButtonBit(PadButton::Cross);
                if (button == 'n') pad.buttons = tox2::padButtonBit(PadButton::Circle);
                if (button == 'g') pad.buttons = tox2::padButtonBit(PadButton::Square);
                const NetPad given = reader.frame(pad, pad, right, commands, true);
                if (button == 0 || frame > 0) continue;
                arte = {};
                for (std::size_t place = 0; place < kArtes.size(); ++place)
                    if (given == tox2::motionPad(place, right)) arte = kArtes[place];
            }
        }
        return arte;
    };
    struct Case {
        std::string_view steps, arte;
    };
    for (const auto& [steps, arte] : {
                 Case{"620 2 3 6n", "236n"},  // walks up, then the motion
                 Case{"420 2 1 4n", "214n"},  // walks back
                 Case{"420 6n", ""},          // walks back and attacks to the front
                 Case{"620 4 6n", "46n"},     // walks up, back, forward
                 Case{"2n6 52 8n", ""},       // low attack, up attack
                 Case{"2n6 6n", ""},          // low attack, side attack
                 Case{"2n8 3 6n", "236n"},    // low attack, and out of it the motion, down still held
                 Case{"2n6 4n", ""},          // low attack, back attack
                 Case{"4n6 6n", ""},          // one side, then the other
                 Case{"2 3 6n4 2 3 6a", ""},  // the first motion is no part of the second
                 Case{"2 3 6n4 2 3 6g", "236g"},
                 Case{"620 4g", ""},  // steps on the guard button
                 Case{"420 6g", ""},
                 Case{"2 3 630 6n", ""},      // too slow
                 Case{"6 3 2 1 4a", "214a"},  // a half circle without its last direction
                 Case{"3 2 1 4 6a", "214a"},  // and without its first
                 Case{"4 1 2 3 6 4n", "412364n"},
                 Case{"430 1 2 3 6 4n", "412364n"},     // out of the run back
                 Case{"2 9n", ""},                      // up has to be hit
                 Case{"8n6 54 8n6 54 2 3 6n", "236n"},  // up attack, up attack, and the motion in the air
                 Case{"6 4 6n", "646n"},
                 Case{"620 52 6 4 6n", "646n"},  // after a walk with a fresh tap
                 Case{"6 2 3n", "623n"},
                 Case{"6 2 3 6n", "623n"},      // going on to the side is fine too
                 Case{"4 6n4 54 4 6n", "46n"},  // the same motion twice, and not all three directions
                 Case{"4 6n8 4 6n", "46n"},
                 Case{"630 3 2 1 4 6a", "632146a"},  // the half circles work out of a run
                 Case{"430 1 2 3 6 4a", "412364a"},
                 Case{"2 3 6n6 3 2 1 4 6a", "632146a"},  // and out of an arte whose last direction is still down
                 Case{"2 1 4a6 1 2 3 6 4n", "412364n"},
                 Case{"6n6 3 2 1 4 6a", "632146a"},
                 Case{"4n6 1 2 3 6 4a", "412364a"},
                 Case{"6n6 3 2 1 4a", "214a"},  // without its last direction it is still the short one
                 Case{"4n6 1 2 3 6n", "236n"},
                 Case{"6n6 2 4 6a", "214a"},  // and the diagonal has to be pressed
                 Case{"2n8 8n", ""},          // down has no way into up without a new press
                 Case{"2n6 52 2 8n", "28n"},
                 Case{"2n8 1 4a", "214a"},
                 Case{"2 6n", "236n"},     // straight across a diagonal
                 Case{"2 52 6n", "236n"},  // with the thumb off the pad for a moment
                 Case{"2 58 6n", ""},
                 Case{"2 8 6n", "28n"},  // what comes behind a motion does not matter
                 // Two motions one after the other are not the long one that is made of both. That would be the two
                 // dearest artes she has.
                 Case{"2 3 6g4 2 3 6g", "236g"},
                 Case{"2 3 6n4 52 2 3 6g", "236g"},
                 Case{"2 3 6n4 530 2 3 6g", "236g"},
                 Case{"2 3 6g4 2 3 6a", ""},
                 Case{"2 3 6n4 3 2 1 4a", "214a"},
                 Case{"2 1 4n4 1 2 3 6a", ""},
                 // Without a button in between they are, also out of a run and right after another arte.
                 Case{"2 3 6 2 3 6a", "236236a"},
                 Case{"2 3 6 2 3 6g", "236236g"},
                 Case{"2 3 6 52 2 3 6g", "236236g"},
                 Case{"620 2 3 6 2 3 6a", "236236a"},
                 Case{"2 3 6n4 2 3 6 2 3 6a", "236236a"},
                 Case{"2 3 6n4 2 3 6 2 3 6g", "236236g"},
                 Case{"2 3 6 3 2 1 4a", "2363214a"},
                 Case{"2 1 4 1 2 3 6a", "2141236a"},
                 // Down twice needs two new presses of it, and any motion that goes on from the second one is meant.
                 Case{"2 52 2g", "22g"},
                 Case{"2g", ""},
                 Case{"220 2g", ""},
                 Case{"2n6 52 2g", ""},
                 Case{"2n6 2g", ""},
                 Case{"2 52 2 3 6g", "236g"},
                 Case{"2 52 2 3 6n", "236n"},
                 // The same motions with the arte button.
                 Case{"6 2 3a", "623a"},
                 Case{"6 2 3 6a", "623a"},
                 Case{"4 2 1a", "421a"},
                 Case{"4 2 1 4a", "421a"},
         }) {
        for (const bool right : {true, false}) {
            const std::string_view came = comes(steps, right);
            CHECK(came == arte);
            if (came != arte) std::printf("    \"%s\": %s\n", std::string(steps).c_str(), std::string(came).c_str());
        }
    }
    // Whoever passes the opponent begins anew: the directions before that meant the other side.
    CommandPad reader;
    for (const char digit : std::string_view("23")) {
        for (int i = 0; i < 3; ++i) reader.frame(stick(digit), stick(digit), true, commands, true);
    }
    NetPad pad = stick('6', false);
    pad.buttons = tox2::padButtonBit(PadButton::Circle);
    CHECK(reader.frame(pad, pad, false, commands, true) == pad);
}

// Every arte right after every other one, by a quick and by a slow thumb. Nothing of the first is left in the second.
void testArteAfterArte() {
    const ArteCommands commands = allOfThem();
    // Plays an arte and says whether it came. `last`: the direction the stick was let go from, for `pause` frames.
    const auto comes = [&](CommandPad& reader, std::string_view text, int each, bool right) {
        const std::string_view digits = tox2::motionDigits(tox2::commandFromText(text)->motion);
        for (std::size_t i = 0; i < digits.size(); ++i) {
            // The same direction twice needs the stick back in the middle.
            const bool again = i > 0 && digits[i] == digits[i - 1];
            for (int frame = 0; again && frame < each; ++frame) reader.frame({}, {}, right, commands, true);
            for (int frame = 0; frame < each; ++frame) {
                const NetPad pad = stick(digits[i], right);
                reader.frame(pad, pad, right, commands, true);
            }
        }
        NetPad pad = stick(digits.back(), right);
        pad.buttons = tox2::padButtonBit(text.back() == 'a'   ? PadButton::Cross
                                         : text.back() == 'g' ? PadButton::Square
                                                              : PadButton::Circle);
        const NetPad given = reader.frame(pad, pad, right, commands, true);
        const auto place = static_cast<std::size_t>(std::ranges::find(kArtes, text) - kArtes.begin());
        return given == tox2::motionPad(place, right);
    };
    for (const std::string_view first : kArtes) {
        for (const std::string_view second : kArtes) {
            for (const int each : {2, 5}) {
                for (const int pause : {0, 1, 20}) {
                    // Without a pause a direction that goes on is no new press, and only a half circle begins with it.
                    const std::string_view digits = tox2::motionDigits(tox2::commandFromText(first)->motion);
                    const bool half_circle = second.starts_with("41236") || second.starts_with("63214");
                    if (pause == 0 && digits.back() == second.front() && !half_circle) continue;
                    for (const bool right : {true, false}) {
                        CommandPad reader;
                        for (int i = 0; i < 3; ++i) reader.frame({}, {}, right, commands, true);
                        const bool first_came = comes(reader, first, each, right);
                        for (int i = 0; i < pause; ++i) reader.frame({}, {}, right, commands, true);
                        // The buttons of the first are still down in a few frames of the second, if it is quick.
                        const bool second_came = comes(reader, second, each, right);
                        CHECK(first_came && second_came);
                        if (!first_came || !second_came)
                            std::printf("    %s, then %s\n", std::string(first).c_str(), std::string(second).c_str());
                    }
                }
            }
        }
    }
}

void testReadyPlaces() {
    std::array<tox2::ArteNeeds, tox2::kArtePlaces> needs{};
    needs[1] = {.tp = 6, .on_ground = false};
    needs[3] = {.tp = 7, .on_ground = true};
    CHECK(tox2::readyPlaces(needs, {.in_air = false, .tp = 7}) == tox2::kEveryArtePlace);
    CHECK(tox2::readyPlaces(needs, {.in_air = false, .tp = 6}) == (tox2::kEveryArtePlace & ~(1u << 3)));
    CHECK(tox2::readyPlaces(needs, {.in_air = true, .tp = 100}) == (tox2::kEveryArtePlace & ~(1u << 3)));
    CHECK(tox2::readyPlaces(needs, {.in_air = false, .tp = 0}) == (tox2::kEveryArtePlace & ~(1u << 3) & ~(1u << 1)));
    CHECK(tox2::readyPlaces(needs, {.no_artes = true, .tp = 100}) == 0u);
}

constexpr std::uint16_t kCircle = tox2::padButtonBit(PadButton::Circle);

// The attack button with the left stick in a direction.
NetPad attackPad(char digit) {
    NetPad pad = stick(digit);
    pad.buttons = kCircle;
    return pad;
}

// A fighter as the game moves one: first the run to the opponent, which takes `run` frames, then attacks that note the
// newest press from some frame on and bring it when their time is over. The game sees a pad `delay` frames after it was
// made.
class Attacker {
public:
    Attacker(int delay, int run) : run_(run), on_the_way_(static_cast<std::size_t>(delay)) {}

    tox2::FighterMoment moment() const {
        tox2::FighterMoment now{.free = state_ == State::Free};
        now.attack_begins = state_ == State::Runs || (state_ == State::Attacks && frame_ < 6);
        now.attacking = state_ != State::Free;
        now.listens = state_ == State::Attacks && frame_ >= kListens;
        now.noted = noted_ != 0;
        now.no_normals = normals_ >= 4;
        return now;
    }
    void frame(const NetPad& made) {
        on_the_way_.push_back(made);
        const NetPad pad = on_the_way_.front();
        on_the_way_.pop_front();
        const bool arte =
                pad.right_x != 0x80 || pad.right_y != 0x80 || (pad.buttons & tox2::padButtonBit(PadButton::Cross)) != 0;
        const bool attack = (pad.buttons & kCircle) != 0;
        const bool pressed = (arte && !arte_) || (attack && !attack_);
        arte_ = arte;
        attack_ = attack;
        const char direction = pad.left_y < 0x80 ? '8' : pad.left_y == 0x80 ? '5' : '2';
        const char press = arte ? 'A' : direction;
        ++frame_;
        if (pressed && (state_ != State::Attacks || (frame_ >= kListens && (arte || normals_ < 4)))) {
            if (state_ == State::Free) frame_ = 0;
            if (state_ == State::Free) state_ = State::Runs;
            noted_ = press;
        }
        if (noted_ != 0 && frame_ >= (state_ == State::Runs ? run_ : kNext)) {
            played_ += noted_;
            normals_ += noted_ == 'A' ? 0 : 1;
            noted_ = 0;
            frame_ = 0;
            state_ = State::Attacks;
        } else if (state_ == State::Attacks && frame_ >= kOver) {
            state_ = State::Free;
            normals_ = 0;
        }
    }
    const std::string& played() const { return played_; }

private:
    static constexpr int kListens = 14, kNext = 22, kOver = 50;
    enum class State { Free, Runs, Attacks };
    State state_ = State::Free;
    int run_, frame_ = 0, normals_ = 0;
    char noted_ = 0;
    bool arte_ = false, attack_ = false;
    std::string played_;
    std::deque<NetPad> on_the_way_;
};

constexpr int kNear = 3, kFar = 27;  // frames until the first attack starts

// What such a fighter plays for these presses, one every `gap` frames: attacks by their direction, A for an arte.
std::string played(std::string_view presses, int gap, int delay, int run = kNear) {
    tox2::PressQueue queue;
    Attacker fighter(delay, run);
    for (int i = 0; i < 500; ++i) {
        const auto press = static_cast<std::size_t>(i / gap);
        NetPad pad;
        if (press < presses.size() && i % gap < gap - 2) {
            // The artes by both of their ways: a button with a direction, and the right stick.
            pad = presses[press] == 'A' ? tox2::motionPad(static_cast<std::size_t>(gap) % tox2::kArtePlaces, true)
                                        : attackPad(presses[press]);
        }
        fighter.frame(queue.frame(pad, fighter.moment(), delay));
    }
    return fighter.played();
}

// One attack for each press that comes in time, and nothing after the last one.
void testPressQueue() {
    using tox2::PressQueue;
    for (const int delay : {0, 3, 8}) {
        // One press for each attack, in its time.
        for (const int gap : {22, 24, 28}) {
            CHECK(played("8855", gap, delay) == "8855");
            CHECK(played("88A", gap, delay) == "88A");
            CHECK(played("5A5", gap, delay) == "5A5");
        }
        CHECK(played("5", 5, delay) == "5");
        // Two or three quick ones are one attack: the others were too early and are gone, also those made during the
        // run to the opponent.
        for (const int run : {kNear, kFar}) {
            CHECK(played("55", 4, delay, run) == "5" && played("55", 5, delay, run) == "5");
        }
        CHECK(played("555", 4, delay, kFar) == "5" && played("8855", 24, delay, kFar) == "855");
        // Mashing goes on as long as the player does. After four of these attacks she stands again and starts anew.
        for (const int gap : {4, 5, 6}) {
            const std::size_t presses = 24;
            const std::string out = played(std::string(presses, '5'), gap, delay);
            const std::size_t meanwhile = (presses * static_cast<std::size_t>(gap) + 21) / 22;  // attacks in that time
            CHECK(!out.empty() && out.size() <= meanwhile);
        }
    }
    // An arte waits longer, and a normal attack that is pressed after it does not take its place.
    CHECK(played("5A", 40, 0) == "5A" && played("55A5", 20, 0).starts_with("55A"));

    // A press shortly before she can move again starts the next string. An early one is forgotten.
    const tox2::FighterMoment free{}, over{.attacking = true, .listens = true, .no_normals = true, .free = false},
            hit{.free = false};
    const auto comesAfter = [&](int frames, const tox2::FighterMoment& next) {
        PressQueue queue;
        queue.frame(attackPad('5'), over);
        for (int i = 1; i < frames; ++i) CHECK(queue.frame(i < 4 ? attackPad('5') : NetPad{}, over) == NetPad{});
        for (int i = 0; i < 30; ++i) {
            if (queue.frame({}, next) == attackPad('5')) return true;
        }
        return false;
    };
    CHECK(comesAfter(5, free) && !comesAfter(PressQueue::kRemembered + 1, free));
    // Whoever is hit has forgotten it.
    CHECK(!comesAfter(5, hit));
    PressQueue queue;
    queue.frame(attackPad('5'), over);
    queue.frame({}, hit);
    for (int i = 0; i < 30; ++i) CHECK(queue.frame({}, free) == NetPad{});

    // Without TC the game does not see the button of an arte, and the press is not kept either. An attack still is.
    PressQueue spent;
    NetPad arte;
    arte.buttons = tox2::padButtonBit(PadButton::Cross);
    CHECK(spent.frame(arte, {.no_artes = true}) == NetPad{});
    for (int i = 0; i < 30; ++i) CHECK(spent.frame(i < 10 ? arte : NetPad{}, free) == NetPad{});
    CHECK(spent.frame(attackPad('5'), {.no_artes = true}) == attackPad('5'));

    // The launch has the button of an arte and is none, so it needs no TC.
    const NetPad launch = tox2::artePlacePad(tox2::kLaunchPlace, true);
    PressQueue free_launch;
    CHECK(free_launch.frame(launch, {.no_artes = true}) == launch);

    // Under the mark of a chase the other strong attack waits for as long as an arte, also when the string has no
    // normal left, and when the mark came only after the press. Without the mark it is one of the normals.
    NetPad knocks;
    knocks.buttons = static_cast<std::uint16_t>(tox2::padButtonBit(PadButton::L1) | kCircle);
    const auto givenUntil = [&](int mark, bool no_normals) {  // the last frame in which the game gets the press
        PressQueue pressed;
        int last = -1;
        for (int i = 0; i < 40; ++i) {
            const tox2::FighterMoment busy{
                    .attacking = true, .no_normals = no_normals, .free = false, .marked = i >= mark};
            if (pressed.frame(i < 3 ? knocks : NetPad{}, busy) == knocks) last = i;
        }
        return last;
    };
    CHECK(givenUntil(0, true) >= PressQueue::kArteRemembered - 4 &&
          givenUntil(5, true) >= PressQueue::kArteRemembered - 4);
    CHECK(givenUntil(100, true) == -1 && givenUntil(100, false) <= PressQueue::kRemembered + 4);
    // Artes hit late, so the press may be over by the time the mark comes. It comes back for the rest of that time, but
    // not when it is older, when something else has been pressed since, or when the attack is over.
    CHECK(givenUntil(12, true) >= PressQueue::kArteRemembered - 4 &&
          givenUntil(20, true) >= PressQueue::kArteRemembered - 4);
    CHECK(givenUntil(PressQueue::kArteRemembered + 1, true) == -1);
    const auto comesBack = [&](int other, int over) {  // another press in that frame, the attack over in that one
        PressQueue pressed;
        bool back = false;
        for (int i = 0; i < 40; ++i) {
            const bool attacking = i != over;
            NetPad pad = i < 3 ? knocks : NetPad{};
            if (i == other) pad = attackPad('5');
            const NetPad given = pressed.frame(pad, {.attacking = attacking, .free = !attacking, .marked = i >= 16});
            back |= i >= 16 && given == knocks;
        }
        return back;
    };
    CHECK(comesBack(100, 100) && !comesBack(12, 100) && !comesBack(100, 12));
    // Out of an arte it waits as long without the mark, also when it was pressed shortly before the arte began, and not
    // in any other attack.
    for (const int arte_from : {0, 5, 100}) {
        PressQueue pressed;
        int last = -1;
        for (int i = 0; i < 40; ++i) {
            const tox2::FighterMoment busy{.attacking = true, .free = false, .knocks = i >= arte_from};
            if (pressed.frame(i < 3 ? knocks : NetPad{}, busy) == knocks) last = i;
        }
        CHECK(arte_from < 40 ? last >= PressQueue::kArteRemembered - 4 : last <= PressQueue::kRemembered + 4);
    }
    NetPad dodges = knocks;
    dodges.left_y = 0x00;
    PressQueue sideways;
    int dodged = 0;
    for (int i = 0; i < 40; ++i)
        dodged +=
                sideways.frame(i < 3 ? dodges : NetPad{}, {.attacking = true, .free = false, .marked = true}) == dodges;
    CHECK(dodged > 0 && dodged <= 2 * PressQueue::kPressed);  // up or down: the dodge, which nothing makes last longer

    // After a dash an arte and an attack come out at once, and no press waits for the end of the recovery.
    const tox2::FighterMoment recovers{.recovers = true};
    for (const NetPad& press :
         {tox2::motionPad(1, true), tox2::motionPad(12, true), attackPad('5'), attackPad('8'), launch}) {
        PressQueue dashes;
        CHECK(dashes.frame(press, recovers) == press);
        for (int i = 0; i < 30; ++i) CHECK(dashes.frame({}, i < 10 ? recovers : free) == NetPad{});
    }

    // A press right before she touches the ground: the game takes it neither for an attack in the air nor for one on
    // the ground. It comes again there, as a new press, whether or not the button is still down.
    const tox2::FighterMoment falling{.in_air = true};
    const auto comesOnGround = [&](int before, int held, const tox2::FighterMoment& then, int delay = 0) {
        PressQueue falls;
        int seen = 0;
        bool up = false;
        for (int i = 0; i < 40; ++i) {
            const NetPad given = falls.frame(i < held ? attackPad('5') : NetPad{}, i < before ? falling : then, delay);
            const bool down = given == attackPad('5');
            if (i == 0) CHECK(down);
            if (down && up) ++seen;
            up = !down;
        }
        return seen;
    };
    for (const int before : {1, 2, 3}) CHECK(comesOnGround(before, 3, free) > 0 && comesOnGround(before, 12, free) > 0);
    CHECK(comesOnGround(PressQueue::kRemembered, 3, free) == 0);
    // Not when an attack came of it, and not once she is hit. Over a connection the first one may still be on its way.
    CHECK(comesOnGround(2, 3, {.attack_begins = true, .attacking = true, .free = false}) == 0);
    CHECK(comesOnGround(2, 3, hit) == 0);
    PressQueue late;
    late.frame(attackPad('5'), falling, 8);
    for (int i = 0; i < PressQueue::kStarts + 7; ++i) CHECK(late.frame({}, free, 8) == NetPad{});

    // Once the game took the press it sees the button down for as long as it is: that brings the Finisher of a chase.
    // Until then the press comes again and again, however long the button is held.
    const auto isDown = [](const NetPad& pad) {
        return (pad.buttons & tox2::padButtonBit(tox2::PadButton::Circle)) != 0;
    };
    const tox2::FighterMoment starts{.attack_begins = true, .attacking = true, .free = false},
            listens{.attacking = true, .listens = true, .free = false},
            takes{.attacking = true, .listens = true, .noted = true, .free = false};
    const auto framesDown = [&](const tox2::FighterMoment& first, const tox2::FighterMoment& second, int held) {
        PressQueue stays;
        for (int i = 0; i < 10; ++i) stays.frame({}, first);
        int down = 0;
        for (int i = 0; i < 60; ++i) {
            if (isDown(stays.frame(i < held ? attackPad('5') : NetPad{}, i < 2 ? first : second))) ++down;
        }
        return down;
    };
    CHECK(framesDown(free, starts, 40) == 40 && framesDown(listens, takes, 40) == 40);
    CHECK(framesDown(listens, takes, 3) == PressQueue::kPressed);
    CHECK(framesDown(listens, listens, 40) == PressQueue::kRemembered);
    PressQueue again;
    std::string seen;
    for (int i = 0; i < 9; ++i) seen += isDown(again.frame(attackPad('5'), listens)) ? '1' : '0';
    CHECK(seen == "111100111");

    // The direction of a waiting press moves nobody, but free run stays free run.
    const tox2::FighterMoment begins{.attack_begins = true, .attacking = true, .free = false};
    PressQueue running;
    running.frame(attackPad('5'), free);
    running.frame({}, begins);
    for (int i = 0; i < 3; ++i) CHECK(running.frame(attackPad('8'), begins) == NetPad{});
    CHECK(running.frame(stick('8'), begins) == NetPad{});
    NetPad run = stick('6');
    run.buttons = tox2::padButtonBit(PadButton::L2);
    CHECK(running.frame(run, begins) == run);
}

// With two motions in one, the longer one comes out.
void testLongerWins() {
    ArteCommands commands = on(1, "236n");
    commands[2] = tox2::commandFromText("236236n");
    CommandPad reader;
    CHECK(play(reader, "236236", PadButton::Circle, commands) == tox2::motionPad(2, true));
    CommandPad other;
    CHECK(play(other, "236", PadButton::Circle, commands) == tox2::motionPad(1, true));
}

// Walking up and then doing down, down-right, right is not right, down, down-right.
void testWalkingFirst() {
    ArteCommands commands = on(1, "236n");
    commands[7] = tox2::commandFromText("623n");
    CommandPad reader;
    CHECK(play(reader, "66666236", PadButton::Circle, commands) == tox2::motionPad(1, true));
    CommandPad other;
    CHECK(play(other, "623", PadButton::Circle, commands) == tox2::motionPad(7, true));
}

void testMovePad() {
    NetPad held;
    CHECK(tox2::movePad(held) == held);
    held.buttons = tox2::padButtonBit(PadButton::Right) | tox2::padButtonBit(PadButton::Circle);
    NetPad pad = tox2::movePad(held);
    CHECK(pad.left_x == 0xff && pad.left_y == 0x80 && pad.buttons == tox2::padButtonBit(PadButton::Circle));
    held.buttons = tox2::padButtonBit(PadButton::Down) | tox2::padButtonBit(PadButton::Left);
    pad = tox2::movePad(held);
    CHECK(pad.left_x < 0x30 && pad.left_y > 0xd0 && pad.buttons == 0);
    // The left stick runs, whatever the D-pad says, and the right stick keeps its artes.
    held.left_x = 0x00;
    held.left_y = 0x90;
    held.right_x = 0xf0;
    held.right_y = 0x70;
    pad = tox2::movePad(held);
    CHECK(pad.left_x == 0x00 && pad.left_y == 0x90 && pad.right_x == 0xf0 && pad.right_y == 0x70);
    CHECK(pad.buttons == tox2::padButtonBit(PadButton::L2));
    // A stick that is hardly tilted does nothing.
    NetPad resting;
    resting.left_x = 0xa0;
    resting.left_y = 0x68;
    CHECK(tox2::movePad(resting) == NetPad{});
}

// The extra places: for the game each is the arte button with a direction, and nothing else looks like them.
void testExtraPlaces() {
    const auto bit = [](PadButton button) { return static_cast<int>(tox2::padButtonBit(button)); };
    const int cross = bit(PadButton::Cross), l1 = bit(PadButton::L1);
    const auto near = [](int axis) { return axis > 0x70 && axis < 0x90; };  // a stick at rest, for the game
    for (const bool right : {true, false}) {
        for (std::size_t place = tox2::kGamePlaces; place < tox2::kArtePlaces; ++place) {
            const NetPad pad = tox2::motionPad(place, right);
            CHECK(pad == tox2::artePlacePad(place, right));
            const std::size_t button = (place - tox2::kGamePlaces) % tox2::kButtonPlaces;
            CHECK(pad.buttons == (button < 4 ? cross : cross | l1) && pad.right_x == 0x80 && pad.right_y == 0x80);
            const NetPad plain = tox2::artePlacePad(button % 4 + (button < 4 ? 0 : 8), right);
            for (const auto& [axis, game] : {std::pair{pad.left_x, plain.left_x}, std::pair{pad.left_y, plain.left_y}})
                CHECK(near(game) ? near(axis) && axis != game : axis == game);
            for (std::size_t other = 0; other < place; ++other)
                CHECK(tox2::motionPad(other, right) != pad && tox2::artePlacePad(other, right) != pad);
        }
    }
    CHECK(tox2::artePlacePad(tox2::kArtePlaces, true) == NetPad{});

    // A fighter with artes on all of them. Which ones lie on the arte button goes by the last pad.
    tox2::FightControls controls{.dpad = true, .launches = true};
    for (std::uint32_t i = 0; i < tox2::kExtraPlaces; ++i) controls.extra[i] = 0x900u + i;
    controls.commands[2] = tox2::commandFromText("214n");
    controls.commands[tox2::kGamePlaces + 1] = tox2::commandFromText("236236g");
    controls.commands[tox2::kGamePlaces + 13] = tox2::commandFromText("22g");
    tox2::setSecondPlayerOnRight(true);
    tox2::setFightControls(0, controls);
    tox2::setFightControls(1, controls);
    const auto plays = [](std::size_t player, std::string_view directions, PadButton button) {
        for (int i = 0; i < 30; ++i) tox2::notePlayedPad(player, tox2::fightControlsPad(player, {}));
        NetPad held;
        for (const char direction : directions) {
            held = {};
            if (direction == '1' || direction == '2' || direction == '3')
                held.buttons |= tox2::padButtonBit(PadButton::Down);
            if (direction == '1' || direction == '4') held.buttons |= tox2::padButtonBit(PadButton::Left);
            if (direction == '3' || direction == '6') held.buttons |= tox2::padButtonBit(PadButton::Right);
            for (int i = 0; i < 3; ++i) tox2::notePlayedPad(player, tox2::fightControlsPad(player, held));
        }
        held.buttons |= tox2::padButtonBit(button);
        tox2::notePlayedPad(player, tox2::fightControlsPad(player, held));
        return tox2::extraArtes(player);
    };
    using Artes = std::array<std::uint32_t, tox2::kButtonPlaces>;
    CHECK((plays(0, "236236", PadButton::Square) ==
           Artes{0x900u, 0x901u, 0x902u, 0x903u, 0x904u, 0x905u, 0x906u, 0x907u}));
    CHECK(tox2::arteByMotion(0) == true && !tox2::extraArtes(1) && !tox2::extraArtes(2));
    CHECK((plays(0, "252", PadButton::Square) ==
           Artes{0x908u, 0x909u, 0x90au, 0x90bu, 0x90cu, 0x90du, 0x90eu, 0x90fu}));
    CHECK(!plays(0, "214", PadButton::Circle) && tox2::arteByMotion(0) == true);
    CHECK(!plays(0, "", PadButton::Circle) && !tox2::arteByMotion(0));
    // The buttons go away again with the press.
    CHECK(plays(0, "252", PadButton::Square).has_value());
    for (int i = 0; i < CommandPad::kPressed; ++i) tox2::notePlayedPad(0, tox2::fightControlsPad(0, {}));
    CHECK(!tox2::extraArtes(0) && !tox2::arteByMotion(0));
    // An arte on the arte button: the game sees nothing of it after the command, and still it counts as held.
    controls.commands[1] = tox2::commandFromText("214a");
    tox2::setFightControls(0, controls);
    plays(0, "214", PadButton::Cross);
    NetPad still{};
    still.buttons = tox2::padButtonBit(PadButton::Cross);
    for (int i = 0; i < 30; ++i) tox2::notePlayedPad(0, tox2::fightControlsPad(0, still));
    CHECK(tox2::keepsArte(0) && !tox2::holdsArte(0));
    tox2::notePlayedPad(0, tox2::fightControlsPad(0, {}));
    CHECK(!tox2::keepsArte(0));
    // Neither free run nor somebody without these controls has any, wherever their stick is.
    NetPad runs = tox2::motionPad(tox2::kGamePlaces, true);
    runs.buttons |= tox2::padButtonBit(PadButton::L2);
    tox2::notePlayedPad(0, runs);
    CHECK(!tox2::extraArtes(0) && tox2::arteByMotion(0) == false);
    tox2::setFightControls(1, {});
    tox2::fightControlsPad(1, {});
    tox2::notePlayedPad(1, tox2::motionPad(tox2::kGamePlaces, true));
    CHECK(!tox2::extraArtes(1) && tox2::arteByMotion(1) == false);
    tox2::setFightControls(0, {});
    tox2::fightControlsPad(0, {});
    tox2::notePlayedPad(0, {});
    // Somebody without these controls: the game gets the button as it is, and a stick that stands in the place of the
    // sign for it is at rest.
    NetPad down{};
    down.buttons = tox2::padButtonBit(PadButton::Cross);
    tox2::notePlayedPad(0, tox2::fightControlsPad(0, down));
    CHECK(tox2::keepsArte(0) && tox2::holdsArte(0) && !tox2::keepsArte(2));
    down = {.right_y = 0x7f};
    tox2::notePlayedPad(0, tox2::fightControlsPad(0, down));
    CHECK(!tox2::keepsArte(0) && tox2::fightControlsPad(0, down).right_y == 0x80);
}

// From the D-pad to the arte that the game finds, for every one of the twenty by its own motion.
void testThroughToTheGame() {
    constexpr std::uint32_t kFirst = 0x900, kLaunch = 0x7ff;
    // The places as the artes page gives them, for a player with as many shortcuts on the right stick.
    for (const std::size_t shortcuts : {0u, 3u, 8u}) {
        tox2::FightControls controls{.dpad = true, .launches = true};
        std::array<std::uint32_t, tox2::kGamePlaces> game{};
        std::size_t arte = 0;
        const auto put = [&](std::size_t place) {
            controls.commands[place] = tox2::commandFromText(kArtes[arte]);
            return kFirst + static_cast<std::uint32_t>(arte++);
        };
        for (std::size_t i = 0; i < shortcuts; ++i) {
            const std::size_t place = i / 4 * 8 + 4 + i % 4;
            game[place] = put(place);
        }
        for (const std::size_t place : {0u, 1u, 2u, 3u, 9u, 10u, 11u}) game[place] = put(place);
        for (std::size_t i = 0; arte < kArtes.size(); ++i) controls.extra[i] = put(tox2::kGamePlaces + i);
        game[tox2::kLaunchPlace] = kLaunch;
        // How the game finds the arte of a press (fn_0008d8c4): up, a side or down, and the same with L1.
        const auto found = [&](const NetPad& pad) -> std::uint32_t {
            const auto out = [](std::uint8_t axis) { return axis < 0x40 || axis > 0xc0; };
            const std::size_t with_l1 = (pad.buttons & tox2::padButtonBit(PadButton::L1)) != 0 ? 1 : 0;
            if (out(pad.right_y)) return game[with_l1 * 8 + (pad.right_y < 0x80 ? 4 : 7)];
            if (out(pad.right_x)) return game[with_l1 * 8 + (pad.right_x < 0x80 ? 5 : 6)];
            if ((pad.buttons & tox2::padButtonBit(PadButton::Cross)) == 0) return 0;
            const std::size_t way = out(pad.left_y) ? (pad.left_y < 0x80 ? 1 : 3) : out(pad.left_x) ? 2 : 0;
            const auto others = tox2::extraArtes(1);
            return others ? (*others)[with_l1 * 4 + way] : game[with_l1 * 8 + way];
        };
        // The D-pad of player 2 for some frames. Gives the first arte that comes.
        const auto holds = [&](char digit, bool right, std::uint16_t button, int frames) {
            const int value = digit - '1', across = (value % 3 - 1) * (right ? 1 : -1), up = value / 3 - 1;
            NetPad held;
            held.buttons = button;
            if (across != 0) held.buttons |= tox2::padButtonBit(across > 0 ? PadButton::Right : PadButton::Left);
            if (up != 0) held.buttons |= tox2::padButtonBit(up > 0 ? PadButton::Up : PadButton::Down);
            std::uint32_t came = 0;
            for (int i = 0; i < frames; ++i) {
                const NetPad pad = tox2::fightControlsPad(1, held);
                tox2::notePlayedPad(1, pad);
                if (came == 0) came = found(pad);
            }
            return came;
        };
        for (const bool right : {true, false}) {
            tox2::setSecondPlayerOnRight(!right);
            tox2::setFightControls(1, controls);
            for (std::size_t wanted = 0; wanted < kArtes.size(); ++wanted) {
                const std::string_view text = kArtes[wanted], digits = text.substr(0, text.size() - 1);
                std::uint32_t early = holds('5', right, 0, 60);
                for (std::size_t i = 0; i < digits.size(); ++i) {
                    if (i > 0 && digits[i] == digits[i - 1]) early |= holds('5', right, 0, 3);
                    early |= holds(digits[i], right, 0, 3);
                }
                const std::uint16_t button = tox2::padButtonBit(text.back() == 'a'   ? PadButton::Cross
                                                                : text.back() == 'g' ? PadButton::Square
                                                                                     : PadButton::Circle);
                CHECK(early == 0 && holds(digits.back(), right, button, 4) == kFirst + wanted);
            }
        }
    }
    tox2::setFightControls(1, {});
    tox2::fightControlsPad(1, {});
    tox2::notePlayedPad(1, {});
    tox2::setSecondPlayerOnRight(true);
}

// The direction that a motion ended with can go up at any time after the button, and the button at any time as well.
// For the game it is never a step, which would take the arte away while the fighter still runs up to the opponent.
// Everything else that the player does with the direction stays.
void testMotionLeavesNoStep() {
    constexpr std::uint16_t kRun = tox2::padButtonBit(PadButton::L2), kGuard = tox2::padButtonBit(PadButton::Square);
    // Frames after the press: the run up begins, sooner out of nothing than out of another attack, and it ends so many
    // after that. Then the arte itself, and free again.
    constexpr int kSoon = 2, kLate = 15, kRunUp = 25, kOver = 60;
    const auto isFar = [](const NetPad& pad) {
        const int x = static_cast<int>(pad.left_x) - 0x80, y = static_cast<int>(pad.left_y) - 0x80;
        return x * x + y * y > 100 * 100;
    };
    const auto isStep = [&](const NetPad& pad) { return isFar(pad) && (pad.buttons & kRun) == 0; };
    for (const std::string_view text : {"214n", "236n", "236g", "214a", "421a", "28n", "22g", "46n", "464n", "412364a",
                                        "632146a", "2363214n", "2141236n", "236236a"}) {
        const std::string_view digits = text.substr(0, text.size() - 1);
        const std::uint16_t button = tox2::padButtonBit(text.back() == 'a'   ? PadButton::Cross
                                                        : text.back() == 'g' ? PadButton::Square
                                                                             : PadButton::Circle);
        const bool back = digits.back() == '4', forward = digits.back() == '6';
        for (const bool right : {true, false}) {
            tox2::setSecondPlayerOnRight(right);
            const auto stick = [&](char digit) {
                const int value = digit - '1', across = (value % 3 - 1) * (right ? 1 : -1), up = value / 3 - 1;
                NetPad held;
                if (across != 0) held.buttons |= tox2::padButtonBit(across > 0 ? PadButton::Right : PadButton::Left);
                if (up != 0) held.buttons |= tox2::padButtonBit(up > 0 ? PadButton::Up : PadButton::Down);
                return held;
            };
            // The button and the last direction are down for so many frames after the press. `attacks`: the press comes
            // in an attack. `more`: what the player holds besides, by the frame.
            const auto plays = [&](int button_frames, int way_frames, bool attacks, const auto& more, const auto& see) {
                tox2::FightControls controls{.dpad = true, .launches = true};
                controls.commands[5] = tox2::commandFromText(text);  // on the right stick, so the left one rests for it
                tox2::setFightControls(0, controls);
                for (int i = 0; i < 40; ++i) tox2::fightControlsPad(0, {});
                for (std::size_t i = 0; i + 1 < digits.size(); ++i) {
                    if (i > 0 && digits[i] == digits[i - 1]) {
                        for (int k = 0; k < 3; ++k) tox2::fightControlsPad(0, {});
                    }
                    for (int k = 0; k < 3; ++k) tox2::fightControlsPad(0, stick(digits[i]));
                }
                if (digits == "22") {
                    for (int k = 0; k < 3; ++k) tox2::fightControlsPad(0, {});
                }
                for (int k = 0; k < 2; ++k) tox2::fightControlsPad(0, stick(digits.back()));
                const int begins = attacks ? kLate : kSoon;
                for (int frame = 0; frame < 90; ++frame) {
                    NetPad held = frame <= way_frames ? stick(digits.back()) : NetPad{};
                    if (frame < button_frames) held.buttons |= button;
                    held.buttons |= more(frame);
                    tox2::FighterMoment moment;
                    if (frame >= begins && frame < kOver) {
                        moment = {.attack_begins = frame < begins + kRunUp, .attacking = true, .free = false};
                    } else if (attacks && frame < begins) {
                        moment = {.attacking = true, .listens = frame >= begins - 4, .free = false};
                    }
                    see(frame, tox2::fightControlsPad(0, held, moment));
                }
            };
            const auto nothing = [](int) -> std::uint16_t { return 0; };
            for (const bool attacks : {false, true}) {
                for (const int button_frames : {1, 3, 4, 5, 6, 7, 8, 9, 12, 25, 50}) {
                    for (const int way_frames : {0, 3, 4, 5, 6, 7, 8, 10, 14, 25, 45, 80}) {
                        bool came = false, no_step = true, held_on = true;
                        plays(button_frames, way_frames, attacks, nothing, [&](int frame, const NetPad& pad) {
                            if (pad == tox2::motionPad(5, right)) {
                                came = true;
                                return;
                            }
                            no_step = no_step && !isStep(pad);
                            // Held on it is what it always is: forward walks, and back runs back, with the button still
                            // down after a moment.
                            if (attacks || frame > way_frames || !(back || forward)) return;
                            if (back && frame < button_frames && frame < tox2::MovePad::kPress) return;
                            const bool runs = isFar(pad) && (pad.buttons & kRun) != 0;
                            held_on = held_on && (back ? runs : !runs && std::abs(pad.left_x - 0x80) > 80);
                        });
                        CHECK(came && no_step && held_on);
                    }
                }
            }
            // Another button gets the direction, as for a step that is meant, also while the one of the motion is down.
            for (const int button_frames : {4, 30}) {
                if (text.back() == 'g' && button_frames == 30) continue;
                bool steps = false;
                plays(
                        button_frames, 40, false,
                        [](int frame) -> std::uint16_t { return frame >= 10 && frame < 14 ? kGuard : 0; },
                        [&](int frame, const NetPad& pad) {
                            steps = steps || (frame >= 10 && frame < 14 && isFar(pad) && (pad.buttons & kGuard) != 0);
                        });
                CHECK(steps);
            }
            // Two taps are a step at any time after the motion: in the run up, in the arte and after it, and with the
            // button of the motion still down.
            for (const PadButton way : {PadButton::Left, PadButton::Right}) {
                for (const int button_frames : {4, 80}) {
                    for (const int from : {6, 9, 15, 24, 40, 62}) {
                        std::string seen;
                        plays(
                                button_frames, 2, false,
                                [&](int frame) -> std::uint16_t {
                                    const int at = frame - from;
                                    return (at >= 0 && at < 3) || (at >= 6 && at < 9) ? tox2::padButtonBit(way) : 0;
                                },
                                [&](int frame, const NetPad& pad) {
                                    if (frame >= from + 6 && frame < from + 12) seen += isStep(pad) ? '1' : '0';
                                });
                        CHECK(seen == "111000");
                    }
                }
            }
            // The end of the motion counts as the first of the two, if it was no longer than a tap.
            if (back || forward) {
                std::string seen;
                const std::uint16_t way = stick(digits.back()).buttons;
                plays(
                        4, 4, false, [&](int frame) -> std::uint16_t { return frame >= 8 && frame < 11 ? way : 0; },
                        [&](int frame, const NetPad& pad) {
                            if (frame >= 8 && frame < 14) seen += isStep(pad) ? '1' : '0';
                        });
                CHECK(seen == "111000");
            }
        }
    }
    tox2::setFightControls(0, {});
    tox2::fightControlsPad(0, {});
    tox2::setSecondPlayerOnRight(true);
}

// L1 with an attack button while the D-pad is held: whenever L1 comes, and whatever goes up first, the game gets the
// attack and never a step. L1 alone moves the fighter as the D-pad does without it.
void testStrongAttackOnTheRun() {
    constexpr std::uint16_t kRun = tox2::padButtonBit(PadButton::L2), kL1 = tox2::padButtonBit(PadButton::L1),
                            kAttack = tox2::padButtonBit(PadButton::Circle),
                            kArte = tox2::padButtonBit(PadButton::Cross);
    const auto isStep = [](const NetPad& pad) {
        const int x = static_cast<int>(pad.left_x) - 0x80, y = static_cast<int>(pad.left_y) - 0x80;
        return x * x + y * y > 100 * 100 && (pad.buttons & kRun) == 0;
    };
    tox2::FightControls controls{.dpad = true, .launches = true};
    controls.commands[5] = tox2::commandFromText("214n");
    // From 40 frames before the attack button on. `holds`: what the player holds, by the frame.
    const auto plays = [&](const auto& holds, const auto& see) {
        tox2::setFightControls(0, controls);
        for (int i = 0; i < 40; ++i) tox2::fightControlsPad(0, {});
        for (int frame = -40; frame < 60; ++frame) {
            tox2::FighterMoment moment;
            if (frame >= 3) moment = {.attack_begins = frame < 20, .attacking = true, .free = false};
            NetPad held;
            held.buttons = holds(frame);
            see(frame, tox2::fightControlsPad(0, held, moment));
        }
    };
    for (const bool right : {true, false}) {
        tox2::setSecondPlayerOnRight(right);
        const std::uint16_t forward = tox2::padButtonBit(right ? PadButton::Right : PadButton::Left),
                            back = tox2::padButtonBit(right ? PadButton::Left : PadButton::Right);
        for (const std::uint16_t way : {forward, back}) {
            for (const std::uint16_t button : {kAttack, kArte}) {
                for (const int lead : {0, 1, 2, 3, 4, 6, 9, 14, 30}) {
                    for (const int button_frames : {2, 5, 8, 25}) {
                        for (const int way_frames : {-1, 0, 2, 4, 6, 9, 30}) {
                            for (const int l1_frames : {0, 3, 6, 12, 40}) {
                                int came = 0;
                                bool no_step = true;
                                plays(
                                        [&](int frame) {
                                            return static_cast<std::uint16_t>(
                                                    (frame < way_frames ? way : 0) |
                                                    (frame >= -lead && frame <= l1_frames ? kL1 : 0) |
                                                    (frame >= 0 && frame < button_frames ? button : 0));
                                        },
                                        [&](int frame, const NetPad& pad) {
                                            no_step = no_step && !isStep(pad);
                                            const bool launch = pad == tox2::artePlacePad(tox2::kLaunchPlace, right);
                                            const bool knocks = (pad.buttons & (kL1 | kAttack)) == (kL1 | kAttack) &&
                                                                pad.left_x == 0x80 && pad.left_y == 0x80;
                                            if (frame >= 0 && (button == kAttack ? launch : knocks)) ++came;
                                        });
                                CHECK(no_step && came >= std::min(button_frames, 4));
                            }
                        }
                    }
                }
            }
            // L1 alone: forward walks, back runs back, as without it.
            NetPad with, without;
            for (const bool l1 : {true, false}) {
                plays([&](int) { return static_cast<std::uint16_t>(way | (l1 ? kL1 : 0)); },
                      [&](int frame, const NetPad& pad) {
                          if (frame == 0) (l1 ? with : without) = pad;
                      });
            }
            with.buttons &= static_cast<std::uint16_t>(~kL1);
            CHECK(with == without && !isStep(with) && with.left_x != 0x80);
        }
        // The dodge has its direction as before, also when L1 is down long before it, and the guard button its step.
        for (const PadButton up_or_down : {PadButton::Up, PadButton::Down}) {
            for (const int lead : {0, 3, 10}) {
                int dodges = 0;
                plays(
                        [&](int frame) {
                            return static_cast<std::uint16_t>(
                                    (frame >= -lead && frame < 8 ? kL1 : 0) |
                                    (frame >= -2 && frame < 8 ? tox2::padButtonBit(up_or_down) : 0) |
                                    (frame >= 0 && frame < 5 ? kAttack : 0));
                        },
                        [&](int, const NetPad& pad) {
                            if (isStep(pad) && pad.left_x == 0x80 && (pad.buttons & (kL1 | kAttack)) == (kL1 | kAttack))
                                ++dodges;
                        });
                CHECK(dodges == 5);
            }
        }
        int steps = 0;
        plays(
                [&](int frame) {
                    return static_cast<std::uint16_t>(
                            kL1 | back | (frame >= 0 && frame < 5 ? tox2::padButtonBit(PadButton::Square) : 0));
                },
                [&](int, const NetPad& pad) {
                    if (isStep(pad) && (pad.buttons & tox2::padButtonBit(PadButton::Square)) != 0) ++steps;
                });
        CHECK(steps == 5);
    }
    tox2::setFightControls(0, {});
    tox2::fightControlsPad(0, {});
    tox2::setSecondPlayerOnRight(true);
}

// The D-pad does motions too, and each player looks at the other.
void testPlayers() {
    tox2::FightControls controls{.commands = on(6, "236n"), .dpad = true};
    tox2::setFightControls(1, controls);
    tox2::setSecondPlayerOnRight(true);
    const auto bit = [](PadButton button) { return tox2::padButtonBit(button); };
    const auto down = bit(PadButton::Down), left = bit(PadButton::Left), circle = bit(PadButton::Circle);
    NetPad result;
    for (const int buttons : {0, +down, +down, down | left, down | left, +left, +left, left | circle}) {
        NetPad held;
        held.buttons = static_cast<std::uint16_t>(buttons);
        result = tox2::fightControlsPad(1, held);
    }
    CHECK(result == tox2::motionPad(6, false));
    // The left stick only runs: the same curve of it is no motion, and the button gets the direction the stick has.
    const auto stick = [](int x, int y, int buttons) {
        NetPad held;
        held.left_x = static_cast<std::uint8_t>(x);
        held.left_y = static_cast<std::uint8_t>(y);
        held.buttons = static_cast<std::uint16_t>(buttons);
        return tox2::fightControlsPad(1, held);
    };
    for (int i = 0; i < CommandPad::kPressed; ++i) stick(0x80, 0x80, 0);
    stick(0x80, 0xff, 0);
    stick(0x26, 0xda, 0);
    stick(0x00, 0x90, 0);
    result = stick(0x00, 0x90, circle);
    CHECK(result.left_x == 0x00 && result.left_y == 0x90 && result.buttons == (circle | bit(PadButton::L2)));
    // Back on the D-pad becomes a run along the line; the left stick is free run in every direction.
    NetPad back;
    back.buttons = bit(PadButton::Right);
    for (int i = 0; i < 20; ++i) result = tox2::fightControlsPad(1, back);
    tox2::notePlayedPad(1, result);
    CHECK(tox2::runsAlongLine(1) && tox2::holdsDirection(1));
    const NetPad free = stick(0xff, 0x80, 0);
    tox2::notePlayedPad(1, free);
    CHECK((free.buttons & bit(PadButton::L2)) != 0 && !tox2::runsAlongLine(1));
    // Towards the opponent is a held direction from the first frame on, but not together with a button, and neither
    // down nor nothing is one.
    for (const auto& [buttons, holds] : {std::pair{+left, true}, std::pair{left | circle, false},
                                         std::pair{+down, false}, std::pair{0, false}, std::pair{+left, true}}) {
        NetPad held;
        held.buttons = static_cast<std::uint16_t>(buttons);
        tox2::notePlayedPad(1, tox2::fightControlsPad(1, held));
        CHECK(tox2::holdsDirection(1) == holds);
    }
    for (int i = 0; i < 30; ++i) tox2::fightControlsPad(1, {});  // forgets those directions
    // Out of AC the left stick runs along the line too, up and down not at all, and the D-pad as always.
    for (const int x : {0x00, 0x30, 0xd0, 0xff}) {
        const NetPad line = tox2::withoutFreeRun(1, stick(x, 0x20, 0));
        CHECK(line.left_x == (x < 0x80 ? 0x01 : 0xff) && line.left_y == 0x80 && line.buttons == bit(PadButton::L2));
        tox2::notePlayedPad(1, line);
        CHECK(tox2::runsAlongLine(1));
    }
    CHECK(tox2::withoutFreeRun(1, stick(0x90, 0x00, circle)) == [&] {
        NetPad pad;
        pad.buttons = circle;
        return pad;
    }());
    CHECK(tox2::withoutFreeRun(1, result) == result);
    // Nobody else has this: their free run is free run in every direction, and without AC they have none.
    NetPad runs = result;
    runs.left_y = 0x40;
    const NetPad walks = tox2::withoutFreeRun(0, runs);
    CHECK(walks.buttons == 0 && walks.left_x == runs.left_x && walks.left_y == 0x40);
    tox2::notePlayedPad(0, result);
    CHECK(!tox2::runsAlongLine(0) && !tox2::holdsDirection(0) && !tox2::holdsDirection(2));
    NetPad other;
    other.buttons = left;
    CHECK(tox2::fightControlsPad(0, other) == other);
}

// Only the motion itself gets its bonus: not the right stick, with L1 or without.
// The left stick of a fighter with controls of their own, played with everybody's inputs.
void testStickPad() {
    using tox2::StickPad;
    constexpr std::uint16_t kRun = tox2::padButtonBit(PadButton::L2), kArte = tox2::padButtonBit(PadButton::Cross),
                            kAttack = tox2::padButtonBit(PadButton::Circle),
                            kGuard = tox2::padButtonBit(PadButton::Square), kL1 = tox2::padButtonBit(PadButton::L1);
    const auto pad = [](int x, int y, std::uint16_t buttons = 0) {
        NetPad out;
        out.left_x = static_cast<std::uint8_t>(x);
        out.left_y = static_cast<std::uint8_t>(y);
        out.buttons = buttons;
        return out;
    };
    for (const bool right : {true, false}) {
        const int back = right ? 0 : 255, forward = right ? 255 : 0;
        const NetPad runs_back = pad(right ? 1 : 255, 128, kRun);
        // Every way but back goes to the game as it is, for as long as it is held.
        StickPad stick;
        for (const NetPad& way : {pad(forward, 128), pad(128, 0), pad(128, 255), pad(forward, 20), pad(back, 0),
                                  pad(right ? 90 : 166, 128)}) {
            for (int i = 0; i < 40; ++i) CHECK(stick.frame(way, right) == way);
        }
        // Back is the game's for as long as a quick push takes, and a run from then on.
        for (int i = 0; i < StickPad::kQuick; ++i) CHECK(stick.frame(pad(back, 140), right) == pad(back, 140));
        for (int i = 0; i < 40; ++i) CHECK(stick.frame(pad(back, 140), right) == runs_back);
        CHECK(stick.frame({}, right) == NetPad{});
        for (int i = 0; i < 3; ++i) CHECK(stick.frame(pad(back, 128), right) == pad(back, 128));
        CHECK(stick.frame({}, right) == NetPad{});
        // A button keeps its direction, and the run waits for it.
        for (int i = 0; i < 30; ++i) stick.frame(pad(back, 128), right);
        for (const std::uint16_t button : {kArte, kAttack}) {
            for (int i = 0; i < StickPad::kPress + StickPad::kQuick; ++i)
                CHECK(stick.frame(pad(back, 128, button), right) == pad(back, 128, button));
            CHECK(stick.frame(pad(back, 128, button), right).buttons == (button | kRun));
            for (int i = 0; i < 30; ++i) stick.frame(pad(back, 128), right);
        }
        // The guard and L1 have it for as long as they are held.
        for (const std::uint16_t button : {kGuard, kL1}) {
            for (int i = 0; i < 60; ++i) CHECK(stick.frame(pad(back, 128, button), right) == pad(back, 128, button));
        }
        // Free run is the player's own, and never the one along the line.
        for (const int x : {0, 1, 60, 255}) {
            const NetPad free = stick.frame(pad(x, 128, kRun), right);
            CHECK(free.buttons == kRun && free.left_x == x && (free.left_y == 128) == (x == 0 || x == 60));
        }
    }
    // A stick at rest gives none of the signs that a pad can carry next to its middle.
    StickPad rests;
    for (int x = 121; x < 136; ++x) {
        for (int y = 121; y < 136; ++y) CHECK(rests.frame(pad(x, y), true) == NetPad{});
    }

    // The whole way to the game, for both players.
    for (const std::size_t player : {0u, 1u}) {
        tox2::setSecondPlayerOnRight(player == 0);  // the opponent is on the right
        tox2::setFightControls(player, {.stick = true, .launches = true});
        CHECK(tox2::playsWithStick(player) && !tox2::playsWithStick(1 - player) && !tox2::playsWithStick(2));
        const tox2::FighterMoment free{};
        const auto game = [&](const NetPad& held) {
            const NetPad played = tox2::fightControlsPad(player, held, free);
            tox2::notePlayedPad(player, played);
            return played;
        };
        const auto rest = [&] {
            for (int i = 0; i < 40; ++i) game({});
        };
        rest();
        // The arte button with a direction is an arte of the buttons, and nobody sees a motion in it.
        bool asked = false;
        for (int i = 0; i < 4; ++i) {
            const NetPad played = game(pad(128, 0, kArte));
            if ((played.buttons & kArte) == 0) continue;
            asked = true;
            CHECK(played.left_y == 0 && tox2::arteByMotion(player) == false && !tox2::extraArtes(player));
        }
        CHECK(asked);
        rest();
        // A whole circle of the stick with a button at its end is still only that button.
        for (const NetPad& way : {pad(128, 255), pad(218, 218), pad(255, 128)}) game(way);
        for (int i = 0; i < 4; ++i) {
            game(pad(255, 128, kAttack));
            CHECK(!tox2::arteByMotion(player).value_or(false) && !tox2::extraArtes(player));
        }
        rest();
        // L1 with the attack button launches, also while the stick leans to the side; L1 with the arte button knocks
        // away. With up or down it stays the dodge.
        const NetPad launch = tox2::artePlacePad(tox2::kLaunchPlace, true);
        const auto gives = [&](const NetPad& held, const auto& is) {
            bool seen = false;
            for (int i = 0; i < 4; ++i) seen = is(game(held)) || seen;
            rest();
            return seen;
        };
        const auto launches = [&](const NetPad& played) { return played == launch; };
        const auto knocks = [&](const NetPad& played) { return played.buttons == (kL1 | kAttack); };
        CHECK(gives(pad(128, 128, kL1 | kAttack), launches) && gives(pad(255, 150, kL1 | kAttack), launches));
        CHECK(!gives(pad(128, 0, kL1 | kAttack), launches) && !gives(pad(150, 255, kL1 | kAttack), launches));
        CHECK(gives(pad(128, 128, kL1 | kArte), knocks) && gives(pad(128, 0, kL1 | kArte), knocks));
        // While they are pressed the stick stands in the middle for them, however the player holds it, so no step may
        // come of that. The dodge and everything else leave the stick alone.
        const auto takesStick = [&](const NetPad& held) {
            game(held);
            return tox2::strongTakesStick(player);
        };
        CHECK(!takesStick(pad(255, 128)) && !takesStick(pad(255, 128, kL1)));
        for (int i = 0; i < 12; ++i) CHECK(takesStick(pad(255, 150, kL1 | kAttack)));
        CHECK(!tox2::strongTakesStick(1 - player) && !tox2::strongTakesStick(2));
        CHECK(!takesStick(pad(255, 128, kL1)));
        rest();
        for (int i = 0; i < 4; ++i) CHECK(takesStick(pad(0, 128, kL1 | kArte)));
        rest();
        for (int i = 0; i < 4; ++i) CHECK(!takesStick(pad(128, 0, kL1 | kAttack)));
        rest();
        for (int i = 0; i < 4; ++i) CHECK(!takesStick(pad(255, 128, kArte)));
        rest();
        for (int i = 0; i < 4; ++i) CHECK(!takesStick(pad(128, 128, kArte)));
        rest();
        for (int i = 0; i < 4; ++i) CHECK(!takesStick(pad(128, 128, kAttack)));
        rest();
        // The button of the launch still counts as held afterwards, which is what the end of a chase goes by.
        for (int i = 0; i < 20; ++i) {
            game(pad(128, 128, kL1 | kAttack));
            CHECK(tox2::holdsAttack(player) == (i >= tox2::StrongButtons::kPressed));
        }
        game({});
        CHECK(!tox2::holdsAttack(player));
        rest();
        // A press during an attack waits until the attack lets the next one in.
        const auto attacking = [&](const NetPad& held, bool listens) {
            tox2::FighterMoment moment;
            moment.attacking = true;
            moment.listens = listens;
            moment.free = false;
            return tox2::fightControlsPad(player, held, moment).buttons;
        };
        for (int i = 0; i < 3; ++i) CHECK((attacking(pad(128, 128, kArte), false) & kArte) == 0);
        for (int i = 0; i < 5; ++i) CHECK(attacking({}, false) == 0);
        bool comes = false;
        for (int i = 0; i < 6; ++i) comes = (attacking({}, true) & kArte) != 0 || comes;
        CHECK(comes);
        rest();
        // Holding back is the run along the line, for the camera and without AC too; any other free run ends there.
        for (int i = 0; i < 30; ++i) game(pad(0, 128));
        CHECK(tox2::runsAlongLine(player) && !tox2::holdsDirection(player));
        const NetPad back = game(pad(0, 128));
        CHECK(tox2::withoutFreeRun(player, back) == back &&
              tox2::withoutFreeRun(player, game(pad(0, 128, kRun))) == back);
        CHECK((tox2::withoutFreeRun(player, game(pad(255, 128, kRun))).buttons & kRun) == 0);
        CHECK(!tox2::runsAlongLine(player));
        rest();
        tox2::setFightControls(player, {});
        game({});
        CHECK(!tox2::playsWithStick(player));
        for (int i = 0; i < 30; ++i) CHECK(game(pad(0, 128)) == pad(0, 128));
        CHECK(!tox2::runsAlongLine(player));
        rest();
    }
    tox2::setSecondPlayerOnRight(true);
}

void testMotionBonus() {
    const auto bit = [](PadButton button) { return static_cast<int>(tox2::padButtonBit(button)); };
    const auto held = [](int buttons) {
        NetPad pad;
        pad.buttons = static_cast<std::uint16_t>(buttons);
        return pad;
    };
    // What the game sees over these frames: whether an arte came, and whether from a motion.
    const auto plays = [](std::size_t player, const NetPad& pad, int frames) {
        std::optional<bool> seen;
        for (int i = 0; i < frames; ++i) {
            tox2::notePlayedPad(player, tox2::fightControlsPad(player, pad));
            if (const auto by_motion = tox2::arteByMotion(player)) seen = by_motion;
        }
        return seen;
    };
    const int down = bit(PadButton::Down), right = bit(PadButton::Right), cross = bit(PadButton::Cross);
    tox2::setSecondPlayerOnRight(true);
    for (std::size_t place = 0; place < tox2::kArtePlaces; ++place) {
        tox2::setFightControls(0, {.commands = on(place, "236a"), .dpad = true});
        for (const int buttons : {0, down, down | right, right}) CHECK(!plays(0, held(buttons), 3));
        CHECK(plays(0, held(right | cross), 30) == true);
        for (const int with_l1 : {0, bit(PadButton::L1)}) {
            for (const int direction : {0, right, down, bit(PadButton::Up)}) {
                // The arte button with a direction is no arte for her, but the right stick is.
                CHECK(!plays(0, held(with_l1 | direction | cross), 60));
            }
            NetPad right_stick = held(with_l1);
            right_stick.right_y = 0x00;
            CHECK(!plays(0, held(with_l1), 60));
            CHECK(plays(0, right_stick, 3) == false);
        }
    }
    // The stick of somebody without these controls can rest there too.
    NetPad resting = held(cross);
    resting.left_x = resting.left_y = 0x7f;
    tox2::setFightControls(1, {});
    CHECK(!plays(1, {}, 1));
    CHECK(plays(1, resting, 3) == false && !tox2::arteByMotion(2));
    tox2::setFightControls(0, {});
    CHECK(!plays(0, {}, 1));
}

// L1 and the attack button launches, L1 and the arte button knocks away, and holding either one brings the Finisher.
void testStrongButtons() {
    const auto bits = [](std::initializer_list<PadButton> buttons) {
        int all = 0;
        for (const PadButton button : buttons) all |= tox2::padButtonBit(button);
        return all;
    };
    const int l1 = bits({PadButton::L1}), attack = bits({PadButton::Circle}), arte = bits({PadButton::Cross}),
              guard = bits({PadButton::Square}), up = bits({PadButton::Up}), right = bits({PadButton::Right});
    const auto play = [](int buttons) {
        NetPad pad;
        pad.buttons = static_cast<std::uint16_t>(buttons);
        const NetPad seen = tox2::fightControlsPad(0, pad);
        tox2::notePlayedPad(0u, seen);
        return seen;
    };
    // The buttons the game sees in the first frame of a press, after some frames of nothing.
    const auto press = [&](int buttons) {
        for (int i = 0; i < 20; ++i) play(0);
        return play(buttons);
    };
    const auto rests = [](const NetPad& pad) { return pad.left_x == 0x80 && pad.left_y == 0x80; };
    tox2::setSecondPlayerOnRight(true);
    tox2::setFightControls(0, {.dpad = true, .launches = true});
    const NetPad launch = press(l1 | attack);
    CHECK(launch == tox2::artePlacePad(tox2::kLaunchPlace, true) && launch.buttons == (l1 | arte) && rests(launch));
    for (int i = 0; i < 10; ++i) play(l1 | attack);
    // After that the game sees no button for it any more, but the fight still knows that it is held, also without L1.
    CHECK(play(l1 | attack).buttons == l1 && tox2::holdsAttack(0));
    CHECK(play(attack).buttons == l1 && tox2::holdsAttack(0));
    CHECK(play(attack | guard).buttons == (l1 | guard) && tox2::holdsAttack(0));
    CHECK(play(0).buttons == 0 && !tox2::holdsAttack(0));
    CHECK(play(attack).buttons == attack);  // a press of its own
    // With the arte button, in any direction, it is the game's strong attack for as long as the button is held.
    for (const int direction : {0, right, up}) {
        const NetPad knock = press(l1 | arte | direction);
        CHECK(knock.buttons == (l1 | attack) && rests(knock) && tox2::holdsAttack(0));
    }
    for (int i = 0; i < 10; ++i) play(arte);
    CHECK((play(arte).buttons & attack) != 0 && tox2::holdsAttack(0));
    CHECK(play(0).buttons == 0 && !tox2::holdsAttack(0));
    // Left or right does not matter, and in the air no direction does.
    const NetPad above = [&] {
        NetPad held;
        held.buttons = static_cast<std::uint16_t>(l1 | attack | up);
        for (int i = 0; i < 20; ++i) tox2::fightControlsPad(0, {}, {.in_air = true});
        return tox2::fightControlsPad(0, held, {.in_air = true});
    }();
    CHECK(press(l1 | attack | right) == launch && above == launch);
    // The dodge stays, and so does everything without L1.
    const NetPad dodge = press(l1 | attack | up);
    CHECK((dodge.buttons & (l1 | attack | arte)) == (l1 | attack) && dodge.left_y != 0x80);
    CHECK(press(attack).buttons == attack && press(arte).buttons == 0);
    // Without a launch nothing changes.
    tox2::setFightControls(0, {.dpad = true});
    CHECK(press(l1 | attack).buttons == (l1 | attack) && (press(l1 | arte).buttons & (attack | arte)) == 0);
    tox2::setFightControls(0, {});
    play(0);
}

// Two taps of a direction are a step, which is a flick of the stick, and holding the second one goes on in free run.
void testDash() {
    using tox2::MovePad;
    const auto pressed = [](PadButton button) {
        NetPad pad;
        pad.buttons = tox2::padButtonBit(button);
        return pad;
    };
    const auto running = [](const NetPad& pad) { return (pad.buttons & tox2::padButtonBit(PadButton::L2)) != 0; };
    const auto hold = [](MovePad& reader, const NetPad& pad, int frames, bool right = true) {
        NetPad last;
        for (int i = 0; i < frames; ++i) last = reader.frame(pad, right);
        return last;
    };
    constexpr bool kRight = true;  // where the opponent is
    for (const PadButton way : {PadButton::Left, PadButton::Right}) {
        const NetPad far = tox2::movePad(pressed(way));
        MovePad reader;
        // The first press walks towards the opponent, and never as a flick. Away from them it runs at once.
        for (int i = 0; i < 5; ++i) {
            const NetPad pad = reader.frame(pressed(way), kRight);
            if (way == PadButton::Right) {
                CHECK(pad.left_x > 0x80 && pad.left_x < 0xe0 && pad.buttons == 0);
            } else {
                CHECK(running(pad) && pad.left_x == far.left_x && pad.left_y == 0x80);
            }
        }
        // However long it is held, letting it go is none either.
        if (way == PadButton::Right) {
            MovePad runs;
            for (int i = 0; i < 40; ++i) CHECK(runs.frame(pressed(way), kRight).left_x < 0xe0);
        }
        CHECK(hold(reader, {}, 5) == NetPad{});
        for (int i = 0; i < MovePad::kFlick; ++i) CHECK(reader.frame(pressed(way), kRight) == far);
        for (int i = 0; i < MovePad::kFlickEnds; ++i) CHECK(reader.frame(pressed(way), kRight) == NetPad{});
        const NetPad pad = hold(reader, pressed(way), 40, kRight);
        CHECK(running(pad) && pad.left_x == far.left_x);
        CHECK(reader.frame({}, kRight) == NetPad{});
        // Holding it was no tap, so the next press is no dash.
        CHECK(reader.frame(pressed(way), kRight) != far);
    }
    // A tap that was too long, a pause that was too long, another direction in between.
    const auto dashes = [&](MovePad& reader) { return running(hold(reader, pressed(PadButton::Right), 10)); };
    MovePad slow;
    hold(slow, pressed(PadButton::Right), 20);
    hold(slow, {}, 3);
    CHECK(!dashes(slow));
    hold(slow, {}, 20);
    CHECK(!dashes(slow));
    hold(slow, {}, 3);
    hold(slow, pressed(PadButton::Left), 3);
    hold(slow, {}, 3);
    CHECK(!dashes(slow));
    hold(slow, pressed(PadButton::Down), 3);
    CHECK(!dashes(slow));
    // While she recovers from a dash the next one waits for as long as its direction is held, and she runs until then.
    const auto next = [&](MovePad& reader, const NetPad& pad, int frames, bool recovers) {
        NetPad last;
        for (int i = 0; i < frames; ++i) last = reader.frame(pad, kRight, false, recovers);
        return last;
    };
    for (const PadButton way : {PadButton::Left, PadButton::Right}) {
        const NetPad far = tox2::movePad(pressed(way));
        NetPad runs = far;
        runs.buttons = tox2::padButtonBit(PadButton::L2);
        MovePad waits;
        next(waits, pressed(way), 3, true);
        next(waits, {}, 3, true);
        for (int i = 0; i < 15; ++i) CHECK(waits.frame(pressed(way), kRight, false, true) == runs);
        for (int i = 0; i < MovePad::kFlickEnds; ++i) CHECK(waits.frame(pressed(way), kRight) == NetPad{});
        for (int i = 0; i < MovePad::kFlick; ++i) CHECK(waits.frame(pressed(way), kRight, false, i > 0) == far);
        for (int i = 0; i < MovePad::kFlickEnds; ++i) CHECK(next(waits, pressed(way), 1, true) == NetPad{});
        // It comes once, however long she recovers after that.
        CHECK(next(waits, pressed(way), 20, true) == runs && next(waits, pressed(way), 20, false) == runs);
        // Another dash the same way does not wait, on the D-pad and with the stick in free run.
        const std::array<int, 2> dashed{static_cast<int>(far.left_x) - 0x80, 0};
        MovePad chains;
        next(chains, pressed(way), 3, true);
        next(chains, {}, 3, true);
        CHECK(chains.frame(pressed(way), kRight, false, true, dashed) == far);
        const auto stick_dashes = [&](const std::array<int, 2>& last) {
            MovePad reader;
            NetPad stick;
            stick.left_x = far.left_x;
            bool came = false;
            for (const NetPad& pad : {stick, NetPad{}, stick}) {
                for (int i = 0; i < 3; ++i)
                    came |= (reader.frame(pad, kRight, false, true, last).buttons &
                             tox2::padButtonBit(PadButton::Square)) != 0;
            }
            return came;
        };
        CHECK(stick_dashes(dashed) && !stick_dashes({-dashed[0], 0}) && !stick_dashes({0, 0x7f}));
        // Whoever lets go gets none.
        MovePad forgets;
        next(forgets, pressed(way), 3, false);
        next(forgets, {}, 3, false);
        next(forgets, pressed(way), 5, true);
        for (int i = 0; i < 20; ++i) CHECK(forgets.frame({}, kRight) == NetPad{});
    }
    // Forward, back, forward is a command and no dash.
    MovePad motions;
    for (const PadButton way : {PadButton::Right, PadButton::Left, PadButton::Right}) {
        CHECK(running(hold(motions, pressed(way), 5)) == (way == PadButton::Left));
        hold(motions, {}, 1);
    }
    // Down moves nobody, and with a button up and down are its direction.
    MovePad upright;
    CHECK(hold(upright, pressed(PadButton::Down), 9) == NetPad{});
    CHECK(upright.frame(pressed(PadButton::Up), true) == NetPad{});
    NetPad launcher = pressed(PadButton::Up);
    launcher.buttons |= tox2::padButtonBit(PadButton::Circle);
    CHECK(upright.frame(launcher, true) == tox2::movePad(launcher));
    // Held away from the opponent, she turns round and runs; with another button it is a direction for that button.
    for (const bool right : {true, false}) {
        const PadButton away = right ? PadButton::Left : PadButton::Right;
        MovePad back;
        CHECK(running(back.frame(pressed(away), right)));
        CHECK(running(hold(back, pressed(away), 20, right)));
        NetPad attack = pressed(away);
        attack.buttons |= tox2::padButtonBit(PadButton::Circle);
        CHECK(!running(back.frame(attack, right)));
        CHECK(!running(hold(back, pressed(away), 20, !right)));
        // The button stays down longer than its press lasts: she runs, and does not stand there or walk backwards.
        MovePad held;
        CHECK(!running(hold(held, attack, MovePad::kPress, right)));
        CHECK(running(hold(held, attack, 2, right)));
        NetPad with_l1 = attack;
        with_l1.buttons |= tox2::padButtonBit(PadButton::L1);
        CHECK(running(held.frame(with_l1, right)));  // L1 is no button that takes a direction
        // A second button gets the direction again, the one towards the opponent keeps it, and so does a guard.
        NetPad second = attack;
        second.buttons |= tox2::padButtonBit(PadButton::Triangle);
        CHECK(held.frame(second, right) == tox2::movePad(second));
        NetPad towards = pressed(right ? PadButton::Right : PadButton::Left);
        towards.buttons |= tox2::padButtonBit(PadButton::Circle);
        CHECK(hold(held, towards, 30, right) == tox2::movePad(towards));
        NetPad guard = pressed(away);
        guard.buttons |= tox2::padButtonBit(PadButton::Square);
        CHECK(hold(held, guard, 30, right) == tox2::movePad(guard));
    }
}

// In free run the stick twice quickly in one direction is the dash, which is the guard button for the game.
void testStickDash() {
    using tox2::MovePad;
    const auto stickAt = [](int x, int y) {
        NetPad pad;
        pad.left_x = static_cast<std::uint8_t>(0x80 + x);
        pad.left_y = static_cast<std::uint8_t>(0x80 + y);
        return pad;
    };
    // Holds the stick there for so many frames; in which ones the game gets the guard button.
    const auto guards = [](MovePad& reader, const NetPad& pad, int frames, bool recovers = false) {
        std::string seen;
        for (int i = 0; i < frames; ++i) {
            const NetPad out = reader.frame(pad, true, true, recovers);
            const bool runs = (out.buttons & tox2::padButtonBit(PadButton::L2)) != 0;
            const bool guard = (out.buttons & tox2::padButtonBit(PadButton::Square)) != 0;
            CHECK(runs == (pad.left_x != 0x80 || pad.left_y != 0x80) && (!guard || runs));
            seen += guard ? 'g' : '.';
        }
        return seen;
    };
    const std::string none(20, '.'), dash = "..ggg...............";
    for (const auto& [x, y] : {std::pair{0x7f, 0}, std::pair{0, -0x7f}, std::pair{-0x5a, 0x5a}}) {
        MovePad reader;
        CHECK(guards(reader, stickAt(x, y), 5) == ".....");
        CHECK(guards(reader, {}, 5) == ".....");
        CHECK(guards(reader, stickAt(x, y), 20) == dash);
        // Whoever stayed out ran, and the next time is no dash.
        CHECK(guards(reader, {}, 5) == ".....");
        CHECK(guards(reader, stickAt(x, y), 20) == none);
        // A pause that was too long.
        MovePad slow;
        guards(slow, stickAt(x, y), 5);
        guards(slow, {}, 20);
        CHECK(guards(slow, stickAt(x, y), 20) == none);
        // Another direction.
        MovePad turns;
        guards(turns, stickAt(x, y), 5);
        guards(turns, {}, 5);
        CHECK(guards(turns, stickAt(-y, x), 5) == ".....");
        // Two dashes one after the other.
        MovePad twice;
        guards(twice, stickAt(x, y), 5);
        guards(twice, {}, 5);
        CHECK(guards(twice, stickAt(x, y), 6) == "..ggg.");
        guards(twice, {}, 5);
        CHECK(guards(twice, stickAt(x, y), 6) == "..ggg.");
    }
    // The next one waits for the end of the last one while the stick stays out, and it comes once.
    MovePad waits;
    guards(waits, stickAt(0x7f, 0), 5);
    guards(waits, {}, 5);
    CHECK(guards(waits, stickAt(0x7f, 0), 15, true) == std::string(15, '.'));
    CHECK(guards(waits, stickAt(0x7f, 0), 1) == "g" && guards(waits, stickAt(0x7f, 0), 5, true) == "gg...");
    CHECK(guards(waits, stickAt(0x7f, 0), 20) == none);
    // A little off is the same direction, and the guard button itself goes through.
    MovePad off;
    guards(off, stickAt(0x7f, 0), 4);
    guards(off, {}, 4);
    CHECK(guards(off, stickAt(0x6e, 0x3f), 20) == dash);
    NetPad guard = stickAt(0x7f, 0);
    guard.buttons = tox2::padButtonBit(PadButton::Square);
    MovePad button;
    CHECK(guards(button, guard, 3) == "ggg");
}

// After a dash nothing comes out for a while but an arte, and she can only run on the way she dashed.
void testDashRecovery() {
    using tox2::DashRecovery;
    constexpr std::uint32_t kStands = 3u, kRuns = 4u, kStops = 6u, kLands = 9u, kStep = 0xfu, kBackstep = 0x10u;
    constexpr int kWhole = static_cast<int>(tox2::kDashFrames + DashRecovery::kFrames);
    constexpr int kRun = tox2::padButtonBit(PadButton::L2), kGuard = tox2::padButtonBit(PadButton::Square),
                  kAttack = tox2::padButtonBit(PadButton::Circle), kArte = tox2::padButtonBit(PadButton::Cross),
                  kL1 = tox2::padButtonBit(PadButton::L1);
    const auto pad = [](int x, int y, int buttons = 0) {
        NetPad made;
        made.left_x = static_cast<std::uint8_t>(0x80 + x);
        made.left_y = static_cast<std::uint8_t>(0x80 + y);
        made.buttons = static_cast<std::uint16_t>(buttons);
        return made;
    };
    const NetPad nothing{}, right = pad(0x7f, 0), left = pad(-0x7f, 0);
    // One frame: the game reads the pad, and then the fight goes on. What the game got of it.
    const auto plays = [](DashRecovery& dash, const NetPad& held, std::uint32_t action, int frame) {
        const NetPad given = dash.pad(held, false);
        dash.frame(action, static_cast<std::uint32_t>(frame));
        return given;
    };
    // A flick of the stick and so many frames of the step that comes of it.
    const auto dashed = [&](const NetPad& flick, int frames) {
        DashRecovery dash;
        for (int i = 0; i < 3; ++i) plays(dash, flick, kStands, i);
        plays(dash, nothing, kStands, 3);
        CHECK(!dash.on());
        for (int i = 0; i < frames; ++i) plays(dash, nothing, kStep, i);
        return dash;
    };
    const auto after = [](const DashRecovery& dash, const NetPad& held, bool warps = false) {
        return DashRecovery(dash).pad(held, warps);
    };

    // Without a dash every pad goes through as it is.
    DashRecovery none;
    for (const NetPad& held : {nothing, right, pad(-0x7f, 1, kRun | kGuard | kAttack | kArte), pad(0, 0, kGuard)})
        CHECK(plays(none, held, kRuns, 0) == held && !none.on() && none.canDash());

    // The step takes her along for eight frames, and she recovers for twelve.
    for (int frames = 1; frames < 34; ++frames) CHECK(dashed(right, frames).on() == (frames < kWhole));
    for (const int frames : {1, 8, kWhole - 1}) {
        const DashRecovery dash = dashed(right, frames);
        // No guard, no jump, and a dash only the way the last one went.
        CHECK(after(dash, pad(0, 0, kGuard)) == nothing && after(dash, pad(0, -0x7f, kGuard)) == nothing);
        for (const int run : {0, kRun}) {
            CHECK(after(dash, pad(0x7f, 1, run | kGuard)) == pad(0x7f, 1, run | kGuard));
            CHECK(after(dash, pad(-0x7f, 1, run | kGuard)) == nothing);
        }
        const auto dashesTo = [&](int x) {
            DashRecovery next = dash;
            next.pad(pad(x, 0, kRun | kGuard), false);
            CHECK(next.canDash() != next.refuses());
            return next.canDash();
        };
        CHECK(!dash.refuses() && dashesTo(0x7f) && !dashesTo(-0x7f));
        // Every attack, whatever its direction.
        for (const int attack : {kAttack, kL1 | kAttack}) {
            for (const int x : {0, 0x7f, -0x7f}) CHECK(after(dash, pad(x, 0, attack)) == pad(x, 0, attack));
        }
        // Every arte, whatever its direction, and the launch.
        for (std::size_t place = 0; place < tox2::kArtePlaces; ++place) {
            for (const bool side : {true, false}) {
                const NetPad arte = tox2::artePlacePad(place, side), motion = tox2::motionPad(place, side);
                CHECK(after(dash, arte) == arte && after(dash, motion) == motion);
            }
        }
        // She runs on, also a little to the side, and stays where she is for any other direction.
        for (const auto& [x, y] : {std::pair{0x7f, 0}, std::pair{0x58, 0}, std::pair{0x7f, 1}, std::pair{0x5a, 0x59},
                                   std::pair{0x5a, -0x59}})
            CHECK(after(dash, pad(x, y, kRun)) == pad(x, y, kRun));
        for (const auto& [x, y] : {std::pair{-0x7f, 0}, std::pair{0, 0x7f}, std::pair{0, -0x7f}, std::pair{0x59, 0x5a},
                                   std::pair{-0x5a, 0x5a}})
            CHECK(after(dash, pad(x, y, kRun)) == nothing && after(dash, pad(x, y)) == nothing);
        // An arte that does not come out is no way round that.
        CHECK(after(dash, pad(-0x7f, 0, kRun | kArte)) == pad(-0x7f, 0, kArte));
        NetPad right_stick = pad(-0x7f, 0, kRun);
        right_stick.right_y = 0x00;
        NetPad only = right_stick;
        only.left_x = 0x80;
        only.buttons = 0;
        CHECK(after(dash, right_stick) == only);
        // In a chase the guard button is the warp.
        CHECK(after(dash, pad(0, 0, kGuard | kAttack), true) == pad(0, 0, kGuard | kAttack));
        CHECK(after(dash, pad(0, 0, kGuard | kAttack)) == pad(0, 0, kAttack));
    }

    // An arte that came out ends it, and so does a hit. Running on, stopping and standing do not.
    for (const std::uint32_t action : {0x11u, 0x12u, 0x13u, 0x17u, 0x28u}) {
        DashRecovery dash = dashed(right, 5);
        dash.frame(action, 0u);
        CHECK(!dash.on() && after(dash, pad(0, 0, kGuard)) == pad(0, 0, kGuard));
    }
    for (const std::uint32_t action : {kStands, kRuns, kStops}) {
        DashRecovery dash = dashed(right, 8);
        for (int i = 0; i < static_cast<int>(DashRecovery::kFrames); ++i) {
            CHECK(dash.on() && after(dash, pad(-0x7f, 0, kRun)) == nothing);
            plays(dash, pad(0x7f, 0, kRun), action, i);
        }
        CHECK(!dash.on() && after(dash, pad(-0x7f, 0, kRun)) == pad(-0x7f, 0, kRun));
    }

    // A backstep takes her along until she lands. From then on she may run on away from the opponent, but not back.
    DashRecovery back;
    for (int i = 0; i < 3; ++i) plays(back, left, kStands, i);
    plays(back, nothing, kStands, 3);
    for (int i = 0; i < 16; ++i) plays(back, nothing, kBackstep, i);
    for (int i = 0; i < static_cast<int>(DashRecovery::kFrames); ++i) {
        CHECK(back.on() && after(back, right) == nothing && after(back, pad(-0x7f, 0, kRun)) == pad(-0x7f, 0, kRun));
        plays(back, nothing, kLands, i);
    }
    CHECK(!back.on() && after(back, right) == right);

    // Where the dash went: where the stick was let go, whatever comes before the first frame of the step, or where it
    // is when the guard button goes down. Every dash has its own.
    DashRecovery turns;
    for (int i = 0; i < 3; ++i) plays(turns, right, kStands, i);
    plays(turns, nothing, kStands, 3);
    CHECK(plays(turns, pad(-0x7f, 0, kRun), kStep, 0) == pad(-0x7f, 0, kRun));  // no frame of the step yet
    CHECK(after(turns, pad(-0x7f, 0, kRun)) == nothing && after(turns, pad(0x7f, 0, kRun)) == pad(0x7f, 0, kRun));
    for (int i = 1; i < 30; ++i) plays(turns, nothing, kStep, i);
    for (int i = 30; i < 33; ++i) plays(turns, left, kStep, i);
    plays(turns, nothing, kStep, 33);
    plays(turns, nothing, kStep, 0);
    CHECK(turns.on() && after(turns, pad(0x7f, 0, kRun)) == nothing && after(turns, left) == left);
    DashRecovery aimed;
    for (int i = 0; i < 9; ++i) plays(aimed, right, kStands, i);
    for (int i = 0; i < 9; ++i) plays(aimed, pad(0, -0x7f, kRun), kRuns, i);
    plays(aimed, pad(0, -0x7f, kRun | kGuard), kRuns, 9);
    plays(aimed, pad(0x20, -0x7a, kRun), kStep, 0);
    CHECK(after(aimed, pad(0, -0x7f, kRun)) == pad(0, -0x7f, kRun) && after(aimed, pad(0x7f, 0, kRun)) == nothing);

    // A guard button that stays down since the dash does not dash again, whichever way. One pressed shortly before the
    // end does.
    const auto dashesAgain = [&](int pressed) {
        DashRecovery dash = dashed(right, 0);
        for (int i = 0; i <= kWhole; ++i) plays(dash, pad(-0x7f, 0, i >= pressed ? kRun | kGuard : kRun), kStep, i);
        CHECK(!dash.on() && after(dash, pad(0, 0, kGuard)) == pad(0, 0, kGuard));
        return dash.canDash();
    };
    CHECK(!dashesAgain(0) && !dashesAgain(kWhole - static_cast<int>(DashRecovery::kEarly)));
    CHECK(dashesAgain(kWhole - static_cast<int>(DashRecovery::kEarly) + 1) && dashesAgain(kWhole));

    // Where the fight stands still a menu may be reading the pad.
    DashRecovery paused = dashed(right, 3);
    const NetPad confirms = pad(0, 0, kGuard);
    CHECK(paused.pad(confirms, false) == nothing && paused.pad(confirms, false) == nothing);
    CHECK(paused.pad(confirms, false) == confirms && paused.pad(confirms, false) == confirms);
    paused.frame(kStep, 3u);
    CHECK(paused.pad(confirms, false) == nothing);
}

// Up is the jump: guard and up for the game, after the time in which an attack can still make it the launcher.
void testJump() {
    using tox2::MovePad;
    const auto held = [](std::initializer_list<PadButton> buttons) {
        NetPad pad;
        for (const PadButton button : buttons) pad.buttons |= tox2::padButtonBit(button);
        return pad;
    };
    constexpr auto kUp = PadButton::Up, kSquare = PadButton::Square, kCircle = PadButton::Circle;
    const auto jumps = [&](const NetPad& pad, int way) {
        return pad.buttons == tox2::padButtonBit(kSquare) && pad.left_y == 0x01 && pad.left_x == 0x80 + way * 0x7f;
    };
    // Plays `pad` for so many frames; how many of them are the jump, and in which one it starts.
    struct Seen {
        int first = -1, frames = 0;
        bool operator==(const Seen&) const = default;
    };
    const auto plays = [&](MovePad& reader, const NetPad& pad, int frames, bool can_jump, int way = 0) {
        Seen seen;
        for (int i = 0; i < frames; ++i) {
            const NetPad out = reader.frame(pad, true, can_jump);
            if (jumps(out, way) && seen.frames++ == 0) seen.first = i;
            CHECK(jumps(out, way) || out == NetPad{} || pad.buttons != tox2::padButtonBit(kUp));
        }
        return seen;
    };
    const Seen never{}, waited{.first = MovePad::kCrouch, .frames = MovePad::kJump};
    MovePad reader;
    CHECK(plays(reader, held({kUp}), 25, true) == waited);
    // In the air there is none, and whoever still holds up jumps again after the landing.
    CHECK(plays(reader, held({kUp}), 40, false) == never);
    CHECK(plays(reader, held({kUp}), 10, true) == (Seen{.first = 0, .frames = MovePad::kJump}));
    // A short tap is a jump too, with its direction.
    for (const auto& [way, side] : {std::pair{-1, PadButton::Left}, std::pair{1, PadButton::Right}}) {
        MovePad tapped;
        CHECK(plays(tapped, held({kUp, side}), 3, true, way) == never);
        CHECK(plays(tapped, {}, 20, true, way) == (Seen{.first = 0, .frames = MovePad::kJump}));
        MovePad further;
        CHECK(plays(further, held({kUp, side}), 25, true, way) == waited);
    }
    // An attack within the crouch is the launcher, and no jump comes after it while up stays down.
    for (int before = 0; before < MovePad::kCrouch; ++before) {
        MovePad launcher;
        CHECK(plays(launcher, held({kUp}), before, true) == never);
        CHECK(launcher.frame(held({kUp, kCircle}), true, true) == tox2::movePad(held({kUp, kCircle})));
        CHECK(plays(launcher, held({kUp}), 40, true) == never);
        CHECK(plays(launcher, {}, 5, true) == never);
        CHECK(plays(launcher, held({kUp}), 25, true) == waited);
    }
    // Down and then up is a motion, guard and up is the game's own jump, and the left stick runs.
    MovePad motion;
    plays(motion, held({PadButton::Down}), 5, true);
    CHECK(plays(motion, held({kUp}), 40, true) == never);
    MovePad guard;
    CHECK(guard.frame(held({kUp, kSquare}), true, true) == tox2::movePad(held({kUp, kSquare})));
    NetPad runs = held({kUp});
    runs.left_x = 0xff;
    MovePad running;
    for (int i = 0; i < 20; ++i) CHECK(running.frame(runs, true, true) == tox2::movePad(runs));
}

}  // namespace

// R1 is a button of the fight only for whoever has the extra pickup.
void testPickupButton() {
    constexpr std::uint16_t kR1 = tox2::padButtonBit(PadButton::R1);
    for (const std::size_t player : {0u, 1u}) {
        const auto holds = [&](std::uint16_t buttons) {
            tox2::notePlayedPad(player, {.buttons = buttons});
            return tox2::holdsPickup(player);
        };
        tox2::setFightControls(player, {});
        CHECK(!tox2::picksUpWithR1(player) && !holds(kR1));
        tox2::setFightControls(player, {.extra_pickup = true});
        CHECK(tox2::picksUpWithR1(player) && !tox2::picksUpWithR1(1 - player) && !tox2::picksUpWithR1(2));
        CHECK(holds(kR1) && holds(static_cast<std::uint16_t>(0xffff)) && !tox2::holdsPickup(1 - player));
        CHECK(!holds(0) && !holds(static_cast<std::uint16_t>(~kR1)) && !tox2::holdsPickup(2));
        tox2::setFightControls(player, {});
        CHECK(!holds(kR1));
    }
}

// R2 and the arte button as the game gets them, for whoever plays.
void testAlteredButton() {
    constexpr std::uint16_t kR2 = tox2::padButtonBit(PadButton::R2), kArte = tox2::padButtonBit(PadButton::Cross);
    for (const std::size_t player : {0u, 1u}) {
        tox2::notePlayedPad(1 - player, {});
        tox2::notePlayedPad(player, {.buttons = kArte});
        CHECK(tox2::holdsArte(player) && !tox2::holdsArte(1 - player) && !tox2::holdsArte(2));
        tox2::notePlayedPad(player, {.buttons = static_cast<std::uint16_t>(~kArte)});
        CHECK(!tox2::holdsArte(player));
        tox2::notePlayedPad(1 - player, {});
        tox2::notePlayedPad(player, {.buttons = kR2});
        CHECK(tox2::holdsR2(player) && !tox2::holdsR2(1 - player) && !tox2::holdsR2(2));
        tox2::notePlayedPad(player, {.buttons = static_cast<std::uint16_t>(~kR2)});
        CHECK(!tox2::holdsR2(player));
        tox2::notePlayedPad(player, {});
    }
}

int main() {
    testAlteredButton();
    testText();
    testEveryMotion();
    testNothingElseChanges();
    testSkippedDiagonal();
    testButtons();
    testFreshMotions();
    testArteAfterArte();
    testReadyPlaces();
    testPressQueue();
    testLongerWins();
    testWalkingFirst();
    testMovePad();
    testDash();
    testStickDash();
    testDashRecovery();
    testJump();
    testExtraPlaces();
    testThroughToTheGame();
    testMotionLeavesNoStep();
    testStrongAttackOnTheRun();
    testPlayers();
    testStickPad();
    testMotionBonus();
    testStrongButtons();
    testPickupButton();
    std::printf("arte command tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
