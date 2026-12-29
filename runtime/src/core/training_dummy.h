#pragma once

// The dummy of a player who trains alone: what its pad holds in each frame of the fight. It guards, jumps, steps back
// or recovers in the air as the training options say, and it plays back moves that the player showed it.
//
// The class only decides. The functions below it keep the one dummy of the program: the game's pad read asks once per
// battle frame, so the dummy acts in exact frames, and the settings page starts a recording.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "net/net_packet.h"

namespace tox2 {

inline constexpr int kDummySlots = 3;

struct DummyRules {
    enum class Guard : std::uint8_t {
        Off,
        Always,
        AfterHit,
        Random,  // each string is guarded or not
    };
    enum class Dodge : std::uint8_t { Off, AfterHit, AfterGuard };
    enum class Playback : std::uint8_t { Off, Loop, AfterGuard, AfterHit, GettingUp };

    bool jumps = false;
    Guard guard = Guard::Off;
    Dodge dodge = Dodge::Off;
    int dodge_count = 1;
    bool air_tech = false;
    Playback playback = Playback::Off;
    int slot = 0;  // kDummySlots: one of those with a recording, by chance
    bool operator==(const DummyRules&) const = default;
};

// The fighters at the last battle frame.
struct DummySight {
    std::uint32_t action = 0;    // the dummy's, see ActorAction
    std::uint32_t opponent = 0;  // the player's
    std::int64_t hit = 0;        // another number with each hit that takes HP from the dummy
    bool airborne = false;
    bool away_left = false;  // the stick goes left to lead the dummy away from the player
    bool own_r1 = false;     // R1 is one of the dummy's buttons in the fight (picksUpWithR1())
};

// The recording that runs.
struct DummyTake {
    int slot = 0;
    int frames = 0;  // 0: it waits for the first button or stick
    bool operator==(const DummyTake&) const = default;
};

class TrainingDummy {
public:
    static constexpr int kLongest = 600;  // frames of a recording, ten seconds

    // The dummy's pad for this frame.
    net::NetPad frame(const DummyRules& rules, const DummySight& sight);

    // From the next frame on the player's pad moves the dummy. The recording starts with the first thing they do once
    // they have let go of everything, so it has no idle frames in front, and ends with stopRecording or after kLongest
    // frames.
    void startRecording(int slot);
    // One frame of it: what the player holds. Returns the dummy's pad.
    net::NetPad recordFrame(const net::NetPad& held, const DummySight& sight);
    // Keeps what was recorded; a recording in which nothing was done leaves the slot as it was.
    void stopRecording();
    std::optional<DummyTake> take() const;
    // The length of what a slot holds, 0 for nothing.
    int recorded(int slot) const;
    bool playing() const { return playing_.has_value(); }

    // A new fight: nothing goes on, the recordings stay.
    void rest();

private:
    struct Moves {
        std::vector<net::NetPad> pads;
        bool away_left = false;  // when it was recorded; on the other side left and right change places
    };
    struct Playing {
        std::size_t slot = 0;
        std::size_t at = 0;
        bool mirrored = false;
        int waited = 0;  // frames the first pad was held back
    };
    // What holds the dummy, or held it until the last frame.
    enum class Hold : std::uint8_t { None, Guarding, Hit, Down };

    void look(const DummyRules& rules, const DummySight& sight);
    void play(int slot, const DummySight& sight);
    net::NetPad playedPad();
    bool guards(const DummyRules& rules) const;
    bool chance();

    std::array<Moves, kDummySlots> slots_{};
    std::optional<Playing> playing_;
    std::optional<DummyTake> take_;
    Moves taken_;
    bool released_ = false;  // the button that asked for the recording is up again

    DummySight last_;
    Hold hold_ = Hold::None;
    std::uint32_t clock_ = 0;
    int since_hit_ = kForever;
    // Random guard: whether the running string is guarded, and for how long nothing has happened.
    bool guards_string_ = false;
    int calm_ = kForever;
    // Steps back still to do, frames since the last reason for one, and whether one runs.
    int steps_left_ = 0;
    int step_age_ = 0;
    bool stepping_ = false;
    std::uint64_t random_ = 0x9e3779b97f4a7c15u;

    static constexpr int kForever = 1 << 20;
};

// What the two ports give the game in a frame of training alone.
struct TrainingPads {
    net::NetPad player, dummy;
};

// Once per battle frame, before the game reads the pads. `held` is what the player holds, `dummy` whether the dummy
// (not the CPU or a second player) is the opponent. The player's own pad comes out `delay` frames later. Main guest
// thread.
TrainingPads trainingPads(net::NetPad held, bool dummy, const DummyRules& rules, const DummySight& sight, int delay);
// The fight is over or a new one begins.
void restTrainingDummy();

// Any thread.
void recordDummy(int slot);
void stopDummyRecording();
std::optional<DummyTake> dummyTake();
int dummyRecorded(int slot);

}  // namespace tox2
