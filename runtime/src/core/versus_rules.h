#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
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

// What some of Yuri's normals do beyond the hit's own reaction (RaeveinFG, 2026-12-22). He plays through Ludger's slot,
// so these are Ludger's attack numbers; ask only while Yuri is picked.
enum class YuriHit : std::uint8_t { Plain, LightLaunch, PickUp, Trip, Spin, TurnAround, Stagger };

constexpr YuriHit yuriHit(std::uint32_t attack) {
    switch (attack) {
        case 0x4d6u: return YuriHit::LightLaunch;  // up: the rising slash
        case 0x4dau: return YuriHit::PickUp;       // up, second hit
        case 0x4d8u: return YuriHit::Stagger;      // down: hook and swipe keep them up for the sweep
        case 0x4dcu: return YuriHit::Trip;         // down, second hit: the low sweep
        case 0x4dbu: return YuriHit::Spin;         // side, second hit: the right-hand hook
        case 0x585u: return YuriHit::TurnAround;   // the strong attack to the side (RaeveinFG, 2026-12-24)
        default: return YuriHit::Plain;
    }
}

// Whether this hit of Yuri's lifts a fighter off the ground into standing hit stun: both up slashes. The knockdown
// limit still holds, so the next knockdown in the combo is a hard one.
constexpr bool yuriPicksUp(YuriHit hit, std::uint32_t action) {
    return (hit == YuriHit::LightLaunch || hit == YuriHit::PickUp) && isOnGround(action);
}

// Whether this hit turns the opponent until their back is to Yuri.
constexpr bool yuriTurns(YuriHit hit) { return hit == YuriHit::Spin || hit == YuriHit::TurnAround; }

// The turn in hit stun, which ends with the opponent's back to Yuri. That is where they face the way he does. The hook
// makes two full turns first; the strong attack to the side only turns them round. `from` and `yuri` are the two
// facings in radians when the hit lands.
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

// Hit stun in the game's unit of about 1.6 frames. A catch out of a launch: some 70 frames, which include the fall.
inline constexpr float kStandingHitStun = 45.0f;
// A catch in hit stun: about 51 frames, enough for her next normal. AC bounds a string of wind balls, one each.
inline constexpr float kHeldHitStun = 32.0f;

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
};

// What a hit of `full` damage in the game costs in a duel; `level_percent` is the share of damage at the duel's level.
constexpr std::uint32_t versusDamage(std::uint32_t full, std::uint32_t level_percent, const DamagingHit& hit) {
    // A back hit keeps 60 % (RaeveinFG, 2026-12-21: back hits far too strong). The game adds about 20 % from behind
    // (median of 7 Gaius attacks, 2026-12-22), so a back hit does about 0.72 times a front hit.
    constexpr std::uint32_t kBackHitPercent = 60u;
    const std::array<std::uint32_t, 4> shares{hit.arte ? level_percent : normalAttackPercent(level_percent),
                                              hit.from_behind ? kBackHitPercent : 100u, attackDamagePercent(hit.attack),
                                              fighterDamagePercent(hit.attacker_character)};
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

// AC recovery. A point needs kAcPointCredit; each frame earns by what the fighter does, so standing and moving time
// add up to the same point: standing 48 frames, moving 216; at 0 AC 72 and 240.
inline constexpr std::uint32_t kAcPointCredit = 4320u;

constexpr std::uint32_t acFrameCredit(bool empty, bool moving) {
    if (empty) return moving ? 18u : 60u;
    return moving ? 20u : 90u;
}

// Whether a fighter blocks in the air, which earns no AC: Milla can stay up there on block (RaeveinFG, 2026-12-22).
constexpr bool blocksInAir(std::uint32_t action, bool on_ground) {
    constexpr std::uint32_t kFirstBlock = 0xau;  // block, a blocked hit, and the same two of the second block kind
    constexpr std::uint32_t kLastBlock = 0xdu;
    return !on_ground && action >= kFirstBlock && action <= kLastBlock;
}

// Frames after a perfect dodge in which an own attack does not pause the recovery.
inline constexpr std::uint32_t kDodgeGraceFrames = 12;

// Shares of the max TP, in thousandths. The sheet's numbers for its pools of 150 / 250 / 400: a normal attack +6 / +10
// / +16 on hit and half on block, a hard knockdown like a hit, a perfect dodge +8 / +14 / +22.
inline constexpr std::uint32_t kTpNormalHitPermille = 40u;
inline constexpr std::uint32_t kTpNormalBlockPermille = 20u;
inline constexpr std::uint32_t kTpHardKnockdownPermille = 40u;
inline constexpr std::uint32_t kTpPerfectDodgePermille = 55u;

// The most TP a fighter can hold: `cap` is the game's own (record +0x6ef8, which can be above the max for a while),
// `max` the plain max TP (+0x28), used while the cap is not known. With `pool` set the rules decide the max (Balanced
// and Training), so a cap above it does not count: Leia started on 203 TP with a pool of 150 (2026-12-22).
constexpr std::uint32_t fullTp(std::uint32_t cap, std::uint32_t max, bool pool) {
    if (cap == 0u || cap > 9999u) return max;
    return pool && max != 0u && max < cap ? max : cap;
}

// Elize, Rowen and Muzet have 20 % more max TP.
constexpr bool isCaster(std::uint32_t character) { return character == 4u || character == 5u || character == 8u; }

// TP gained from `permille` of the pool. Casters gain what the others do, so their extra 20 % is left out.
constexpr std::uint32_t tpGain(std::uint32_t max_tp, bool caster, std::uint32_t permille) {
    const std::uint32_t pool = caster ? max_tp * 5u / 6u : max_tp;
    return std::max(1u, (pool * permille + 500u) / 1000u);
}

// One combo or blockstring on one fighter: which artes connected, the pickups off the ground, and the bonuses that
// are given once.
class VersusCombo {
public:
    // Frames both fighters must be free before the combo counts as over. A hit reaches this class a frame before the
    // fighter's action shows it, and a fighter in guard shows one free frame between two blocked hits.
    static constexpr std::uint32_t kNeutralFrames = 4;
    // After a pickup, a fighter still lying this long after the last hit counts as knocked down again.
    static constexpr std::uint32_t kLyingFrames = 20;

    // An attack connected, blocked or not. `arte` is false for normal and strong attacks. `free_pickup`: lifting the
    // fighter off the ground with it does not count as the combo's pickup.
    void hit(std::uint32_t attack, bool arte, bool blocked, bool free_pickup = false) {
        begin();
        neutral_ = 0;
        since_hit_ = 0;
        if (arte && !arteUsed(attack) && arte_count_ < artes_.size()) artes_[arte_count_++] = attack;
        if (arte && !blocked && first_arte_ == 0u) first_arte_ = attack;
        if (!blocked && !free_pickup && isAction(action_, ActorAction::LyingDown)) picked_up_ = true;
    }

    // Once per battle frame. Returns true on the frame a hard knockdown starts that earns the attacker the bonus.
    bool frame(std::uint32_t action, std::uint32_t attacker_action) {
        const bool landed = isAction(action, ActorAction::LyingDown) && !isAction(action_, ActorAction::LyingDown);
        action_ = action;
        if (hard_ && !isOnGround(action)) hard_ = false;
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
    // A hard knockdown: nothing hits the fighter until they are up.
    [[nodiscard]] bool untouchable() const { return hard_; }

    [[nodiscard]] bool arteUsed(std::uint32_t attack) const {
        if (!active_) return false;
        const auto end = artes_.begin() + static_cast<std::ptrdiff_t>(arte_count_);
        return std::find(artes_.begin(), end, attack) != end;
    }

    // The first arte that landed unblocked in the running combo; 0 while there is none.
    [[nodiscard]] std::uint32_t firstArte() const { return active_ ? first_arte_ : 0u; }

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
    std::size_t arte_count_ = 0;
    std::uint32_t first_arte_ = 0;
    std::uint32_t action_ = 0;
    std::uint32_t neutral_ = 0;
    std::uint32_t since_hit_ = 0;
    bool active_ = false;
    bool picked_up_ = false;
    bool hard_ = false;
    bool knockdown_paid_ = false;
    bool crit_paid_ = false;
};

}  // namespace tox2
