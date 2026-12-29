#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <type_traits>

#include "core/versus_rules.h"

namespace tox2 {

// The pictures of the counter in the folder of a guest fighter, see overlay/tc_counter.h. For the runtime itself, no
// file of the game's archive.
inline constexpr const char* kTcCounterPictures = "tc-counter.png";

// Whether a fighter rests in this action, which ends their string once no attack holds the opponent: standing, running,
// stopping, landing and guarding, and also while the opponent's attacks hold them. Not in an attack, a cast, a step or
// a jump.
constexpr bool tcRests(std::uint32_t action) {
    constexpr std::uint32_t kJumpStart = 7u, kInAir = 8u;
    return (isFree(action) && action != kJumpStart && action != kInAir) || isReacting(action);
}

// What an attack takes out of a gauge.
enum class TcCost : std::uint8_t {
    Nothing,  // the dodge of a strong attack with up or down
    Basic,
    Knock,   // the strong attack that knocks away, which starts a chase
    Launch,  // the one that throws up, which starts one as well
    Arte,
};
constexpr bool isStrong(TcCost cost) { return cost == TcCost::Knock || cost == TcCost::Launch; }
// `attack`: by Ludger's numbers. `arte`, `launch`: what the game's table and the fighter's folder say about it.
// `strong`: it comes from the button of the strong attacks, which in the air brings the same attack as the end of a
// string.
constexpr TcCost tcCost(std::uint32_t attack, bool arte, bool launch, bool strong) {
    constexpr std::uint32_t kStrongAttack = 0x583u, kStrongToTheSide = 0x585u;
    if (launch) return TcCost::Launch;
    if (attack == kStrongAttack || attack == kStrongToTheSide) return TcCost::Knock;
    if (arte) return TcCost::Arte;
    const auto normal = ownNormal(attack);
    if (!normal) return TcCost::Nothing;
    return strong && *normal == OwnNormal::AirBreakAway ? TcCost::Knock : TcCost::Basic;
}

// What the display shows of a gauge.
struct TcShown {
    enum class Ring : std::uint32_t {
        None,
        BasicBack,  // enough TC are spent: one basic attack is back
        AllBack,    // the last TC is back
    };
    std::uint32_t tc = 0;
    Ring ring = Ring::None;
    std::uint32_t ring_age = 0;  // in frames
    bool operator==(const TcShown&) const = default;
};

// What the display shows of the blue mark of a chase (core/chase_link.h): whether it can come now.
struct ChaseSign {
    bool ready = true;    // enough different artes in one combo bring it
    float waited = 1.0f;  // until then: the part of the wait that is over, from 0 to 1
    bool mark = false;    // it is on the opponent
    bool link = false;    // the link that it started runs
    bool operator==(const ChaseSign&) const = default;
};

// What the display shows of a fighter with a gauge.
struct VersusGauge {
    TcShown tc;
    ChaseSign sign;
    bool operator==(const VersusGauge&) const = default;
};

// The gauge that a guest fighter can have in the place of AC (RaeveinFG, 2026-12-25; times measured in the game it
// comes from). An arte takes one TC, and so does a step out of a basic attack. The basic attacks are free, but only so
// many go into one string, with a count of their own on the ground and in the air. The two strong attacks are free as
// well, each once in a string (RaeveinFG, 2026-12-26: with the launch at its start the other one never came out of an
// arte). TC come back one at a time, just as AC do. Nothing in here touches the game.
// Time is counted in battle frames (60 a second). The gauge is part of the state that two PCs in one match have to
// agree on: it can be saved, compared and put back byte by byte.
class TcGauge {
public:
    static constexpr std::uint32_t kFull = 5;
    static constexpr std::uint32_t kGroundBasics = 4;
    static constexpr std::uint32_t kAirBasics = 3;
    static constexpr std::uint32_t kSpentForBasic = 2;  // so many TC give one basic attack back
    static constexpr std::uint32_t kRingFrames = 18;    // a ring is gone after that

    // The start of a round: everything is there.
    void start() { *this = TcGauge{}; }

    // Once per battle frame, before what the fighter does in it. `rests`: tcRests() of their action. `opponent_free`:
    // no attack holds the opponent (isReacting()). When both are true, the string is over and the next one is full.
    // `earns`: they do what brings AC back to the others, at the speed that `feet` has there (acFrameCredit()). In the
    // game the gauge comes from all of it was back in under a second, and going forward made that too quick (RaeveinFG,
    // 2026-12-27).
    void frame(bool rests, bool opponent_free, bool earns, Footwork feet) {
        if (ring_ != TcShown::Ring::None && ++ring_age_ >= kRingFrames) show(TcShown::Ring::None);
        if (rests && opponent_free) {
            fillString();
            spent_ = 0;
        }
        if (tc_ >= kFull || !earns) return;
        credit_ += acFrameCredit(tc_ == 0u, feet);
        if (credit_ < kAcPointCredit) return;
        credit_ = 0;
        if (++tc_ == kFull) show(TcShown::Ring::AllBack);
    }

    // Whether an arte, a basic attack or a strong attack may start. When not, the press does nothing and is not kept
    // for later.
    [[nodiscard]] bool canUseArte() const { return tc_ != 0u; }
    [[nodiscard]] bool canUseBasic(bool in_air) const { return basics(in_air) != 0u; }
    [[nodiscard]] bool canKnock() const { return knocks_ != 0u; }
    [[nodiscard]] bool canLaunch() const { return launches_ != 0u; }

    // One of them starts, in its first frame; for a spell that is the start of the cast. `in_air`: the fighter is off
    // the ground then. The basic attack that artes give back is one of where they are, or one of the other count when
    // none is missing there.
    void arteStarts(bool in_air) {
        if (tc_ == 0u) return;
        --tc_;
        credit_ = 0;
        if (++spent_ < kSpentForBasic) return;
        spent_ = 0;
        const bool to_air = in_air ? air_ < kAirBasics : ground_ >= kGroundBasics;
        if (to_air)
            air_ = std::min(air_ + 1u, kAirBasics);
        else
            ground_ = std::min(ground_ + 1u, kGroundBasics);
        show(TcShown::Ring::BasicBack);
    }
    void basicStarts(bool in_air) {
        std::uint32_t& left = in_air ? air_ : ground_;
        if (left != 0u) --left;
    }
    // A step cancels a basic attack. It gives no basic attack back, as an arte does.
    void stepCancels() {
        if (tc_ == 0u) return;
        --tc_;
        credit_ = 0;
    }
    void knockStarts() { knocks_ = 0; }
    void launchStarts() { launches_ = 0; }
    // In a chase there is only one of the two between two warps, and the one that started it was that.
    void strongInLink() { knocks_ = launches_ = 0; }

    // The warp of a chase: both counts and the strong attacks are back. TC stay as they are.
    void warps() { fillString(); }

    // Every TC is back at once: a strong attack started a chase, or hit in one.
    void refill() {
        if (tc_ < kFull) show(TcShown::Ring::AllBack);
        tc_ = kFull;
        credit_ = spent_ = 0;
    }

    [[nodiscard]] std::uint32_t tc() const { return tc_; }
    [[nodiscard]] std::uint32_t basics(bool in_air) const { return in_air ? air_ : ground_; }

    // For the display, and whether the chime for the last TC sounds in this frame: ask once per frame, after frame().
    [[nodiscard]] TcShown shown() const { return {.tc = tc_, .ring = ring_, .ring_age = ring_age_}; }
    [[nodiscard]] bool chimes() const { return ring_ == TcShown::Ring::AllBack && ring_age_ == 1u; }

    bool operator==(const TcGauge&) const = default;

private:
    void fillString() {
        ground_ = kGroundBasics;
        air_ = kAirBasics;
        knocks_ = launches_ = 1;
    }
    void show(TcShown::Ring ring) {
        ring_ = ring;
        ring_age_ = 0;
    }

    // All of one size, so that there are no bytes between them.
    std::uint32_t tc_ = kFull;
    std::uint32_t credit_ = 0;  // earned for the next TC, of kAcPointCredit
    std::uint32_t spent_ = 0;   // TC spent on artes since the last basic attack came back
    std::uint32_t ground_ = kGroundBasics;
    std::uint32_t air_ = kAirBasics;
    std::uint32_t knocks_ = 1;
    std::uint32_t launches_ = 1;
    TcShown::Ring ring_ = TcShown::Ring::None;
    std::uint32_t ring_age_ = 0;
};
static_assert(std::is_trivially_copyable_v<TcGauge> && std::has_unique_object_representations_v<TcGauge>);

}  // namespace tox2
