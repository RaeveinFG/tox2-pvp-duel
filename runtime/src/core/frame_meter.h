#pragma once

// The frame meter of a training fight: what both fighters did in each battle frame, as two rows of small cells, and the
// numbers players compare attacks by. Only the counting; core/training_frames.h reads the fighters from the game and
// overlay/training_panels.h draws.
//
// A cell is a frame of the game's own time. The game runs slower for a few frames after each hit, so a frame of the
// screen can add less than a whole cell; that way an attack is as long when it hits as when it misses. Frames in which
// neither fighter does anything get no cell. A row is full after kCells frames and then starts again from the left,
// over the frames before. After a pause the meter starts from the left with empty rows.

#include <array>
#include <cstdint>
#include <optional>

namespace tox2 {

enum class FrameState : std::uint8_t {
    Free,      // can act: stands, moves, guards without being hit
    Startup,   // in an attack that cannot hit yet, or not again yet
    Active,    // in an attack that can hit
    Recovery,  // in an attack that is done hitting
    Stun,      // was hit or blocked a hit, is down or getting up
    Step,
};

// One fighter in one battle frame, as read from the game.
struct FighterFrame {
    std::uint32_t action = 0;        // see ActorAction
    std::uint32_t action_frame = 0;  // how long they have been in it
    std::uint32_t attack = 0;
    bool hits = false;         // their running attack can hit in this frame
    bool shot = false;         // so can something of an attack before it
    bool untouchable = false;  // attacks pass through them
};

struct FrameCell {
    FrameState state = FrameState::Free;
    bool shot = false;
    bool untouchable = false;
    bool operator==(const FrameCell&) const = default;
};

// About a fighter's last attack. Frames are counted from 1, the attack's first one.
struct FrameNumbers {
    std::uint32_t attack = 0;
    int first_active = 0;  // the first frame that could hit; 0: none so far
    int lands = 0;         // the frame that did hit first, or was blocked; 0: none so far
    int active = 0;        // how many frames could hit
    int total = 0;         // its length up to where the fighter could act again or went on to the next attack
    bool over = false;     // the fighter can act again
    bool operator==(const FrameNumbers&) const = default;
};

class FrameMeter {
public:
    static constexpr int kCells = 120;  // two seconds
    // A pause of more frames than this ends an exchange: the next one starts from the left.
    static constexpr int kPause = 20;

    // One frame of the screen; `speed` is how much of a frame the game's own time went on in it.
    void frame(const std::array<FighterFrame, 2>& fighters, float speed = 1.0f);

    // How many cells there are since the last start from the left.
    int count() const { return count_; }
    // Whether the last cell is over: neither fighter has done anything since.
    bool resting() const { return idle_ > 0; }
    // The cell with this number, counted from 0. The meter remembers the last 2 * kCells.
    const FrameCell& cell(int player, int number) const { return history_[player][number % kKept]; }
    const FrameNumbers& numbers(int player) const { return fighters_[player].numbers; }
    // How many frames before the other this player could act again after the last contact of an attack; negative:
    // after. Nothing until both can.
    std::optional<int> advantage(int player) const;

private:
    static constexpr int kKept = 2 * kCells;

    struct Fighter {
        FighterFrame last;
        FrameState state = FrameState::Free;
        FrameNumbers numbers;
        int since_active = 0;  // cells of the running attack after its last active one
    };
    // From the moment an attack touches until both can act.
    struct Exchange {
        int attacker = 0;
        std::array<std::optional<int>, 2> free_at;  // in counted frames
    };

    FrameState stateOf(Fighter& fighter, int player, const FighterFrame& now, bool starts);
    void push(const std::array<FrameCell, 2>& cells);

    std::array<Fighter, 2> fighters_{};
    std::array<std::array<FrameCell, kKept>, 2> history_{};
    std::optional<Exchange> exchange_;
    float part_ = 0.0f;  // of the frame that has not become a cell yet
    int count_ = 0;
    int idle_ = kPause + 1;  // frames in which neither did anything
    int now_ = 0;
};

}  // namespace tox2
