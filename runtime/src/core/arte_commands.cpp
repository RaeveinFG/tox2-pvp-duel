#include "core/arte_commands.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <utility>

#include "core/versus_rules.h"
#include "input/pad_buttons.h"

namespace tox2 {
namespace {

constexpr std::uint8_t kMiddle = 0x80;
constexpr int kFullStick = 127;
constexpr int kFarEnough = 64;  // of 127; a stick at rest is never quite in the middle
constexpr std::uint8_t kNoDirection = 5;
// Of kFullStick: a stick that was never further out is no step for the game when it is let go (see MovePad::kGentle).
constexpr int kNoStep = kFullStick * MovePad::kGentle / 100 + 1;
constexpr std::uint8_t gently(std::uint8_t axis) {
    return static_cast<std::uint8_t>(kMiddle + (static_cast<int>(axis) - kMiddle) * MovePad::kGentle / 100);
}
// The left stick at rest in the pad of a motion. movePad() never gives this value unless the player runs.
constexpr std::uint8_t kMotionRest = kMiddle - 1;
// And so far below it stands the right stick while the arte button is still down after it has given a command.
constexpr std::uint8_t kArteKept = kMiddle - 1;
// The same on the extra places, a value for each eight of them. All three are far inside of what the game takes for a
// stick at rest.
constexpr std::array<std::uint8_t, kExtraPlaces / kButtonPlaces> kExtraRest{kMiddle - 2, kMiddle - 3};

struct Motion {
    std::string_view digits;  // as shown
    std::string_view steps;   // what has to be found, in this order: the same, and 5 where the stick is let go
    int frames;               // from the last moment of the first direction to the button
};

// The game the motions come from gives the short ones 16 of these frames, which is tight on a pad, so they get 24. The
// ones with two opposite directions keep the 16: turning round and attacking would be one of them too often.
constexpr std::array<Motion, kArteMotions> kMotions{{
        {"22", "252", 24},
        {"64", "64", 16},
        {"46", "46", 16},
        {"236", "236", 24},
        {"214", "214", 24},
        {"28", "28", 16},
        {"623", "623", 24},
        {"421", "421", 24},
        {"646", "646", 24},
        {"464", "464", 24},
        {"412364", "412364", 42},
        {"632146", "632146", 42},
        {"2363214", "2363214", 42},
        {"2141236", "2141236", 50},
        {"236236", "236236", 50},
        {"214214", "214214", 42},
}};

constexpr std::string_view kButtonLetters = "ang";  // for CommandButton, in its order

PadButton padButtonOf(CommandButton button) {
    switch (button) {
        case CommandButton::Attack: return PadButton::Circle;
        case CommandButton::Guard: return PadButton::Square;
        default: return PadButton::Cross;
    }
}

bool isOut(std::uint8_t x, std::uint8_t y) {
    const auto away = [](std::uint8_t axis) { return std::abs(static_cast<int>(axis) - kMiddle); };
    return std::max(away(x), away(y)) >= kFarEnough;
}

// Whether the left stick is held away from the opponent, more to the side than up or down.
bool isAway(const net::NetPad& pad, bool right) {
    const int across = static_cast<int>(pad.left_x) - kMiddle, up = static_cast<int>(pad.left_y) - kMiddle;
    return std::abs(across) >= kFarEnough && std::abs(across) > std::abs(up) && (across > 0) != right;
}

// The run away from the opponent along the line between the two.
net::NetPad runsBack(net::NetPad pad, bool right) {
    pad.buttons |= padButtonBit(PadButton::L2);
    pad.left_x = static_cast<std::uint8_t>(right ? kMiddle - kFullStick : kMiddle + kFullStick);
    pad.left_y = kMiddle;
    return pad;
}

// How far the left stick is out, across and down.
std::array<int, 2> stickWay(const net::NetPad& pad) {
    return {static_cast<int>(pad.left_x) - kMiddle, static_cast<int>(pad.left_y) - kMiddle};
}
int squaredLength(const std::array<int, 2>& way) { return way[0] * way[0] + way[1] * way[1]; }
// Whether two of these are the same direction, within 45 degrees.
bool sameWay(const std::array<int, 2>& one, const std::array<int, 2>& other) {
    const int along = one[0] * other[0] + one[1] * other[1];
    return along > 0 && 2ll * along * along >= 1ll * squaredLength(one) * squaredLength(other);
}

bool asksForArte(const net::NetPad& pad) {
    return (pad.buttons & padButtonBit(PadButton::Cross)) != 0 || isOut(pad.right_x, pad.right_y);
}
// Whether these are the buttons of the launch (see StrongButtons), which is an arte for the game and none for the
// player.
bool isLaunch(const net::NetPad& pad) {
    constexpr int kButtons = padButtonBit(PadButton::L1) | padButtonBit(PadButton::Cross);
    return (pad.buttons & kButtons) == kButtons && pad.left_x == kMiddle && pad.left_y == kMiddle &&
           !isOut(pad.right_x, pad.right_y);
}

// Whether these are the buttons of the strong attack that knocks away, as the game gets them from StrongButtons. With
// up or down they are the dodge.
bool isStrongAttack(const net::NetPad& pad) {
    constexpr int kButtons = padButtonBit(PadButton::L1) | padButtonBit(PadButton::Circle);
    return (pad.buttons & kButtons) == kButtons && pad.left_y == kMiddle && !asksForArte(pad);
}

// The direction of the left stick as a digit of a number pad, towards the opponent being 6.
std::uint8_t directionOf(const net::NetPad& pad, bool right) {
    constexpr int kFarEnough = 80;  // of 127
    const int x = (static_cast<int>(pad.left_x) - kMiddle) * (right ? 1 : -1);
    const int y = kMiddle - static_cast<int>(pad.left_y);
    if (x * x + y * y < kFarEnough * kFarEnough) return kNoDirection;
    // Eight equal parts: tan(22.5 degrees) is 0.4142.
    const bool sideways = std::abs(y) * 10000 > std::abs(x) * 4142;
    const bool upright = std::abs(x) * 10000 > std::abs(y) * 4142;
    const int column = upright ? (x > 0 ? 1 : -1) : 0;
    const int row = sideways ? (y > 0 ? 1 : -1) : 0;
    return static_cast<std::uint8_t>(5 + column + 3 * row);
}

}  // namespace

std::string_view motionDigits(std::size_t motion) {
    return motion < kMotions.size() ? kMotions[motion].digits : std::string_view{};
}

std::optional<ArteCommand> commandFromText(std::string_view text) {
    if (text.empty()) return std::nullopt;
    const std::size_t button = kButtonLetters.find(text.back());
    if (button == std::string_view::npos) return std::nullopt;
    text.remove_suffix(1);
    for (std::size_t i = 0; i < kMotions.size(); ++i) {
        if (kMotions[i].digits != text) continue;
        return ArteCommand{.motion = static_cast<std::uint8_t>(i), .button = static_cast<CommandButton>(button)};
    }
    return std::nullopt;
}

std::string commandText(const ArteCommand& command) {
    return std::string(motionDigits(command.motion)) + kButtonLetters[static_cast<std::size_t>(command.button)];
}

net::NetPad artePlacePad(std::size_t place, bool right) {
    constexpr std::uint8_t kUp = 0x00, kLeft = 0x00, kDown = 0xff, kRight = 0xff;
    constexpr std::size_t kWithL1 = kGamePlaces / 2, kDirections = kButtonPlaces / 2;
    net::NetPad pad;
    if (place >= kArtePlaces) return pad;
    if (place >= kGamePlaces) {
        const std::size_t extra = place - kGamePlaces, button = extra % kButtonPlaces;
        pad = artePlacePad(button % kDirections + (button < kDirections ? 0 : kWithL1), right);
        const std::uint8_t rest = kExtraRest[extra / kButtonPlaces];
        if (pad.left_x == kMiddle) pad.left_x = rest;
        if (pad.left_y == kMiddle) pad.left_y = rest;
        return pad;
    }
    if (place >= kWithL1) pad.buttons |= padButtonBit(PadButton::L1);
    switch (place % kWithL1) {
        case 0: break;
        case 1: pad.left_y = kUp; break;
        case 2: pad.left_x = right ? kRight : kLeft; break;
        case 3: pad.left_y = kDown; break;
        case 4: pad.right_y = kUp; break;
        case 5: pad.right_x = kLeft; break;
        case 6: pad.right_x = kRight; break;
        default: pad.right_y = kDown; break;
    }
    if (place % kWithL1 < kDirections) pad.buttons |= padButtonBit(PadButton::Cross);
    return pad;
}

net::NetPad motionPad(std::size_t place, bool right) {
    net::NetPad pad = artePlacePad(place, right);
    if (pad.left_x == kMiddle) pad.left_x = kMotionRest;
    if (pad.left_y == kMiddle) pad.left_y = kMotionRest;
    return pad;
}

net::NetPad movePad(net::NetPad held) {
    if (isOut(held.left_x, held.left_y)) {
        held.buttons |= padButtonBit(PadButton::L2);
        // Exactly sideways is the run back on the D-pad, for which the camera stays (see notePlayedPad).
        if (held.left_y == kMiddle) held.left_y = kMiddle + 1;
    } else {
        const auto down = [&held](PadButton button) { return (held.buttons & padButtonBit(button)) != 0; };
        const int column = (down(PadButton::Right) ? 1 : 0) - (down(PadButton::Left) ? 1 : 0);
        const int row = (down(PadButton::Down) ? 1 : 0) - (down(PadButton::Up) ? 1 : 0);
        // As far out as a stick goes, also between two directions. A stick that is hardly tilted would walk, so it
        // counts as nothing.
        const int far = column != 0 && row != 0 ? 90 : kFullStick;
        held.left_x = static_cast<std::uint8_t>(kMiddle + column * far);
        held.left_y = static_cast<std::uint8_t>(kMiddle + row * far);
    }
    constexpr auto kDirections =
            static_cast<std::uint16_t>(padButtonBit(PadButton::Up) | padButtonBit(PadButton::Down) |
                                       padButtonBit(PadButton::Left) | padButtonBit(PadButton::Right));
    held.buttons &= static_cast<std::uint16_t>(~kDirections);
    return held;
}

net::NetPad MovePad::jump(const net::NetPad& pad) {
    net::NetPad jumps = pad;
    jumps.buttons |= padButtonBit(PadButton::Square);
    jumps.left_x = static_cast<std::uint8_t>(kMiddle + sideways_ * kFullStick);
    jumps.left_y = kMiddle - kFullStick;
    return jumps;
}

net::NetPad MovePad::withStickDash(net::NetPad pad, bool out, bool recovers, const std::array<int, 2>& dashed) {
    constexpr int kSure = 2;  // frames after which the way of the stick is clear, and free run has begun
    const std::array<int, 2> way = stickWay(pad);
    if (out != stick_out_) {
        const bool quick = stick_frames_ < kTap;
        // A pause that was too long ends it, and so does a stick that stays out.
        if (!quick || !out) tapped_way_ = quick ? stick_way_ : std::array<int, 2>{};
        stick_way_ = {};
        stick_out_ = out;
        stick_frames_ = 0;
        dash_frames_ = 0;
    } else {
        stick_frames_ = std::min(stick_frames_ + 1, kTap);
        const bool waits = recovers && !sameWay(way, dashed);
        if (!waits || dash_frames_ != kSure - 1) dash_frames_ = std::min(dash_frames_ + 1, kTap);
    }
    if (!out) return pad;
    if (squaredLength(way) > squaredLength(stick_way_)) stick_way_ = way;
    if (dash_frames_ < kSure || dash_frames_ >= kSure + kFlick) return pad;
    if (sameWay(way, tapped_way_)) pad.buttons |= padButtonBit(PadButton::Square);
    return pad;
}

net::NetPad MovePad::frame(const net::NetPad& held, bool right, bool can_jump, bool recovers,
                           const std::array<int, 2>& dashed) {
    net::NetPad pad = movePad(held);
    const auto down = [&held](PadButton button) { return (held.buttons & padButtonBit(button)) != 0; };
    int way = (down(PadButton::Right) ? 1 : 0) - (down(PadButton::Left) ? 1 : 0);
    if (down(PadButton::Up) || down(PadButton::Down)) way = 2;
    if (way != way_) {
        const bool in_time = frames_ < kTap;
        dash_ = way != 0 && way_ == 0 && way == tapped_ && in_time ? way : 0;
        tapped_ = way == 0 && way_ != 2 && in_time ? way_ : 0;
        way_ = way;
        frames_ = 0;
        if (dash_ == 0) flicked_ = 0;
    } else if (frames_ < kTap) {
        ++frames_;
    }
    since_down_ = down(PadButton::Down) ? 0 : std::min(since_down_ + 1, kTap);
    constexpr auto kDirections =
            static_cast<std::uint16_t>(padButtonBit(PadButton::Up) | padButtonBit(PadButton::Down) |
                                       padButtonBit(PadButton::Left) | padButtonBit(PadButton::Right));
    // The arte button moves nobody: by itself it does nothing (see CommandPad). It only ends a jump that has not begun.
    // Nor does L1, which only says what the button after it does. When the direction was all the way out for it, the
    // attack button brought the stick back to the middle (see StrongButtons), and for the game that is a step: L1 a few
    // frames before the button, on the way to the opponent, never gave the attack (measured, 2026-12-27).
    constexpr auto kNoMove =
            static_cast<std::uint16_t>(kDirections | padButtonBit(PadButton::Cross) | padButtonBit(PadButton::L1));
    since_press_ = (held.buttons & ~last_ & ~kNoMove) != 0 ? 0 : std::min(since_press_ + 1, kPress);
    const bool up = down(PadButton::Up), new_up = up && (last_ & padButtonBit(PadButton::Up)) == 0;
    const bool other_button = (held.buttons & ~kDirections) != 0,
               runs = (pad.buttons & padButtonBit(PadButton::L2)) != 0;
    last_ = held.buttons;
    next_jump_ = can_jump ? std::max(next_jump_ - 1, 0) : 0;
    if (new_up) up_ = since_down_ < kTap ? kNoJump : 0;
    if (other_button || runs) {
        up_ = kNoJump;
        jump_ = 0;
    }
    if (up_ != kNoJump) {
        if (up) sideways_ = (down(PadButton::Right) ? 1 : 0) - (down(PadButton::Left) ? 1 : 0);
        if (can_jump && next_jump_ == 0 && jump_ == 0 && (!up || up_ >= kCrouch)) {
            jump_ = kJump;
            next_jump_ = kNextJump;
        }
        up_ = up ? std::min(up_ + 1, kCrouch) : kNoJump;
    }
    if (jump_ > 0) {
        --jump_;
        return jump(pad);
    }
    // The left stick is free run already, in its own direction.
    if (runs) return withStickDash(pad, true, recovers, dashed);
    withStickDash(pad, false, recovers, dashed);
    if (dash_ != 0) {
        if (recovers && flicked_ <= 0 && !sameWay({dash_, 0}, dashed)) {
            // She runs until then. That is with the stick out, and for the game a flick comes from the middle.
            flicked_ = -kFlickEnds;
            pad.buttons |= padButtonBit(PadButton::L2);
        } else if (flicked_ < kFlick + kFlickEnds) {
            if (flicked_ < 0 || flicked_ >= kFlick) pad.left_x = kMiddle;
            ++flicked_;
        } else {
            pad.buttons |= padButtonBit(PadButton::L2);
        }
        return pad;
    }
    if (way == 0) return pad;
    const auto stand = [&pad] {
        pad.left_x = pad.left_y = kMiddle;
        return pad;
    };
    // With another button it is a direction for that button. Back stays one only while the press is new, or while she
    // guards: the game would walk her backwards on it as soon as she is free.
    const bool back = way == (right ? -1 : 1);
    if ((held.buttons & ~kNoMove) != 0 &&
        (!back || down(PadButton::Square) || since_press_ < kPress || frames_ < kPress))
        return pad;
    if (way == 2) return stand();  // down moves nobody, and up has had its jump
    if (back) {
        pad.buttons |= padButtonBit(PadButton::L2);
    } else {
        pad.left_x = gently(pad.left_x);
    }
    return pad;
}

bool CommandPad::rolledOver(std::uint8_t direction, std::size_t back) const {
    constexpr std::string_view kRound = "89632147";  // the directions of a stick, one next to the other
    constexpr std::size_t kGap = 2;                  // frames in which a thumb is on neither side of the D-pad
    const std::size_t place = kRound.find(static_cast<char>('0' + direction));
    if (place == std::string_view::npos || back == 0) return false;
    std::size_t newer = back - 1;
    while (newer > 0 && ago(newer) == kNoDirection && back - newer <= kGap) --newer;
    const int before = kRound[(place + 7) % 8] - '0', after = kRound[(place + 1) % 8] - '0';
    return (ago(back) == before && ago(newer) == after) || (ago(back) == after && ago(newer) == before);
}

bool CommandPad::done(std::size_t motion) const {
    constexpr std::size_t kWalks = 12;
    const std::string_view steps = kMotions[motion].steps;
    const auto digit = [](char c) { return static_cast<std::uint8_t>(c - '0'); };
    const auto limit = std::min(kKept, static_cast<std::size_t>(kMotions[motion].frames) + 1);
    // Back from this press, each direction where it was held last. What lies in between or behind the last one does not
    // matter, and one that the stick went straight across counts, except for the first.
    std::size_t back = 0;
    std::optional<std::size_t> second;  // where the second direction was pressed, unless the stick only went across it
    for (std::size_t step = steps.size() - 1;;) {
        if (back >= limit) return false;
        const std::uint8_t wanted = digit(steps[step]);
        const bool pressed = ago(back) == wanted;
        const bool rolled = !pressed && step > 0 && rolledOver(wanted, back);
        if (pressed && step == 1) second = back;
        if (pressed && step == 0) break;
        if (pressed || rolled) --step;
        if (!rolled) ++back;
    }
    const std::uint8_t first = digit(steps.front());
    std::size_t began = back;
    while (began + 1 < kKept && ago(began + 1) == first) ++began;
    const bool sideways = first == 4 || first == 6;
    if (sideways && steps.size() <= 3 && began - back >= kWalks) return false;
    if (began < since_press_) return true;
    // The first direction was held for the attack before. Down may begin a motion that goes on through a diagonal, if
    // the diagonal was really pressed; straight from down to a side is the next attack. A side may begin a half circle
    // in the same way: the thumb is there already after an arte that ends on it (RaeveinFG, 2026-12-26).
    const bool half_circle = sideways && steps.size() > 3;
    const bool through_diagonal = (first == 2 || half_circle) && (steps[1] == '1' || steps[1] == '3');
    return through_diagonal && back <= since_press_ && second && *second < since_press_;
}

net::NetPad CommandPad::frame(const net::NetPad& held, const net::NetPad& stick, bool right,
                              const ArteCommands& commands, bool forced, ArtePlaceBits ready) {
    constexpr std::uint16_t kRun = padButtonBit(PadButton::L2);
    constexpr std::uint16_t kEnds =
            padButtonBit(PadButton::Circle) | padButtonBit(PadButton::Cross) | padButtonBit(PadButton::Square);
    at_ = (at_ + 1) % kKept;
    since_press_ = std::min(since_press_ + 1, kKept);
    if (right != right_) {
        // She has passed the opponent, and every direction means the other one now.
        right_ = right;
        directions_.fill(kNoDirection);
        since_press_ = 0;
    }
    directions_[at_] = directionOf(stick, right);
    const auto pressed = static_cast<std::uint16_t>(held.buttons & ~last_);
    last_ = held.buttons;
    swallowed_ &= held.buttons;

    // With two motions in one, the later row wins: the long ones hold the short ones. L1 belongs to the shortcuts and
    // to the strong attack, so whoever holds it means those.
    std::optional<std::size_t> found;
    if ((held.buttons & padButtonBit(PadButton::L1)) == 0) {
        for (std::size_t place = 0; place < commands.size(); ++place) {
            const std::optional<ArteCommand>& command = commands[place];
            if (!command || command->motion >= kMotions.size() || (ready >> place & 1u) == 0) continue;
            if ((pressed & padButtonBit(padButtonOf(command->button))) == 0 || !done(command->motion)) continue;
            if (found && commands[*found]->motion >= command->motion) continue;
            found = place;
        }
    }
    if (found) {
        swallowed_ |= padButtonBit(padButtonOf(commands[*found]->button));
        place_ = found;
        left_ = kPressed;
        still_out_ = true;
    } else if (directions_[at_] == kNoDirection || (pressed & ~kRun) != 0) {
        still_out_ = false;
    }
    if ((pressed & kEnds) != 0) since_press_ = 0;
    if (left_ > 0) {
        --left_;
        net::NetPad pad = motionPad(*place_, right);
        pad.command = held.command;
        return pad;
    }
    net::NetPad pad = held;
    pad.buttons &= static_cast<std::uint16_t>(~swallowed_);
    if (forced) pad.buttons &= static_cast<std::uint16_t>(~padButtonBit(PadButton::Cross));
    if (still_out_ && swallowed_ != 0 && (pad.buttons & kRun) == 0 &&
        squaredLength(stickWay(pad)) > kNoStep * kNoStep) {
        pad.left_x = gently(pad.left_x);
        pad.left_y = gently(pad.left_y);
    }
    return pad;
}

net::NetPad StickPad::frame(net::NetPad pad, bool right) {
    constexpr std::uint16_t kRun = padButtonBit(PadButton::L2);
    // With these held the direction is theirs: the guard's step, the jump and the artes with L1.
    constexpr std::uint16_t kTakesStick = padButtonBit(PadButton::Square) | padButtonBit(PadButton::L1);
    const bool pressed = (pad.buttons & ~last_ & ~kRun) != 0;
    last_ = pad.buttons;
    since_press_ = pressed ? 0 : std::min(since_press_ + 1, kPress);
    // Next to the middle are signs that both PCs read out of a pad (kMotionRest), and a stick at rest can stand there.
    constexpr int kAtRest = 8;
    const int across = static_cast<int>(pad.left_x) - kMiddle, up = static_cast<int>(pad.left_y) - kMiddle;
    if (std::max(std::abs(across), std::abs(up)) < kAtRest) pad.left_x = pad.left_y = kMiddle;
    if ((pad.buttons & kRun) != 0) {
        back_ = 0;
        // Free run of the player's own never looks like the run along the line.
        if (pad.left_y == kMiddle && std::abs(across) == kFullStick) ++pad.left_y;
        return pad;
    }
    const bool held_back = isAway(pad, right) && since_press_ >= kPress && (pad.buttons & kTakesStick) == 0;
    back_ = held_back ? back_ + 1 : 0;
    return back_ > kQuick ? runsBack(pad, right) : pad;
}

net::NetPad StrongButtons::frame(net::NetPad pad, const net::NetPad& held, bool right, bool in_air) {
    constexpr std::uint16_t kL1 = padButtonBit(PadButton::L1), kAttack = padButtonBit(PadButton::Circle),
                            kArte = padButtonBit(PadButton::Cross), kRun = padButtonBit(PadButton::L2);
    const auto pressed = static_cast<std::uint16_t>(held.buttons & ~last_);
    last_ = held.buttons;
    if ((held.buttons & kAttack) == 0) launches_ = false;
    if ((held.buttons & kArte) == 0) knocks_ = false;
    if ((held.buttons & kL1) != 0) {
        const bool dodges = !in_air && (held.left_y != kMiddle || (held.buttons & kRun) != 0);
        if ((pressed & kArte) != 0) {
            knocks_ = true;
        } else if ((pressed & kAttack) != 0 && !dodges && !knocks_) {
            launches_ = true;
            left_ = kPressed;
        }
    }
    const std::uint16_t command = pad.command;
    if (left_ > 0) {
        --left_;
        pad = artePlacePad(kLaunchPlace, right);
    } else if (launches_ || knocks_) {
        // All other buttons stay: the guard button warps while this one is still down.
        constexpr std::uint16_t kOurs = kAttack | kArte | kRun;
        pad.buttons = static_cast<std::uint16_t>((pad.buttons & ~kOurs) | kL1 | (knocks_ ? kAttack : 0));
        pad.left_x = knocks_ ? kMiddle : kMotionRest;
        pad.left_y = kMiddle;
    }
    pad.command = command;
    return pad;
}

void PressQueue::note(const net::NetPad& pad, const FighterMoment& moment, bool attacking, int delay) {
    const bool arte = asksForArte(pad), launch = isLaunch(pad);
    if (arte && !launch && moment.no_artes) {  // nothing comes of it, now or later
        swallowed_ = last_;
        return;
    }
    const bool lasting = arte || ((moment.marked || moment.knocks) && isStrongAttack(pad));
    const Press press{.pad = pad, .left = lasting ? kArteRemembered : kRemembered, .arte = arte, .lasting = lasting};
    if (attacking) {
        swallowed_ = last_;
        if (waiting_.left > 0 && waiting_.lasting && !lasting) return;
        waiting_ = press;
        given_ = false;
        return;
    }
    // This one starts an attack by itself, and whatever was left is older.
    waiting_ = {};
    given_ = false;
    held_left_ = 0;
    starts_ = kStarts + delay;
    from_air_ = press;
    falls_ = moment.in_air;
}

void PressQueue::offer(const FighterMoment& moment, int delay) {
    if (waiting_.left <= 0 || next_ > 0 || (moment.no_normals && !waiting_.lasting)) return;
    // Its last frames do not rely on `listens`: the game decides by itself what it takes.
    const int last_frames = (waiting_.lasting ? 2 * kRemembered : kRemembered) / 2;
    if (!moment.listens && !moment.free && waiting_.left > last_frames) return;
    held_ = waiting_.pad;
    held_left_ = kPressed;
    next_ = kPressed + kReleased + delay;
    given_ = true;
}

net::NetPad PressQueue::frame(net::NetPad pad, const FighterMoment& moment, int delay) {
    constexpr std::uint16_t kButtons = padButtonBit(PadButton::Circle) | padButtonBit(PadButton::Cross);
    constexpr std::uint16_t kStick = padButtonBit(PadButton::Up);  // stands for the right stick, which has no bit
    auto down = static_cast<std::uint16_t>(pad.buttons & kButtons);
    if (isOut(pad.right_x, pad.right_y)) down |= kStick;
    const bool pressed = (down & ~last_) != 0;
    last_ = down;
    swallowed_ &= down;
    if (pressed || (down & padButtonBit(PadButton::Circle)) == 0) stays_down_ = false;
    if (next_ > 0) --next_;
    starts_ = moment.attacking ? 0 : std::max(starts_ - 1, 0);

    if (faded_.left > 0) --faded_.left;
    if (waiting_.left > 0 && --waiting_.left == 0 && !waiting_.lasting && isStrongAttack(waiting_.pad))
        faded_ = {.pad = waiting_.pad, .left = kArteRemembered - kRemembered, .arte = false, .lasting = true};
    if (pressed || (!moment.attacking && starts_ == 0)) faded_ = {};
    if (faded_.left > 0 && moment.marked && waiting_.left <= 0) {
        waiting_ = faded_;
        given_ = false;
        faded_ = {};
    }
    // The mark comes with a hit, and the strong attack may have been pressed just before it, or before the arte that it
    // is to come out of has begun.
    if (waiting_.left > 0 && !waiting_.lasting && (moment.marked || moment.knocks) && isStrongAttack(waiting_.pad)) {
        waiting_.lasting = true;
        waiting_.left += kArteRemembered - kRemembered;
    }
    if (given_ && (moment.noted || moment.attack_begins)) {
        // Only now: until the game takes a press it has to see it come again and again.
        stays_down_ = !waiting_.arte && !pressed && (down & padButtonBit(PadButton::Circle)) != 0;
        waiting_ = {};
    }
    const bool attacking = moment.attacking || starts_ > 0;
    // Hit, or it is all over. An arte that waited for the end of an attack is not meant for the dash after it.
    if (!attacking && !moment.free) waiting_ = {};
    if (waiting_.left <= 0) given_ = false;
    if (falls_ && (moment.attacking || !moment.free || --from_air_.left <= 0)) falls_ = false;
    if (falls_ && !attacking && !moment.in_air) {
        falls_ = false;
        waiting_ = moment.noted ? Press{} : from_air_;
        given_ = false;
        next_ = kReleased;
        swallowed_ = last_;
    }
    if (pressed) note(pad, moment, attacking, delay);
    if (moment.attacking ? !moment.attack_begins && !moment.noted : !attacking && moment.free) offer(moment, delay);

    if (held_left_ > 0) {
        --held_left_;
        held_.command = pad.command;
        return held_;
    }
    pad.buttons &= static_cast<std::uint16_t>(~(swallowed_ & kButtons));
    if (stays_down_) pad.buttons |= padButtonBit(PadButton::Circle);
    if ((swallowed_ & kStick) != 0) pad.right_x = pad.right_y = kMiddle;
    // Its direction belongs to the press and moves nobody meanwhile. Free run ends the attack, as always.
    if (waiting_.left > 0 && (pad.buttons & padButtonBit(PadButton::L2)) == 0) pad.left_x = pad.left_y = kMiddle;
    return pad;
}

void DashRecovery::frame(std::uint32_t action, std::uint32_t action_frame) {
    if (isStep(action) && (action != action_ || action_frame < action_frame_)) way_ = next_way_;
    action_ = action;
    action_frame_ = action_frame;
    pads_ = 0;
    if (isDash(action, action_frame)) {
        left_ = kFrames;
    } else if (!isStep(action) && !isFree(action)) {
        left_ = 0;  // an arte came out of it, or they were hit
    } else if (left_ > 0) {
        --left_;
    }
}

net::NetPad DashRecovery::pad(net::NetPad pad, bool warps) {
    constexpr std::uint16_t kGuard = padButtonBit(PadButton::Square), kAttack = padButtonBit(PadButton::Circle),
                            kArte = padButtonBit(PadButton::Cross), kRun = padButtonBit(PadButton::L2);
    const std::array<int, 2> way = stickWay(pad);
    const bool out = isOut(pad.left_x, pad.left_y), guards = (pad.buttons & kGuard) != 0;
    // The game starts a step when the stick is let go after a flick, or when it is out together with the guard button.
    // By the first frame of the step the stick can be somewhere else already.
    constexpr std::array<int, 2> kNowhere{};
    if (!out && stick_ != kNowhere) next_way_ = stick_;
    if (out && guards && (guard_ == 0u || stick_ == kNowhere)) next_way_ = way;
    stick_ = out ? way : kNowhere;
    guard_ = guards ? std::min(guard_ + 1u, kEarly + 1u) : 0u;
    pads_ = std::min(pads_ + 1u, kPaused);
    if (!on() || pads_ == kPaused) return pad;
    const bool goes_on = sameWay(way, way_);
    // With the guard button the stick starts the next dash. One that has been down for longer only guards.
    const int waits = (warps || (goes_on && guard_ <= kEarly) ? 0 : kGuard) | (goes_on ? 0 : kRun);
    pad.buttons = static_cast<std::uint16_t>(pad.buttons & ~waits);
    // With an attack or an arte the direction says which one.
    if (out && !goes_on && (pad.buttons & (kArte | kAttack)) == 0) pad.left_x = pad.left_y = kMiddle;
    return pad;
}

bool DashRecovery::refuses() const { return on() && !sameWay(next_way_, way_); }

ArtePlaceBits readyPlaces(const std::array<ArteNeeds, kArtePlaces>& needs, const FighterMoment& moment) {
    ArtePlaceBits ready = 0;
    if (moment.no_artes) return ready;
    for (std::size_t place = 0; place < needs.size(); ++place) {
        if (moment.tp >= needs[place].tp && !(moment.in_air && needs[place].on_ground)) ready |= 1u << place;
    }
    return ready;
}

namespace {

struct Players {
    std::mutex mutex;
    std::array<FightControls, 2> controls;
    std::array<bool, 2> changed{};
    std::array<bool, 2> along_line{};
    std::array<bool, 2> direction{};
    std::array<bool, 2> attack{};
    std::array<bool, 2> arte{};
    std::array<bool, 2> arte_kept{};
    std::array<bool, 2> pickup{};
    std::array<bool, 2> r2{};
    std::array<bool, 2> strong{};
    std::array<std::optional<bool>, 2> by_motion;
    std::array<std::size_t, 2> extra{};  // which eight of the extra places an arte is asked for on, 0 for none
};

Players& players() {
    static Players instance;
    return instance;
}

std::atomic<bool> g_second_on_right{true};

}  // namespace

void setFightControls(std::size_t player, const FightControls& controls) {
    Players& p = players();
    const std::lock_guard lock(p.mutex);
    if (player >= p.controls.size()) return;
    p.controls[player] = controls;
    p.changed[player] = true;
}

void setSecondPlayerOnRight(bool right) { g_second_on_right.store(right); }

void notePlayedPad(std::size_t player, const net::NetPad& pad) {
    Players& p = players();
    const std::lock_guard lock(p.mutex);
    if (player >= p.controls.size()) return;
    const int across = std::abs(static_cast<int>(pad.left_x) - kMiddle);
    const bool dpad = p.controls[player].dpad, runs = (pad.buttons & padButtonBit(PadButton::L2)) != 0;
    const bool own_controls = dpad || p.controls[player].stick;
    p.along_line[player] = own_controls && runs && pad.left_y == kMiddle && across == kFullStick;
    p.direction[player] =
            dpad && pad.left_y == kMiddle && across != 0 && (pad.buttons & ~padButtonBit(PadButton::L2)) == 0;
    constexpr std::uint16_t kL1 = padButtonBit(PadButton::L1), kArte = padButtonBit(PadButton::Cross);
    const bool holds_launch = own_controls && (pad.buttons & (kL1 | kArte)) == kL1 && pad.left_x == kMotionRest &&
                              pad.left_y == kMiddle && !isOut(pad.right_x, pad.right_y);  // see StrongButtons
    p.attack[player] = holds_launch || (pad.buttons & padButtonBit(PadButton::Circle)) != 0;
    p.pickup[player] = p.controls[player].extra_pickup && (pad.buttons & padButtonBit(PadButton::R1)) != 0;
    p.arte[player] = (pad.buttons & kArte) != 0;
    p.arte_kept[player] = p.arte[player] || pad.right_y == kArteKept;
    p.r2[player] = (pad.buttons & padButtonBit(PadButton::R2)) != 0;
    const bool strong = (pad.buttons & kL1) != 0 && (pad.buttons & (kArte | padButtonBit(PadButton::Circle))) != 0 &&
                        pad.left_x == kMiddle && pad.left_y == kMiddle;
    p.strong[player] = p.controls[player].stick && p.controls[player].launches && (strong || holds_launch);
    p.by_motion[player].reset();
    p.extra[player] = 0;
    if (!asksForArte(pad)) return;
    const auto rests = [&pad](std::uint8_t at) { return pad.left_x == at || pad.left_y == at; };
    for (std::size_t i = 0; i < kExtraRest.size() && dpad && !runs; ++i) {
        if (rests(kExtraRest[i])) p.extra[player] = i + 1;
    }
    p.by_motion[player] = dpad && !runs && (p.extra[player] != 0 || rests(kMotionRest));
}

bool playsWithStick(std::size_t player) {
    Players& p = players();
    const std::lock_guard lock(p.mutex);
    return player < p.controls.size() && p.controls[player].stick;
}

bool runsAlongLine(std::size_t player) {
    Players& p = players();
    const std::lock_guard lock(p.mutex);
    return player < p.along_line.size() && p.along_line[player];
}

bool holdsDirection(std::size_t player) {
    Players& p = players();
    const std::lock_guard lock(p.mutex);
    return player < p.direction.size() && p.direction[player];
}

bool holdsAttack(std::size_t player) {
    Players& p = players();
    const std::lock_guard lock(p.mutex);
    return player < p.attack.size() && p.attack[player];
}

bool picksUpWithR1(std::size_t player) {
    Players& p = players();
    const std::lock_guard lock(p.mutex);
    return player < p.controls.size() && p.controls[player].extra_pickup;
}

bool holdsPickup(std::size_t player) {
    Players& p = players();
    const std::lock_guard lock(p.mutex);
    return player < p.pickup.size() && p.pickup[player];
}

bool holdsArte(std::size_t player) {
    Players& p = players();
    const std::lock_guard lock(p.mutex);
    return player < p.arte.size() && p.arte[player];
}

bool keepsArte(std::size_t player) {
    Players& p = players();
    const std::lock_guard lock(p.mutex);
    return player < p.arte_kept.size() && p.arte_kept[player];
}

bool holdsR2(std::size_t player) {
    Players& p = players();
    const std::lock_guard lock(p.mutex);
    return player < p.r2.size() && p.r2[player];
}

bool strongTakesStick(std::size_t player) {
    Players& p = players();
    const std::lock_guard lock(p.mutex);
    return player < p.strong.size() && p.strong[player];
}

std::optional<bool> arteByMotion(std::size_t player) {
    Players& p = players();
    const std::lock_guard lock(p.mutex);
    return player < p.by_motion.size() ? p.by_motion[player] : std::nullopt;
}

std::optional<std::array<std::uint32_t, kButtonPlaces>> extraArtes(std::size_t player) {
    Players& p = players();
    const std::lock_guard lock(p.mutex);
    if (player >= p.extra.size() || p.extra[player] == 0) return std::nullopt;
    std::array<std::uint32_t, kButtonPlaces> artes{};
    for (std::size_t i = 0; i < artes.size(); ++i)
        artes[i] = p.controls[player].extra[(p.extra[player] - 1) * kButtonPlaces + i];
    return artes;
}

net::NetPad withoutFreeRun(std::size_t player, net::NetPad pad) {
    constexpr std::uint16_t kRun = padButtonBit(PadButton::L2);
    if ((pad.buttons & kRun) == 0) return pad;
    Players& p = players();
    const std::lock_guard lock(p.mutex);
    if (player < p.controls.size() && p.controls[player].dpad) {
        const int across = static_cast<int>(pad.left_x) - kMiddle;
        pad.left_x = pad.left_y = kMiddle;
        if (std::abs(across) >= kFarEnough) {
            pad.left_x = static_cast<std::uint8_t>(kMiddle + (across < 0 ? -kFullStick : kFullStick));
            return pad;
        }
    }
    if (player < p.controls.size() && p.controls[player].stick) {
        // Their own way back stays. Free run in any other direction ends as everybody's does.
        const bool right = (player == 0) == g_second_on_right.load();
        if (isAway(pad, right)) return runsBack(pad, right);
    }
    pad.buttons &= static_cast<std::uint16_t>(~kRun);
    return pad;
}

namespace {

net::NetPad controlsPad(std::size_t player, const net::NetPad& held, const FighterMoment& moment, int delay) {
    static std::array<CommandPad, 2> readers;
    static std::array<MovePad, 2> dpad;
    static std::array<StickPad, 2> stick;
    static std::array<StrongButtons, 2> strong;
    static std::array<PressQueue, 2> queues;
    if (player >= readers.size()) return held;
    FightControls controls;
    {
        Players& p = players();
        const std::lock_guard lock(p.mutex);
        controls = p.controls[player];
        if (std::exchange(p.changed[player], false)) {
            readers[player] = {};
            dpad[player] = {};
            stick[player] = {};
            strong[player] = {};
            queues[player] = {};
        }
    }
    const bool second_on_right = g_second_on_right.load();
    const bool right = player == 0 ? second_on_right : !second_on_right;
    if (controls.stick) {
        net::NetPad played = stick[player].frame(held, right);
        if (controls.launches) {
            // L1 and the attack button with up or down is the dodge. A stick held to the side is never quite level.
            net::NetPad aimed = played;
            const int up = std::abs(static_cast<int>(aimed.left_y) - kMiddle);
            if (up < kFarEnough || up <= std::abs(static_cast<int>(aimed.left_x) - kMiddle)) aimed.left_y = kMiddle;
            played = strong[player].frame(played, aimed, right, moment.in_air);
        }
        return queues[player].frame(played, moment, delay);
    }
    if (!controls.dpad) return readers[player].frame(held, right, controls.commands);
    // The left stick only runs. A run often goes round in a curve, which would count as a motion.
    net::NetPad directions = held;
    directions.left_x = directions.left_y = kMiddle;
    const net::NetPad moved = dpad[player].frame(held, right, moment.can_jump, moment.recovers, moment.dashed);
    net::NetPad played = readers[player].frame(moved, movePad(directions), right, controls.commands, true,
                                               readyPlaces(controls.needs, moment));
    if (controls.launches) played = strong[player].frame(played, moved, right, moment.in_air);
    return queues[player].frame(played, moment, delay);
}

}  // namespace

net::NetPad fightControlsPad(std::size_t player, const net::NetPad& held, const FighterMoment& moment, int delay) {
    constexpr std::uint16_t kArte = padButtonBit(PadButton::Cross);
    constexpr int kNearMiddle = 0x20;  // for the game the stick is at rest there
    net::NetPad pad = controlsPad(player, held, moment, delay);
    if (pad.right_y == kArteKept) pad.right_y = kMiddle;  // a stick at rest can stand there by itself
    const int across = std::abs(static_cast<int>(pad.right_x) - kMiddle);
    const int up = std::abs(static_cast<int>(pad.right_y) - kMiddle);
    if ((held.buttons & kArte) != 0 && (pad.buttons & kArte) == 0 && std::max(across, up) < kNearMiddle) {
        pad.right_x = kMiddle;
        pad.right_y = kArteKept;
    }
    return pad;
}

}  // namespace tox2
