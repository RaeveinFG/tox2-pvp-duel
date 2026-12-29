#pragma once

#include <cstdint>

namespace tox2 {

// The motion of an attack that goes on while the fighter stands again and may do everything. After a hit Yuri is free
// before the motion of his basic attack is over (tox2FreeAfterHit()), and in three of them he throws the sword up and
// has not caught it by then (RaeveinFG, 2026-12-28). As in his own game the motion runs to its end when no press puts
// another one in its place. To the fight he stands: only the motion of the stance starts later.
class MotionPlaysOut {
public:
    // He is sent back to standing out of an attack that plays at `speed`.
    constexpr void leavesAttack(std::uint32_t motion, float speed) {
        *this = {};
        state_ = State::Leaves;
        motion_ = motion;
        speed_ = speed;
    }

    // The game starts `motion`, and goes over into it in `blend` frames. True when that has to wait, which is only so
    // for the stance, and once: whatever else starts takes the attack's place.
    constexpr bool waits(std::uint32_t motion, float blend) {
        constexpr std::uint32_t kStance = 0;
        const bool waits = state_ == State::Leaves && motion == kStance && motion_ != kStance;
        const MotionPlaysOut before = *this;
        *this = {};
        if (!waits) return false;
        *this = before;
        state_ = State::PlaysOut;
        blend_ = blend;
        return true;
    }

    // Once per frame in which the fighter stands, with the motion that they show and the frames left of it. True when
    // the stance starts now.
    constexpr bool ends(std::uint32_t motion, std::uint32_t frames_left) {
        if (state_ != State::PlaysOut) return false;
        if (motion != motion_) {
            *this = {};
            return false;
        }
        return frames_left <= 1u;
    }

    [[nodiscard]] constexpr bool playsOut() const { return state_ == State::PlaysOut; }
    [[nodiscard]] constexpr float speed() const { return speed_; }
    [[nodiscard]] constexpr float blend() const { return blend_; }

private:
    enum class State : std::uint8_t { None, Leaves, PlaysOut };
    State state_ = State::None;
    std::uint32_t motion_ = 0;
    float speed_ = 1.0f;
    float blend_ = 0.0f;
};

}  // namespace tox2
