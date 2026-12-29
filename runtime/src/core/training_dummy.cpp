#include "core/training_dummy.h"

#include <algorithm>
#include <mutex>
#include <utility>

#include "core/versus_rules.h"
#include "input/pad_buttons.h"

namespace tox2 {

namespace {

using net::NetPad;

constexpr PadButtons kGuardButton = padButtonBit(PadButton::Square);
constexpr std::uint8_t kCentre = 0x80;

constexpr std::uint32_t kStanding = 3u, kAfterStep = 9u, kGuarding = 0xau, kBackstep = 0x10u, kAirRecovery = 0x1cu;
// Whether the dummy cannot act. An air recovery holds it until it stands.
constexpr bool isHeld(std::uint32_t action) { return isReacting(action) || action == kAirRecovery; }

// After this many frames without an attack or a reaction the next attack begins a new string.
constexpr int kStringOver = 30;

// A pad with a button or a stick in use. Sticks rest a little off their centre.
bool isUsed(const NetPad& pad) {
    constexpr int kRest = 0x30;
    const auto off = [](std::uint8_t axis) { return axis < kCentre - kRest || axis > kCentre + kRest; };
    return pad.buttons != 0 || off(pad.left_x) || off(pad.left_y) || off(pad.right_x) || off(pad.right_y);
}

// What of a pad moves the dummy: menus would stop the player's own screen, the d-pad links two fighters, and L3 with R3
// puts both back to their starts. R1 opens a panel too, but with L1 it changes Ludger's weapon, and some fighters have
// it as a button of their own.
NetPad fightingPart(NetPad pad, bool own_r1) {
    PadButtons dropped = padButtonBit(PadButton::Select) | padButtonBit(PadButton::Start) |
                         padButtonBit(PadButton::Triangle) | padButtonBit(PadButton::Up) |
                         padButtonBit(PadButton::Right) | padButtonBit(PadButton::Down) | padButtonBit(PadButton::Left);
    constexpr PadButtons kSticks = padButtonBit(PadButton::L3) | padButtonBit(PadButton::R3);
    if ((pad.buttons & kSticks) == kSticks) dropped |= kSticks;
    if (!own_r1 && (pad.buttons & padButtonBit(PadButton::L1)) == 0) dropped |= padButtonBit(PadButton::R1);
    pad.buttons &= static_cast<PadButtons>(~dropped);
    pad.command = 0;
    return pad;
}

// Left and right change places. 0x80 is the centre, so the two sides are not of the same size.
constexpr std::uint8_t mirrored(std::uint8_t axis) {
    return axis == kCentre ? kCentre : static_cast<std::uint8_t>(0xff - axis);
}

}  // namespace

bool TrainingDummy::chance() {
    random_ = random_ * 6364136223846793005u + 1442695040888963407u;
    return (random_ >> 63) != 0u;
}

void TrainingDummy::play(int slot, const DummySight& sight) {
    if (slot >= kDummySlots) {
        std::array<int, kDummySlots> filled{};
        int count = 0;
        for (int i = 0; i < kDummySlots; ++i) {
            if (recorded(i) > 0) filled[count++] = i;
        }
        if (count == 0) return;
        random_ = random_ * 6364136223846793005u + 1442695040888963407u;
        slot = filled[(random_ >> 33) % static_cast<std::uint64_t>(count)];
    }
    if (recorded(slot) == 0) return;
    const auto place = static_cast<std::size_t>(slot);
    steps_left_ = 0;
    stepping_ = false;
    playing_ = Playing{.slot = place, .at = 0, .mirrored = slots_[place].away_left != sight.away_left};
}

NetPad TrainingDummy::playedPad() {
    const Moves& moves = slots_[playing_->slot];
    NetPad pad = moves.pads[playing_->at];
    if (playing_->mirrored) {
        pad.left_x = mirrored(pad.left_x);
        pad.right_x = mirrored(pad.right_x);
    }
    if (++playing_->at >= moves.pads.size()) playing_.reset();
    return pad;
}

// Brings what the dummy remembers up to this frame, and starts a recording whose moment has come.
void TrainingDummy::look(const DummyRules& rules, const DummySight& sight) {
    ++clock_;
    since_hit_ = sight.hit != last_.hit ? 0 : std::min(since_hit_ + 1, kForever);

    const bool attacked = isAttacking(sight.opponent);
    if (attacked && calm_ >= kStringOver) guards_string_ = chance();
    calm_ = attacked || isHeld(sight.action) ? 0 : std::min(calm_ + 1, kForever);

    const Hold before = hold_;
    if (!isHeld(sight.action)) {
        hold_ = Hold::None;
    } else if (isAction(sight.action, ActorAction::BlockingHit)) {
        hold_ = Hold::Guarding;
    } else {
        hold_ = isOnGround(sight.action) ? Hold::Down : Hold::Hit;
    }

    using Playback = DummyRules::Playback;
    if (hold_ != Hold::None || rules.playback == Playback::Off) {
        playing_.reset();
    } else if (!playing_) {
        const bool now = rules.playback == Playback::Loop ||
                         (rules.playback == Playback::AfterGuard && before == Hold::Guarding) ||
                         (rules.playback == Playback::AfterHit && before == Hold::Hit) ||
                         (rules.playback == Playback::GettingUp && before == Hold::Down);
        if (now) play(rules.slot, sight);
    }
}

bool TrainingDummy::guards(const DummyRules& rules) const {
    // Blocked hits take no HP, so they do not make this longer; a second dropped guard in a blocked string, two and a
    // half were too long (RaeveinFG, 2026-12-20).
    constexpr int kGuardAfterHit = 90;
    switch (rules.guard) {
        case DummyRules::Guard::Off: return false;
        case DummyRules::Guard::Always: return true;
        case DummyRules::Guard::AfterHit: return since_hit_ < kGuardAfterHit;
        case DummyRules::Guard::Random: return guards_string_ && calm_ < kStringOver;
    }
    return false;
}

NetPad TrainingDummy::frame(const DummyRules& rules, const DummySight& sight) {
    look(rules, sight);
    last_ = sight;
    if (playing_) {
        // The game takes no attack from a fighter whose guard comes down or who lands, and a button that went down
        // there stays without effect. So the first pad waits until that is over, which takes a few frames.
        constexpr int kWaitAtMost = 20;
        const bool settles = sight.action == kGuarding || sight.action == kAfterStep;
        if (playing_->at == 0 && settles && playing_->waited++ < kWaitAtMost) return {};
        return playedPad();
    }

    NetPad pad;
    bool guard = guards(rules);
    // A long launch keeps the dummy up for seconds. A guard tapped in the air is the game's air recovery; the game
    // decides whether the launch allows one, so a combo that leaves a gap shows as a recovery.
    constexpr int kTechWindow = 360;
    const bool techs = rules.air_tech && sight.airborne && since_hit_ < kTechWindow;
    // Guard with the stick up is the game's jump: for 12 frames, every one and a half seconds, not while it is being
    // hit. The stick, because the d-pad's Up links two fighters.
    constexpr std::uint32_t kJumpEvery = 90, kJumpFor = 12;
    if (rules.jumps && !techs && since_hit_ >= static_cast<int>(kJumpEvery) && clock_ % kJumpEvery < kJumpFor) {
        guard = true;
        pad.left_y = 0x00;
    }
    if (techs) guard = clock_ % 4 < 2;

    // Steps back: hit stun or a blocked hit asks for them. A flick is sent while the dummy can act; it counts once the
    // step shows, and the next one waits for its end.
    const bool asked =
            (rules.dodge == DummyRules::Dodge::AfterHit && isAction(sight.action, ActorAction::HitStun)) ||
            (rules.dodge == DummyRules::Dodge::AfterGuard && isAction(sight.action, ActorAction::BlockingHit));
    if (asked) {
        steps_left_ = rules.dodge_count;
        step_age_ = 0;
        stepping_ = false;
    } else if (steps_left_ > 0 || stepping_) {
        constexpr int kGiveUpAfter = 48;
        if (sight.action == kBackstep) {
            if (!stepping_) --steps_left_;
            stepping_ = true;
            step_age_ = 0;
        } else {
            stepping_ = false;
            const bool can_act = sight.action == kStanding || sight.action == kGuarding || sight.action == kAfterStep;
            if (++step_age_ > kGiveUpAfter) {
                steps_left_ = 0;
            } else if (steps_left_ > 0 && can_act && !sight.airborne && !techs) {
                // The game steps back when the stick goes from the centre away from the opponent while guard is held.
                guard = true;
                constexpr std::uint32_t kFlick = 3;
                if (clock_ % (2 * kFlick) < kFlick) pad.left_x = sight.away_left ? 0x00 : 0xff;
            }
        }
    }
    if (guard) pad.buttons |= kGuardButton;
    return pad;
}

void TrainingDummy::startRecording(int slot) {
    if (slot < 0 || slot >= kDummySlots) return;
    playing_.reset();
    steps_left_ = 0;
    stepping_ = false;
    taken_ = {};
    released_ = false;
    take_ = DummyTake{.slot = slot, .frames = 0};
}

NetPad TrainingDummy::recordFrame(const NetPad& held, const DummySight& sight) {
    last_ = sight;
    if (!take_) return {};
    const NetPad pad = fightingPart(held, sight.own_r1);
    if (taken_.pads.empty()) {
        if (!isUsed(held)) released_ = true;
        if (!isUsed(pad) || !released_) return {};
        taken_.away_left = sight.away_left;
    }
    taken_.pads.push_back(pad);
    take_->frames = static_cast<int>(taken_.pads.size());
    if (take_->frames >= kLongest) stopRecording();
    return pad;
}

void TrainingDummy::stopRecording() {
    if (!take_) return;
    if (!taken_.pads.empty()) slots_[static_cast<std::size_t>(take_->slot)] = std::move(taken_);
    taken_ = {};
    take_.reset();
}

std::optional<DummyTake> TrainingDummy::take() const { return take_; }

int TrainingDummy::recorded(int slot) const {
    if (slot < 0 || slot >= kDummySlots) return 0;
    return static_cast<int>(slots_[static_cast<std::size_t>(slot)].pads.size());
}

void TrainingDummy::rest() {
    stopRecording();
    playing_.reset();
    last_ = {};
    hold_ = Hold::None;
    since_hit_ = calm_ = kForever;
    guards_string_ = false;
    steps_left_ = 0;
    stepping_ = false;
}

namespace {

std::mutex g_mutex;
TrainingDummy g_dummy;

// The player's pads of the last frames, for the delay.
constexpr std::size_t kKeptPads = 16;
std::array<NetPad, kKeptPads> g_held{};
std::size_t g_held_count = 0;
// The Select that ended a recording is still down. The game must not see it: held on, it would open the settings page.
bool g_select_ends = false;

}  // namespace

TrainingPads trainingPads(NetPad held, bool dummy, const DummyRules& rules, const DummySight& sight, int delay) {
    const std::lock_guard lock(g_mutex);
    TrainingPads pads;
    constexpr PadButtons kSelect = padButtonBit(PadButton::Select);
    if (g_dummy.take()) {
        if ((held.buttons & kSelect) != 0 || !dummy) {
            g_dummy.stopRecording();
            g_select_ends = true;
        } else {
            // The player's own fighter waits meanwhile.
            pads.dummy = g_dummy.recordFrame(held, sight);
        }
        g_held = {};
        return pads;
    }
    g_select_ends = g_select_ends && (held.buttons & kSelect) != 0;
    if (g_select_ends) held.buttons &= static_cast<PadButtons>(~kSelect);
    if (dummy) pads.dummy = g_dummy.frame(rules, sight);
    g_held[g_held_count % kKeptPads] = held;
    const auto back = static_cast<std::size_t>(std::clamp(delay, 0, static_cast<int>(kKeptPads) - 1));
    pads.player = g_held[(g_held_count + kKeptPads - back) % kKeptPads];
    ++g_held_count;
    return pads;
}

void restTrainingDummy() {
    const std::lock_guard lock(g_mutex);
    g_dummy.rest();
    g_held = {};
    g_select_ends = false;
}

void recordDummy(int slot) {
    const std::lock_guard lock(g_mutex);
    g_dummy.startRecording(slot);
}

void stopDummyRecording() {
    const std::lock_guard lock(g_mutex);
    g_dummy.stopRecording();
}

std::optional<DummyTake> dummyTake() {
    const std::lock_guard lock(g_mutex);
    return g_dummy.take();
}

int dummyRecorded(int slot) {
    const std::lock_guard lock(g_mutex);
    return g_dummy.recorded(slot);
}

}  // namespace tox2
