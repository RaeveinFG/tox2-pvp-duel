#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

#include "core/versus_rules.h"

namespace tox2 {

// The two rules by which every fighter in Versus stands by a move (RaeveinFG, 2026-12-26), without any access to the
// game, so the unit tests can run them.
//
// "Players can cancel a step into another step in the same direction, but cannot reverse directions on the fly:
// changing direction triggers the 12-frame dash recovery (interruptible only by an arte or basic attack)." "Disable
// both step-canceling and follow-up attack chains on whiffed moves (allow them only on hit or block)."

// A direction on the ground of the arena, of length 1; no direction is all 0.
using GroundWay = std::array<float, 2>;

constexpr GroundWay reversed(const GroundWay& way) { return {-way[0], -way[1]}; }

// Whether two of these are the same direction, within 45 degrees.
constexpr bool sameGroundWay(const GroundWay& one, const GroundWay& other) {
    constexpr float kCosine = 0.7071f;
    return one[0] * other[0] + one[1] * other[1] >= kCosine;
}

// What may follow a step. The steps of the game go along the line to the opponent: a step towards them on the ground,
// or a backstep, which is a hop. A fighter with the D-pad controls dashes in any direction and has DashRecovery for it.
class StepRecovery {
public:
    // The recovery: from which frame of a step it counts, and how long any other direction stays shut then. The next
    // step in the same direction may start from frame 12 on, which is a number of the game (0.2 seconds). With 0 and 12
    // straight back opens in that frame, too. A backstep recovers from its landing on; with 0 it has done so by then.
    static constexpr std::uint32_t kRecoversFrom = 12;
    static constexpr std::uint32_t kRecovery = 12;
    // A step asked for that short before the end comes at the end. An earlier one is forgotten.
    static constexpr std::uint32_t kEarly = 8;

    // Once per frame of the fight: what the fighter does (+0x14 of the actor), for how many frames (+0x20), and the way
    // to the opponent.
    constexpr void frame(std::uint32_t action, std::uint32_t action_frame, const GroundWay& to_opponent) {
        if (isStep(action) && (action != action_ || action_frame < action_frame_)) {
            way_ = wayOf(action, to_opponent);
            asked_ = false;
        }
        action_ = action;
        action_frame_ = action_frame;
        if (action == kBackstep) {
            landed_ = kRecoversFrom != 0 ? kRecovery : 0;
        } else if (action == kStep || !isFree(action)) {
            landed_ = 0;  // another step has its own frames, and an attack or a hit ends the recovery
        } else if (landed_ > 0) {
            --landed_;
        }
        if (left(action, action_frame) == 0) asked_ = false;
    }

    // Frames until every direction is open again, for a fighter who does that now. A backstep has not landed yet, and
    // no step comes out of it.
    [[nodiscard]] constexpr std::uint32_t left(std::uint32_t action, std::uint32_t action_frame) const {
        if (action != kStep) return isFree(action) || action == kBackstep ? landed_ : 0;
        return kRecoversFrom + kRecovery - std::min(action_frame, kRecoversFrom + kRecovery);
    }

    // Whether a fighter who asks for that direction now, for a step or on foot, has to wait. From then on they recover.
    constexpr bool refuses(const GroundWay& way, std::uint32_t action, std::uint32_t action_frame) {
        if (left(action, action_frame) == 0 || (!asked_ && sameGroundWay(way, way_))) return false;
        asked_ = true;
        return true;
    }
    [[nodiscard]] constexpr bool recovers() const { return asked_; }

    // The direction of a step of that kind.
    static constexpr GroundWay wayOf(std::uint32_t step, const GroundWay& to_opponent) {
        return step == kBackstep ? reversed(to_opponent) : to_opponent;
    }

private:
    static constexpr std::uint32_t kStep = 0xfu, kBackstep = 0x10u;

    std::uint32_t action_ = 0;
    std::uint32_t action_frame_ = 0;
    GroundWay way_{};           // of the last step
    std::uint32_t landed_ = 0;  // frames left after a backstep
    bool asked_ = false;        // for another direction, in this recovery
};

// Whether nobody can guard or jump out of an attack that has touched nobody, either. RaeveinFG named steps and further
// attacks. But after a guard everything may start, so a step could still follow a miss.
inline constexpr bool kMissHoldsGuard = true;

// An attack that has only been blocked goes on into the next attack or arte, but no step and no jump comes out of it
// (RaeveinFG, 2026-12-26). This one says whether nobody can guard out of it, either, for the same reason as above: a
// step could follow the guard.
inline constexpr bool kBlockHoldsGuard = true;

// Whether the attack a fighter is in has touched the opponent, as a hit or as a blocked one. Until it does, nothing
// comes out of it and it runs to its end.
class AttackContact {
public:
    // For so many frames a press counts that the game has noted during such an attack, for a step or a basic attack,
    // and for an arte, whose motion takes longer to do again. So it comes out at the end of the attack, or at the
    // contact.
    static constexpr std::uint32_t kEarly = 8;
    static constexpr std::uint32_t kArteEarly = 24;

    // Once per frame of the fight, with the number of the attack (+0x330 of the actor).
    constexpr void frame(std::uint32_t action, std::uint32_t action_frame, std::uint32_t attack) {
        const bool attacks = isAttacking(action);
        const bool begins =
                attacks && (!isAttacking(action_) || (action == action_ ? action_frame < action_frame_
                                                                        : isAction(action, ActorAction::AttackStart)));
        if (begins) {
            std::ranges::rotate(earlier_, earlier_.end() - 1);
            earlier_[0] = attack_;
        }
        // A spell that comes out of an attack begins with its cast.
        began_ = begins || (isAction(action, ActorAction::Cast) && !isAction(action_, ActorAction::Cast));
        if (begins || !attacks) touched_ = hit_ = false;
        action_ = action;
        action_frame_ = action_frame;
        if (attacks) attack_ = attack;  // some attacks go over into another number on their way
    }

    // An attack of the fighter's with that number has touched the opponent, who blocked it or not. A wave or a spell of
    // an earlier attack does not count for the one that runs now.
    constexpr void touch(std::uint32_t attack, bool blocked) {
        if (attack != attack_ && std::ranges::find(earlier_, attack) != earlier_.end()) return;
        if (!isAttacking(action_)) return;
        touched_ = true;
        hit_ |= !blocked;
    }

    // Whether an attack or a cast has begun in this frame.
    [[nodiscard]] constexpr bool began() const { return began_; }
    // Whether the running attack has touched nobody so far.
    [[nodiscard]] constexpr bool missed() const { return isAttacking(action_) && !touched_; }
    // Whether it has touched the opponent, but was blocked every time so far. One hit of many is enough for a step.
    [[nodiscard]] constexpr bool onlyBlocked() const { return isAttacking(action_) && touched_ && !hit_; }

    // Whether it has hit the opponent, who did not block that hit.
    [[nodiscard]] constexpr bool hasHit() const { return isAttacking(action_) && hit_; }

    // Once per frame, with what the game has noted for the time after the attack. True when it has to be forgotten.
    constexpr bool forgets(bool noted, bool arte) {
        const bool counts = noted && (missed() || onlyBlocked()) && !isAction(action_, ActorAction::Cast);
        noted_ = counts ? noted_ + 1u : 0u;
        if (noted_ <= (arte ? kArteEarly : kEarly)) return false;
        noted_ = 0;
        return true;
    }

private:
    std::uint32_t action_ = 0;
    bool began_ = false;
    std::uint32_t action_frame_ = 0;
    std::uint32_t attack_ = 0;
    std::array<std::uint32_t, 3> earlier_{};  // the attacks before it, the last one first
    std::uint32_t noted_ = 0;                 // frames the game has had a press
    bool touched_ = false;
    bool hit_ = false;  // and not only as a blocked one
};

// A basic attack that has touched nobody lets a step out, and nothing else (RaeveinFG, 2026-12-26). An attack at once
// out of that step would be the same bait, so the step has to run for a while first.
class StepOutOfMiss {
public:
    // The first frame of such a basic attack in which the step comes. The game has a time of its own for it in every
    // attack, and with 0 only that one counts.
    static constexpr std::uint32_t kStepFrom = 0;
    // For how many frames of that step no attack and no arte comes out of it.
    static constexpr std::uint32_t kAttackFrom = 12;

    // Once per frame of the fight: what the fighter does (+0x14 of the actor), for how many frames (+0x20), and whether
    // they were in a basic attack that had touched nobody in the frame before.
    constexpr void frame(std::uint32_t action, std::uint32_t action_frame, bool out_of_miss) {
        const bool begins = isStep(action) && (action != action_ || action_frame < action_frame_);
        left_ = begins ? (out_of_miss ? kAttackFrom : 0u) : left_ - std::min(left_, 1u);
        action_ = action;
        action_frame_ = action_frame;
    }

    [[nodiscard]] constexpr bool holdsAttacks() const { return left_ != 0; }

private:
    std::uint32_t action_ = 0;
    std::uint32_t action_frame_ = 0;
    std::uint32_t left_ = 0;
};

// Alvin's charge comes out of every arte while its button is held, also out of one that has touched nobody (RaeveinFG,
// 2026-12-26). He may step out of the charge at any time, so the step out of it waits until an arte that has missed, or
// has only been blocked, would have been over.
class ChargeHold {
public:
    // The arte that runs lets no step out so far, and so many frames of its animation are left.
    constexpr void arteEndsIn(std::uint32_t frames) { arte_left_ = frames; }

    // Once per frame of the fight: whether the fighter is in the charge, and whether they are in an attack that lets no
    // step out so far.
    constexpr void frame(bool charges, bool held) {
        left_ = !charges ? 0u : charges_ ? left_ - std::min(left_, 1u) : arte_left_;
        charges_ = charges;
        if (!held) arte_left_ = 0;
    }

    // Frames for which no step comes out of the charge.
    [[nodiscard]] constexpr std::uint32_t left() const { return left_; }

private:
    std::uint32_t arte_left_ = 0;
    std::uint32_t left_ = 0;
    bool charges_ = false;
};

}  // namespace tox2
