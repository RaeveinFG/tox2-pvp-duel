#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>

namespace tox2 {

// Versus combat rules from RaeveinFG's AC and TP rules sheet v10 (2026-12-22), without any access to the game, so the
// unit tests can run them. Time is counted in battle frames (60 a second), which two PCs in one match agree on.

// Actions of a battle actor (+0x14), found from logs and the decompiled battle code.
enum class ActorAction : std::uint32_t {
    AttackStart = 0x11,
    Attack = 0x12,
    Cast = 0x13,
    ArteRelease = 0x15,
    BlockingHit = 0xb,
    GuardBroken = 0xe,
    HitStun = 0x17,
    Launched = 0x18,
    LyingDown = 0x19,
    GettingUp = 0x1a,
    GettingUpLate = 0x1b,
    LaunchReaction = 0x1f,
    Stunned = 0x20,
    Bound = 0x21,
};

constexpr bool isAction(std::uint32_t action, ActorAction expected) {
    return action == static_cast<std::uint32_t>(expected);
}

// The three parts of the run to the opponent that comes before an attack out of its reach.
constexpr bool runsUp(std::uint32_t action) { return action >= 0x28u && action <= 0x2au; }

// Whether an attack has been asked for but is not far enough for the game to note the press for the next one.
constexpr bool attackBegins(std::uint32_t action, std::uint32_t frame) {
    constexpr std::uint32_t kNotesPresses = 6;  // its script starts four frames after the action
    return runsUp(action) || isAction(action, ActorAction::AttackStart) ||
           (isAction(action, ActorAction::Attack) && frame < kNotesPresses);
}

// Whether a fighter in this action does as they are told: standing, walking, running, jumping, landing and guarding.
constexpr bool isFree(std::uint32_t action) {
    constexpr std::uint32_t kGuarding = 0xau;
    return action <= kGuarding;
}

// The same for a jump, of one who stands on the ground.
constexpr bool canJump(std::uint32_t action) {
    constexpr std::uint32_t kJumpStart = 7u, kInAir = 8u;
    return isFree(action) && action != kJumpStart && action != kInAir;
}

constexpr bool isAttacking(std::uint32_t action) {
    return isAction(action, ActorAction::AttackStart) || isAction(action, ActorAction::Attack) ||
           isAction(action, ActorAction::Cast) || isAction(action, ActorAction::ArteRelease);
}

constexpr bool isOnGround(std::uint32_t action) {
    return isAction(action, ActorAction::LyingDown) || isAction(action, ActorAction::GettingUp) ||
           isAction(action, ActorAction::GettingUpLate);
}

// Whether the fighter cannot act because of the opponent's attacks. An air tech ends it.
constexpr bool isReacting(std::uint32_t action) {
    return isOnGround(action) || isAction(action, ActorAction::BlockingHit) ||
           isAction(action, ActorAction::GuardBroken) || isAction(action, ActorAction::HitStun) ||
           isAction(action, ActorAction::Launched) || isAction(action, ActorAction::LaunchReaction) ||
           isAction(action, ActorAction::Stunned) || isAction(action, ActorAction::Bound);
}

// What some of Yuri's normals do beyond the hit's own reaction (RaeveinFG, 2026-12-22). By Ludger's attack numbers, see
// yuriNumber() in core/guest_fighter.h; ask only for a hit of Yuri's.
enum class YuriHit : std::uint8_t { Plain, LightLaunch, PickUp, Trip, Spin, TurnAround, Stagger, Whirl };

constexpr YuriHit yuriHit(std::uint32_t attack) {
    switch (attack) {
        case 0x4d6u: return YuriHit::LightLaunch;  // up: the rising slash
        case 0x4dau: return YuriHit::PickUp;       // up, second hit
        case 0x4d8u: return YuriHit::Stagger;      // down: hook and swipe keep them up for the sweep
        case 0x4dcu: return YuriHit::Trip;         // down, second hit: the low sweep
        case 0x4dbu: return YuriHit::Spin;         // side, second hit: the right-hand hook
        case 0x585u: return YuriHit::TurnAround;   // the strong attack to the side (RaeveinFG, 2026-12-24)
        case 0x5e9u: return YuriHit::Whirl;        // Crushing Eagle (RaeveinFG, 2026-12-27)
        default: return YuriHit::Plain;
    }
}

// Whether this hit of Yuri's lifts a fighter off the ground into standing hit stun: both up slashes and Crushing Eagle.
// The knockdown limit still holds, so the next knockdown in the combo is a hard one.
constexpr bool yuriPicksUp(YuriHit hit, std::uint32_t action) {
    return (hit == YuriHit::LightLaunch || hit == YuriHit::PickUp || hit == YuriHit::Whirl) && isOnGround(action);
}

// How fast Yuri's attacks play, in percent of the times in his files: his basics, and his artes. One number turns the
// motion, its hits, the times for the next attack and the way together, so that he can be made faster or slower without
// new files. His files have the times of his own game, where the first basic without a direction hits in frame 13 after
// the press, the second in 10, and hits follow each other after 18. RaeveinFG, 2026-12-27, wanted all of his basics
// slower: about 16, 13, and 22 to 23. The first ones down and to the side are less slow than the rest: they would come
// later than in the versions before he got the times of his own game (20 and 19), which RaeveinFG had asked to have
// faster.
inline constexpr std::uint32_t kYuriBasicsPercent = 72u;
inline constexpr std::uint32_t kYuriDownPercent = 94u;  // hits in frame 19
inline constexpr std::uint32_t kYuriSidePercent = 84u;  // 18
inline constexpr std::uint32_t kYuriArtesPercent = 100u;
// `attack`: by Ludger's numbers. The strong attacks and those in the air keep the times of his own game: slowed down
// with the rest they looked like slow motion (RaeveinFG, 2026-12-28).
constexpr float yuriSpeed(bool arte, std::uint32_t attack) {
    constexpr std::uint32_t kFirstOnGround = 0x4d5u, kSide = 0x4d7u, kDown = 0x4d8u, kLastOnGround = 0x4dcu;
    if (!arte && (attack < kFirstOnGround || attack > kLastOnGround)) return 1.0f;
    const std::uint32_t basic = attack == kDown   ? kYuriDownPercent
                                : attack == kSide ? kYuriSidePercent
                                                  : kYuriBasicsPercent;
    return static_cast<float>(arte ? kYuriArtesPercent : basic) / 100.0f;
}

// Whether this hit turns the opponent until their back is to Yuri. Crushing Eagle does so with whoever stands or lies;
// in the air it blows them up and back, as in his own game.
constexpr bool yuriTurns(YuriHit hit, bool in_air = false) {
    return hit == YuriHit::Spin || hit == YuriHit::TurnAround || (hit == YuriHit::Whirl && !in_air);
}

// The turn in hit stun, which ends with the opponent's back to Yuri. That is where they face the way he does. The hook
// and Crushing Eagle make two full turns first; the strong attack to the side only turns them round. `from` and `yuri`
// are the two facings in radians when the hit lands.
inline constexpr std::uint32_t kSpinFrames = 22u;
inline constexpr std::uint32_t kTurnAroundFrames = 8u;
constexpr std::uint32_t spinFrames(YuriHit hit) { return hit == YuriHit::TurnAround ? kTurnAroundFrames : kSpinFrames; }
inline float spinLength(YuriHit hit, float from, float yuri) {
    constexpr float kFullTurn = 2.0f * 3.14159265f;
    const float rest = std::remainder(yuri - from, kFullTurn);
    if (hit == YuriHit::TurnAround) return rest;
    return 2.0f * kFullTurn + (rest < -0.25f * kFullTurn ? rest + kFullTurn : rest);
}
constexpr float spinTurn(std::uint32_t frame, std::uint32_t frames, float length) {
    return length * static_cast<float>(std::min(frame, frames)) / static_cast<float>(frames);
}

// The normals of a guest with strings of their own, "normals=own" in kGuestAbout. In their own game a string is three
// of them and a break attack, and each press picks its attack by the direction held (measured, 2026-12-25). What is
// different here is in nextOwnNormal().
enum class OwnNormal : std::uint8_t {
    First,  // no direction, left or right
    Second,
    LowFirst,  // down
    LowSecond,
    Launcher,  // up
    Rising,    // the second one takes her into the air as well
    AirFirst,
    AirSecond,
    BreakAway,  // the fourth attack: left or right
    BreakLaunch,
    AirBreakAway,
    AirBreak,
};

// Ludger's attack number whose script and row each of them has, in their order. The last two are normals of his hammer:
// his swords have only ten.
inline constexpr std::array<std::uint32_t, 12> kOwnNormals{0x4d5u, 0x4d9u, 0x4d8u, 0x4dcu, 0x4d6u, 0x4dau,
                                                           0x4ddu, 0x4deu, 0x4d7u, 0x4dbu, 0x4e0u, 0x4dfu};

constexpr std::uint32_t ownNormalNumber(OwnNormal normal) { return kOwnNormals[static_cast<std::size_t>(normal)]; }

constexpr std::optional<OwnNormal> ownNormal(std::uint32_t attack) {
    for (std::size_t i = 0; i < kOwnNormals.size(); ++i) {
        if (kOwnNormals[i] == attack) return static_cast<OwnNormal>(i);
    }
    return std::nullopt;
}

constexpr bool isAirNormal(OwnNormal normal) {
    return normal == OwnNormal::AirFirst || normal == OwnNormal::AirSecond || normal == OwnNormal::AirBreakAway ||
           normal == OwnNormal::AirBreak;
}

// The motion of each of them, in their order.
inline constexpr std::array<std::uint32_t, 12> kOwnMotions{50u, 54u, 65u, 66u, 51u, 64u, 58u, 59u, 55u, 56u, 69u, 70u};

constexpr std::optional<OwnNormal> ownNormalOfMotion(std::uint32_t motion) {
    for (std::size_t i = 0; i < kOwnMotions.size(); ++i) {
        if (kOwnMotions[i] == motion) return static_cast<OwnNormal>(i);
    }
    return std::nullopt;
}

// The direction of an attack button, as the game notes it at the press.
enum class PressDirection : std::uint32_t { None, Up, Side, Down };

// A running string of these normals.
struct OwnString {
    std::uint32_t attacks = 0;
    std::uint32_t in_a_row = 0;       // the last ones that came from the same direction
    std::optional<OwnNormal> last{};  // nothing before the first
};

constexpr OwnNormal firstOfPair(OwnNormal normal) {
    return static_cast<OwnNormal>(static_cast<std::uint8_t>(normal) & ~1u);
}

// The frames in which such a fighter goes over from one motion into the next. `frames`: what the game takes, which is 4
// for nearly everything; where it asks for something else, that stays. The game such a guest comes from (measured,
// 2026-12-25) takes 12 from a normal into the other one of its pair, 6 into standing, running and landing, and none
// into another attack. Her swings here hit after 12 frames instead of 19, so 12 is 8.
constexpr double ownBlend(std::uint32_t from, std::uint32_t to, double frames) {
    constexpr double kUsual = 4.0;
    constexpr double kInPair = 8.0;
    constexpr double kToRest = 6.0;
    constexpr double kOutOfKnees = 20.0;
    constexpr std::array<std::uint32_t, 6> kAtRest{0u, 2u, 3u, 11u, 141u, 142u};  // standing, running, landing
    constexpr auto kIsAttack = [](std::uint32_t motion) {
        return (motion >= 50u && motion <= 70u) || (motion >= 100u && motion <= 140u);
    };
    // In these two she stays deep in her knees until an arte is over that she has come down from too early. She gets up
    // out of them as slowly as out of a jump, and may do anything meanwhile.
    constexpr std::array<std::uint32_t, 2> kInHerKnees{158u, 159u};
    if (frames != kUsual) return frames;
    if (to == 0u && std::ranges::find(kInHerKnees, from) != kInHerKnees.end()) return kOutOfKnees;
    if (std::ranges::find(kAtRest, to) != kAtRest.end()) return kToRest;
    if (!kIsAttack(from) || !kIsAttack(to)) return frames;
    const auto last = ownNormalOfMotion(from), next = ownNormalOfMotion(to);
    return last && next && firstOfPair(*last) == firstOfPair(*next) ? kInPair : 0.0;
}

constexpr bool isBreakAttack(OwnNormal normal) {
    return firstOfPair(normal) == OwnNormal::BreakAway || firstOfPair(normal) == OwnNormal::AirBreakAway;
}

// The attack that a press brings next; nothing once a break attack has ended the string. Without a direction she goes
// on swinging left and right, and with down she does the same low (RaeveinFG, 2026-12-25). From the fourth attack on up
// and the sides bring the break attack on the ground. In the air there are only the plain swings, and how many of each
// she has is up to the gauge (core/tc_counter.h). `strong`: with the button of the strong attacks, which in the air
// brings a break attack at any time.
constexpr std::optional<OwnNormal> nextOwnNormal(const OwnString& string, PressDirection direction, bool in_air,
                                                 bool strong = false) {
    constexpr std::uint32_t kNormals = 3u;
    if (string.last && isBreakAttack(*string.last)) return std::nullopt;
    // She leaves the ground in the middle of the rising attack, and what follows it is always an attack in the air.
    if (string.last == OwnNormal::Rising) in_air = true;
    if (strong && in_air) return OwnNormal::AirBreakAway;
    const bool side = direction == PressDirection::Side;
    const bool loops = direction == PressDirection::None || direction == PressDirection::Down;
    if (string.attacks >= kNormals && !in_air && !loops) return side ? OwnNormal::BreakAway : OwnNormal::BreakLaunch;
    OwnNormal first = OwnNormal::First;
    if (in_air)
        first = OwnNormal::AirFirst;
    else if (direction == PressDirection::Up)
        first = OwnNormal::Launcher;
    else if (direction == PressDirection::Down)
        first = OwnNormal::LowFirst;
    const bool goes_on = string.last && firstOfPair(*string.last) == first;
    const std::uint32_t second = goes_on ? string.in_a_row % 2u : 0u;
    return static_cast<OwnNormal>(static_cast<std::uint8_t>(first) + second);
}

constexpr OwnString withOwnNormal(const OwnString& string, OwnNormal normal) {
    const bool goes_on = string.last && firstOfPair(*string.last) == firstOfPair(normal);
    return {.attacks = string.attacks + 1u, .in_a_row = goes_on ? string.in_a_row + 1u : 1u, .last = normal};
}

// Whether a fighter keeps their place when the two bodies touch: they are attacking and the other is being hit, so the
// other takes the whole push. An arte that pulls the opponent in would otherwise shove its own user away. Blocking is
// not being hit; there both share the push.
constexpr bool holdsGround(std::uint32_t action, std::uint32_t other_action) {
    return isAttacking(action) && isReacting(other_action) && !isAction(other_action, ActorAction::BlockingHit);
}

// Whether the user of this attack stays where they are. Leia's 0x698 moves its user 70 units to the side of the
// opponent; in a duel only free run sidesteps (RaeveinFG, 2026-12-22).
constexpr bool staysInPlace(std::uint32_t action, std::uint32_t attack) {
    constexpr std::uint32_t kSidesteppingArte = 0x698u;
    return isAttacking(action) && attack == kSidesteppingArte;
}

// Whether this attack catches: it puts a launched fighter into standing hit stun and holds one in hit stun longer.
// Milla's jumping normal, the homing wind ball (RaeveinFG, 2026-12-22): the game gives a launched fighter no reaction
// to it, and its hit stun of 40 frames ends just before her next normal can hit, in frame 42.
constexpr bool catchesInCombo(std::uint32_t attack) {
    constexpr std::uint32_t kMillaWindBall = 0x2bu;
    return attack == kMillaWindBall;
}

// Whether a hit brings the fighter down instead of up, by the reaction in its record and by how fast it lifts them, in
// units a second. After an arte with such a hit nobody recovers, neither in the air nor on the ground (RaeveinFG,
// 2026-12-28). `in_air`: the fighter is off their feet; whoever stands only flinches at a push downwards, unless the
// hit blows them away.
constexpr bool knocksDown(std::uint32_t reaction, float lift, bool in_air) {
    constexpr std::uint32_t kBlownAway = 3u, kKnockedDown = 4u;
    // Two artes of Muzet's drag the opponent along with 100 downwards, which is less than their own weight.
    constexpr float kStrikesDown = -200.0f;
    return reaction == kKnockedDown || (lift <= kStrikesDown && (in_air || reaction == kBlownAway));
}

// Whether a hit throws the fighter straight up, by the same numbers and how fast it pushes them away. After an arte with
// such a hit nobody recovers either (RaeveinFG, 2026-12-29). The game's artes are on two sides: a push of at most a fifth
// of the lift, or one of about a third and more, which throw them up and away.
constexpr bool throwsStraightUp(std::uint32_t reaction, float push, float lift) {
    constexpr std::uint32_t kBlownAway = 3u;
    constexpr float kMostPush = 0.25f;
    return reaction == kBlownAway && lift > 0.0f && (push < 0.0f ? -push : push) <= lift * kMostPush;
}

// Hit stun in the game's unit of about 1.6 frames. A catch out of a launch: some 70 frames, which include the fall.
inline constexpr float kStandingHitStun = 45.0f;
// A catch in hit stun: about 51 frames, enough for her next normal. AC bounds a string of wind balls, one each.
inline constexpr float kHeldHitStun = 32.0f;

// What a hit adds to the hit stun it has in the game, in the same unit. Muzet's Soul Absorption hits four times, every
// 27 frames, and even when all of it lands the opponent could act 4 frames before her. The last hit holds them 10
// frames longer (RaeveinFG, 2026-12-27), so she is first by 6. `frame`: of the attack, when it hits.
constexpr float moreHitStun(std::uint32_t attack, std::uint32_t frame) {
    constexpr std::uint32_t kSoulAbsorption = 0x4cbu;
    constexpr std::uint32_t kLastHitFrom = 140u;  // they land in frames 72, 99, 126 and 153
    constexpr float kTenFrames = 9.0f;            // measured: 6.25 are 7 frames
    return attack == kSoulAbsorption && frame >= kLastHitFrom ? kTenFrames : 0.0f;
}

// Whether this attack always staggers a fighter it hits, except one who is launched or down. Binding Sphere (Milla's
// and Muzet's) is a knockdown for the game, which turns a knockdown into a stagger by chance, so the same arte held the
// opponent in one use and threw them down in the next (RaeveinFG, 2026-12-22: no random knockdown or air tech).
constexpr bool alwaysStaggers(std::uint32_t attack) {
    constexpr std::uint32_t kMillaBindingSphere = 0x34u;
    constexpr std::uint32_t kMuzetBindingSphere = 0x41fu;
    return attack == kMillaBindingSphere || attack == kMuzetBindingSphere;
}

// Whether a fighter's arte pulls the opponent back to where they were at its release: Milla's Splash while the water
// falls there, only when it was charged (RaeveinFG, 2026-12-22). A tapped one is an Attack and never gets to
// ArteRelease.
constexpr bool pullsOpponent(std::uint32_t action, std::uint32_t attack) {
    constexpr std::uint32_t kMillaSplash = 0x42u;
    return isAction(action, ActorAction::ArteRelease) && attack == kMillaSplash;
}

// Whether a fighter is in a step or a backstep, and whether it is still the dash itself: a step on the ground slides to
// a stop after so many frames, a backstep is a hop until they land.
inline constexpr std::uint32_t kDashFrames = 8u;
constexpr bool isStep(std::uint32_t action) {
    constexpr std::uint32_t kStep = 0xfu, kBackstep = 0x10u;
    return action == kStep || action == kBackstep;
}
constexpr bool isDash(std::uint32_t action, std::uint32_t frame) {
    constexpr std::uint32_t kStep = 0xfu;
    return isStep(action) && (action != kStep || frame < kDashFrames);
}

// Whether a fighter with the D-pad controls starts to run in this frame of an action that the game would let end first.
// Held free run ends a step on the ground once it has moved (RaeveinFG, 2026-12-24, for the double tap), and any held
// direction ends a landing or the slide after a run, as in their own game (RaeveinFG, 2026-12-25).
constexpr bool runsFromStep(std::uint32_t action, std::uint32_t frame, bool free_run, bool direction) {
    constexpr std::uint32_t kStep = 0xfu;
    constexpr std::uint32_t kLanding = 9u;
    constexpr std::uint32_t kStopping = 6u;
    return (action == kStep && !isDash(action, frame) && free_run) ||
           ((action == kLanding || action == kStopping) && (free_run || direction));
}

// Whether such a fighter can start a dash in the direction of the left stick now: out of free run, or on the way into
// it. (RaeveinFG, 2026-12-25)
constexpr bool dashesFromRun(std::uint32_t action, bool free_run, bool on_ground) {
    constexpr std::uint32_t kStanding = 3u, kStopping = 6u;  // free run and running are between these two
    constexpr std::uint32_t kLanding = 9u;
    return ((action >= kStanding && action <= kStopping) || action == kLanding) && free_run && on_ground;
}

// How far such a fighter turns to the opponent in this frame, in radians: once they stop after a run, until half a turn
// is done, at the speed they turn with in their own game (measured, 2026-12-25). There they keep their back to the
// opponent until the next press; RaeveinFG wants them to turn here (2026-12-25). A guard or a jump during the turn
// brings them round within four frames, as a jump does there. Attacks and steps turn everybody at once, by the game.
constexpr float turnAfterRunPerFrame(std::uint32_t action, std::uint32_t last_action, std::uint32_t frame) {
    constexpr std::uint32_t kStanding = 3u, kFreeRun = 4u, kStopping = 6u, kJumpStart = 7u, kInAir = 8u,
                            kGuarding = 0xau;
    constexpr std::uint32_t kHalfTurnFrames = 17u, kQuickFrames = 4u;
    constexpr float kCalm = 0.1885f;   // 10.8 degrees
    constexpr float kQuick = 0.7854f;  // 45 degrees
    const bool stops = action == kStopping || (action == kStanding && frame <= kHalfTurnFrames &&
                                               (last_action == kStopping || last_action == kFreeRun));
    if (stops) return kCalm;
    const bool quick = action == kJumpStart || action == kInAir || action == kGuarding;
    return quick && frame <= kQuickFrames ? kQuick : 0.0f;
}

inline constexpr float kHalfTurn = 3.14159265f;

// The angle of (x, z) from the z axis, as atan2(x, z) gives it, good to 0.0001. Both PCs of a match have to get the
// same to the last digit, and the function of the C library goes another way on another processor.
constexpr float angleOf(float x, float z) {
    const float across = x < 0.0f ? -x : x, along = z < 0.0f ? -z : z;
    if (across == 0.0f && along == 0.0f) return 0.0f;
    const bool steep = across > along;
    const float t = steep ? along / across : across / along;
    const float s = t * t;
    float angle = t * (0.9998660f + s * (-0.3302995f + s * (0.1801410f + s * (-0.0851330f + s * 0.0208351f))));
    if (steep) angle = 0.5f * kHalfTurn - angle;
    if (z < 0.0f) angle = kHalfTurn - angle;
    return x < 0.0f ? -angle : angle;
}

// The facing of a fighter who looks along (x, z). The game counts it from the other side.
constexpr float facingAlong(float x, float z) { return angleOf(-x, -z); }

// The facing one frame further on the way from `from` to `to`, `most` radians at most. Half a turn goes through the
// side where the camera stands, so the player sees the fighter's face and not their back. `camera`: the angle of its
// place, as angleOf() gives it.
inline float turnedTowards(float from, float to, float camera, float most) {
    constexpr float kNearlyHalf = 2.6f;
    constexpr float kWhole = 2.0f * kHalfTurn;
    float rest = std::remainder(to - from, kWhole);
    if (std::fabs(rest) > kNearlyHalf) {
        const bool rising = std::remainder(from - camera, kWhole) > 0.0f;
        if (rising != (rest > 0.0f)) rest += rising ? kWhole : -kWhole;
    }
    return std::fabs(rest) <= most ? to : std::remainder(from + (rest > 0.0f ? most : -most), kWhole);
}

// Whether such a fighter stands still in this frame, because an attack of theirs begins: until its script makes the
// first step, which is after the fourth frame at the earliest. The game lets everybody slide on with what is left of
// the run to the opponent, or of the step of the attack before, for 60 units and more. In the game such a guest comes
// from whoever attacks out of a run stands at once, and RaeveinFG saw her slide (2026-12-25). A jump keeps its way.
constexpr bool standsForAttack(std::uint32_t action, std::uint32_t last_action, std::uint32_t frame, bool on_ground) {
    constexpr std::uint32_t kFirstFrames = 4u;
    const bool starts = isAction(action, ActorAction::AttackStart);
    if (!starts && !(isAction(action, ActorAction::Attack) && frame < kFirstFrames)) return false;
    // In the air only out of another attack. The second action of an attack follows the first, which had its turn.
    return on_ground || isAction(last_action, ActorAction::Attack);
}

// The attacks that such a fighter does not stand still for, by Ludger's numbers: her running attack goes on with the
// run it comes out of, and the two dodges, on the strong attack with up and with down, are nothing but their way to the
// side.
constexpr bool goesOnWithItsWay(std::uint32_t attack) {
    constexpr std::uint32_t kDodgeUp = 0x584u, kRunningAttack = 0x585u, kDodgeDown = 0x586u;
    return attack == kDodgeUp || attack == kRunningAttack || attack == kDodgeDown;
}

// The strong attack of such a fighter, the one that starts a chase, goes after the opponent before it hits: as far as
// two of her neutral attacks step, but no closer than the hit needs, so that it shoves nobody who is near already
// (RaeveinFG, 2026-12-25). `strong`: the attack in the air came from the button of the strong attacks. Returns how far
// she goes in this frame of the attack, 0 while she stands for the hit, and nothing for the frames and attacks that are
// none of this. `launches`: it is the launch, which goes as far.
constexpr std::optional<float> strongStep(std::uint32_t attack, bool strong, std::uint32_t frame, float distance,
                                          bool launches = false) {
    constexpr std::uint32_t kOnGround = 0x583u, kInAir = 0x4e0u;
    constexpr float kWay = 104.0f;
    constexpr float kNearEnough = 110.0f;  // from middle to middle
    const bool in_air = attack == kInAir && strong;
    if (attack != kOnGround && !in_air && !launches) return std::nullopt;
    const std::uint32_t frames = in_air ? 8u : 11u;  // the hits are in the 9th, and in the 13th for the other two
    if (frame == 0u || frame > frames + 1u) return std::nullopt;
    if (frame > frames) return 0.0f;
    return std::clamp(distance - kNearEnough, 0.0f, kWay / static_cast<float>(frames));
}

// Both up slashes of Yuri's go after an opponent who lies far away: up to 210 units, before the blade sweeps over the
// ground (RaeveinFG, 2026-12-27: they missed whoever lay there). After Azure Wolf Strike the opponent lies 360 away.
// Whoever stands is not chased, and whoever lies near is reached by the step the attack has anyway. PickupRun ends the
// way at the body that lies there. `attack` is Ludger's number, `distance` from middle to middle. Returns how
// far he goes in this frame of the attack, 0 in the frame he stops in, and nothing for all others.
inline constexpr float kLiesFar = 175.0f;
inline constexpr std::uint32_t kPickupStepFirst = 2u;
constexpr std::optional<float> pickupStep(std::uint32_t attack, std::uint32_t frame, float distance) {
    constexpr std::uint32_t kLast = 15u;  // the blade is down in the 20th
    constexpr float kWay = 210.0f;
    constexpr float kNearEnough = 110.0f;  // from middle to middle
    const YuriHit hit = yuriHit(attack);
    if (hit != YuriHit::LightLaunch && hit != YuriHit::PickUp) return std::nullopt;
    if (frame < kPickupStepFirst || frame > kLast + 1u) return std::nullopt;
    if (frame > kLast) return 0.0f;
    return std::clamp(distance - kNearEnough, 0.0f, kWay / static_cast<float>(kLast - kPickupStepFirst + 1u));
}

// The way to somebody who lies far away. The game lets nobody walk through a body on the ground, and how far its middle
// is from its edge depends on how it lies. So he stops once he gets no closer: he pushed it 220 units along the floor
// (RaeveinFG, 2026-12-27).
class PickupRun {
public:
    // Before the first step, with the distance at which the attack begins.
    void begin(float distance) {
        goes_ = distance > kLiesFar;
        distance_ = distance;
        stuck_ = 0;
    }
    [[nodiscard]] bool goes() const { return goes_; }
    // How far he really goes when he wants to go `step` from `distance` away.
    float next(float step, float distance) {
        constexpr float kGetsCloser = 0.25f;  // of a step, in a frame
        constexpr std::uint32_t kStuckFrames = 2u;
        if (stuck_ < kStuckFrames && step > 0.0f) stuck_ = distance_ - distance < step * kGetsCloser ? stuck_ + 1u : 0u;
        distance_ = distance;
        return stuck_ < kStuckFrames ? step : 0.0f;
    }

private:
    float distance_ = 0.0f;
    std::uint32_t stuck_ = 0;  // frames in a row
    bool goes_ = false;
};

// Yuri's artes that may start in the air and rise themselves: Severing Fang, Wailing Havoc and Pyre Havoc. In the air
// they do so with the first frame of their motion, which the game holds for a few frames while it goes over from the
// last pose. He stays at his height until then: he fell 110 units first, out of Wailing Blast, and it looked as if he
// snapped to the ground (RaeveinFG, 2026-12-27). `attack` is Ludger's number.
constexpr bool holdsHeight(std::uint32_t attack, std::uint32_t frame) {
    constexpr std::uint32_t kSeveringFang = 0x502u, kWailingHavoc = 0x509u, kPyreHavoc = 0x5e6u, kRises = 4u;
    return (attack == kSeveringFang || attack == kWailingHavoc || attack == kPyreHavoc) && frame < kRises;
}

// The lift of a hit that draws a lower opponent up to the attacker (RaeveinFG, 2026-12-25), in units a second. `own`:
// what the hit lifts anyway, `missing`: how far below the wanted height the opponent is. Each hit of the whirl makes up
// half of it before the next one, so the way gets shorter from hit to hit and the opponent does not jump there at once.
// Whoever is high enough gets the hit's own lift.
constexpr float drawnLift(float own, float missing) {
    constexpr float kBetweenHits = 0.1f;  // six frames
    constexpr float kGravity = 1800.0f;
    constexpr float kFastest = 900.0f;  // the strong attack of Ludger throws up with 914
    if (missing <= 0.0f) return own;
    return std::clamp(missing * 0.5f / kBetweenHits + kGravity * kBetweenHits * 0.5f, own, std::max(own, kFastest));
}

// The lift of a hit that has the opponent `rises` higher (or lower, below 0) after `frames` frames, in units a second.
// Yuri and his opponent stay at one height that way through the artes that go up, whether the opponent stood, lay or
// was in the air before (RaeveinFG, 2026-12-27). The game takes 1800 a second off the speed each second.
constexpr float levelLift(float rises, std::uint32_t frames) {
    constexpr float kFallsPerFrame = 0.5f;  // units a frame, more with every frame
    constexpr float kFrames = 60.0f;
    constexpr float kFastestDown = -500.0f;  // as a hit that strikes down
    constexpr float kFastestUp = 1200.0f;
    if (frames == 0) return 0.0f;
    const auto count = static_cast<float>(frames);
    const float fallen = kFallsPerFrame * count * (count - 1.0f) * 0.5f;
    return std::clamp((rises + fallen) * kFrames / count, kFastestDown, kFastestUp);
}

// The speed such a fighter has left after one more frame of stopping, `frame` frames into it. The game brakes everybody
// evenly, which takes a run 33 frames and 220 units. In their own game every frame leaves 85 percent, and her clip goes
// on after the slide until it is over (measured, 2026-12-25). The game ends the stop as soon as the speed is 0, so it
// is a very low one until then. Speeds are in units a second.
constexpr double stoppingSpeed(double speed, std::uint32_t frame) {
    constexpr double kLeft = 0.85;
    constexpr double kSlowest = 30.0;
    constexpr double kStandsStill = 0.1;
    constexpr std::uint32_t kClipFrames = 30u;
    if (frame >= kClipFrames) return 0.0;
    const double left = speed * kLeft;
    return left < kSlowest ? kStandsStill : left;
}

// Which step a fighter comes down from while in this action: 0 a step, 1 a backstep, nothing for a jump.
constexpr std::optional<std::size_t> landsFromStep(std::uint32_t action, std::uint32_t last_action) {
    constexpr std::uint32_t kStep = 0xfu;
    constexpr std::uint32_t kBackstep = 0x10u;
    constexpr std::uint32_t kLanding = 9u;
    const std::uint32_t from = action == kLanding ? last_action : action;
    if (from == kStep) return 0u;
    if (from == kBackstep) return 1u;
    return std::nullopt;
}

// Whether a fighter in this action can be pulled. Steps dodge the pull and a fighter on the ground is left alone.
constexpr bool canBePulled(std::uint32_t action) {
    constexpr std::uint32_t kStep = 0xfu;
    constexpr std::uint32_t kStepEnd = 0x10u;
    return action != kStep && action != kStepEnd && !isOnGround(action);
}

// How far such a pull moves a fighter in one frame, on x and z, who is `x` and `z` away from its centre. Each hit of
// Splash shoves them about 130 units out over the 24 frames to the next one. Running is 6.3 units a frame, so a fighter
// who is free to run gets out slowly.
inline std::array<float, 2> pullStep(float x, float z) {
    constexpr float kReach = 350.0f;  // a fighter this far got away
    constexpr float kPerFrame = 4.0f;
    constexpr float kCentre = 15.0f;  // close enough
    const float distance = std::sqrt(x * x + z * z);
    if (distance <= kCentre || distance > kReach) return {0.0f, 0.0f};
    const float share = std::min(kPerFrame, distance - kCentre) / distance;
    return {x * share, z * share};
}

// Gaius' two strong attacks: the neutral one, and the one for left and right.
inline constexpr std::uint32_t kGaiusStrongNeutral = 0x3f6u;
inline constexpr std::uint32_t kGaiusStrongSide = 0x5ceu;

// Whether a step can cancel this attack once it hit, unblocked: Gaius' strong attacks (RaeveinFG, 2026-12-22 and 24).
// The neutral one hits in frame 33 and leaves the ground in frame 35, too soon to react on the ground, so the step also
// works in the air.
constexpr bool stepCancelsOnHit(std::uint32_t attack) {
    return attack == kGaiusStrongNeutral || attack == kGaiusStrongSide;
}

// Whether a step can cancel this attack in its frame `frame` because it cannot hit yet: Gaius' strong attack to the
// side, to fake it (RaeveinFG, 2026-12-24). It hits from frame 43 on; once it can hit, a miss or a block leaves him in
// it.
constexpr bool stepCancelsBeforeHit(std::uint32_t attack, std::uint32_t frame) {
    constexpr std::uint32_t kFirstActive = 43u;
    return attack == kGaiusStrongSide && frame < kFirstActive;
}

// The arte that takes `arte` out of the rest of a combo once it connected; 0 for none. Gaius' Swallow Fury and Demonic
// Wrath did too much damage together (RaeveinFG, 2026-12-24). The other way round both can be used.
constexpr std::uint32_t lockedOutBy(std::uint32_t arte) {
    constexpr std::uint32_t kSwallowFury = 0x3fdu;
    constexpr std::uint32_t kDemonicWrath = 0x69du;
    return arte == kDemonicWrath ? kSwallowFury : 0u;
}

// Whether a strong attack stuns by the game's own chance. Normal and strong attacks never stun in Versus, except
// Ludger's strong attack to the left or right with the hammer (RaeveinFG, 2026-12-24).
constexpr bool strongAttackCanStun(std::uint32_t attack) {
    constexpr std::uint32_t kLudgerHammerSide = 0x589u;
    return attack == kLudgerHammerSide;
}

// How many hits a fighter takes without a flinch while preparing this attack: three in Gaius' Divine Ascension
// (RaeveinFG, 2026-12-24). In the game itself he guards without the button until he strikes; the hits keep the damage
// they have on that guard.
constexpr std::uint32_t armorHits(std::uint32_t attack) {
    constexpr std::uint32_t kDivineAscension = 0x404u;
    return attack == kDivineAscension ? 3u : 0u;
}

// Whether a hit goes through such armor and ends it: the ones that break a guard do. The left and right strong attacks
// have 100 guard damage, a few of their hits 50, nearly all other attacks 4.
constexpr bool breaksArmor(float guard_damage) { return guard_damage >= 50.0f; }

// The share of its damage an attack keeps, for attacks that hit too hard next to the others.
constexpr std::uint32_t attackDamagePercent(std::uint32_t attack) {
    constexpr std::uint32_t kIncinerationWave = 0x3feu;  // Gaius; 9 % less (RaeveinFG, 2026-12-22)
    if (attack == kIncinerationWave) return 91u;
    // Alvin's heavy artes did 800 to 1600 of 2537 HP in one use at Lv 50, his arcane artes about 500. At 75 % Cross
    // Cleave still took a third of the HP, as much as a whole combo should (RaeveinFG, 2026-12-22: too much damage).
    constexpr std::uint32_t kDemonInferno = 0x61u;
    constexpr std::uint32_t kCrossCleave = 0x63u;
    constexpr std::uint32_t kBoilermaker = 0x5dcu;
    if (attack == kDemonInferno || attack == kCrossCleave || attack == kBoilermaker) return 50u;
    return 100u;
}

// The share of their damage a fighter keeps, at every level and on top of attackDamagePercent.
constexpr std::uint32_t fighterDamagePercent(std::uint32_t character) {
    constexpr std::uint32_t kGaius = 7u;  // 5 % less, to take two combos for a KO (RaeveinFG, 2026-12-22)
    return character == kGaius ? 95u : 100u;
}

// Muzet's Spell Boost in a duel: from which share of her full HP down her spells hit harder, and what they do then,
// both in percent (RaeveinFG, 2026-12-27). In the game the skill goes by her TP: the fewer she has, the stronger, up to
// twice as strong. A duel starts with none.
struct SpellBoost {
    std::uint32_t up_to_hp = 35;
    std::uint32_t damage = 125;
};
inline constexpr SpellBoost kSpellBoost;
// Whether an attack of that kind gets it now. Like the game's skill it is for the artes with a casting time, the kinds
// 4 to 6 of the arte table, and not for those she does with her hair and hands.
constexpr bool isSpellBoosted(std::uint32_t character, std::uint32_t kind, std::uint32_t hp, std::uint32_t full_hp) {
    constexpr std::uint32_t kMuzet = 8u;
    return character == kMuzet && kind >= 4u && kind <= 6u &&
           std::uint64_t{hp} * 100u <= std::uint64_t{full_hp} * kSpellBoost.up_to_hp;
}

// Normal attacks did almost nothing next to artes at a low damage share (Lv 50 at 25 %: ~40-60 per hit against 100-290
// for artes), so they get twice the share, at most 100 % (RaeveinFG, 2026-12-21: 50 % for normals at 25 %).
constexpr std::uint32_t normalAttackPercent(std::uint32_t percent) {
    return percent >= 100u ? percent : std::min(100u, percent * 2u);
}

struct DamagingHit {
    std::uint32_t attack = 0;
    std::uint32_t attacker_character = 0;
    bool arte = true;
    bool from_behind = false;
    bool burst = false;      // of Yuri's burst artes
    bool by_motion = false;  // an arte done with its motion
    bool boosted = false;    // isSpellBoosted()
    // In a chase of the attacker: what its warps leave of a hit from the front.
    std::optional<std::uint32_t> chase_percent;
};

// What a hit of `full` damage in the game costs in a duel; `level_percent` is the share of damage at the duel's level.
constexpr std::uint32_t versusDamage(std::uint32_t full, std::uint32_t level_percent, const DamagingHit& hit) {
    // A back hit keeps 60 % (RaeveinFG, 2026-12-21: back hits far too strong). The game adds about 20 % from behind
    // (median of 7 Gaius attacks, 2026-12-22), so a back hit does about 0.72 times a front hit.
    constexpr std::uint32_t kBackHitPercent = 60u;
    // In a chase the fighter is behind the opponent after every other warp. There only the warps count, so this takes
    // just the game's own 20 % off again (RaeveinFG, 2026-12-25).
    constexpr std::uint32_t kBackHitInChase = 83u;
    // Which side of the opponent a burst hits is chance, since they may still be spinning when it begins. From behind
    // it does half of what it does from the front (RaeveinFG, 2026-12-28), with the game's own 20 % counted in.
    constexpr std::uint32_t kBackHitInBurst = 42u;
    constexpr std::uint32_t kMotionPercent = 115u;  // RaeveinFG, 2026-12-25; not for buttons, right stick or L1
    const std::array<std::uint32_t, 7> shares{hit.arte ? level_percent : normalAttackPercent(level_percent),
                                              !hit.from_behind    ? 100u
                                              : hit.burst         ? kBackHitInBurst
                                              : hit.chase_percent ? kBackHitInChase
                                                                  : kBackHitPercent,
                                              attackDamagePercent(hit.attack),
                                              fighterDamagePercent(hit.attacker_character),
                                              hit.by_motion ? kMotionPercent : 100u,
                                              hit.boosted ? kSpellBoost.damage : 100u,
                                              hit.chase_percent.value_or(100u)};
    if (full == 0u) return 0u;
    std::uint64_t damage = full;
    for (const std::uint32_t share : shares) damage = damage * share / 100u;
    return damage == 0u ? 1u : static_cast<std::uint32_t>(damage);  // a hit still costs at least 1 HP
}

// Where player 1 starts on the arena's x axis: kStartDistance from the opponent, on the side of their own start. Both
// players are turned along that axis, so they face each other only when their z is the same too.
constexpr float duelStartX(float opponent_x, float own_x) {
    constexpr float kStartDistance = 500.0f;  // the melee start (Ludger, Jude)
    return own_x < opponent_x ? opponent_x - kStartDistance : opponent_x + kStartDistance;
}

// How much faster than the game the animation of a fighter's normal attack plays in the attack's frame `frame`;
// `opener`: the attack does not follow another normal. The attack hits when its animation reaches a set time. Only the
// wind-up is sped up, so the recovery keeps its length.
// Measured in game, RaeveinFG's numbers of 2026-12-22. Leia: every normal; her first hit in frame 17, the game's is 21
// or 22. Only the opener, since their later normals are fast as they are: Jude, a hit in frame 15 for the game's 18,
// Milla, frame 20 for 31, Muzet, 24 for 27, and Rowen, 30 for 36 (from the start distance, with the shot's flight).
constexpr float normalWindUpSpeed(std::uint32_t character, bool opener, std::uint32_t frame) {
    struct WindUp {
        std::uint32_t character;
        bool opener_only;
        std::uint32_t last_frame;
        float speed;
    };
    constexpr std::array<WindUp, 5> kWindUps{{
            {1u, true, 14u, 1.35f},   // Jude
            {2u, true, 19u, 2.0f},    // Milla
            {5u, true, 13u, 1.65f},   // Rowen
            {6u, false, 16u, 1.42f},  // Leia
            {8u, true, 23u, 1.13f},   // Muzet
    }};
    for (const WindUp& wind_up : kWindUps) {
        if (wind_up.character != character) continue;
        return frame <= wind_up.last_frame && (opener || !wind_up.opener_only) ? wind_up.speed : 1.0f;
    }
    return 1.0f;
}

constexpr std::uint32_t kAlvinCharge = 0xbeu;  // holding the arte button after an arte charges the sword

// Whether the speed of normalWindUpSpeed ends early, in the attack's frame `frame`: for Milla's jumping normal, the
// wind ball. The ball flies as long as her animation goes on, so sped up any longer it only reached half as far
// (RaeveinFG, 2026-12-24). It still leaves her hand in frame 10 and now flies for 25 frames, as in the game.
constexpr bool windUpIsOver(std::uint32_t attack, std::uint32_t frame) {
    constexpr std::uint32_t kWindBall = 0x2bu;
    return attack == kWindBall && frame >= 8u;
}

// How much faster than the game a whole attack plays, for moves other than normals. RaeveinFG, 2026-12-22: Alvin's
// charge a bit faster. The game takes 40 frames to the charge and about 40 more after the button is let go; the charge
// itself waits for the attack's script, not for the animation, so that wait goes down faster too.
constexpr float moveSpeed(std::uint32_t attack) { return attack == kAlvinCharge ? 1.25f : 1.0f; }

// Whether a step can cancel this attack at any time: Alvin's charge, so that he is not stuck in it when the opponent
// comes at him (RaeveinFG, 2026-12-22).
constexpr bool stepCancelsAlways(std::uint32_t attack) { return attack == kAlvinCharge; }

// How many of Alvin's three Charge Plus skills are on at a level; each lets him store one charge more than the one he
// has without them (RaeveinFG, 2026-12-22: Charge Plus at 50, Charge Plus 2 at 100, Charge Plus 3 at 200).
constexpr std::uint32_t chargePlusSkills(std::uint32_t level) {
    return level >= 200u ? 3u : level >= 100u ? 2u : level >= 50u ? 1u : 0u;
}

// Whether the visual effects of a fighter's normals end with the attack. Milla's keep their own time, up to 65 frames,
// so with the faster opener they stayed in the air after the swing and ran on over the next attack.
constexpr bool effectsEndWithNormal(std::uint32_t character) { return character == 2u; }

// The time in seconds an effect has left when it is ended that way, so that it does not disappear within one frame.
inline constexpr float kEndedEffectSeconds = 4.0f / 60.0f;

// How a fighter moves on their own, for the AC recovery.
enum class Footwork : std::uint8_t {
    Standing,
    Moving,
    Approaching,  // towards an opponent whom no attack holds
};

// Going towards the opponent brings AC back quicker than any other way (RaeveinFG, 2026-12-26), so that attacking pays
// and running away does not. While an attack holds the opponent it counts as any movement: a quick recovery while
// moving had made combos of 54 hits (2026-12-20).
// `moved`: x and z of the way since the last frame, `to_opponent`: from the fighter to them.
constexpr Footwork footwork(const std::array<float, 2>& moved, const std::array<float, 2>& to_opponent,
                            bool opponent_held) {
    constexpr float kStill = 0.7f;  // moved less than this in a frame: standing still
    const float way = moved[0] * moved[0] + moved[1] * moved[1];
    if (way <= kStill * kStill) return Footwork::Standing;
    // Within 45 degrees, as for two steps in the same direction.
    const float along = moved[0] * to_opponent[0] + moved[1] * to_opponent[1];
    const float distance = to_opponent[0] * to_opponent[0] + to_opponent[1] * to_opponent[1];
    const bool towards = along > 0.0f && 2.0f * along * along >= way * distance;
    return towards && !opponent_held ? Footwork::Approaching : Footwork::Moving;
}

// AC recovery. A point needs kAcPointCredit; each frame earns by what the fighter does, so the times of all three add
// up to the same point: standing 48 frames, approaching 72, moving 216; at 0 AC 72, 96 and 240.
inline constexpr std::uint32_t kAcPointCredit = 4320u;

constexpr std::uint32_t acFrameCredit(bool empty, Footwork feet) {
    switch (feet) {
        case Footwork::Standing: return empty ? 60u : 90u;
        case Footwork::Approaching: return empty ? 45u : 60u;
        case Footwork::Moving: break;
    }
    return empty ? 18u : 20u;
}

// Whether a fighter blocks in the air, which earns no AC: Milla can stay up there on block (RaeveinFG, 2026-12-22).
constexpr bool blocksInAir(std::uint32_t action, bool on_ground) {
    constexpr std::uint32_t kFirstBlock = 0xau;  // block, a blocked hit, and the same two of the second block kind
    constexpr std::uint32_t kLastBlock = 0xdu;
    return !on_ground && action >= kFirstBlock && action <= kLastBlock;
}

// Frames after a perfect dodge in which an own attack does not pause the recovery.
inline constexpr std::uint32_t kDodgeGraceFrames = 12;

// The most TP a fighter can hold: `cap` is the game's own (record +0x6ef8, which can be above the max for a while),
// `max` the plain max TP (+0x28), used while the cap is not known. With `pool` set the rules decide the max (Balanced
// and Training), so a cap above it does not count: Leia started on 203 TP with a pool of 150 (2026-12-22).
constexpr std::uint32_t fullTp(std::uint32_t cap, std::uint32_t max, bool pool) {
    if (cap == 0u || cap > 9999u) return max;
    return pool && max != 0u && max < cap ? max : cap;
}

// Elize, Rowen and Muzet have 20 % more max TP.
constexpr bool isCaster(std::uint32_t character) { return character == 4u || character == 5u || character == 8u; }

// One combo or blockstring on one fighter: which artes connected, the pickups off the ground, and the bonuses that
// are given once.
class VersusCombo {
public:
    // Frames both fighters must be free before the combo counts as over. A hit reaches this class a frame before the
    // fighter's action shows it, and a fighter in guard shows one free frame between two blocked hits.
    static constexpr std::uint32_t kNeutralFrames = 4;
    // After a pickup, a fighter still lying this long after the last hit counts as knocked down again.
    static constexpr std::uint32_t kLyingFrames = 20;
    // After knockDown() the game takes a moment until the fighter falls. Whoever has not by then is free again.
    static constexpr std::uint32_t kFallStarts = 10;

    // An attack connected, blocked or not. `arte` is false for normal and strong attacks. `extra_pickup`: it lifts the
    // fighter off the ground with the ExtraPickup of the attacker, which is not the combo's own.
    void hit(std::uint32_t attack, bool arte, bool blocked, bool extra_pickup = false) {
        begin();
        neutral_ = 0;
        since_hit_ = 0;
        if (arte && !arteUsed(attack) && arte_count_ < artes_.size()) artes_[arte_count_++] = attack;
        if (!blocked) ++hits_;
        if (arte && !blocked) {
            const auto place = static_cast<std::size_t>(std::ranges::find(artes_, attack) - artes_.begin());
            static_assert(std::tuple_size_v<decltype(artes_)> <= 64u);
            const std::uint64_t bit = place < artes_.size() ? std::uint64_t{1} << place : 0u;
            if ((landed_ & bit) == 0u) newest_arte_ = attack;
            landed_ |= bit;
        }
        if (extra_pickup)
            extra_used_ = true;
        else if (!blocked && isAction(action_, ActorAction::LyingDown))
            picked_up_ = true;
    }

    // Once per battle frame. Returns true on the frame a hard knockdown starts that earns the attacker the bonus.
    bool frame(std::uint32_t action, std::uint32_t attacker_action) {
        const bool landed = isAction(action, ActorAction::LyingDown) && !isAction(action_, ActorAction::LyingDown);
        action_ = action;
        if (falls_ != 0u) {
            if (isOnGround(action))
                falls_ = 0;
            else if (!isAction(action, ActorAction::Launched) && --falls_ == 0u)
                hard_ = shut_ = false;
        } else if (hard_ && !isOnGround(action)) {
            hard_ = shut_ = false;
        }
        if (!active_) return false;
        ++since_hit_;
        neutral_ = isReacting(action) || isAttacking(attacker_action) ? 0u : neutral_ + 1u;
        if (neutral_ >= kNeutralFrames) {
            active_ = false;
            return false;
        }
        const bool lying = isAction(action, ActorAction::LyingDown);
        if (hard_ || !picked_up_ || !lying || (!landed && since_hit_ < kLyingFrames)) return false;
        hard_ = true;
        return !std::exchange(knockdown_paid_, true);
    }

    [[nodiscard]] bool active() const { return active_; }
    // A mystic arte is over that was for this fighter: it ends in a hard knockdown, whatever its last hit does. The
    // attacker gets no bonus for that one (RaeveinFG, 2026-12-28).
    void knockDown() {
        hard_ = shut_ = true;
        falls_ = kFallStarts;
    }
    // A hard knockdown: nothing hits the fighter until they are up, but for an attack with an ExtraPickup.
    [[nodiscard]] bool untouchable() const { return hard_; }
    // Whether the knockdown lets no recovery out of it, neither in the air nor on the ground: that of a mystic arte.
    [[nodiscard]] bool letsNobodyRecover() const { return shut_; }
    // Whether the combo's own pickup is used up, and whether the attacker's extra one is.
    [[nodiscard]] bool pickedUp() const { return active_ && picked_up_; }
    [[nodiscard]] bool extraUsed() const { return active_ && extra_used_; }

    [[nodiscard]] bool arteUsed(std::uint32_t attack) const {
        if (!active_) return false;
        const auto end = artes_.begin() + static_cast<std::ptrdiff_t>(arte_count_);
        return std::find(artes_.begin(), end, attack) != end;
    }

    // How many hits of the running combo were not blocked.
    [[nodiscard]] std::uint32_t hits() const { return active_ ? hits_ : 0u; }
    // How many different artes landed unblocked in it.
    [[nodiscard]] std::uint32_t landedArtes() const {
        return active_ ? static_cast<std::uint32_t>(std::popcount(landed_)) : 0u;
    }
    // The last one of them that was new to the combo; 0 for none.
    [[nodiscard]] std::uint32_t newestArte() const { return active_ ? newest_arte_ : 0u; }

    // Whether this critical hit is the combo's first, which gives the attacker +1 AC.
    // The game may give the bonus before it reports the hit, so this starts the combo too.
    bool takeCritBonus() {
        begin();
        return !std::exchange(crit_paid_, true);
    }

private:
    void begin() {
        if (active_) return;
        const std::uint32_t action = action_;
        *this = VersusCombo{};
        action_ = action;
        active_ = true;
    }

    std::array<std::uint32_t, 48> artes_{};
    std::uint64_t landed_ = 0;  // a bit for each of them that hit without being blocked
    std::size_t arte_count_ = 0;
    std::uint32_t hits_ = 0;
    std::uint32_t newest_arte_ = 0;
    std::uint32_t action_ = 0;
    std::uint32_t neutral_ = 0;
    std::uint32_t since_hit_ = 0;
    bool active_ = false;
    bool picked_up_ = false;
    bool extra_used_ = false;
    bool hard_ = false;
    bool shut_ = false;        // no recovery either
    std::uint32_t falls_ = 0;  // on the way down since knockDown(): so many frames more may pass before they fall
    bool knockdown_paid_ = false;
    bool crit_paid_ = false;
};

// Yuri's extra pickup (RaeveinFG, 2026-12-27): an attack that comes with R1 held takes the opponent off the ground even
// where the combo has no pickup left, once per combo and for one AC more. The AC goes at that moment, so holding the
// button costs nothing. This class knows which attack has it.
class ExtraPickup {
public:
    // The button still counts for an attack that begins so many frames after it was let go.
    static constexpr std::uint32_t kGrace = 3;

    // Once per frame of the fight. `held`: the button. `waits`: a press waits for its attack, or the fighter runs up to
    // the opponent for it. `attacks`: the attack with the number `attack` runs, and `begins`: since this frame.
    void frame(bool held, bool waits, bool attacks, bool begins, std::uint32_t attack) {
        if (held)
            since_held_ = 0;
        else if (!waits)
            since_held_ = std::min(since_held_ + 1u, kGrace + 1u);
        if (begins && attack == attack_) attack_ = 0;  // the same one again
        if (!attacks || attack == attack_ || !(held || (begins && since_held_ <= kGrace))) return;
        attack_ = attack;
        paid_ = false;
    }

    // Whether `attack` came with the button. It keeps that until it is started again, for a wave still on its way.
    [[nodiscard]] bool has(std::uint32_t attack) const { return attack != 0u && attack == attack_; }
    // Whether that attack has picked the opponent up. All of its hits belong to the same pickup.
    [[nodiscard]] bool paid() const { return paid_; }
    void pay() { paid_ = true; }

private:
    std::uint32_t since_held_ = kGrace + 1;
    std::uint32_t attack_ = 0;
    bool paid_ = false;
};

}  // namespace tox2
