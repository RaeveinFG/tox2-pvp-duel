// Self-checking tests for the Local VS character select logic (overlay/local_vs_model.h). No game, pad or ImGui.

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "core/arte_calls.h"
#include "core/burst_arte.h"
#include "core/chase_link.h"
#include "core/chase_look.h"
#include "core/combo_scaling.h"
#include "core/motion_plays_out.h"
#include "core/mystic_arte.h"
#include "core/super_meter.h"
#include "core/thrown_turn.h"
#include "core/versus_rules.h"
#include "input/held_select.h"
#include "overlay/local_vs_model.h"

namespace {

int g_passed = 0;
int g_failed = 0;

#define CHECK(cond)                                                       \
    do {                                                                  \
        if (cond) {                                                       \
            ++g_passed;                                                   \
        } else {                                                          \
            ++g_failed;                                                   \
            std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                 \
    } while (false)

using tox2::LocalVsModel;
using tox2::SelectAction;
using tox2::SelectRow;

std::uint32_t framesPerPoint(bool empty, tox2::Footwork feet) {
    std::uint32_t frames = 0;
    for (std::uint32_t credit = 0; credit < tox2::kAcPointCredit; frames++) credit += tox2::acFrameCredit(empty, feet);
    return frames;
}

// The opponent stands along x, 500 away.
void goingForwardIsMovingToTheOpponent() {
    using tox2::Footwork;
    constexpr std::array kThere{500.0f, 0.0f};
    const auto feet = [&](float x, float z, bool held = false) { return tox2::footwork({x, z}, kThere, held); };
    CHECK(feet(0.0f, 0.0f) == Footwork::Standing && feet(0.6f, 0.0f) == Footwork::Standing);
    CHECK(feet(0.8f, 0.0f) == Footwork::Approaching && feet(9.0f, 0.0f) == Footwork::Approaching);
    CHECK(feet(-9.0f, 0.0f) == Footwork::Moving);                                          // away
    CHECK(feet(0.0f, 9.0f) == Footwork::Moving && feet(0.0f, -9.0f) == Footwork::Moving);  // around them
    // Up to 45 degrees off the line, to both sides.
    for (const float side : {1.0f, -1.0f}) {
        CHECK(feet(9.0f, side * 8.9f) == Footwork::Approaching);
        CHECK(feet(9.0f, side * 9.1f) == Footwork::Moving);
        CHECK(feet(-9.0f, side * 1.0f) == Footwork::Moving);
    }
    // In a combo it is like any other movement, so that nobody gets a string back by walking after the opponent.
    CHECK(feet(9.0f, 0.0f, true) == Footwork::Moving && feet(0.0f, 0.0f, true) == Footwork::Standing);
    // The same wherever the two stand, and with both in one place there is no forward.
    CHECK(tox2::footwork({-3.0f, -4.0f}, {-30.0f, -40.0f}, false) == Footwork::Approaching);
    CHECK(tox2::footwork({3.0f, 4.0f}, {-30.0f, -40.0f}, false) == Footwork::Moving);
    CHECK(tox2::footwork({9.0f, 0.0f}, {0.0f, 0.0f}, false) == Footwork::Moving);
}

void acRecoveryFollowsTheSheet() {
    using tox2::Footwork;
    CHECK(framesPerPoint(false, Footwork::Standing) == 48u);
    CHECK(framesPerPoint(false, Footwork::Approaching) == 72u);
    CHECK(framesPerPoint(false, Footwork::Moving) == 216u);
    CHECK(framesPerPoint(true, Footwork::Standing) == 72u);
    CHECK(framesPerPoint(true, Footwork::Approaching) == 96u);
    CHECK(framesPerPoint(true, Footwork::Moving) == 240u);
    CHECK(tox2::blocksInAir(0xau, false) && tox2::blocksInAir(0xbu, false));
    CHECK(!tox2::blocksInAir(0xau, true));   // on the ground
    CHECK(!tox2::blocksInAir(0x8u, false));  // in the air without blocking
    CHECK(!tox2::blocksInAir(0x18u, false));
}

void fullTpFollowsTheRules() {
    CHECK(tox2::fullTp(203, 150, true) == 150);  // the pool of the rules
    CHECK(tox2::fullTp(203, 150, false) == 203);
    CHECK(tox2::fullTp(135, 150, true) == 135);  // the game holds no more than its cap
    CHECK(tox2::fullTp(0, 150, true) == 150);    // not worked out yet
    CHECK(tox2::fullTp(0xffffffffu, 150, false) == 150);
}

// Every heavy arte stands in the list once, with a price that leaves a mystic arte within reach. The rest is free.
void heavyArtesHaveTheirPrice() {
    for (const tox2::ArtePrice& price : tox2::kHeavyArtes) {
        const auto same = [&](const tox2::ArtePrice& other) { return other.arte == price.arte; };
        CHECK(std::ranges::count_if(tox2::kHeavyArtes, same) == 1);
        CHECK(price.tp <= tox2::kMysticArteTp && tox2::priceOfArte(price.arte, true, 99u) == price.tp);
    }
    CHECK(tox2::priceOfArte(0xffffu, true, 99u) == 0u);
    // A guest without lines there pays by their own game.
    const std::uint32_t listed = tox2::kHeavyArtes.front().arte;
    CHECK(tox2::priceOfArte(listed, false, 23u) == 0u && tox2::priceOfArte(listed, false, 24u) == 25u);
    CHECK(tox2::priceOfArte(listed, false, 30u) == 30u && tox2::priceOfArte(listed, false, 49u) == 40u);
    CHECK(tox2::priceOfArte(listed, false, 72u) == 50u);
    CHECK(tox2::isCaster(5u) && !tox2::isCaster(6u));  // Rowen, not Leia
}

void onlyDodgesCountAsDodges() {
    constexpr std::uint32_t kStep = 0xfu, kAttack = 0x12u, kSnapPivot = 0xbbu, kArte = 0x4d0u;
    CHECK(tox2::isPerfectDodge(kAttack, kSnapPivot, tox2::kLongAgo));
    CHECK(tox2::isPerfectDodge(kStep, 0u, 0u) && tox2::isPerfectDodge(kStep, kArte, 18u));
    CHECK(!tox2::isPerfectDodge(kStep, 0u, 19u));      // nobody attacks
    CHECK(!tox2::isPerfectDodge(kAttack, kArte, 0u));  // an arte that jumps over the opponent
}

void superMeterCountsInQuarters() {
    using tox2::MeterFill;
    using tox2::MeterSource;
    using tox2::SuperMeter;
    constexpr std::uint32_t kPool = 250u;
    constexpr tox2::MeterIncome kIn = tox2::kMeterIncome;
    // What each thing brings, over a few times so that the quarters show.
    const auto brings = [](MeterSource source, double tp, std::uint32_t nth = 1u) {
        SuperMeter meter;
        for (int i = 0; i < 8; ++i) meter.gain(source, 9999u, nth);
        return meter.tp() == static_cast<std::uint32_t>(8.0 * tp);
    };
    CHECK(brings(MeterSource::Hit, kIn.hit) && brings(MeterSource::BlockedHit, kIn.blocked_hit));
    CHECK(brings(MeterSource::Arte, kIn.arte) && brings(MeterSource::BlockedArte, kIn.blocked_arte));
    CHECK(brings(MeterSource::HardKnockdown, kIn.hard_knockdown));
    CHECK(brings(MeterSource::PerfectDodge, kIn.perfect_dodge));
    for (std::uint32_t i = 0; i < kIn.being_hit.size(); ++i)
        CHECK(brings(MeterSource::BeingHit, kIn.being_hit[i], i + 1u));
    CHECK(brings(MeterSource::BeingHit, kIn.being_hit.back(), 40u));

    // Never above the most this fighter can have, and never below nothing.
    SuperMeter meter;
    CHECK(meter.tp() == 0u && meter.pays(0u) && !meter.pays(1u) && !meter.paysMystic());
    for (int i = 0; i < 1000; ++i) meter.gain(MeterSource::PerfectDodge, kPool);
    CHECK(meter.tp() == kPool && meter.pays(kPool) && !meter.pays(kPool + 1u) && meter.paysMystic());
    meter.payHeavy(50u);
    CHECK(meter.tp() == kPool - 50u);
    meter.frame(120u, MeterFill::Never, true);  // a smaller pool
    CHECK(meter.tp() == 120u);
    meter.payHeavy(500u);
    CHECK(meter.tp() == 0u);
    // A mystic arte takes everything, also a quarter that is left over.
    meter.start();
    CHECK(meter.tp() == tox2::kStartTp && !meter.paysMystic());
    while (!meter.paysMystic()) meter.gain(MeterSource::BeingHit, 9999u, 5u);
    for (int i = 0; i < 3; ++i) meter.gain(MeterSource::BeingHit, 9999u, 5u);
    meter.payMystic();
    CHECK(meter.tp() == 0u);
    meter.gain(MeterSource::BeingHit, 9999u, 1u);
    CHECK(meter.tp() == static_cast<std::uint32_t>(kIn.being_hit[0]));

    // For practice the bar follows the most TP for a while, because the game works that out late, or all the time.
    for (const MeterFill fill : {MeterFill::AtStart, MeterFill::Always}) {
        meter.start();
        meter.frame(150u, fill, false);
        CHECK(meter.tp() == 150u);
        for (std::uint32_t i = 0; i < SuperMeter::kSettles; ++i) meter.frame(kPool, fill, false);
        CHECK(meter.tp() == kPool);
        meter.payHeavy(30u);
        meter.frame(kPool, fill, true);
        CHECK(meter.tp() == (fill == MeterFill::Always ? kPool : kPool - 30u));
    }

    // The report of a round, and the next one starts with nothing but the TP that are left.
    meter.start();
    for (int i = 0; i < 60; ++i) meter.frame(kPool, MeterFill::Never, i >= 10);
    meter.gain(MeterSource::Hit, kPool);
    while (!meter.paysMystic()) meter.gain(MeterSource::HardKnockdown, kPool);
    meter.frame(kPool, MeterFill::Never, true);
    meter.payHeavy(0u);  // a free arte is no payment
    meter.payHeavy(30u);
    meter.holdBack(9u);
    const SuperMeter::Report report = meter.takeReport();
    const auto of = [&](MeterSource source) { return report.in[static_cast<std::size_t>(source)]; };
    CHECK(of(MeterSource::Hit).times == 1u && SuperMeter::inTp(of(MeterSource::Hit).quarters) == kIn.hit);
    CHECK(report.heavy.times == 1u && SuperMeter::inTp(report.heavy.quarters) == 30.0 && report.mystic.times == 0u);
    CHECK(report.frames == 51u && report.ready_at == 51u && report.started == tox2::kStartTp);
    CHECK(report.held_back.times == 1u && SuperMeter::inTp(report.held_back.quarters) == 9.0);
    const std::uint32_t left = meter.tp();
    const SuperMeter::Report next = meter.takeReport();
    CHECK(next.started == left && next.frames == 0u && next.ready_at == 0u && next.heavy.times == 0u);
}

constexpr std::uint32_t kStanding = 3u;
constexpr std::uint32_t kGuarding = 0xau;
constexpr std::uint32_t kBlocking = 0xbu;
constexpr std::uint32_t kAttacking = 0x12u;
constexpr std::uint32_t kHitStun = 0x17u;
constexpr std::uint32_t kLaunched = 0x18u;
constexpr std::uint32_t kLying = 0x19u;
constexpr std::uint32_t kGettingUp = 0x1au;

// Runs `count` frames; returns how many of them earned the hard knockdown bonus.
int run(tox2::VersusCombo& combo, std::uint32_t action, std::uint32_t count, std::uint32_t attacker = kStanding) {
    int bonuses = 0;
    for (std::uint32_t i = 0; i < count; i++) bonuses += combo.frame(action, attacker) ? 1 : 0;
    return bonuses;
}

void swallowFuryLocksOutDemonicWrath() {
    constexpr std::uint32_t kSwallowFury = 0x3fdu, kDemonicWrath = 0x69du;
    static_assert(tox2::lockedOutBy(kDemonicWrath) == kSwallowFury);
    static_assert(tox2::lockedOutBy(kSwallowFury) == 0u && tox2::lockedOutBy(0x404u) == 0u);
}

void divineAscensionHasArmor() {
    static_assert(tox2::armorHits(0x404u) == 3u && tox2::armorHits(0x3fdu) == 0u && tox2::armorHits(0u) == 0u);
    static_assert(tox2::breaksArmor(100.0f) && tox2::breaksArmor(50.0f) && !tox2::breaksArmor(4.0f));
}

void hammerStunsToTheSideOnly() {
    for (std::uint32_t attack = 0x56bu; attack <= 0x58au; ++attack)  // Ludger's strong attacks are all in here
        CHECK(tox2::strongAttackCanStun(attack) == (attack == 0x589u));
}

void windBallKeepsItsFlight() {
    static_assert(!tox2::windUpIsOver(0x2bu, 7u) && tox2::windUpIsOver(0x2bu, 8u) && !tox2::windUpIsOver(0x2cu, 30u));
}

void artesHitOncePerCombo() {
    constexpr std::uint32_t kArte = 0x4d1u;
    tox2::VersusCombo combo;
    CHECK(!combo.arteUsed(kArte));
    combo.hit(0x500u, false, false);
    combo.hit(kArte, true, false);
    CHECK(combo.arteUsed(kArte));
    CHECK(!combo.arteUsed(0x500u));  // a normal attack
    CHECK(!combo.arteUsed(0x4d2u));
    run(combo, kStanding, 1u);  // the action follows the hit a frame later
    run(combo, kHitStun, 200u);
    CHECK(combo.arteUsed(kArte));
    // Free, but the attacker is still attacking: not neutral yet.
    run(combo, kStanding, 20u, kAttacking);
    CHECK(combo.arteUsed(kArte));
    run(combo, kStanding, tox2::VersusCombo::kNeutralFrames);
    CHECK(!combo.arteUsed(kArte) && !combo.active());

    // A blockstring counts too, across the single free frame between two blocked hits.
    combo.hit(kArte, true, true);
    run(combo, kBlocking, 24u);
    run(combo, kGuarding, 1u);
    run(combo, kBlocking, 24u);
    CHECK(combo.arteUsed(kArte));
    run(combo, kGuarding, tox2::VersusCombo::kNeutralFrames);
    CHECK(!combo.arteUsed(kArte));
}

// The mark of the chase goes by the different artes that hit.
void landedArtesAreCounted() {
    tox2::VersusCombo combo;
    combo.hit(0x500u, false, false);  // a normal attack
    CHECK(combo.landedArtes() == 0u);
    combo.hit(0x4d1u, true, false);
    combo.hit(0x4d1u, true, false);
    CHECK(combo.landedArtes() == 1u);
    combo.hit(0x4d2u, true, true);  // blocked, and then it gets through
    CHECK(combo.landedArtes() == 1u && combo.arteUsed(0x4d2u));
    combo.hit(0x4d2u, true, false);
    CHECK(combo.landedArtes() == 2u);
    combo.hit(0x4d3u, true, false);
    CHECK(combo.landedArtes() == 3u);
    run(combo, kStanding, 1u);
    run(combo, kHitStun, 100u);
    CHECK(combo.landedArtes() == 3u);
    run(combo, kStanding, tox2::VersusCombo::kNeutralFrames);
    CHECK(combo.landedArtes() == 0u);
    combo.hit(0x4d3u, true, false);
    CHECK(combo.landedArtes() == 1u);
}

void secondKnockdownIsHard() {
    tox2::VersusCombo combo;
    combo.hit(1u, false, false);
    CHECK(run(combo, kLaunched, 30u) == 0);
    CHECK(run(combo, kLying, 10u) == 0);
    CHECK(!combo.untouchable());  // the first knockdown can be picked up
    combo.hit(2u, true, false);
    CHECK(run(combo, kLaunched, 30u) == 0);
    CHECK(!combo.untouchable());
    CHECK(run(combo, kLying, 40u) == 1);
    CHECK(combo.untouchable());
    CHECK(run(combo, kGettingUp, 20u) == 0);
    CHECK(combo.untouchable());
    run(combo, kStanding, 1u);
    CHECK(!combo.untouchable());

    // Never picked up: an ordinary knockdown, however long it lasts.
    run(combo, kStanding, 10u);
    combo.hit(1u, false, false);
    run(combo, kLaunched, 10u);
    CHECK(run(combo, kLying, 100u) == 0 && !combo.untouchable());

    // Hit on the ground without being lifted: hard once the attack has run out.
    combo.hit(2u, true, false);
    CHECK(run(combo, kLying, tox2::VersusCombo::kLyingFrames - 1u) == 0 && !combo.untouchable());
    CHECK(run(combo, kLying, 1u) == 1 && combo.untouchable());
}

// The end of a mystic arte: a hard knockdown from the fall on, without a bonus and without a recovery.
void mysticArteEndsInHardKnockdown() {
    tox2::VersusCombo combo;
    combo.hit(1u, true, false);
    combo.knockDown();
    CHECK(combo.untouchable() && combo.letsNobodyRecover());
    CHECK(run(combo, kStanding, 2u) == 0 && run(combo, kLaunched, 60u) == 0 && combo.untouchable());
    CHECK(run(combo, kLying, 100u) == 0 && run(combo, kGettingUp, 60u) == 0);
    CHECK(combo.untouchable() && combo.letsNobodyRecover());
    run(combo, kStanding, 1u);
    CHECK(!combo.untouchable() && !combo.letsNobodyRecover());

    // Down already when it ends, and with no combo running any more.
    run(combo, kStanding, 10u);
    run(combo, kLying, 5u);
    combo.knockDown();
    CHECK(run(combo, kLying, 5u) == 0 && combo.untouchable() && combo.letsNobodyRecover());
    run(combo, kStanding, 1u);
    CHECK(!combo.untouchable() && !combo.letsNobodyRecover());

    // Nobody stays out of reach who does not fall.
    combo.knockDown();
    run(combo, kStanding, tox2::VersusCombo::kFallStarts - 1u);
    CHECK(combo.untouchable());
    run(combo, kStanding, 1u);
    CHECK(!combo.untouchable() && !combo.letsNobodyRecover());

    // The hard knockdown of a combo lets them recover as before.
    combo.hit(1u, false, false);
    run(combo, kLying, 10u);
    combo.hit(2u, true, false);
    run(combo, kLaunched, 5u);
    run(combo, kLying, 1u);
    CHECK(combo.untouchable() && !combo.letsNobodyRecover());
}

// Whether a hit brings somebody down, out of which nobody recovers.
void artesThatKnockDown() {
    constexpr std::uint32_t kFlinch = 1u, kBlownAway = 3u, kKnockedDown = 4u;
    CHECK(tox2::knocksDown(kKnockedDown, 0.0f, false) && tox2::knocksDown(kKnockedDown, 300.0f, true));
    CHECK(tox2::knocksDown(kFlinch, -500.0f, true) && !tox2::knocksDown(kFlinch, -500.0f, false));
    CHECK(tox2::knocksDown(kBlownAway, -600.0f, true) && tox2::knocksDown(kBlownAway, -600.0f, false));
    CHECK(!tox2::knocksDown(kBlownAway, 500.0f, true) && !tox2::knocksDown(kBlownAway, 0.0f, true));
    CHECK(!tox2::knocksDown(2u, -100.0f, true));
    CHECK(tox2::throwsStraightUp(kBlownAway, 0.0f, 750.0f) && tox2::throwsStraightUp(kBlownAway, 125.0f, 700.0f));
    CHECK(tox2::throwsStraightUp(kBlownAway, -50.0f, 800.0f) && !tox2::throwsStraightUp(kBlownAway, -500.0f, 250.0f));
    CHECK(!tox2::throwsStraightUp(kBlownAway, 200.0f, 600.0f) && !tox2::throwsStraightUp(kBlownAway, 0.0f, 0.0f));
    CHECK(!tox2::throwsStraightUp(kFlinch, 0.0f, 750.0f));
}

// Yuri's extra pickup next to the combo's own one. Either can come first, and the knockdown after both is a hard one.
void extraPickupOncePerCombo() {
    tox2::VersusCombo combo;
    combo.hit(1u, false, false);
    run(combo, kLying, 5u);
    combo.hit(2u, false, false);
    CHECK(combo.pickedUp() && !combo.extraUsed());
    run(combo, kHitStun, 10u);
    CHECK(run(combo, kLying, 1u) == 1 && combo.untouchable());
    combo.hit(3u, true, false, true);
    CHECK(combo.pickedUp() && combo.extraUsed());
    CHECK(run(combo, kHitStun, 10u) == 0 && !combo.untouchable());
    CHECK(run(combo, kLying, 1u) == 0 && combo.untouchable());  // hard again, without a second bonus
    run(combo, kStanding, 10u);
    CHECK(!combo.pickedUp() && !combo.extraUsed());

    combo.hit(1u, false, false);
    run(combo, kLying, 40u);
    combo.hit(3u, true, false, true);
    combo.hit(3u, true, false, true);  // the rest of its hits
    CHECK(!combo.pickedUp() && combo.extraUsed());
    run(combo, kHitStun, 10u);
    CHECK(run(combo, kLying, 40u) == 0 && !combo.untouchable());
    combo.hit(4u, false, false);
    CHECK(combo.pickedUp() && combo.extraUsed());
    run(combo, kHitStun, 10u);
    CHECK(run(combo, kLying, 1u) == 1 && combo.untouchable());
}

// Yuri's order of artes: every altered and arcane one of the spec once, and what comes out of it.
void burstsComeOutOfTheLadder() {
    using enum tox2::BurstElement;
    std::size_t altered = 0, arcane = 0;
    for (const tox2::ArteOnLadder& line : tox2::kYuriLadder) {
        CHECK(std::ranges::count(tox2::kYuriLadder, line.arte, &tox2::ArteOnLadder::arte) == 1);
        if (line.arte == 0x4d2u) continue;  // Destruction Field, below
        CHECK(line.tier == tox2::ArteTier::Altered || line.tier == tox2::ArteTier::Arcane);
        CHECK(tox2::tierOf(line.arte) == line.tier && tox2::burstOutOf(line.arte) == line.burst);
        ++(line.tier == tox2::ArteTier::Altered ? altered : arcane);
    }
    CHECK(altered == 10u && arcane == 12u);
    CHECK(tox2::burstOutOf(0x5f0u) == Plain && tox2::burstOutOf(0x67du) == Blaze && tox2::burstOutOf(0x4f9u) == Crush);
    // The only base arte with one.
    CHECK(tox2::tierOf(0x4d2u) == tox2::ArteTier::Base && tox2::burstOutOf(0x4d2u) == Blaze);
    // Azure Storm is an altered arte, but none comes out of it.
    CHECK(tox2::tierOf(0x4f8u) == tox2::ArteTier::Altered && !tox2::burstOutOf(0x4f8u));
    CHECK(tox2::burstOutOf(0x50bu) == Flood && tox2::burstOutOf(0x5efu) == Storm && tox2::burstOutOf(0x507u) == Plain);
    CHECK(tox2::burstOutOf(0x5e7u) == Flood && tox2::burstOutOf(0x5edu) == Storm && tox2::burstOutOf(0x4fbu) == Storm);
    // They leave him in the air, where no burst begins: Pyre Havoc, Severing Fang, Wailing Havoc.
    CHECK(tox2::tierOf(0x5e6u) == tox2::ArteTier::Altered && !tox2::burstOutOf(0x5e6u));
    for (const std::uint32_t arte : {0x502u, 0x509u, 0x508u, 0x5e8u, 0x5ebu, 0x67cu})
        CHECK(tox2::tierOf(arte) == tox2::ArteTier::Arcane && !tox2::burstOutOf(arte));
    // Base artes: Azure Edge, Cerberus Strike, Fang Strike, Tiger Blade, Azure Blast, Draconian Slash.
    for (const std::uint32_t base : {0x505u, 0x4d1u, 0x4d0u, 0x50cu, 0x5ecu, 0x6d6u, 0u})
        CHECK(tox2::tierOf(base) == tox2::ArteTier::Base && !tox2::burstOutOf(base));
    CHECK(tox2::ArteTier::Base < tox2::ArteTier::Altered && tox2::ArteTier::Altered < tox2::ArteTier::Arcane);
}

// Only a new press of R2 counts, and only while an arte runs that has hit.
void burstsAskForANewPress() {
    tox2::BurstPress press;
    constexpr std::uint32_t kWaits = tox2::BurstPress::kWaits, kDecides = tox2::BurstPress::kDecides;
    const auto frames = [&](bool held, bool open, std::uint32_t count = 1, bool may_come = true, bool arte = false) {
        for (std::uint32_t i = 0; i < count; ++i) press.frame(held, arte, open, may_come);
        return press.asks();
    };
    const auto taps = [&](bool may_come = true) {
        return !frames(true, true, 4, may_come) && frames(false, true, 1, may_come);
    };
    CHECK(!frames(true, false, 20) && !frames(true, true, 60));  // held from the start
    CHECK(!frames(false, true) && taps());                       // let go and tapped
    CHECK(frames(false, true, kWaits - 1u) && !frames(false, true));
    CHECK(!frames(false, false) && !frames(true, false) && !frames(true, true) && !frames(false, true));  // too early
    CHECK(taps() && !frames(false, false));  // the arte is over
    CHECK(taps());
    press.taken();
    CHECK(!press.asks() && !frames(false, true));
    // A press stays until the burst may come, and its time runs from then on.
    CHECK(taps(false) && frames(false, true, 100, false));
    CHECK(frames(false, true, kWaits - 1u) && !frames(false, true));
    CHECK(taps(false) && !frames(false, false, 1, false));  // the arte is over before that
    // Held without the arte button it counts after a while, and with it, it is for an altered arte.
    CHECK(!frames(true, true, kDecides) && frames(true, true) && !frames(false, true, kWaits));
    for (const std::uint32_t after : {1u, 8u, kDecides, kDecides + 5u}) {
        frames(true, true, after, false);
        CHECK(!frames(true, true, 1, false, true) && !frames(true, true, 40, false, true) &&
              !frames(false, true, 1, false, true) && !frames(false, true, 40, false));
    }
    // An arte button that is still down from the arte before does not make it one.
    CHECK(!frames(false, true, 3, false, true) && !frames(true, true, 3, false, true) &&
          frames(false, true, 1, false, true));
    CHECK(!frames(false, false));
    CHECK(tox2::burstMayCome(true));
    CHECK(tox2::burstMayCome(false) == (tox2::kBurstStart == tox2::BurstStart::AtThePress));
}

// The time in which R2 brings a burst: 1.5 seconds from the last hit of the arte, also when he stands again before
// that.
void burstWindowFollowsTheHits() {
    using tox2::BurstWindow;
    constexpr std::uint32_t kDragonSwarm = 0x5f0u, kHavoc = 0x509u, kBasic = 0x4d5u;
    BurstWindow window;
    const auto frames = [&](std::uint32_t running, std::uint32_t count, bool free = false, bool holds = true) {
        for (std::uint32_t i = 0; i < count; ++i) window.frame(running, free, holds);
        return window.element().has_value();
    };
    CHECK(BurstWindow::kFrames == 90u && !frames(kDragonSwarm, 10));
    window.hit(kDragonSwarm);
    CHECK(frames(kDragonSwarm, 60) && !window.after() && window.element() == tox2::BurstElement::Plain);
    window.hit(kDragonSwarm);  // every hit gives the whole time
    CHECK(frames(kDragonSwarm, 89) && !frames(kDragonSwarm, 1));
    // The arte is over, and he stands.
    window.hit(kDragonSwarm);
    CHECK(frames(kDragonSwarm, 40) && frames(0u, 49, true) && window.after() && !frames(0u, 1, true) &&
          !window.after());
    // Not when the opponent is out of the combo, when he is hit himself, or after another attack.
    for (const auto& [running, free, holds] :
         {std::tuple{0u, true, false}, {0u, false, true}, {kBasic, false, true}, {kHavoc, false, true}}) {
        window.hit(kDragonSwarm);
        CHECK(frames(kDragonSwarm, 10) && !frames(running, 1, free, holds) && !frames(0u, 1, true));
    }
    window.hit(kHavoc);  // no burst comes out of it
    CHECK(!frames(kHavoc, 1));
}

// Ten seconds between two bursts, whichever they are, from the end of the first one on. The last one stays known.
void burstsRestInBetween() {
    tox2::BurstRest rest;
    CHECK(rest.over() && !rest.last());
    rest.begins(tox2::BurstElement::Blaze);
    for (int i = 0; i < 200; ++i) rest.frame(true);  // the burst itself
    CHECK(rest.left() == tox2::BurstRest::kFrames);
    for (std::uint32_t i = 0; i < 599u; ++i) rest.frame(false);
    CHECK(!rest.over() && rest.left() == 1u && rest.last() == tox2::BurstElement::Blaze);
    for (int i = 0; i < 3; ++i) rest.frame(false);
    CHECK(rest.over() && rest.left() == 0u && rest.last() == tox2::BurstElement::Blaze);
    rest.begins(tox2::BurstElement::Flood);
    CHECK(!rest.over() && rest.last() == tox2::BurstElement::Flood);
}

// The opponent is in front of him after a quarter of a second, long before the strike.
void burstPullIsFast() {
    using tox2::BurstPull;
    BurstPull pull(BurstPull::Place{.from_him = {0.0f, 900.0f}, .height = 200.0f});
    float before = 900.0f;
    for (std::uint32_t i = 1; i <= BurstPull::kPullFrames; ++i) {
        CHECK(pull.frame(BurstPull::kPose) && pull.now().from_him[1] < before);
        before = pull.now().from_him[1];
    }
    CHECK(BurstPull::kPullFrames == 15u && BurstPull::kPullFrames < tox2::kPoseFrames);
    CHECK(std::abs(before - BurstPull::kAhead) < 0.01f && std::abs(pull.now().height - BurstPull::kHeight) < 0.01f);
}

// Blaze leans whoever does not turn by themselves as far as Jude leans in his own motion, turns them once around the
// long axis of their body at his pace, and leaves them in their place.
void blazeTurnsTheThrown() {
    constexpr std::uint32_t kJude = 1u, kRowen = 5u, kLeia = 6u, kLudger = 9u;
    for (std::uint32_t character = 0; character < 12u; ++character) {
        const bool turns_already = character == kJude || character == kRowen || character == kLeia;
        const bool fighter = character >= 1u && character < kLudger;
        CHECK(tox2::thrownPose(character).has_value() == (fighter && !turns_already));
    }
    const auto near = [](float a, float b) { return std::fabs(a - b) < 0.02f; };
    using Point = std::array<float, 3>;
    const auto moved = [](const tox2::GuestMatrix& matrix, const Point& from) {
        Point to{};
        for (std::size_t i = 0; i < 3u; ++i)
            to[i] = from[0] * matrix[i] + from[1] * matrix[4u + i] + from[2] * matrix[8u + i] + matrix[12u + i];
        return to;
    };
    const auto same = [&](const Point& a, const Point& b) {
        return near(a[0], b[0]) && near(a[1], b[1]) && near(a[2], b[2]);
    };
    // About the vertical it goes from z towards x.
    for (const float turn : {0.3f, 1.5f, -2.8f}) {
        CHECK(same(moved(tox2::turnAbout({0.0f, 1.0f, 0.0f}, std::sin(turn), std::cos(turn)), {0.0f, 30.0f, 10.0f}),
                   {10.0f * std::sin(turn), 30.0f, 10.0f * std::cos(turn)}));
    }
    // However they lie, face and are big: the middle of the body stays, its axis leans as far as Jude's, and it begins
    // and ends in the pose of their own motion.
    constexpr Point kPlace{-640.0f, 212.0f, 35.0f};
    const Point hand{kPlace[0] + 40.0f, kPlace[1] + 120.0f, kPlace[2] - 25.0f};
    for (const tox2::ThrownPose& pose : {*tox2::thrownPose(4u), *tox2::thrownPose(8u), tox2::kGuestThrownPose}) {
        tox2::ThrownLook before{};
        for (std::uint32_t frame = 0; frame <= tox2::kThrownEnds + 1u; ++frame) {
            const tox2::ThrownLook look = tox2::thrownLook(pose, frame);
            const float leans = look.own_lean + look.lean;
            if (frame == tox2::kThrownBlend)
                CHECK(near(leans, tox2::kJudesLean[0]) && look.turn == tox2::kJudesTurn[0]);
            if (frame > tox2::kThrownBlend && frame <= tox2::kThrownFalls) CHECK(leans >= 57.9f && leans <= 92.0f);
            // No jump, and the turn never goes back.
            if (frame < tox2::kThrownEnds)
                CHECK(std::fabs(leans - before.own_lean - before.lean) < 9.0f && look.turn >= before.turn &&
                      look.turn - before.turn < 18.0f);
            before = look;
            for (const float facing : {0.0f, -1.57f, 2.9f}) {
                for (const float size : {1.0f, 0.9f}) {
                    const Point middle{kPlace[0] + std::sin(facing) * look.depth * size, kPlace[1] + pose.height * size,
                                       kPlace[2] + std::cos(facing) * look.depth * size};
                    const auto along_body = [&](float degrees) {
                        const float lean = degrees * std::numbers::pi_v<float> / 180.0f;
                        return Point{middle[0] + 50.0f * std::sin(facing) * std::sin(lean),
                                     middle[1] + 50.0f * std::cos(lean),
                                     middle[2] + 50.0f * std::cos(facing) * std::sin(lean)};
                    };
                    const tox2::GuestMatrix matrix = tox2::thrownMatrix(pose, frame, kPlace, facing, size);
                    CHECK(same(moved(matrix, middle), middle));
                    CHECK(same(moved(matrix, along_body(look.own_lean)), along_body(leans)));
                    CHECK(same(moved(matrix, hand), hand) == (frame == 0u || frame >= tox2::kThrownEnds));
                    CHECK(matrix[3] == 0.0f && matrix[7] == 0.0f && matrix[11] == 0.0f && matrix[15] == 1.0f);
                }
            }
        }
        CHECK(tox2::thrownLook(pose, tox2::kThrownEnds - 1u).turn == 360.0f);
    }
}

// The glyph on the opponent stands for as long as a press of R2 counts, and goes in one of two ways.
void burstSignFollowsTheOffer() {
    using tox2::BurstSign;
    BurstSign sign;
    const auto frames = [&](std::optional<tox2::BurstElement> offers, std::uint32_t count, bool begins = false) {
        for (std::uint32_t i = 0; i < count; ++i) sign.frame(offers, begins);
        return sign.shown();
    };
    CHECK(!frames(std::nullopt, 5) && !frames(std::nullopt, 5, true));
    CHECK(frames(tox2::BurstElement::Storm, 1) && sign.age() == 1u && sign.element() == tox2::BurstElement::Storm);
    CHECK(frames(tox2::BurstElement::Storm, 90) && sign.age() == BurstSign::kStands && sign.lit() == 90u &&
          sign.strength() == 1.0f);
    // The burst begins: it opens.
    CHECK(frames(std::nullopt, 1, true) && frames(std::nullopt, BurstSign::kEnds - BurstSign::kStands - 1u, true) &&
          sign.age() == BurstSign::kEnds - 1u && sign.strength() == 1.0f);
    CHECK(!frames(std::nullopt, 1, true));
    // The arte is over without one: it fades where it stands.
    CHECK(frames(tox2::BurstElement::Blaze, 30) && frames(std::nullopt, 6) && sign.age() == BurstSign::kStands &&
          sign.strength() == 0.5f);
    CHECK(!frames(std::nullopt, 5));
    // The next arte offers another one while the last still fades.
    CHECK(frames(tox2::BurstElement::Blaze, 30) && frames(std::nullopt, 3) && frames(tox2::BurstElement::Flood, 1));
    CHECK(sign.age() == 1u && sign.strength() == 1.0f && sign.element() == tox2::BurstElement::Flood);
}

// Yuri's mystic arte asks for the arte button to be held for a second while the arte runs. A tap never brings it.
void mysticArteAsksForAHold() {
    tox2::MysticHold hold;
    const auto frames = [&](bool held, bool runs, std::uint32_t count) {
        for (std::uint32_t i = 0; i < count; ++i) hold.frame(held, runs);
        return hold.longEnough();
    };
    constexpr std::uint32_t kFrames = tox2::MysticHold::kFrames;
    CHECK(kFrames >= 60u && kFrames <= 90u);
    CHECK(!frames(true, false, 200) && !frames(true, true, kFrames - 1u) && frames(true, true, 1) &&
          frames(true, true, 100));
    CHECK(!frames(false, true, 1) && !frames(true, true, kFrames - 1u) && !frames(false, true, 1));  // begins anew
    CHECK(frames(true, true, kFrames) && !frames(true, false, 1));                                   // the arte is over
    for (int tap = 0; tap < 40; ++tap) CHECK(!frames(true, true, 4) && !frames(false, true, 4));
}

// Tension begins with the sixth hit, once in a combo.
void tensionFollowsTheHits() {
    constexpr std::uint32_t kFrames = tox2::Tension::kFrames;
    tox2::Tension tension;
    const auto frames = [&](std::uint32_t hits, std::uint32_t count = 1) {
        for (std::uint32_t i = 0; i < count; ++i) tension.frame(hits);
        CHECK(tension.burstTp() == (tension.on() ? tox2::kTenseBurstTp : tox2::kBurstTp));
        return tension.on();
    };
    CHECK(!frames(0u, 10) && !frames(5u, 10) && frames(6u));
    CHECK(frames(6u, kFrames - 1u) && !frames(6u) && !frames(6u, 10));
    CHECK(!frames(7u) && !frames(20u));               // later hits do not start it again
    CHECK(!frames(0u) && !frames(3u) && frames(7u));  // the next combo
    CHECK(frames(9u, 100) && frames(12u, kFrames - 101u) && !frames(13u));
    CHECK(!frames(0u) && frames(6u) && frames(0u, kFrames - 1u) && !frames(0u));  // it goes on after the combo
    CHECK(tox2::kBurstTp == 50u && tox2::kTenseBurstTp == 25u);
    // The level goes by his own HP: more than half, half or less, 30 % or less.
    for (const std::uint32_t full : {1000u, 2537u, 9999999u}) {
        const std::uint32_t half = full / 2u;
        const auto third = static_cast<std::uint32_t>(std::uint64_t{full} * 30u / 100u);
        CHECK(tox2::burstLevel(full, full) == 1u && tox2::burstLevel(half + 1u, full) == 1u);
        CHECK(tox2::burstLevel(half, full) == 2u && tox2::burstLevel(third + 1u, full) == 2u);
        CHECK(tox2::burstLevel(third, full) == 3u && tox2::burstLevel(1u, full) == 3u);
    }
    // Flood and Crush: they reel first, and a hit from before the burst does not count.
    using tox2::BurstElement;
    constexpr std::uint32_t kReels = tox2::kReelsFirst;
    for (const BurstElement element : {BurstElement::Flood, BurstElement::Crush}) {
        const std::uint32_t until = tox2::swaysUntil(element), last = until - 1u;
        CHECK(tox2::startsToSway(element, last, kReels) && tox2::startsToSway(element, last, last - 1u));
        CHECK(!tox2::startsToSway(element, until, kReels) && !tox2::startsToSway(element, last, kReels - 1u));
        CHECK(!tox2::startsToSway(element, last, last) && !tox2::startsToSway(element, 60u, 100u));
    }
    // The last light hit comes 72 and 24 frames after the pose, the first heavy one 100 and 64.
    CHECK(tox2::swaysUntil(BurstElement::Flood) > 112u && tox2::swaysUntil(BurstElement::Flood) < 138u);
    CHECK(tox2::swaysUntil(BurstElement::Crush) > 64u && tox2::swaysUntil(BurstElement::Crush) < 104u);
    for (const BurstElement element : {BurstElement::Plain, BurstElement::Blaze, BurstElement::Storm})
        CHECK(tox2::swaysUntil(element) == 0u && !tox2::startsToSway(element, 60u, kReels));
    for (const BurstElement element :
         {BurstElement::Plain, BurstElement::Blaze, BurstElement::Crush, BurstElement::Storm, BurstElement::Flood})
        CHECK(tox2::fillsAilments(element) == (element != BurstElement::Crush));
}

// Brutal Fang: a fresh press of the attack button while a jab hits adds one more, three at most.
void pressesAddJabs() {
    using tox2::ExtraJabs;
    CHECK(ExtraJabs::counts(0x4d3u) && !ExtraJabs::counts(0x4d1u) && !ExtraJabs::counts(0x9d3u));
    // The six hits of the arte before its last blow, eight frames apart, and presses in these frames after each of
    // them.
    const auto plays = [](ExtraJabs& jabs, std::initializer_list<int> presses, int hits = 6) {
        jabs.frame(true, false);
        for (int hit = 0; hit < hits; ++hit) {
            jabs.touch();
            for (int frame = 0; frame < 8; ++frame) {
                jabs.frame(false, std::ranges::find(presses, frame) != presses.end());
            }
        }
        return jabs.count();
    };
    ExtraJabs jabs;
    CHECK(plays(jabs, {}) == 0u && plays(jabs, {6}) == 0u && plays(jabs, {7}) == 0u);  // no press, or too late
    CHECK(plays(jabs, {0}) == 3u && plays(jabs, {5}) == 3u && plays(jabs, {1, 3, 5}) == 3u);
    CHECK(plays(jabs, {2}, 2) == 0u && plays(jabs, {2}, 3) == 1u && plays(jabs, {0, 2, 4}, 4) == 2u);  // one for each
    CHECK(plays(jabs, {0}, 2) == 0u);  // the next arte begins with none
    // A button that is held is one press, from before the hit none at all.
    jabs.frame(true, false);
    for (int hit = 0; hit < 6; ++hit) {
        if (hit == 1) jabs.frame(false, true);
        jabs.touch();
        for (int frame = 0; frame < 8; ++frame) jabs.frame(false, hit > 0);
    }
    CHECK(jabs.count() == 0u);
}

// Which attack has it: one that comes with the button, held at the press or while the attack runs.
void extraPickupGoesByTheButton() {
    constexpr std::uint32_t kFirst = 0x9d1u, kSecond = 0x9d2u;
    constexpr int kGrace = static_cast<int>(tox2::ExtraPickup::kGrace);
    tox2::ExtraPickup pickup;
    const auto idle = [&](int frames, bool held = false, bool waits = false) {
        for (int i = 0; i < frames; ++i) pickup.frame(held, waits, false, false, 0u);
    };
    const auto attacks = [&](std::uint32_t attack, bool held, int frames = 20) {
        for (int i = 0; i < frames; ++i) pickup.frame(held, false, true, i == 0, attack);
    };
    idle(10);
    attacks(kFirst, false);
    CHECK(!pickup.has(kFirst) && !pickup.has(0u));
    attacks(kFirst, true);
    CHECK(pickup.has(kFirst) && !pickup.has(kSecond) && !pickup.paid());
    pickup.pay();
    idle(10);
    attacks(kSecond, false);  // the first one's wave can still be on its way
    CHECK(pickup.has(kFirst) && !pickup.has(kSecond) && pickup.paid());
    attacks(kFirst, false);
    CHECK(!pickup.has(kFirst));
    attacks(kFirst, true);
    CHECK(pickup.has(kFirst) && !pickup.paid());
    pickup.pay();
    attacks(kFirst, true);  // used again
    CHECK(pickup.has(kFirst) && !pickup.paid());
    attacks(kSecond, true);
    CHECK(pickup.has(kSecond) && !pickup.has(kFirst));

    // Let go a moment too early it still counts, and while the press waits for its attack nothing runs out.
    for (const int before : {0, 1, kGrace - 1, kGrace, 30}) {
        pickup = {};
        idle(1, true);
        idle(before);
        attacks(kFirst, false);
        CHECK(pickup.has(kFirst) == (before < kGrace));
        pickup = {};
        idle(1, true);
        idle(before, false, true);
        attacks(kFirst, false);
        CHECK(pickup.has(kFirst));
    }
    // Later than the press: from then on.
    pickup = {};
    attacks(kFirst, false, 10);
    pickup.frame(true, false, true, false, kFirst);
    CHECK(pickup.has(kFirst));
    pickup.pay();
    pickup.frame(true, false, true, false, kFirst);
    CHECK(pickup.paid());  // still the same use
    pickup = {};
    idle(100, true);
    CHECK(!pickup.has(0u));
}

void critBonusOncePerCombo() {
    tox2::VersusCombo combo;
    CHECK(combo.takeCritBonus());  // before the hit itself is reported
    combo.hit(1u, false, false);
    CHECK(!combo.takeCritBonus());
    run(combo, kHitStun, 30u);
    CHECK(!combo.takeCritBonus());
    run(combo, kStanding, 10u);
    combo.hit(1u, false, false);
    CHECK(combo.takeCritBonus());
}

void startsOnDifferentCharacters() {
    const LocalVsModel model;
    CHECK(model.pick(0).character == tox2::kLudger);
    CHECK(model.pick(1).character == 1);
    CHECK(!model.bothReady() && !model.started() && !model.cancelled());
}

void bothMayTakeTheSameCharacter() {
    LocalVsModel model;
    // P1 on Ludger (9) going right wraps to 1, which P2 has too.
    model.apply(0, SelectAction::Right);
    CHECK(model.pick(0).character == 1 && model.pick(1).character == 1);
    model.apply(1, SelectAction::Left);
    CHECK(model.pick(1).character == 9);
    model.apply(1, SelectAction::Right);
    // Each keeps their own level.
    model.apply(1, SelectAction::Down);
    model.apply(1, SelectAction::Right);
    CHECK(model.pick(0).character == model.pick(1).character && model.pick(0).level() != model.pick(1).level());
    for (int player = 0; player < 2; ++player) {
        while (model.pick(player).row != SelectRow::Ready) model.apply(player, SelectAction::Down);
        model.apply(player, SelectAction::Accept);
    }
    const LocalVsModel::Clock::time_point now{};
    model.tick(now);
    CHECK(model.secondsLeft(now) == 3);
    model.tick(now + tox2::kLocalVsStartDelay);
    CHECK(model.started());
}

void variantRowForEveryCharacter() {
    LocalVsModel model;
    // P1 is Ludger: Character, Level, Variant, Control, Ready.
    model.apply(0, SelectAction::Down);
    model.apply(0, SelectAction::Down);
    CHECK(model.pick(0).row == SelectRow::Variant);
    // P2 is Jude: Level is followed by Variant too, then Control and Ready.
    model.apply(1, SelectAction::Down);
    model.apply(1, SelectAction::Down);
    CHECK(model.pick(1).row == SelectRow::Variant);
    model.apply(1, SelectAction::Down);
    CHECK(model.pick(1).row == SelectRow::Control);
    model.apply(1, SelectAction::Down);
    CHECK(model.pick(1).row == SelectRow::Ready);
    // The cursor stops at the bottom.
    model.apply(1, SelectAction::Down);
    CHECK(model.pick(1).row == SelectRow::Ready);
}

void versionCycles() {
    LocalVsModel model;
    CHECK(model.pick(0).version == tox2::CharacterVersion::Balanced);
    model.apply(0, SelectAction::Down);
    model.apply(0, SelectAction::Down);
    model.apply(0, SelectAction::Right);
    CHECK(model.pick(0).version == tox2::CharacterVersion::Chaos);
    model.apply(0, SelectAction::Right);  // wraps
    CHECK(model.pick(0).version == tox2::CharacterVersion::Balanced);
    model.apply(0, SelectAction::Left);
    CHECK(model.pick(0).version == tox2::CharacterVersion::Chaos);
    CHECK(std::string(tox2::characterVersionName(tox2::kLudger, tox2::CharacterVersion::Chaos)) == "Chaos Ludger");
    CHECK(std::string(tox2::characterVersionName(1, tox2::CharacterVersion::Balanced)) == "Balanced");
}

void controlRowCycles() {
    LocalVsModel model;
    // Both start on Semi-Auto, like a new game; Right steps Semi-Auto -> Manual -> Auto as the game's Select does.
    CHECK(model.pick(1).control == tox2::ControlMode::SemiAuto);
    model.apply(1, SelectAction::Down);
    model.apply(1, SelectAction::Down);
    model.apply(1, SelectAction::Down);
    CHECK(model.pick(1).row == SelectRow::Control);
    model.apply(1, SelectAction::Right);
    CHECK(model.pick(1).control == tox2::ControlMode::Manual);
    model.apply(1, SelectAction::Right);
    CHECK(model.pick(1).control == tox2::ControlMode::Auto);
    model.apply(1, SelectAction::Right);  // wraps
    CHECK(model.pick(1).control == tox2::ControlMode::SemiAuto);
    model.apply(1, SelectAction::Left);
    CHECK(model.pick(1).control == tox2::ControlMode::Auto);
    // The game's values: 0 Auto, 1 Semi-Auto, 2 Manual.
    CHECK(static_cast<int>(tox2::ControlMode::Auto) == 0 && static_cast<int>(tox2::ControlMode::SemiAuto) == 1 &&
          static_cast<int>(tox2::ControlMode::Manual) == 2);
    CHECK(std::string(tox2::controlModeName(tox2::ControlMode::SemiAuto)) == "Semi-Auto");
}

void levelCycles() {
    LocalVsModel model;
    model.apply(1, SelectAction::Down);
    CHECK(model.pick(1).level() == 50);
    model.apply(1, SelectAction::Right);
    CHECK(model.pick(1).level() == 100);
    model.apply(1, SelectAction::Right);
    CHECK(model.pick(1).level() == 50);
    model.apply(1, SelectAction::Left);
    CHECK(model.pick(1).level() == 100);
}

void bothReadyConfirms() {
    using Clock = LocalVsModel::Clock;
    using std::chrono::milliseconds;
    LocalVsModel model;
    const Clock::time_point t0{};
    // Accept moves down a row until Ready, where it readies.
    for (int i = 0; i < 5; ++i) model.apply(0, SelectAction::Accept);
    CHECK(model.pick(0).ready);
    CHECK(!model.bothReady());
    // A ready player ignores everything but Back.
    model.apply(0, SelectAction::Left);
    CHECK(model.pick(0).character == tox2::kLudger);
    model.apply(0, SelectAction::Back);
    CHECK(!model.pick(0).ready);
    for (int i = 0; i < 5; ++i) model.apply(0, SelectAction::Accept);
    for (int i = 0; i < 5; ++i) model.apply(1, SelectAction::Accept);
    CHECK(model.bothReady());

    // The countdown: 3, 2, 1, then started.
    model.tick(t0);
    CHECK(!model.started() && model.secondsLeft(t0) == 3);
    model.tick(t0 + milliseconds(1500));
    CHECK(!model.started() && model.secondsLeft(t0 + milliseconds(1500)) == 2);
    model.tick(t0 + milliseconds(2999));
    CHECK(!model.started() && model.secondsLeft(t0 + milliseconds(2999)) == 1);

    // Backing out during the countdown stops it; readying again starts it over.
    model.apply(1, SelectAction::Back);
    model.tick(t0 + milliseconds(3500));
    CHECK(!model.started() && model.secondsLeft(t0 + milliseconds(3500)) == 0);
    model.apply(1, SelectAction::Accept);
    model.tick(t0 + milliseconds(4000));
    CHECK(model.secondsLeft(t0 + milliseconds(4000)) == 3);
    model.tick(t0 + milliseconds(7000));
    CHECK(model.started());

    // After starting, actions change nothing until unready().
    model.apply(1, SelectAction::Back);
    CHECK(model.started() && model.pick(1).ready);
    model.unready();
    CHECK(!model.started() && !model.bothReady() && !model.pick(0).ready && !model.pick(1).ready);
}

void backFromTopRowCancels() {
    LocalVsModel model;
    model.apply(1, SelectAction::Down);
    model.apply(1, SelectAction::Back);  // back to the top row first
    CHECK(model.pick(1).row == SelectRow::Character && !model.cancelled());
    model.apply(1, SelectAction::Back);
    CHECK(model.cancelled());
}

// Select on the field of the story, in a game started through Versus: the game gets a tap only when it is over, and
// nothing of a hold, which asks for the Versus menu once.
void selectIsHeldOrTapped() {
    using namespace std::chrono_literals;
    using Clock = tox2::HeldSelect::Clock;
    const Clock::time_point t0 = Clock::time_point{} + 10s;
    tox2::HeldSelect select;
    CHECK(!select.update(false, t0).for_game);
    CHECK(!select.update(true, t0).for_game && !select.update(true, t0 + 300ms).for_game);
    CHECK(select.update(false, t0 + 310ms).for_game && select.update(false, t0 + 400ms).for_game);
    CHECK(!select.update(false, t0 + 420ms).for_game);
    CHECK(!select.update(true, t0 + 2000ms).asks && !select.update(true, t0 + 2490ms).asks);
    const auto held = select.update(true, t0 + 2500ms);
    CHECK(held.asks && !held.for_game && !select.update(true, t0 + 2600ms).asks);
    CHECK(!select.update(false, t0 + 2700ms).for_game && !select.update(false, t0 + 2710ms).for_game);
    CHECK(!select.update(true, t0 + 3000ms).asks && select.update(true, t0 + 3500ms).asks);
}

void inputActsOncePerPressAndRepeats() {
    using Clock = tox2::SelectInput::Clock;
    tox2::SelectInput input;
    const Clock::time_point t0{};
    tox2::SelectSample held;
    held.right = true;
    held.accept = true;
    // Held when the screen opened: nothing until released.
    CHECK(input.update(held, t0).empty());
    CHECK(input.update({}, t0).empty());
    std::vector<SelectAction> actions = input.update(held, t0);
    CHECK(actions.size() == 2);
    // Accept never repeats; Right repeats after the delay, then at the interval.
    CHECK(input.update(held, t0 + std::chrono::milliseconds(100)).empty());
    actions = input.update(held, t0 + tox2::SelectInput::kRepeatDelay);
    CHECK(actions.size() == 1 && actions[0] == SelectAction::Right);
    CHECK(input.update(held, t0 + tox2::SelectInput::kRepeatDelay + std::chrono::milliseconds(10)).empty());
    actions = input.update(held, t0 + tox2::SelectInput::kRepeatDelay + tox2::SelectInput::kRepeatInterval);
    CHECK(actions.size() == 1);
}

// The value `fields` writes at `offset`; nullopt when it leaves that word alone. A word may be written only once.
std::optional<std::uint32_t> written(const tox2::RecordFields& fields, std::uint32_t offset) {
    std::optional<std::uint32_t> value;
    for (const auto& [at, word] : fields) {
        if (at != offset) continue;
        CHECK(!value);
        value = word;
    }
    return value;
}

void levelFillsTheRecord() {
    const tox2::LevelStats stats{
            .exp = 7, .hp = 100, .tp = 20, .str = 1, .intel = 2, .vit = 3, .dex = 4, .agi = 5, .psy = 6};
    const tox2::RecordFields fields = tox2::levelFields(stats, 50);
    CHECK(fields.size() == 28);
    CHECK(written(fields, 0x0c) == 50u && written(fields, 0x20) == 7u);
    // Current, full and worked-out HP and TP.
    for (const std::uint32_t at : {0x10u, 0x24u, 0x6ef4u}) CHECK(written(fields, at) == 100u);
    for (const std::uint32_t at : {0x14u, 0x28u, 0x6ef8u}) CHECK(written(fields, at) == 20u);
    for (std::uint32_t i = 0; i < 6; ++i) {
        CHECK(written(fields, 0x34 + i * 4) == i + 1);
        CHECK(written(fields, 0x6f04 + i * 4) == i + 1);
        CHECK(written(fields, 0xb4 + i * 4) == 0u);  // no boosts
    }
    CHECK(written(fields, 0xa8) == 0u && written(fields, 0xac) == 0u);
}

void damageFollowsLevel() {
    CHECK(tox2::damageForLevel(30) == 25);
    CHECK(tox2::damageForLevel(50) == 25);
    CHECK(tox2::damageForLevel(100) == 50);
    CHECK(tox2::damageForLevel(200) == 100);
}

void gearSetsAreWorn() {
    for (std::uint32_t character = tox2::kFirstCharacter; character <= tox2::kLastCharacter; ++character) {
        for (const std::uint32_t level : tox2::kLocalVsLevels) {
            const auto balanced = tox2::gearFields(character, level, tox2::CharacterVersion::Balanced);
            const auto chaos = tox2::gearFields(character, level, tox2::CharacterVersion::Chaos);
            CHECK(balanced && chaos);
            if (!balanced || !chaos) continue;
            const std::optional<std::uint32_t> item = written(*balanced, tox2::kWeaponSlotOffset);
            CHECK(item && *item > tox2::kWeaponItemBase);
            CHECK(written(*balanced, tox2::kAccessorySlotOffset) == 0u);
            const std::uint32_t accessory = written(*chaos, tox2::kAccessorySlotOffset).value_or(0);
            CHECK(accessory > tox2::kAccessoryItemBase && accessory < tox2::kAccessoryItemBase + 0x1000);
            for (const std::uint32_t slot : {tox2::kBodySlotOffset, tox2::kHeadSlotOffset}) {
                const std::uint32_t worn = written(*balanced, slot).value_or(0);
                const std::uint32_t stronger = written(*chaos, slot).value_or(0);
                CHECK(worn > tox2::kArmorItemBase && worn < tox2::kArmorItemBase + 0x1000);
                CHECK(stronger > tox2::kArmorItemBase && stronger < tox2::kArmorItemBase + 0x1000 && stronger != worn);
            }
            const bool ludger = character == tox2::kLudger;
            for (const auto& set : {*balanced, *chaos}) {
                CHECK(set.size() == (ludger ? 8u : 4u) && written(set, tox2::kWeaponSlotOffset) == item);
                if (!ludger) continue;
                CHECK(written(set, tox2::kLudgerSwordsCopy) == item);
                CHECK(written(set, tox2::ludgerArteSet(tox2::LudgerWeapon::DualSwords)) == item);
                const auto hammer = written(set, tox2::ludgerArteSet(tox2::LudgerWeapon::Hammer));
                const auto guns = written(set, tox2::ludgerArteSet(tox2::LudgerWeapon::Guns));
                CHECK(hammer && guns && hammer != item && guns != item && hammer != guns);
            }
        }
    }
    CHECK(!tox2::gearFields(tox2::kLudger, 200, tox2::CharacterVersion::Balanced));
    CHECK(!tox2::gearFields(10, 50, tox2::CharacterVersion::Chaos));
}

void ludgerL1Cleared() {
    using tox2::LudgerWeapon;
    CHECK(tox2::ludgerArteSet(LudgerWeapon::DualSwords) == 0x4960u);
    CHECK(tox2::ludgerArteSet(LudgerWeapon::Hammer) == 0x49c8u);
    CHECK(tox2::ludgerArteSet(LudgerWeapon::Guns) == 0x4a30u);
    const auto fields = tox2::ludgerL1ClearFields();
    // Three weapon sets and the active set, 12 L1 words each, all set to 0.
    CHECK(fields.size() == 4u * tox2::kArteSetL1Words);
    CHECK(fields[0].first == 0x4974u);   // Dual Swords: arte button with L1, neutral (set + 0x14)
    CHECK(fields[4].first == 0x4994u);   // Dual Swords: right stick with L1, first type (set + 0x34)
    CHECK(fields[8].first == 0x49b4u);   // Dual Swords: right stick with L1, first arte id (set + 0x54)
    CHECK(fields[12].first == 0x49dcu);  // Hammer
    CHECK(fields[24].first == 0x4a44u);  // Guns
    CHECK(fields[36].first == 0x4628u);  // active set: where the L1 test arte landed
    const bool all_zero =
            std::all_of(fields.begin(), fields.end(), [](const auto& field) { return field.second == 0u; });
    CHECK(all_zero);
    // Never touches the arte button (set + 0x04..0x10) or the plain right stick (types 0x24..0x30, ids 0x44..0x50).
    const bool keeps_plain = std::none_of(fields.begin(), fields.end(), [](const auto& field) {
        const std::uint32_t at = field.first >= 0x4960u ? (field.first - 0x4960u) % 0x68u : field.first - 0x4614u;
        return at < 0x14u || (at >= 0x24u && at < 0x34u) || (at >= 0x44u && at < 0x54u);
    });
    CHECK(keeps_plain);
}

}  // namespace

void versusEntryRows() {
    tox2::VersusEntryMenu menu;
    CHECK(menu.row() == tox2::VersusEntryRow::LocalVs);
    CHECK(!menu.apply(SelectAction::Down) && menu.row() == tox2::VersusEntryRow::Training);
    CHECK(menu.apply(SelectAction::Accept) == tox2::VersusEntryChoice::Training);
    CHECK(!menu.apply(SelectAction::Down) && menu.row() == tox2::VersusEntryRow::Online);
    CHECK(menu.apply(SelectAction::Accept) == tox2::VersusEntryChoice::Online);
    CHECK(!menu.apply(SelectAction::Down) && menu.row() == tox2::VersusEntryRow::Back);
    CHECK(menu.apply(SelectAction::Accept) == tox2::VersusEntryChoice::Back);
    CHECK(!menu.apply(SelectAction::Down) && menu.row() == tox2::VersusEntryRow::LocalVs);
    CHECK(menu.apply(SelectAction::Accept) == tox2::VersusEntryChoice::LocalVs);
    CHECK(!menu.apply(SelectAction::Up) && menu.row() == tox2::VersusEntryRow::Back);
    CHECK(menu.apply(SelectAction::Back) == tox2::VersusEntryChoice::Back);

    CHECK(!menu.apply(SelectAction::Left));
}

void theWeaponSeenIsTheOneOnTheSelect() {
    tox2::WeaponCatalog catalog{};
    catalog[1].options = {{1, "Knuckle A"}, {3, "Knuckle B"}};
    LocalVsModel model;
    model.setWeapons(catalog);
    // Without a skin it is the weapon of the gear set, which differs between the levels.
    CHECK(model.setPick(1, tox2::PlayerPick{.character = 1}));
    CHECK(model.seenWeapon(1) == 0x06u);
    CHECK(model.setPick(1, tox2::PlayerPick{.character = 1, .level_index = 1}));
    CHECK(model.seenWeapon(1) == 0x0eu);
    CHECK(model.setPick(1, tox2::PlayerPick{.character = 1, .version = tox2::CharacterVersion::Chaos}));
    CHECK(model.seenWeapon(1) == 0x06u);
    CHECK(model.setPick(1, tox2::PlayerPick{.character = 1, .skin_index = 2}));
    CHECK(model.seenWeapon(1) == 3u);
    CHECK(model.setPick(0, tox2::PlayerPick{.character = tox2::kLudger}));
    CHECK(model.seenWeapon(0) == 0x9fu);  // his swords
    model.setYuriAvailable(true);
    CHECK(model.setPick(0, tox2::PlayerPick{.character = tox2::kLudger, .yuri = true}));
    CHECK(!model.seenWeapon(0));  // his sword has a picture of its own
}

void skinRowFollowsTheCharacter() {
    tox2::WeaponCatalog catalog{};
    catalog[1].options = {{1, "Knuckle A"}, {3, "Knuckle B"}};
    catalog[2].options = {{0x18, "Sword A"}, {0x19, "Sword C"}, {0x1a, "Sword D"}};
    catalog[2].default_index = 1;
    LocalVsModel model;
    model.setWeapons(catalog);
    CHECK(model.startingWeapon(1) != nullptr && model.startingWeapon(1)->number == 1);
    CHECK(model.startingWeapon(2) != nullptr && model.startingWeapon(2)->number == 0x19);
    CHECK(model.startingWeapon(tox2::kLudger) == nullptr);
    // P2: Down, Down reaches Skin (Character -> Level -> Skin); right goes from the weapon's own look through the list.
    model.apply(1, SelectAction::Down);
    model.apply(1, SelectAction::Down);
    CHECK(model.pick(1).row == SelectRow::Skin && model.shows(1, SelectRow::Skin) && model.skin(1) == nullptr);
    model.apply(1, SelectAction::Right);
    CHECK(model.skin(1) != nullptr && model.skin(1)->number == 1);
    model.apply(1, SelectAction::Right);
    CHECK(model.skin(1) != nullptr && model.skin(1)->number == 3);
    model.apply(1, SelectAction::Right);
    CHECK(model.skin(1) == nullptr);  // wraps
    model.apply(1, SelectAction::Left);
    CHECK(model.skin(1) != nullptr && model.skin(1)->number == 3);
    // Another character starts on their weapon's own look.
    model.apply(1, SelectAction::Back);
    model.apply(1, SelectAction::Right);
    CHECK(model.pick(1).character == 2 && model.skin(1) == nullptr);
    // Ludger without swords in the catalog has no skin row: the cursor goes from Level to Version.
    CHECK(!model.shows(0, SelectRow::Skin));
    model.apply(0, SelectAction::Down);
    model.apply(0, SelectAction::Down);
    CHECK(model.pick(0).row == SelectRow::Variant);
    model.apply(0, SelectAction::Down);
    CHECK(model.pick(0).row == SelectRow::Control);
    model.apply(0, SelectAction::Down);
    CHECK(model.pick(0).row == SelectRow::Ready);
}

void costumeRowFollowsTheCharacter() {
    tox2::CostumeCatalog catalog{};
    catalog[1] = {{0x400004c, 0, 0, "Default"}, {0x40001bc, 0, 111, "Yuri"}};
    catalog[2] = {{0x400004d, 0, 0, "Default"}, {0x40000a8, 0, 0, "Color"}};
    catalog[tox2::kLudger] = {{0x4000054, 0, 0, "Default"}};
    LocalVsModel model;
    model.setCostumes(catalog);
    CHECK(model.costume(1) != nullptr && model.costume(1)->item == 0x400004c);
    // P2: Character -> Level -> Costume (no weapons known); right changes it and wraps.
    model.apply(1, SelectAction::Down);
    model.apply(1, SelectAction::Down);
    CHECK(model.pick(1).row == SelectRow::Costume);
    model.apply(1, SelectAction::Right);
    CHECK(model.costume(1)->item == 0x40001bc);
    model.apply(1, SelectAction::Right);
    CHECK(model.costume(1)->item == 0x400004c);
    model.apply(1, SelectAction::Left);
    CHECK(model.costume(1)->item == 0x40001bc);
    // Another character starts on their own first costume.
    model.apply(1, SelectAction::Back);
    model.apply(1, SelectAction::Right);
    CHECK(model.pick(1).character == 2 && model.costume(1)->item == 0x400004d);
    // One costume is nothing to choose from: the cursor skips the row.
    model.apply(0, SelectAction::Down);
    model.apply(0, SelectAction::Down);
    CHECK(model.pick(0).row == SelectRow::Variant);
}

void yuriStandsAfterLudger() {
    tox2::CostumeCatalog costumes{};
    costumes[tox2::kLudger] = {{0x4000054, 0, 0, "Default"}, {0x40000b0, 0, 0, "No Jacket"}};
    LocalVsModel model;
    model.setCostumes(costumes);
    // Without his files the row goes from Ludger straight back to the first character.
    model.apply(0, SelectAction::Right);
    CHECK(model.pick(0).character == 1 && !model.pick(0).yuri);
    model.apply(0, SelectAction::Left);
    CHECK(model.pick(0).character == tox2::kLudger && !model.pick(0).yuri);

    model.setYuriAvailable(true);
    // Ludger in another costume, then Yuri: Ludger's costumes are not for him.
    model.apply(0, SelectAction::Down);
    model.apply(0, SelectAction::Down);
    model.apply(0, SelectAction::Right);
    CHECK(model.costume(0)->item == 0x40000b0);
    model.apply(0, SelectAction::Back);
    model.apply(0, SelectAction::Right);
    CHECK(model.pick(0).yuri && model.pick(0).character == tox2::kLudger);
    CHECK(std::string(tox2::pickName(model.pick(0))) == "Yuri");
    CHECK(model.costume(0) == nullptr);
    // No costume row for him: Level leads to Version.
    model.apply(0, SelectAction::Down);
    model.apply(0, SelectAction::Down);
    CHECK(model.pick(0).row == SelectRow::Variant);
    model.apply(0, SelectAction::Back);
    // P2 gets everybody while P1 has Yuri: Ludger, and Yuri as well.
    int yuris = 0;
    int ludgers = 0;
    for (int i = 0; i < 10; ++i) {
        model.apply(1, SelectAction::Right);
        if (model.pick(1).character == tox2::kLudger) ++(model.pick(1).yuri ? yuris : ludgers);
    }
    CHECK(yuris == 1 && ludgers == 1 && model.pick(1).character == 1);
    model.apply(0, SelectAction::Left);
    CHECK(model.pick(0).character == tox2::kLudger && !model.pick(0).yuri);
    CHECK(std::string(tox2::pickName(model.pick(0))) == "Ludger");
    model.apply(0, SelectAction::Right);
    model.setYuriAvailable(false);
    CHECK(!model.pick(0).yuri);
}

void twoGuestsStandAfterLudger() {
    tox2::CostumeCatalog catalog{};
    catalog[tox2::kLudger] = {{0x4000054, 0, 0, "Default"}, {0x40000b0, 0, 0, "No Jacket"}};
    catalog[tox2::guestCostumeList(1)] = {{0x4000399, 0x40000c9, 199, "Default"}, {0x400039a, 0x40000c9, 199, "Coat"}};
    LocalVsModel model;
    model.setCostumes(catalog);
    model.setYuriAvailable(true);
    model.setGuestNames({"Yuri", "Second"});
    model.setYuriSwords({{999, "First Sword"}, {918, "Second Sword"}});
    model.setYuriSwords({{901, "Spear"}}, 1);
    model.setOtherGuests({{"third", "Third"}});
    // Ludger, the two guests, then the one who needs a restart.
    model.apply(0, SelectAction::Right);
    CHECK(model.pick(0).yuri && model.pick(0).guest == 0 && model.name(0) == "Yuri");
    CHECK(model.costume(0) == nullptr && model.skin(0)->name == "First Sword" && model.shows(0, SelectRow::Skin));
    model.apply(0, SelectAction::Right);
    CHECK(model.pick(0).yuri && model.pick(0).guest == 1 && model.name(0) == "Second");
    CHECK(model.pick(0).character == tox2::kLudger && !model.seenWeapon(0));
    // Looks of their own, and only one weapon, which needs no row.
    CHECK(model.skin(0)->number == 901 && !model.shows(0, SelectRow::Skin));
    CHECK(model.costume(0)->item == 0x4000399 && model.costume(0)->dlc == 199);
    model.apply(0, SelectAction::Down);
    model.apply(0, SelectAction::Down);
    CHECK(model.pick(0).row == SelectRow::Costume);
    model.apply(0, SelectAction::Right);
    CHECK(model.costume(0)->name == "Coat");
    // Both in one match, player 2 as the other one.
    model.apply(1, SelectAction::Left);
    CHECK(model.name(1) == "Third" && !model.pick(1).yuri && model.pick(1).guest == 0);
    model.apply(1, SelectAction::Left);
    CHECK(model.name(1) == "Second");
    model.apply(1, SelectAction::Left);
    CHECK(model.name(1) == "Yuri" && model.pick(1).guest == 0 && model.name(0) == "Second");
    model.apply(1, SelectAction::Left);
    CHECK(model.name(1) == "Ludger" && !model.pick(1).yuri);
    // New swords for one guest leave the other's choice alone.
    CHECK(model.setPick(1, tox2::PlayerPick{.character = tox2::kLudger, .yuri = true, .skin_index = 1}));
    model.setYuriSwords({{901, "Spear"}}, 1);
    CHECK(model.pick(1).skin_index == 1);
    // What arrives has to fit: no third guest, no guest without the mark, and nobody else is one.
    CHECK(!model.setPick(1, tox2::PlayerPick{.character = tox2::kLudger, .yuri = true, .guest = 2}));
    CHECK(!model.setPick(1, tox2::PlayerPick{.character = tox2::kLudger, .guest = 1}));
    CHECK(!model.setPick(1, tox2::PlayerPick{.character = 1, .yuri = true, .guest = 1}));
    CHECK(!model.setPick(1, tox2::PlayerPick{.character = tox2::kLudger, .yuri = true, .guest = 1, .skin_index = 1}));
    // Online there is only the first one: Ludger takes the other's place, in a costume of his own.
    model.setGuestNames({"Yuri"});
    CHECK(!model.pick(0).yuri && model.pick(0).guest == 0 && model.name(0) == "Ludger");
    CHECK(model.costume(0)->item == 0x4000054 && model.name(1) == "Yuri");
}

void otherGuestsNeedARestart() {
    tox2::CostumeCatalog catalog{};
    catalog[tox2::kLudger] = {{0x4000054, 0, 0, "Default"}, {0x40000b0, 0, 0, "No Jacket"}};
    LocalVsModel model;
    model.setCostumes(catalog);
    model.setYuriAvailable(true);
    model.setGuestNames({"Second"});
    model.setOtherGuests({{"yuri", "Yuri"}, {"third", "Third"}});
    // Ludger, the guest of this run, then the two others, then the first character again.
    CHECK(model.name(0) == "Ludger" && model.otherGuest(0) == nullptr);
    model.apply(0, SelectAction::Right);
    CHECK(model.pick(0).yuri && model.name(0) == "Second" && model.otherGuest(0) == nullptr);
    CHECK(model.costume(0) == nullptr && !model.shows(0, SelectRow::Costume));
    model.apply(0, SelectAction::Right);
    CHECK(!model.pick(0).yuri && model.name(0) == "Yuri" && model.otherGuest(0)->id == "yuri");
    model.apply(0, SelectAction::Right);
    CHECK(model.name(0) == "Third" && model.pick(0).character == tox2::kLudger);
    // There is nothing to set for them, and Ready does not make the player ready.
    CHECK(model.costume(0) == nullptr && model.skin(0) == nullptr && !model.seenWeapon(0));
    CHECK(!model.shows(0, SelectRow::Level) && !model.shows(0, SelectRow::Costume));
    model.apply(0, SelectAction::Down);
    CHECK(model.pick(0).row == SelectRow::Ready && model.restartFor() == nullptr);
    model.apply(0, SelectAction::Accept);
    CHECK(!model.pick(0).ready && model.restartFor() != nullptr && model.restartFor()->id == "third");
    model.forgetRestart();
    CHECK(model.restartFor() == nullptr);
    // Nobody can fight as one, whatever arrives.
    CHECK(!model.setPick(1, model.pick(0)));
    model.apply(0, SelectAction::Back);
    model.apply(0, SelectAction::Right);
    CHECK(model.pick(0).character == 1 && model.otherGuest(0) == nullptr && model.shows(0, SelectRow::Level));
    model.apply(0, SelectAction::Left);
    CHECK(model.name(0) == "Third");
    // Online there are none, and the guest of this run is away as well when it is not Yuri.
    model.setOtherGuests({});
    model.setYuriAvailable(false);
    CHECK(model.name(0) == "Ludger");
    model.apply(0, SelectAction::Right);
    CHECK(model.pick(0).character == 1);
}

void yuriHasCostumesOfHisOwn() {
    tox2::CostumeCatalog catalog{};
    catalog[tox2::kLudger] = {{0x4000054, 0, 0, "Default"}, {0x40000a1, 0, 0, "Color"}, {0x40000a2, 0, 0, "Jacket"}};
    LocalVsModel model;
    model.setCostumes(catalog);
    model.setYuriAvailable(true);
    const auto to_third_row = [&model] {
        for (int i = 0; i < 2; ++i) model.apply(0, SelectAction::Down);
    };
    // Without costumes of his own he has no row for them, although Ludger has some.
    model.apply(0, SelectAction::Right);
    CHECK(model.pick(0).yuri && model.costume(0) == nullptr);
    to_third_row();
    CHECK(model.pick(0).row == SelectRow::Variant);

    catalog[tox2::kYuriCostumeList] = {{0x40000a3, 0x40000c9, 0, "Default"}, {0x4000340, 0x40000c9, 190, "Robe"}};
    model.setCostumes(catalog);
    model.apply(0, SelectAction::Back);
    to_third_row();
    CHECK(model.pick(0).row == SelectRow::Costume);
    CHECK(model.costume(0) != nullptr && model.costume(0)->item == 0x40000a3);
    model.apply(0, SelectAction::Right);
    CHECK(model.costume(0)->name == "Robe");
    model.apply(0, SelectAction::Right);
    CHECK(model.costume(0)->name == "Default");

    // What the other PC sends has to be on his list, which can be shorter than Ludger's.
    tox2::PlayerPick pick = model.pick(0);
    pick.costume_index = 2;
    CHECK(!model.setPick(0, pick));
    pick.costume_index = 1;
    CHECK(model.setPick(0, pick) && model.costume(0)->item == 0x4000340);
    // Without his files Ludger takes his place, in a costume of Ludger's own.
    model.setYuriAvailable(false);
    CHECK(!model.pick(0).yuri && model.costume(0)->item == 0x4000054);
    model.setYuriAvailable(true);
    CHECK(model.setPick(0, pick));
    // Ludger starts on a costume of his own again.
    model.apply(0, SelectAction::Back);
    model.apply(0, SelectAction::Left);
    CHECK(!model.pick(0).yuri && model.costume(0)->item == 0x4000054);
}

void yuriHasSwordsOfHisOwn() {
    tox2::WeaponCatalog weapons{};
    weapons[tox2::kLudger].options = {{0x89, "Swords A"}, {0x8a, "Swords B"}, {0x8b, "Swords C"}, {0x9e, "Swords D"}};
    LocalVsModel model;
    model.setWeapons(weapons);
    model.setYuriAvailable(true);
    const auto to_skin = [&model] {
        for (int i = 0; i < 2; ++i) model.apply(0, SelectAction::Down);  // Level, Skin
    };
    // A skin of Ludger's does not carry over to him.
    to_skin();
    CHECK(model.pick(0).row == SelectRow::Skin);
    model.apply(0, SelectAction::Left);
    CHECK(model.skin(0) != nullptr && model.skin(0)->name == "Swords D");
    model.apply(0, SelectAction::Back);
    model.apply(0, SelectAction::Right);
    CHECK(model.pick(0).yuri && model.pick(0).skin_index == 0);
    // Without a list he has the one sword and no row for it.
    CHECK(model.skin(0) == nullptr);
    to_skin();
    CHECK(model.pick(0).row == SelectRow::Variant);
    model.apply(0, SelectAction::Back);

    model.setYuriSwords({{999, "First Sword"}, {918, "Second Sword"}, {926, "Third Sword"}});
    CHECK(model.skin(0) != nullptr && model.skin(0)->number == 999 && model.skin(0)->name == "First Sword");
    to_skin();
    CHECK(model.pick(0).row == SelectRow::Skin);
    model.apply(0, SelectAction::Left);  // wraps to the last one
    CHECK(model.skin(0)->number == 926);
    model.apply(0, SelectAction::Right);
    CHECK(model.skin(0)->number == 999);
    model.apply(0, SelectAction::Right);
    CHECK(model.skin(0)->name == "Second Sword");
    model.apply(0, SelectAction::Down);
    CHECK(model.pick(0).row == SelectRow::Variant);  // still no costumes

    // What the other PC sends has to be on his list, which can be shorter than Ludger's.
    tox2::PlayerPick pick = model.pick(0);
    pick.skin_index = 2;
    CHECK(model.setPick(0, pick) && model.skin(0)->name == "Third Sword");
    pick.skin_index = 3;
    CHECK(!model.setPick(0, pick) && model.skin(0)->name == "Third Sword");
    pick.yuri = false;
    pick.skin_index = 4;  // Ludger's fourth swords
    CHECK(model.setPick(0, pick) && model.skin(0)->name == "Swords D");

    // A list with nothing in it: only "nothing to pick" is on it.
    model.setYuriSwords({});
    pick.yuri = true;
    CHECK(!model.setPick(0, pick));
    pick.skin_index = 0;
    CHECK(model.setPick(0, pick) && model.skin(0) == nullptr);
}

// A guest with controls of their own has a row for the inputs, and nobody else does.
void inputsRowIsForGuestsWithBoth() {
    LocalVsModel model;
    model.setYuriAvailable(true);
    model.setGuestNames({"Yuri", "Second"});
    model.setInputChoice(true, 1);
    model.setInputChoice(true, tox2::kMostGuests);  // no such place
    const auto to_guest = [&model](int player, std::size_t guest) {
        for (int i = 0; i < 20 && (!model.pick(player).yuri || model.pick(player).guest != guest); ++i)
            model.apply(player, SelectAction::Right);
        CHECK(model.pick(player).yuri && model.pick(player).guest == guest);
    };
    to_guest(0, 0);
    CHECK(!model.shows(0, SelectRow::Inputs) && !model.shows(1, SelectRow::Inputs));
    to_guest(0, 1);
    CHECK(model.shows(0, SelectRow::Inputs) && model.pick(0).inputs == tox2::InputStyle::Command);
    while (model.pick(0).row != SelectRow::Variant) model.apply(0, SelectAction::Down);
    model.apply(0, SelectAction::Down);
    CHECK(model.pick(0).row == SelectRow::Inputs);
    model.apply(0, SelectAction::Right);
    CHECK(model.pick(0).inputs == tox2::InputStyle::Tales && model.pick(1).inputs == tox2::InputStyle::Command);
    CHECK(std::string_view(tox2::inputStyleName(model.pick(0).inputs)) == "Tales");
    model.apply(0, SelectAction::Left);
    CHECK(std::string_view(tox2::inputStyleName(model.pick(0).inputs)) == "Command");
    model.apply(0, SelectAction::Left);
    CHECK(model.pick(0).inputs == tox2::InputStyle::Tales);
    model.apply(0, SelectAction::Down);
    CHECK(model.pick(0).row == SelectRow::Control);
    // The choice stays while the player looks at others.
    while (model.pick(0).row != SelectRow::Character) model.apply(0, SelectAction::Up);
    to_guest(0, 0);
    model.apply(0, SelectAction::Up);
    to_guest(0, 1);
    CHECK(model.pick(0).inputs == tox2::InputStyle::Tales);
}

// Everybody's inputs for such a guest: twelve places, and none on L1 with the arte button.
void talesArtesTakeTheFreePlaces() {
    std::array<std::uint16_t, 20> artes{};
    for (std::size_t i = 0; i < artes.size(); ++i) artes[i] = static_cast<std::uint16_t>(0x500 + i);
    tox2::ArteSets sets{};
    sets[0][6] = 0x502;
    sets[1][1] = 0x503;  // on a place that is none
    tox2::fillFreePlaces(artes, sets, true);
    const std::array<std::uint16_t, 8> first = {0x500, 0x501, 0x503, 0x504, 0x505, 0x506, 0x502, 0x507};
    const std::array<std::uint16_t, 8> second = {0, 0, 0, 0, 0x508, 0x509, 0x50a, 0x50b};
    CHECK(sets[0] == first && sets[1] == second);
    tox2::ArteSets few{};
    tox2::fillFreePlaces(std::span(artes).first(3), few, true);
    CHECK(few[0][2] == 0x502 && few[0][3] == 0 && few[1] == (std::array<std::uint16_t, 8>{}));
    tox2::ArteSets all{};
    tox2::fillFreePlaces(artes, all, false);
    CHECK(all[1][0] == 0x508 && all[1][7] == 0x50f);
    tox2::clearTakenPlaces(all);
    CHECK(all[0][3] == 0x503 && all[1][3] == 0 && all[1][4] == 0x50c);
    for (int row = 0; row <= 8; ++row) {
        CHECK(tox2::nextArteRow(row, 1, false) == std::min(row + 1, 8));
        CHECK(tox2::nextArteRow(row, -1, false) == std::max(row - 1, 0));
    }
    CHECK(tox2::nextArteRow(0, 1, true) == 5 && tox2::nextArteRow(5, 1, true) == 6 &&
          tox2::nextArteRow(8, 1, true) == 8);
    CHECK(tox2::nextArteRow(6, -1, true) == 5 && tox2::nextArteRow(5, -1, true) == 0 &&
          tox2::nextArteRow(0, -1, true) == 0);
}

// The name of the arte a player uses: there while it runs and a moment longer. The next one takes its place at once.
void arteNameStaysWhileTheArteRuns() {
    using tox2::ArteCall;
    ArteCall call;
    call.frame(true);
    CHECK(call == ArteCall{} && call.strength() == 0.0f);
    call.begins(4, true);
    float before = 0.0f;
    for (int i = 0; i < 4; ++i) {
        CHECK(call.strength() > before);
        before = call.strength();
        call.frame(true);
    }
    CHECK(before == 1.0f);
    for (int i = 0; i < 500; ++i) call.frame(true);
    CHECK(call.arte == 4 && call.by_motion && call.over == 0 && call.strength() == 1.0f);
    // It has ended, and another attack that has no name runs in between.
    for (std::uint32_t i = 0; i < ArteCall::kStays; ++i) {
        call.frame(i % 3 == 1);
        CHECK(call.arte == 4 && call.strength() == 1.0f);
    }
    for (std::uint32_t i = 0; i < ArteCall::kFades / 2; ++i) call.frame(true);
    CHECK(call.strength() == 0.5f);
    for (std::uint32_t i = 0; i < ArteCall::kFades / 2; ++i) {
        CHECK(call.strength() > 0.0f);
        call.frame(false);
    }
    CHECK(call == ArteCall{});
    call.begins(1, true);
    for (int i = 0; i < 30; ++i) call.frame(i < 20);
    call.begins(2, false);
    CHECK((call == ArteCall{.arte = 2}) && call.strength() < 0.5f);
}

void ludgerSkinRowShowsHisSwords() {
    tox2::WeaponCatalog catalog{};
    catalog[1].options = {{1, "Knuckle A"}};
    catalog[tox2::kLudger].options = {{0x89, "Swords A"}, {0x8a, "Swords B"}};
    LocalVsModel model;
    model.setWeapons(catalog);
    // His rows are Character, Level, Skin, Version, Control, Ready.
    model.apply(0, SelectAction::Down);
    model.apply(0, SelectAction::Down);
    CHECK(model.pick(0).row == SelectRow::Skin && model.skin(0) == nullptr);
    model.apply(0, SelectAction::Right);
    CHECK(model.skin(0) != nullptr && model.skin(0)->number == 0x89);
    model.apply(0, SelectAction::Left);
    model.apply(0, SelectAction::Left);
    CHECK(model.skin(0) != nullptr && model.skin(0)->number == 0x8a);
    model.apply(0, SelectAction::Down);
    CHECK(model.pick(0).row == SelectRow::Variant);
    // One weapon has no other look to pick.
    CHECK(!model.shows(1, SelectRow::Skin));
}

void rulesRowsChangeAndContinue() {
    using tox2::LocalVsRules;
    using tox2::RulesChoice;
    using tox2::RulesRow;
    LocalVsRules rules;
    CHECK(rules.values().rounds_to_win == 3);
    rules.apply(SelectAction::Right);
    CHECK(rules.values().rounds_to_win == 2);
    CHECK(rules.valueText(RulesRow::Rounds) == "Best of 3");
    // Accept moves down a row until Continue, where it continues.
    rules.apply(SelectAction::Accept);
    CHECK(rules.row() == RulesRow::EvenStats);
    rules.apply(SelectAction::Down);
    rules.apply(SelectAction::Left);  // HP wraps from 100% to the lowest share
    CHECK(rules.values().hp_percent == 25);
    CHECK(rules.valueText(RulesRow::Hp) == "25%");
    rules.apply(SelectAction::Down);
    CHECK(rules.valueText(RulesRow::Damage) == "Auto");  // the default follows the level
    rules.apply(SelectAction::Right);
    CHECK(rules.values().damage_percent == 10);
    rules.apply(SelectAction::Left);
    CHECK(rules.values().damage_percent == tox2::kDamageAuto);
    rules.apply(SelectAction::Right);
    rules.apply(SelectAction::Up);
    rules.apply(SelectAction::Up);
    rules.apply(SelectAction::Up);
    CHECK(rules.row() == RulesRow::Rounds);
    rules.apply(SelectAction::Up);  // wraps to Continue
    CHECK(rules.row() == RulesRow::Continue);
    CHECK(rules.apply(SelectAction::Accept) == RulesChoice::Continue);
    CHECK(rules.apply(SelectAction::Back) == RulesChoice::Back);
}

void backFromTopRowResumes() {
    tox2::LocalVsModel model;
    model.apply(0, SelectAction::Right);
    const std::uint32_t picked = model.pick(0).character;
    model.apply(0, SelectAction::Back);
    CHECK(model.cancelled());
    model.resume();
    CHECK(!model.cancelled());
    CHECK(model.pick(0).character == picked);
}

void trainingSetupRows() {
    using tox2::RulesChoice;
    using tox2::TrainingBehaviour;
    using tox2::TrainingRecover;
    using tox2::TrainingRow;
    tox2::TrainingSetup setup;
    CHECK(setup.behaviour() == TrainingBehaviour::Stand);
    setup.apply(SelectAction::Right);
    CHECK(setup.behaviour() == TrainingBehaviour::Cpu);
    setup.apply(SelectAction::Left);
    setup.apply(SelectAction::Left);  // wraps from Stand to Player 2
    CHECK(setup.behaviour() == TrainingBehaviour::Human);
    CHECK(setup.valueText(TrainingRow::Behaviour) == "Player 2");
    setup.apply(SelectAction::Left);
    CHECK(setup.behaviour() == TrainingBehaviour::RunAway);
    CHECK(setup.valueText(TrainingRow::Behaviour) == "Run away (WIP)");
    CHECK(!setup.apply(SelectAction::Accept));  // moves down to Recover HP
    CHECK(setup.row() == TrainingRow::Recover);
    setup.apply(SelectAction::Right);
    CHECK(setup.values().recover == TrainingRecover::Both);
    CHECK(std::string(tox2::TrainingSetup::label(TrainingRow::Recover)) == "Recover HP");
    setup.apply(SelectAction::Up);
    setup.apply(SelectAction::Up);  // wraps to Continue
    CHECK(setup.row() == TrainingRow::Continue);
    setup.apply(SelectAction::Right);  // nothing to change on Continue
    CHECK(setup.valueText(TrainingRow::Continue).empty());
    CHECK(setup.apply(SelectAction::Accept) == RulesChoice::Continue);
    CHECK(setup.apply(SelectAction::Back) == RulesChoice::Back);
}

void comboScalingFollowsTheDraft() {
    CHECK(tox2::comboDamagePercent(0) == 100u);
    CHECK(tox2::comboDamagePercent(1) == 100u);
    CHECK(tox2::comboDamagePercent(2) == 94u);
    CHECK(tox2::comboDamagePercent(10) == 46u);
    CHECK(tox2::comboDamagePercent(15) == 16u);
    CHECK(tox2::comboDamagePercent(16) == 15u);
    CHECK(tox2::comboDamagePercent(99) == 15u);
    CHECK(tox2::scaledHpAfterHit(1000, 900, 50) == 950u);
    CHECK(tox2::scaledHpAfterHit(1000, 900, 100) == 900u);
    CHECK(tox2::scaledHpAfterHit(1000, 999, 15) == 999u);   // at least 1 HP per hit
    CHECK(tox2::scaledHpAfterHit(1000, 0, 15) == 0u);       // the game's KO stands
    CHECK(tox2::scaledHpAfterHit(900, 1000, 15) == 1000u);  // a heal is not touched
}

void player1StartsAcrossFromTheOpponent() {
    CHECK(tox2::duelStartX(-250.0f, 250.0f) == 250.0f);  // Ludger: the game's own start
    CHECK(tox2::duelStartX(-250.0f, 779.6f) == 250.0f);  // Leia starts further back
    CHECK(tox2::duelStartX(250.0f, -250.0f) == -250.0f);
}

void gaiusDoesLess() {
    for (std::uint32_t character = 1u; character <= 9u; character++)
        CHECK(tox2::fighterDamagePercent(character) == (character == 7u ? 95u : 100u));
    CHECK(tox2::scaledHpAfterHit(1000, 900, tox2::fighterDamagePercent(7u)) == 905u);
}

void spellBoostGoesByHp() {
    constexpr std::uint32_t kMuzet = 8u, kMartial = 2u, kSpell = 5u, kFull = 1000u;
    constexpr std::uint32_t kLimit = kFull * tox2::kSpellBoost.up_to_hp / 100u;
    CHECK(tox2::isSpellBoosted(kMuzet, kSpell, kLimit, kFull) && tox2::isSpellBoosted(kMuzet, kSpell, 1u, kFull));
    CHECK(!tox2::isSpellBoosted(kMuzet, kSpell, kLimit + 1u, kFull) &&
          !tox2::isSpellBoosted(kMuzet, kSpell, kFull, kFull));
    for (std::uint32_t kind = 0u; kind <= 10u; ++kind)  // spells only, and no mystic arte (3 and 7)
        CHECK(tox2::isSpellBoosted(kMuzet, kind, 1u, kFull) == (kind >= 4u && kind <= 6u));
    for (std::uint32_t character = 1u; character <= 9u; ++character)
        CHECK(tox2::isSpellBoosted(character, kSpell, 1u, kFull) == (character == kMuzet));
    CHECK(!tox2::isSpellBoosted(kMuzet, kMartial, 1u, kFull));
    CHECK(tox2::versusDamage(4000u, 25u, {.attacker_character = kMuzet, .boosted = true}) ==
          1000u * tox2::kSpellBoost.damage / 100u);
}

void damageRulesStack() {
    using tox2::DamagingHit;
    using tox2::versusDamage;
    CHECK(versusDamage(1000u, 25u, DamagingHit{.arte = true}) == 250u);
    CHECK(versusDamage(1000u, 25u, DamagingHit{.arte = false}) == 500u);
    CHECK(versusDamage(1000u, 100u, DamagingHit{.arte = false}) == 1000u);
    CHECK(versusDamage(1000u, 50u, DamagingHit{.attack = 0x3feu, .attacker_character = 7u}) == 432u);
    CHECK(versusDamage(1000u, 25u, DamagingHit{.from_behind = true}) == 150u);
    // Half from behind in a burst: 1200 there are 1000 from the front.
    CHECK(versusDamage(1000u, 25u, DamagingHit{.burst = true}) == 250u);
    CHECK(versusDamage(1200u, 25u, DamagingHit{.from_behind = true, .burst = true}) == 126u);
    CHECK(versusDamage(1000u, 100u, DamagingHit{.by_motion = true}) == 1150u);
    CHECK(versusDamage(1000u, 40u, DamagingHit{.by_motion = true}) == 460u);
    CHECK(versusDamage(1000u, 40u, DamagingHit{.chase_percent = 75u}) == 300u);
    CHECK(versusDamage(1000u, 25u, DamagingHit{.arte = false, .chase_percent = 25u}) == 125u);
    // In a link it does not matter that a hit comes from behind: 1200 there are 1000 from the front.
    CHECK(versusDamage(1200u, 100u, DamagingHit{.from_behind = true, .chase_percent = 100u}) == 996u);
    CHECK(versusDamage(1200u, 100u, DamagingHit{.from_behind = true, .chase_percent = 75u}) == 747u);
    CHECK(versusDamage(1u, 25u, DamagingHit{}) == 1u);
    CHECK(versusDamage(0u, 25u, DamagingHit{}) == 0u);
}

void incinerationWaveDoesLess() {
    CHECK(tox2::attackDamagePercent(0x3feu) == 91u);
    CHECK(tox2::attackDamagePercent(0x405u) == 100u);
    for (const std::uint32_t attack : {0x61u, 0x63u, 0x5dcu}) CHECK(tox2::attackDamagePercent(attack) == 50u);
    CHECK(tox2::attackDamagePercent(0x60u) == 100u);
    CHECK(tox2::chargePlusSkills(30u) == 0u);
    CHECK(tox2::chargePlusSkills(50u) == 1u && tox2::chargePlusSkills(99u) == 1u);
    CHECK(tox2::chargePlusSkills(100u) == 2u && tox2::chargePlusSkills(200u) == 3u);
    CHECK(tox2::scaledHpAfterHit(1000, 900, tox2::attackDamagePercent(0x3feu)) == 909u);
}

// The rest of an attack's motion, which is shown while the fighter stands: only the stance waits for its end, and only
// after such an attack.
void motionPlaysOut() {
    constexpr std::uint32_t kStance = 0, kWalk = 2, kCircle = 50, kOther = 54;
    tox2::MotionPlaysOut rest;
    CHECK(!rest.waits(kStance, 4.0f) && !rest.playsOut() && !rest.ends(kCircle, 0));
    rest.leavesAttack(kCircle, 0.72f);
    CHECK(!rest.playsOut());  // the attack is still there in this frame
    CHECK(rest.waits(kStance, 4.0f) && rest.playsOut() && rest.speed() == 0.72f && rest.blend() == 4.0f);
    CHECK(!rest.ends(kCircle, 30) && rest.playsOut());
    CHECK(rest.ends(kCircle, 1) && rest.playsOut());
    CHECK(!rest.waits(kStance, 4.0f) && !rest.playsOut());  // the stance that starts then
    // Whatever else he does comes at once, in the first frame and later.
    rest.leavesAttack(kCircle, 0.72f);
    CHECK(!rest.waits(kWalk, 4.0f) && !rest.playsOut() && !rest.waits(kStance, 4.0f));
    rest.leavesAttack(kCircle, 0.72f);
    CHECK(rest.waits(kStance, 4.0f) && !rest.waits(kWalk, 4.0f) && !rest.playsOut());
    // A motion that somebody else has put in its place is not cut.
    rest.leavesAttack(kCircle, 0.72f);
    CHECK(rest.waits(kStance, 4.0f) && !rest.ends(kOther, 0) && !rest.playsOut());
}

// Yuri's own reactions, and the turns of the hook and the strong attack to the side, which end with the opponent's back
// to him and then hold.
void yuriHitReactions() {
    CHECK(tox2::yuriHit(0x4d6u) == tox2::YuriHit::LightLaunch);
    CHECK(tox2::yuriHit(0x4d8u) == tox2::YuriHit::Stagger);
    CHECK(tox2::yuriHit(0x4dcu) == tox2::YuriHit::Trip);
    CHECK(tox2::yuriHit(0x4dbu) == tox2::YuriHit::Spin);
    CHECK(tox2::yuriHit(0x585u) == tox2::YuriHit::TurnAround);
    CHECK(tox2::yuriHit(0x4d5u) == tox2::YuriHit::Plain);
    CHECK(tox2::yuriTurns(tox2::YuriHit::Spin) && tox2::yuriTurns(tox2::YuriHit::TurnAround));
    CHECK(!tox2::yuriTurns(tox2::YuriHit::Plain));
    // His basics are slower than in his own game, the first ones down and to the side a little less. His artes are not.
    CHECK(tox2::yuriSpeed(false, 0x4d5u) == 0.72f && tox2::yuriSpeed(true, 0x5f0u) == 1.0f);
    CHECK(tox2::yuriSpeed(false, 0x4d8u) == 0.94f && tox2::yuriSpeed(false, 0x4d7u) == 0.84f);
    // The strong attacks and those in the air have the times of his own game.
    for (const std::uint32_t attack : {0x583u, 0x585u, 0x4ddu, 0x4deu, 0x4e0u})
        CHECK(tox2::yuriSpeed(false, attack) == 1.0f);
    CHECK(tox2::yuriHit(0x5e9u) == tox2::YuriHit::Whirl);  // Crushing Eagle spins whoever is not in the air
    CHECK(tox2::yuriTurns(tox2::YuriHit::Whirl) && !tox2::yuriTurns(tox2::YuriHit::Whirl, true));
    CHECK(tox2::yuriTurns(tox2::YuriHit::Spin, true) && tox2::spinFrames(tox2::YuriHit::Whirl) == tox2::kSpinFrames);
    constexpr std::uint32_t kLying = 0x19u;
    CHECK(tox2::yuriPicksUp(tox2::yuriHit(0x4d6u), kLying) && tox2::yuriPicksUp(tox2::yuriHit(0x4dau), kLying));
    CHECK(!tox2::yuriPicksUp(tox2::yuriHit(0x4dau), 0x17u));  // on their feet: the game's own reaction
    CHECK(!tox2::yuriPicksUp(tox2::yuriHit(0x4d8u), kLying));
    CHECK(tox2::yuriPicksUp(tox2::YuriHit::Whirl, kLying) && !tox2::yuriPicksUp(tox2::YuriHit::Whirl, 0x17u));

    constexpr float kQuarter = 1.5707963f;
    const auto near = [](float a, float b) { return std::abs(a - b) < 0.001f; };
    constexpr auto kHook = tox2::YuriHit::Spin;
    CHECK(near(tox2::spinLength(kHook, kQuarter, -kQuarter), 10.0f * kQuarter));  // facing Yuri: two turns and a half
    CHECK(near(tox2::spinLength(kHook, -kQuarter, kQuarter), 10.0f * kQuarter));
    CHECK(near(tox2::spinLength(kHook, kQuarter, kQuarter), 8.0f * kQuarter));  // the back is to him already: two turns
    constexpr auto kStrong = tox2::YuriHit::TurnAround;
    CHECK(near(std::abs(tox2::spinLength(kStrong, kQuarter, -kQuarter)), 2.0f * kQuarter));  // facing Yuri: half a turn
    CHECK(near(tox2::spinLength(kStrong, 0.0f, kQuarter), kQuarter));                        // side on: a quarter
    CHECK(near(tox2::spinLength(kStrong, kQuarter, kQuarter), 0.0f));                        // the back already: none
    CHECK(tox2::spinFrames(kHook) == tox2::kSpinFrames && tox2::spinFrames(kStrong) == tox2::kTurnAroundFrames);
    CHECK(tox2::spinTurn(0u, tox2::kSpinFrames, 8.0f) == 0.0f);
    CHECK(near(tox2::spinTurn(tox2::kSpinFrames, tox2::kSpinFrames, 8.0f), 8.0f));
    CHECK(near(tox2::spinTurn(tox2::kSpinFrames + 40u, tox2::kSpinFrames, 8.0f), 8.0f));
}

// The strings as measured in the game they come from: N no direction, U up, S left or right, D down, L the strong
// attack without a direction; "air" from a jump.
void ownStringsGoByTheDirections() {
    using enum tox2::OwnNormal;
    const auto string = [](const char* presses, bool in_air = false) {
        tox2::OwnString running;
        std::vector<tox2::OwnNormal> attacks;
        for (const char* press = presses; *press != '\0'; ++press) {
            const auto direction = *press == 'U'   ? tox2::PressDirection::Up
                                   : *press == 'S' ? tox2::PressDirection::Side
                                   : *press == 'D' ? tox2::PressDirection::Down
                                                   : tox2::PressDirection::None;
            const auto next = tox2::nextOwnNormal(running, direction, in_air, *press == 'L');
            if (!next) break;
            attacks.push_back(*next);
            running = tox2::withOwnNormal(running, *next);
            in_air = in_air || *next == Rising;
        }
        return attacks;
    };
    using Attacks = std::vector<tox2::OwnNormal>;
    // Without a direction it goes on and on; the gauge ends it. On the ground a direction ends it with a break attack,
    // from the fourth on. In the air there are only the plain swings.
    CHECK((string("NNNNNNN") == Attacks{First, Second, First, Second, First, Second, First}));
    CHECK((string("NNNUN") == Attacks{First, Second, First, BreakLaunch}));
    CHECK((string("NNNNNSN") == Attacks{First, Second, First, Second, First, BreakAway}));
    // The strong attack in the air is the break attack, whenever it comes, and ends the string.
    CHECK((string("UULN") == Attacks{Launcher, Rising, AirBreakAway}));
    CHECK((string("LN", true) == Attacks{AirBreakAway}) && (string("NLN", true) == Attacks{AirFirst, AirBreakAway}));
    // Down goes on and on too, and either can take over from the other.
    CHECK((string("DDDDDDD") == Attacks{LowFirst, LowSecond, LowFirst, LowSecond, LowFirst, LowSecond, LowFirst}));
    CHECK((string("NNNNNDU") == Attacks{First, Second, First, Second, First, LowFirst, BreakLaunch}));
    CHECK((string("DDDDNNS") == Attacks{LowFirst, LowSecond, LowFirst, LowSecond, First, Second, BreakAway}));
    CHECK((string("SSSS") == Attacks{First, Second, First, BreakAway}));
    CHECK((string("NSNS") == Attacks{First, Second, First, BreakAway}));  // left and right have no pair of their own
    CHECK((string("UUNN") == Attacks{Launcher, Rising, AirFirst, AirSecond}));
    CHECK((string("UUUU") == Attacks{Launcher, Rising, AirFirst, AirSecond}));
    CHECK((string("UUNS") == Attacks{Launcher, Rising, AirFirst, AirSecond}));
    CHECK((string("UNNNN") == Attacks{Launcher, First, Second, First, Second}));
    CHECK((string("NNUU") == Attacks{First, Second, Launcher, BreakLaunch}));
    CHECK((string("NUUN") == Attacks{First, Launcher, Rising, AirFirst}));
    CHECK((string("UNUN") == Attacks{Launcher, First, Launcher, First}));
    CHECK((string("NDND") == Attacks{First, LowFirst, First, LowFirst}));
    CHECK((string("NDUS", true) == Attacks{AirFirst, AirSecond, AirFirst, AirSecond}));
    // Every attack has one number, and the game's other numbers are none of them.
    for (std::uint8_t i = 0; i < tox2::kOwnNormals.size(); ++i) {
        const auto normal = static_cast<tox2::OwnNormal>(i);
        CHECK(tox2::ownNormal(tox2::ownNormalNumber(normal)) == normal);
    }
    CHECK(!tox2::ownNormal(0x4d4u) && !tox2::ownNormal(0x583u) && !tox2::ownNormal(0u));
    // The press for the second attack comes too early while she still runs up for the first one, and in its first
    // frames.
    for (const std::uint32_t action : {0x28u, 0x29u, 0x2au, 0x11u}) CHECK(tox2::attackBegins(action, 40));
    CHECK(tox2::attackBegins(0x12u, 5) && !tox2::attackBegins(0x12u, 6));
    for (const std::uint32_t action : {0u, 1u, 0x13u, 0x17u, 0x27u, 0x2bu}) CHECK(!tox2::attackBegins(action, 0));
    // A jump comes out of standing, walking, a landing and the guard, but not in the air, in a step, an attack or a
    // hit.
    for (const std::uint32_t action : {3u, 5u, 9u, 0xau}) CHECK(tox2::canJump(action) && tox2::isFree(action));
    CHECK(tox2::isFree(8u) && !tox2::isFree(0xbu) && !tox2::isFree(0x12u) && !tox2::isFree(0x17u));
    for (const std::uint32_t action : {7u, 8u, 0xbu, 0xfu, 0x10u, 0x11u, 0x12u, 0x17u, 0x28u})
        CHECK(!tox2::canJump(action));
}

// How a fighter turns to somebody: the angles, and the way there in frames.
void turnsGoTheShortWay() {
    constexpr float kHalf = tox2::kHalfTurn;
    float worst = 0.0f;
    for (int i = -180; i <= 180; ++i) {
        const float angle = static_cast<float>(i) * kHalf / 180.0f;
        const float got = tox2::angleOf(250.0f * std::sin(angle), 250.0f * std::cos(angle));
        worst = std::max(worst, std::fabs(std::remainder(got - angle, 2.0f * kHalf)));
    }
    CHECK(worst < 0.0001f && tox2::angleOf(0.0f, 0.0f) == 0.0f);
    // Somebody with the facing 0 looks along -z, with a quarter turn along -x.
    CHECK(std::fabs(tox2::facingAlong(0.0f, -5.0f)) < 0.0001f);
    CHECK(std::fabs(tox2::facingAlong(-5.0f, 0.0f) - 0.5f * kHalf) < 0.0001f);

    const auto turn = [](float from, float to, float camera, float most = 0.1885f) {
        int frames = 0;
        float way = 0.0f;
        while (from != to && frames < 100) {
            const float next = tox2::turnedTowards(from, to, camera, most);
            way += std::remainder(next - from, 2.0f * tox2::kHalfTurn);
            from = next;
            ++frames;
        }
        return std::pair{frames, way};
    };
    // Half a turn takes 17 frames and passes the camera, whichever way she looked and wherever the opponent went
    // meanwhile. Where she looks passes the angle of the camera, which is the facing half a turn from it.
    for (const float side : {1.0f, -1.0f}) {
        for (const float off : {-0.3f, 0.0f, 0.3f}) {
            const float camera = 0.4f, from = camera + side * 0.5f * kHalf;
            const auto [frames, way] = turn(from, camera - side * 0.5f * kHalf + off, camera);
            CHECK(frames >= 15 && frames <= 19 && std::fabs(way) < 1.2f * kHalf);
            CHECK((way > 0.0f) == (side > 0.0f));
        }
    }
    // Everything else goes the short way, across the ends of the scale too.
    const auto [few, back] = turn(3.0f, -3.0f, 0.0f);
    CHECK(few == 2 && std::fabs(back - (2.0f * kHalf - 6.0f)) < 0.0001f);
    CHECK(turn(0.2f, 0.2f, 1.0f).first == 0 && turn(1.0f, 0.0f, 1.0f).first == 6);
    CHECK(turn(0.0f, kHalf, 1.0f, 0.7854f).first == 4);
}

// The chase: a mark after three different artes, the link after a strong attack under the mark.
void chaseLinkFollowsTheCombo() {
    using tox2::ChaseLink;
    constexpr std::uint32_t kArtes = ChaseLink::kMarkArtes;
    // A combo of so many hits, as long as nothing else is said with enough artes for the mark; 0: they are free.
    const auto wait = [](ChaseLink& chase, std::uint32_t frames, std::uint32_t hits, std::uint32_t artes = kArtes) {
        for (std::uint32_t i = 0; i < frames; ++i) chase.frame(hits, hits == 0u ? 0u : artes);
    };
    ChaseLink chase;
    for (std::uint32_t artes = 0; artes < kArtes; ++artes) wait(chase, 20, 30, artes);
    CHECK(!chase.marked() && !chase.mark() && !chase.strongAttackHit() && chase.ready());
    wait(chase, 1, 3);
    CHECK(chase.marked() && !chase.running() && chase.mark() == ChaseLink::Mark{} && !chase.ready());
    // It stays for its two seconds, also when the combo is over, and breaks up. The same combo brings no second one.
    wait(chase, 40, 9);
    wait(chase, 40, 0);
    CHECK(chase.marked() && (chase.mark() == ChaseLink::Mark{.age = 80u, .breaking = 0u}));
    wait(chase, 10, 0);
    CHECK(!chase.marked() && (chase.mark() == ChaseLink::Mark{.age = 90u, .breaking = 1u}));
    wait(chase, ChaseLink::kMarkBreaksUp, 0);
    CHECK(!chase.mark());
    ChaseLink one;
    CHECK(one.waited() == 1.0f);
    wait(one, 10, 12);
    CHECK(one.marked() && one.waited() == 0.0f);
    wait(one, ChaseLink::kMarkFrames + 40, 12);
    CHECK(!one.marked() && std::fabs(one.waited() - 49.0f / 600.0f) < 0.001f);
    // After a mark that nobody used the next one takes its time.
    wait(one, 1, 0);
    wait(one, ChaseLink::kWaitAfterMark - 51, 8, 0);
    CHECK(!one.marked() && !one.ready());
    wait(one, 1, 8);
    CHECK(one.marked());

    // Artes that hit while the next mark has to wait do not count for it.
    ChaseLink late;
    wait(late, ChaseLink::kMarkFrames + 1, 8);
    wait(late, 1, 0);
    wait(late, ChaseLink::kWaitAfterMark, 8, 2);
    wait(late, 100, 8, 4);
    CHECK(late.ready() && !late.marked());
    wait(late, 1, 9, 5);
    CHECK(late.marked());

    // The time of the mark begins with the last hit of the arte that brought it.
    ChaseLink held_back;
    held_back.frame(9, kArtes, 0x507u);
    wait(held_back, 80, 12);
    held_back.arteHit(0x502u);
    CHECK(held_back.marked());
    held_back.arteHit(0x507u);
    wait(held_back, ChaseLink::kMarkFrames - 1, 12);
    CHECK(held_back.marked());
    wait(held_back, 1, 12);
    CHECK(!held_back.marked());

    // The strong attack: both stand still, with the mark, then the link runs. No second mark meanwhile.
    CHECK(one.strongAttackHit() && one.running() && one.standsStill() && one.marked() && !one.spent());
    CHECK(!one.strongAttackHit());
    wait(one, ChaseLink::kStandstill - 1, 9);
    CHECK(one.standsStill() && one.marked());
    wait(one, 1, 9);
    CHECK(!one.standsStill() && one.running() && !one.marked() && one.mark()->breaking == 1u && one.spent() == 0.0f);
    wait(one, ChaseLink::kLinkFrames / 2, 20);
    CHECK(one.spent() == 0.5f && one.linkAge() == ChaseLink::kLinkFrames / 2 && !one.marked());
    wait(one, ChaseLink::kLinkFrames / 2, 30);
    CHECK(!one.running() && !one.spent() && !one.marked());
    wait(one, 5, 31);
    CHECK(!one.marked());
    // After a link it takes longer.
    CHECK(std::fabs(one.waited() - 5.0f / 1200.0f) < 0.001f);
    wait(one, 1, 0);
    wait(one, ChaseLink::kWaitAfterLink - 7, 8, 0);
    CHECK(!one.marked() && !one.ready());
    wait(one, 1, 8);
    CHECK(one.marked());
    // An attack in it that throws lets both stand still for a while, and that does not cost any time of the link.
    ChaseLink again;
    wait(again, 1, 8);
    again.strongAttackHit();
    again.standAgain();  // they stand still already
    wait(again, ChaseLink::kStandstill, 9);
    CHECK(!again.standsStill() && again.spent() == 0.0f);
    wait(again, 60, 9);
    CHECK(again.spent() == 0.25f);
    again.standAgain();
    wait(again, ChaseLink::kShortStandstill - 1, 9);
    CHECK(again.standsStill() && again.spent() < 0.26f);
    wait(again, 1, 9);
    CHECK(!again.standsStill() && again.spent() == 0.25f);
    wait(again, 179, 9);
    CHECK(again.running());
    wait(again, 1, 9);
    CHECK(!again.running());
    // The Finisher ends it at once, and the wait begins there.
    ChaseLink finished;
    wait(finished, 1, 8);
    finished.strongAttackHit();
    wait(finished, 60, 9);
    finished.end();
    CHECK(!finished.running() && !finished.marked());
    wait(finished, 1, 0);
    wait(finished, ChaseLink::kWaitAfterLink - 2, 8, 0);
    CHECK(!finished.marked());
    wait(finished, 1, 8);
    CHECK(finished.marked());

    // Something has to follow an attack that throws, in the second after it began. Nobody has to hurry while both stand
    // still, and what began in time may still come a little later.
    constexpr std::uint32_t kSecond = ChaseLink::kConfirmFrames,
                            kWhole = ChaseLink::kStandstill + ChaseLink::kLinkFrames;
    const auto thrown = [&](std::uint32_t since) {
        ChaseLink link;
        wait(link, 1, 8);
        link.strongAttackHit();
        link.waitForFollowUp(since);
        return link;
    };
    // For how many frames the link runs on, with something on its way until `begun`.
    const auto lasts = [&](ChaseLink link, std::uint32_t begun = 0u) {
        std::uint32_t frames = 0;
        while (link.running()) {
            wait(link, 1, 9);
            link.endUnlessFollowed(++frames < begun);
        }
        return frames;
    };
    CHECK(kSecond == 60u && lasts(thrown(18)) == 42u && lasts(thrown(14)) == 46u);
    CHECK(lasts(thrown(50)) == ChaseLink::kStandstill && lasts(thrown(200)) == ChaseLink::kStandstill);
    CHECK(lasts(thrown(18), 40) == 42u && lasts(thrown(18), 55) == 55u);
    CHECK(lasts(thrown(18), 1000) == 42u + ChaseLink::kConfirmWaits);
    // With a warp or a hit it has all of its time again, until the next one that throws.
    ChaseLink followed = thrown(18);
    CHECK(!followed.endUnlessFollowed(false));
    followed.followedUp();
    CHECK(lasts(followed) == kWhole);
    followed = thrown(18);
    followed.warp();
    CHECK(lasts(followed) == kWhole);
    wait(followed, 100, 9);
    followed.standAgain();
    followed.waitForFollowUp(18);
    CHECK(lasts(followed) == 42u);
    // The spikes of a warp give a second as well: with them the link is over, unless something hits. A second warp does
    // not begin that time anew while they are there.
    const auto pins = [&](std::uint32_t second_warp) {
        ChaseLink link = thrown(18);
        wait(link, 40, 9);
        link.warp();
        std::uint32_t frames = 0;
        link.pin();
        while (link.running()) {
            wait(link, 1, 9);
            link.endUnlessFollowed(false);
            if (++frames == second_warp) link.warp();
            if (frames == second_warp + 14u) link.pin();
        }
        return frames;
    };
    CHECK(ChaseLink::kPinFrames == 60u && pins(1000) == 60u && pins(27) == 60u);
    CHECK(pins(50) == 64u + 60u);  // they had gone before its own came
    ChaseLink hit_in_time = thrown(18);
    wait(hit_in_time, 40, 9);
    hit_in_time.warp();
    hit_in_time.pin();
    wait(hit_in_time, 30, 9);
    hit_in_time.letGo();
    hit_in_time.followedUp();
    CHECK(lasts(hit_in_time) == kWhole - 70u);
    // The wait for the next mark begins with that end.
    ChaseLink alone = thrown(18);
    for (std::uint32_t i = 0; i < 42u; ++i) {
        wait(alone, 1, 9);
        CHECK(alone.endUnlessFollowed(false) == (i == 41u));
    }
    CHECK(!alone.running() && !alone.marked() && !alone.endUnlessFollowed(false));
    wait(alone, 1, 0);
    wait(alone, ChaseLink::kWaitAfterLink - 2, 8, 0);
    CHECK(!alone.marked());
    wait(alone, 1, 8);
    CHECK(alone.marked());
    ChaseLink none;
    none.waitForFollowUp(18);  // there is no link
    CHECK(!none.endUnlessFollowed(false) && !none.running());

    // Every warp makes what follows weaker, until the combo is over; the next link begins with all of it again. After
    // two the link has none left, and goes on without them.
    ChaseLink warping;
    warping.warp();  // there is no link yet
    CHECK(warping.damagePercent() == 100u && !warping.hasWarps());
    wait(warping, 1, 8);
    warping.strongAttackHit();
    CHECK(warping.damagePercent() == 100u);
    for (const std::uint32_t percent : {60u, 40u}) {
        CHECK(warping.hasWarps());
        warping.warp();
        CHECK(warping.damagePercent() == percent);
    }
    CHECK(ChaseLink::kMostWarps == 2u && !warping.hasWarps() && warping.running());
    warping.warp();
    CHECK(warping.damagePercent() == 40u);
    wait(warping, ChaseLink::kStandstill + ChaseLink::kLinkFrames + 10, 20);
    CHECK(!warping.running() && warping.damagePercent() == 40u);
    wait(warping, 1, 0);
    CHECK(warping.damagePercent() == 100u);
    wait(warping, ChaseLink::kWaitAfterLink, 8, 0);
    wait(warping, 1, 9);
    CHECK(warping.strongAttackHit() && warping.hasWarps());
    warping.warp();
    CHECK(warping.damagePercent() == 60u);
    warping.reset();
    CHECK(warping.damagePercent() == 100u && warping.ready());

    // The spikes hold the opponent in a link only: until the next hit, for two seconds at most, or until it is over.
    using Spikes = ChaseLink::Spikes;
    ChaseLink pinned;
    pinned.pin();
    CHECK(!pinned.pinned() && !pinned.spikes());
    wait(pinned, 1, 8);
    pinned.strongAttackHit();
    wait(pinned, ChaseLink::kStandstill + 10, 9);
    pinned.pin();
    CHECK(pinned.pinned() && pinned.spikes() == Spikes{});
    wait(pinned, 20, 9);
    pinned.pin();
    CHECK((pinned.spikes() == Spikes{.age = 20u, .going = 0u}));
    pinned.letGo();
    CHECK(!pinned.pinned() && (pinned.spikes() == Spikes{.age = 20u, .going = 1u}));
    wait(pinned, ChaseLink::kPinFliesApart, 10);
    CHECK(!pinned.spikes());
    pinned.pin();
    wait(pinned, ChaseLink::kPinFrames - 1, 10);
    CHECK(pinned.pinned());
    wait(pinned, 1, 10);
    CHECK(!pinned.pinned() && pinned.running());
    pinned.pin();
    wait(pinned, ChaseLink::kLinkFrames, 10);
    CHECK(!pinned.running() && !pinned.pinned());

    // Back at their starts there is neither mark nor link, and the hits of the combo before bring none.
    ChaseLink reset;
    wait(reset, 1, 8);
    reset.reset();
    CHECK(!reset.marked() && !reset.mark() && !reset.running());
    wait(reset, 5, 9);
    CHECK(!reset.marked());
    wait(reset, 1, 0);
    wait(reset, 1, 8);
    CHECK(reset.marked());

    // The throws go exactly as far as they should, whatever the length of the frames. On the ground they stay there.
    for (const std::uint32_t attack : {0x583u, 0x4d7u, 0x4dbu, 0x4e0u, 0x4dfu}) {
        auto by = tox2::chaseThrow(attack);
        CHECK(by.has_value());
        if (!by) continue;
        if (by->to_ground) by->down = 165.0f;
        CHECK(by->stays() == (attack == 0x583u || attack == 0x4d7u));
        for (const float frame : {1.0f, 0.4f, 0.02f, 1.7f}) {
            tox2::ChaseFlight flight{.by = *by, .direction = {0.6f, -0.8f}, .on = true, .stays = by->stays()};
            float x = 0.0f, y = 0.0f, z = 0.0f;
            for (int i = 0; i < 3000; ++i) {
                const auto step = flight.step(frame);
                x += step[0] * frame / 60.0f;
                y += step[1] * frame / 60.0f;
                z += step[2] * frame / 60.0f;
                if (!flight.on) break;
            }
            CHECK(std::fabs(std::hypot(x, z) - by->away - by->slides) < 0.5f && x > 0.0f && z < 0.0f);
            CHECK(std::fabs(y - by->up + by->down) < 0.5f && flight.on == by->stays());
        }
    }
    // An even flight and then a slide that begins with its speed; up slower and slower; down in an arc or steeply.
    const auto way = [](std::uint32_t attack, int frames) {
        tox2::ChaseThrow by = *tox2::chaseThrow(attack);
        if (by.to_ground) by.down = 200.0f;
        tox2::ChaseFlight flight{.by = by, .direction = {1.0f, 0.0f}, .on = true, .stays = by.stays()};
        std::array<float, 2> at{};
        for (int i = 0; i < frames; ++i) {
            const auto step = flight.step(1.0f);
            at[0] += step[0] / 60.0f;
            at[1] += step[1] / 60.0f;
        }
        return at;
    };
    const auto close = [](std::array<float, 2> is, float x, float y) {
        return std::fabs(is[0] - x) < 1.0f && std::fabs(is[1] - y) < 1.0f;
    };
    CHECK(close(way(0x583u, 1), 30.0f, 0.0f) && close(way(0x583u, 17), 510.0f, 0.0f));
    CHECK(way(0x583u, 18)[0] - way(0x583u, 17)[0] > 25.0f && close(way(0x583u, 40), 670.0f, 0.0f));
    CHECK(close(way(0x4dbu, 25), 225.0f, 320.0f) && way(0x4dbu, 5)[1] > 110.0f);
    CHECK(close(way(0x4e0u, 14), 280.0f, -50.0f) && close(way(0x4e0u, 28), 560.0f, -200.0f));
    CHECK(close(way(0x4dfu, 4), 60.0f, -100.0f) && close(way(0x4dfu, 8), 120.0f, -200.0f));
    // Held by the spikes they do not move at all.
    tox2::ChaseFlight held{.by = {}, .on = true, .stays = true};
    CHECK(held.step(1.0f) == (std::array<float, 3>{}) && held.on);
    CHECK(!tox2::chaseThrow(0x4d5u) && !tox2::chaseThrow(0x50cu));
    // The strong attack starts a link, on the ground and in the air, and the end of a string does not.
    CHECK(tox2::startsChase(0x583u, true) && tox2::startsChase(0x4e0u, true));
    CHECK(!tox2::startsChase(0x4e0u, false) && !tox2::startsChase(0x4d7u, false));

    // The warp goes through the opponent, the Finisher stays in front of them. In the air she arrives below them.
    const auto behind = tox2::chasePlace({300.0f, 2.0f, 0.0f}, {300.0f, 0.0f}, 2.0f, false);
    CHECK(behind[0] == 370.0f && behind[1] == 2.0f && behind[2] == 0.0f);
    const auto above = tox2::chasePlace({0.0f, 322.0f, 300.0f}, {0.0f, 200.0f}, 2.0f, false);
    CHECK(above[0] == 0.0f && above[1] == 272.0f && above[2] == 370.0f);
    CHECK(tox2::chasePlace({0.0f, 42.0f, 300.0f}, {0.0f, 200.0f}, 2.0f, false)[1] == 2.0f);
    const auto front = tox2::chasePlace({0.0f, 322.0f, 300.0f}, {0.0f, 200.0f}, 2.0f, true);
    CHECK(front[1] == 327.0f && front[2] == 115.0f);
    CHECK(tox2::chasePlace({5.0f, 0.0f, 5.0f}, {0.0f, 0.0f}, 0.0f, false)[2] == 75.0f);
    // From standing, running, stopping, the air and the landing, and out of an attack once the next one may follow.
    for (const std::uint32_t action : {3u, 4u, 5u, 6u, 8u, 9u}) CHECK(tox2::canWarp(action, false, false));
    CHECK(tox2::canWarp(0x12u, true, false) && !tox2::canWarp(0x12u, false, false) &&
          !tox2::canWarp(0x12u, true, true));
    for (const std::uint32_t action : {0xau, 0xbu, 0x11u, 0x17u, 0x28u}) CHECK(!tox2::canWarp(action, true, false));
}

// The attack that starts a link goes after the opponent, as far as two neutral attacks and not into them.
void strongAttackReachesFurther() {
    const auto goes = [](std::uint32_t attack, bool strong, float distance) {
        float way = 0.0f;
        for (std::uint32_t frame = 0; frame < 20u; ++frame)
            way += tox2::strongStep(attack, strong, frame, distance - way).value_or(0.0f);
        return way;
    };
    const auto near = [](float a, float b) { return std::fabs(a - b) < 0.01f; };
    CHECK(near(goes(0x583u, true, 400.0f), 104.0f) && near(goes(0x583u, false, 214.0f), 104.0f));
    CHECK(near(goes(0x583u, true, 160.0f), 50.0f) && goes(0x583u, true, 110.0f) == 0.0f &&
          goes(0x583u, true, 40.0f) == 0.0f);
    CHECK(near(goes(0x4e0u, true, 400.0f), 104.0f) && goes(0x4e0u, false, 400.0f) == 0.0f &&
          goes(0x4d5u, false, 400.0f) == 0.0f);
    CHECK(tox2::strongStep(0x508u, true, 5u, 400.0f, true) == tox2::strongStep(0x583u, true, 5u, 400.0f) &&
          !tox2::strongStep(0x508u, true, 5u, 400.0f));
    // She stands when it hits, and what comes after that is the attack's own.
    CHECK(tox2::strongStep(0x583u, true, 12u, 400.0f) == 0.0f && !tox2::strongStep(0x583u, true, 13u, 400.0f));
    CHECK(tox2::strongStep(0x4e0u, true, 9u, 400.0f) == 0.0f && !tox2::strongStep(0x4e0u, true, 0u, 400.0f));
}

// Severing Fang, Wailing Havoc and Pyre Havoc begin at the height he is at.
void wailingHavocHoldsItsHeight() {
    for (const std::uint32_t arte : {0x502u, 0x509u, 0x5e6u}) {
        CHECK(tox2::holdsHeight(arte, 0u) && tox2::holdsHeight(arte, 3u) && !tox2::holdsHeight(arte, 4u));
    }
    CHECK(!tox2::holdsHeight(0x50cu, 0u) && !tox2::holdsHeight(0x4d6u, 0u));
}

// A loadout with artes that have left the list gets others in their places and keeps the rest.
void goneArtesAreReplaced() {
    const std::array<std::uint16_t, 4> artes{0x505, 0x4d0, 0x5ee, 0x5ea};
    tox2::ArteSets sets{};
    sets[0] = {0x505, 0x6d6, 0, 0x67d};
    sets[1][2] = 0x67c;
    sets[1][3] = 0x5ea;
    tox2::replaceGoneArtes(artes, sets);
    CHECK(sets[0][0] == 0x505 && sets[0][1] == 0x4d0 && sets[0][2] == 0 && sets[0][3] == 0x5ee);
    CHECK(sets[1][2] == 0 && sets[1][3] == 0x5ea && sets[2] == tox2::ArteSets{}[2]);
}

// Yuri's up slashes go to an opponent who lies, and stop before the blade comes down.
void upSlashGoesToWhoeverLies() {
    const auto goes = [](std::uint32_t attack, float distance) {
        float way = 0.0f;
        for (std::uint32_t frame = 0; frame < 40u; ++frame)
            way += tox2::pickupStep(attack, frame, distance - way).value_or(0.0f);
        return way;
    };
    const auto near = [](float a, float b) { return std::fabs(a - b) < 0.01f; };
    CHECK(near(goes(0x4d6u, 360.0f), 210.0f) && near(goes(0x4dau, 360.0f), 210.0f));
    // A body that lets him no closer ends the way after two frames; one that he comes closer to does not.
    tox2::PickupRun run;
    run.begin(170.0f);
    CHECK(!run.goes());
    run.begin(240.0f);
    CHECK(run.goes() && run.next(11.0f, 239.0f) == 11.0f && run.next(11.0f, 239.0f) == 0.0f);
    CHECK(run.next(11.0f, 180.0f) == 0.0f);  // and he does not start again
    run.begin(240.0f);
    CHECK(run.next(11.0f, 229.0f) == 11.0f && run.next(11.0f, 218.0f) == 11.0f && run.next(11.0f, 217.0f) == 11.0f);
    CHECK(run.next(11.0f, 206.0f) == 11.0f && run.next(0.0f, 206.0f) == 0.0f);
    CHECK(near(goes(0x4d6u, 200.0f), 90.0f) && goes(0x4d6u, 110.0f) == 0.0f && goes(0x4d6u, 20.0f) == 0.0f);
    CHECK(goes(0x4d5u, 360.0f) == 0.0f && goes(0x4d8u, 360.0f) == 0.0f && goes(0x583u, 360.0f) == 0.0f);
    CHECK(!tox2::pickupStep(0x4d6u, 1u, 360.0f) && tox2::pickupStep(0x4d6u, 16u, 360.0f) == 0.0f &&
          !tox2::pickupStep(0x4d6u, 17u, 360.0f));
}

// A whirl draws a lower opponent up to the attacker, a shorter way with every hit.
void whirlDrawsTheOpponentUp() {
    const auto near = [](float a, float b) { return std::fabs(a - b) < 0.01f; };
    CHECK(tox2::drawnLift(144.0f, 0.0f) == 144.0f && tox2::drawnLift(144.0f, -50.0f) == 144.0f);
    CHECK(near(tox2::drawnLift(144.0f, 100.0f), 590.0f) && tox2::drawnLift(340.0f, 10.0f) == 340.0f);
    CHECK(tox2::drawnLift(144.0f, 500.0f) == 900.0f && tox2::drawnLift(950.0f, 500.0f) == 950.0f);
    float missing = 130.0f;
    for (int hit = 0; hit < 8; ++hit) {
        const float before = missing;
        missing -=
                tox2::drawnLift(144.0f, missing) * 0.1f - 9.0f;  // six frames up, and what the game pulls down in them
        CHECK(missing < before);
    }
    CHECK(missing < 0.0f && missing > -15.0f);
}

// A hit of Yuri's that levels: the opponent is at the wanted height after that many frames, from wherever they were.
void hitBringsTheOpponentLevel() {
    for (const float rises : {111.0f, 55.0f, 0.0f, -40.0f}) {
        for (const std::uint32_t frames : {12u, 15u, 22u, 25u}) {
            float height = 0.0f;
            float speed = tox2::levelLift(rises, frames);
            for (std::uint32_t frame = 0; frame < frames; ++frame) {
                height += speed / 60.0f;
                speed -= 30.0f;
            }
            CHECK(std::fabs(height - rises) < 0.1f);
        }
    }
    CHECK(tox2::levelLift(100.0f, 0u) == 0.0f);
    CHECK(tox2::levelLift(-900.0f, 15u) == -500.0f && tox2::levelLift(900.0f, 15u) == 1200.0f);
}

// The pictures of the link: the mark comes and goes as measured, and lies on the opponent in the picture.
void chaseLinkLooksRight() {
    using tox2::ChaseLink;
    const auto near = [](float a, float b) { return std::fabs(a - b) < 0.02f; };
    constexpr float kDegree = 0.01745329f;
    const tox2::MarkLook first = tox2::markLook({.age = 2u, .breaking = 0u});
    CHECK(near(first.ring_a.size, 0.585f) && near(first.ring_a.strength, 0.167f) && near(first.points.out, 24.3f));
    CHECK(near(first.ring_a.turn, (75.0f - 1.8f) * kDegree) && near(first.ring_b.turn, (2.4f - 75.0f) * kDegree));
    CHECK(near(first.points.strength, 0.333f) && near(first.bubble_across, 130.0f) &&
          near(first.bubble_strength, 0.75f));
    // The spikes slide in, stand still, and fly apart while they fade.
    CHECK(near(tox2::spikesLook({.age = 0u, .going = 0u}).out, 110.0f));
    CHECK(tox2::spikesLook({.age = 8u, .going = 0u}).out == 0.0f && tox2::spikesLook({.age = 60u}).strength == 1.0f);
    CHECK(near(tox2::spikesLook({.age = 60u, .going = 6u}).out, 74.0f));
    CHECK(tox2::spikesLook({.age = 60u, .going = 8u}).strength == 0.0f);
    const tox2::MarkLook whole = tox2::markLook({.age = 100u, .breaking = 0u});
    CHECK(whole.ring_a.size == 1.0f && whole.ring_b.size == 1.0f && whole.points.out == 0.0f);
    CHECK(whole.ring_a.strength == 1.0f && whole.points.strength == 1.0f && whole.bubble_strength == 0.0f);
    CHECK(near(whole.ring_a.turn, -90.0f * kDegree) && near(whole.ring_b.turn, 120.0f * kDegree));
    const tox2::MarkLook gone = tox2::markLook({.age = 100u, .breaking = ChaseLink::kMarkBreaksUp});
    CHECK(near(gone.ring_a.strength, 0.0f) && near(gone.points.strength, 0.0f) && gone.ring_a.size > 1.2f);
    // The ball of a hoop is on its circle, and the line behind it closes after one round.
    for (const int hoop : {0, 1}) {
        const auto ball = tox2::hoopSpot(hoop, 33u, 0.0f), behind = tox2::hoopSpot(hoop, 33u, 1.0f);
        CHECK(near(std::hypot(ball[0], ball[1], ball[2]), 83.0f) && near(ball[0], behind[0]) &&
              near(ball[1], behind[1]));
    }
    CHECK(tox2::hoopColour(0.0f) == tox2::hoopColour(0.5f) && tox2::hoopColour(1.0f)[0] == 1.0f);
    CHECK(tox2::hoopStrength(30u) == 0.5f && tox2::hoopStrength(100u) == 1.0f);

    // A camera that looks along z from 1,000 away: the picture's right is -x.
    tox2::ChaseView view{.camera = {.at = {0.0f, 100.0f, 0.0f}, .yaw = 0.0f, .pitch = 0.0f, .distance = 1000.0f},
                         .lens = 45.0f * kDegree};
    const auto middle = tox2::inPicture(view, {0.0f, 100.0f, 0.0f});
    CHECK(middle && near(middle->x, 0.0f) && near(middle->y, 0.0f) && near(middle->depth, 1000.0f));
    const auto edge = tox2::inPicture(view, {-100.0f, 100.0f + 414.2f, 0.0f});
    CHECK(edge && near(edge->y, -0.5f) && near(edge->x, 0.1207f) && std::fabs(edge->unit - 0.001207f) < 0.00001f);
    CHECK(!tox2::inPicture(view, {0.0f, 100.0f, 1000.0f}));
    // From above, what is nearer lies lower in the picture.
    view.camera.pitch = -0.2f;
    CHECK(tox2::inPicture(view, {0.0f, 100.0f, 200.0f})->y > 0.0f &&
          tox2::inPicture(view, {0.0f, 100.0f, -200.0f})->y < 0.0f);

    // Each picture gets the view that was noted when the game asked for it.
    tox2::forgetChaseView();
    tox2::chaseViewIsShown();
    CHECK(!tox2::chaseViewOf(1u));
    view.lens = 2.0f;
    tox2::noteChaseView(view);
    tox2::chaseViewIsShown();
    view.lens = 3.0f;
    tox2::noteChaseView(view);
    tox2::chaseViewIsShown();
    CHECK(tox2::chaseViewOf(2u) && tox2::chaseViewOf(2u)->lens == 2.0f && tox2::chaseViewOf(3u)->lens == 3.0f);
    CHECK(!tox2::chaseViewOf(4u) && !tox2::chaseViewOf(1u));
    for (int i = 0; i < 8; ++i) tox2::chaseViewIsShown();
    CHECK(!tox2::chaseViewOf(2u) && tox2::chaseViewOf(11u));
    tox2::forgetChaseView();
}

// How such a fighter goes over from one motion into the next, runs out of a landing and stops after a run.
void ownMotionsFlow() {
    constexpr std::uint32_t kStanding = 0u, kRunning = 2u, kStopping = 4u, kFalling = 10u, kLanding = 11u;
    constexpr std::uint32_t kKnee = 118u, kCirque = 105u, kUsual = 4u;
    const auto blend = [](std::uint32_t from, std::uint32_t to) { return tox2::ownBlend(from, to, kUsual); };
    const auto motion = [](tox2::OwnNormal normal) { return tox2::kOwnMotions[static_cast<std::size_t>(normal)]; };
    for (std::uint8_t i = 0; i < tox2::kOwnMotions.size(); ++i)
        CHECK(tox2::ownNormalOfMotion(tox2::kOwnMotions[i]) == static_cast<tox2::OwnNormal>(i));
    CHECK(!tox2::ownNormalOfMotion(kStanding) && !tox2::ownNormalOfMotion(kKnee));
    using enum tox2::OwnNormal;
    // One swing flows into the other of its pair, both ways. Everything else in a string starts at once.
    for (const auto& [first, second] : {std::pair{First, Second}, std::pair{LowFirst, LowSecond},
                                        std::pair{Launcher, Rising}, std::pair{AirFirst, AirSecond}})
        CHECK(blend(motion(first), motion(second)) == 8.0 && blend(motion(second), motion(first)) == 8.0);
    for (const auto next : {LowFirst, Launcher, BreakAway, BreakLaunch})
        CHECK(blend(motion(First), motion(next)) == 0.0);
    CHECK(blend(motion(Rising), motion(AirFirst)) == 0.0 && blend(motion(AirSecond), motion(AirBreak)) == 0.0);
    CHECK(blend(motion(First), kKnee) == 0.0 && blend(kKnee, motion(AirFirst)) == 0.0 && blend(kKnee, kCirque) == 0.0);
    // Into standing, running and landing from anywhere.
    for (const std::uint32_t from : {motion(First), kKnee, kRunning, kFalling}) {
        for (const std::uint32_t to : {kStanding, kRunning, kLanding, 141u, 142u}) CHECK(blend(from, to) == 6.0);
    }
    // Slowly out of her knees, but only into standing.
    for (const std::uint32_t knees : {158u, 159u}) {
        CHECK(blend(knees, kStanding) == 20.0 && blend(knees, kRunning) == 6.0 && blend(knees, kLanding) == 6.0);
        CHECK(blend(knees, motion(First)) == kUsual && blend(kStanding, knees) == kUsual);
        CHECK(tox2::ownBlend(knees, kStanding, 0.0) == 0.0);
    }
    CHECK(blend(157u, kStanding) == 6.0 && blend(160u, kStanding) == 6.0);
    // The rest is the game's own, also where it asks for another number.
    CHECK(blend(kStanding, motion(First)) == kUsual && blend(kRunning, kKnee) == kUsual);
    CHECK(blend(kRunning, kStopping) == kUsual && blend(motion(First), 27u) == kUsual);
    CHECK(tox2::ownBlend(kKnee, kStanding, 16.0) == 16.0 && tox2::ownBlend(kKnee, kStanding, 0.0) == 0.0);

    // A held direction ends every landing. A step needs free run and has to have moved.
    constexpr std::uint32_t kLands = 9u, kStep = 0xfu;
    CHECK(tox2::runsFromStep(kLands, 0u, false, true) && tox2::runsFromStep(kLands, 0u, true, false));
    CHECK(!tox2::runsFromStep(kLands, 0u, false, false));
    CHECK(tox2::runsFromStep(kStep, 8u, true, false) && !tox2::runsFromStep(kStep, 7u, true, false));
    CHECK(!tox2::runsFromStep(kStep, 20u, false, true));
    CHECK(tox2::isDash(kStep, 0u) && tox2::isDash(kStep, 7u) && !tox2::isDash(kStep, 8u) && tox2::isDash(0x10u, 15u));
    CHECK(tox2::isStep(kStep) && tox2::isStep(0x10u) && !tox2::isStep(kLands) && !tox2::isDash(0x11u, 0u));
    for (const std::uint32_t action : {3u, 8u, 0x10u, 0x12u, 0x17u}) CHECK(!tox2::runsFromStep(action, 9u, true, true));
    // So does the slide after a run: she can turn round and run again at once.
    constexpr std::uint32_t kStands = 3u, kFreeRun = 4u, kStops = 6u;
    CHECK(tox2::runsFromStep(kStops, 0u, false, true) && tox2::runsFromStep(kStops, 3u, true, false));
    CHECK(!tox2::runsFromStep(kStops, 3u, false, false));

    // A dash in the direction of the stick needs free run and the ground, and is no way out of an attack or a step.
    for (const std::uint32_t action : {kStands, kFreeRun, 5u, kStops, kLands}) {
        CHECK(tox2::dashesFromRun(action, true, true));
        CHECK(!tox2::dashesFromRun(action, false, true) && !tox2::dashesFromRun(action, true, false));
    }
    for (const std::uint32_t action : {1u, 7u, 8u, 0xau, kStep, 0x10u, 0x11u, 0x12u, 0x17u})
        CHECK(!tox2::dashesFromRun(action, true, true));

    // Once she stops she turns to the opponent, and is done after half a turn, also when the slide was cut short. A
    // guard and a jump are quicker.
    const auto turns = [](std::uint32_t action, std::uint32_t last, std::uint32_t frame) {
        return tox2::turnAfterRunPerFrame(action, last, frame);
    };
    for (const std::uint32_t frame : {0u, 17u, 29u}) CHECK(turns(kStops, kFreeRun, frame) == turns(kStops, 5u, 0u));
    CHECK(turns(kStops, kFreeRun, 0u) * 17.0f > tox2::kHalfTurn);
    CHECK(turns(kStands, kStops, 0u) > 0.0f && turns(kStands, kFreeRun, 17u) > 0.0f);
    CHECK(turns(kStands, kStops, 18u) == 0.0f && turns(kStands, 0x12u, 0u) == 0.0f);
    for (const std::uint32_t action : {kFreeRun, 5u, kStep, 0x12u}) CHECK(turns(action, kStops, 0u) == 0.0f);
    for (const std::uint32_t action : {7u, 8u, 0xau})
        CHECK(turns(action, kStops, 0u) * 4.0f >= tox2::kHalfTurn && turns(action, kStops, 5u) == 0.0f);

    // She stands while an attack begins, on the ground always, in the air only out of another attack.
    constexpr std::uint32_t kStarts = 0x11u, kAttacks = 0x12u, kRunUp = 0x28u, kJumps = 8u;
    for (const std::uint32_t last : {3u, 4u, kRunUp, kAttacks}) CHECK(tox2::standsForAttack(kStarts, last, 0u, true));
    CHECK(tox2::standsForAttack(kAttacks, kStarts, 3u, true) && !tox2::standsForAttack(kAttacks, kStarts, 4u, true));
    CHECK(tox2::standsForAttack(kStarts, kAttacks, 0u, false) && !tox2::standsForAttack(kStarts, kJumps, 0u, false));
    CHECK(!tox2::standsForAttack(kAttacks, kStarts, 0u, false));
    for (const std::uint32_t action : {3u, 4u, 6u, 0xfu, 0x17u, kRunUp})
        CHECK(!tox2::standsForAttack(action, kAttacks, 0u, true));

    // In her own game 540 units a second, 9 a frame, end after 57 units and 18 frames. After that she stands still
    // until her clip is over.
    double speed = 540.0, way = speed;
    std::uint32_t slides = 1, frame = 1;
    while ((speed = tox2::stoppingSpeed(speed, frame)) > 0.0) {
        way += speed;
        if (speed > 1.0) ++slides;
        ++frame;
    }
    CHECK(slides == 18u && way > 56.0 * 60.0 && way < 58.0 * 60.0 && frame == 30u);
}

// The artes of a fighter who has them on motions only: whatever is on no shortcut gets a place of its own, and none
// lies on the one of the launch.
void everyArteHasAPlace() {
    std::vector<std::uint16_t> artes;
    for (std::uint16_t i = 0; i < 20; ++i) artes.push_back(static_cast<std::uint16_t>(0x500 + i));
    const auto placed = [&](const tox2::ArteSets& sets, const std::vector<std::uint16_t>& extra) {
        std::vector<std::uint16_t> all = extra;
        for (std::size_t place = 0; place < tox2::kGamePlaces; ++place) {
            const std::uint16_t arte = sets[place / tox2::kArteSlots][place % tox2::kArteSlots];
            if (arte != 0) all.push_back(arte);
        }
        CHECK(sets[tox2::kLaunchPlace / tox2::kArteSlots][tox2::kLaunchPlace % tox2::kArteSlots] == 0);
        CHECK(extra.size() <= tox2::kExtraPlaces);
        std::ranges::sort(all);
        all.erase(std::unique(all.begin(), all.end()), all.end());
        return all == artes;
    };
    // Eight shortcuts: seven lie on the arte button, in their order, and the other five on the extra places.
    tox2::ArteSets sets{};
    for (std::size_t i = 0; i < 4; ++i) {
        sets[0][tox2::kStickPlace + i] = artes[i];
        sets[1][tox2::kStickPlace + i] = artes[4 + i];
    }
    std::vector<std::uint16_t> extra = tox2::fillHiddenPlaces(artes, sets);
    CHECK(placed(sets, extra) && extra == std::vector<std::uint16_t>(artes.begin() + 15, artes.end()));
    CHECK(sets[0][0] == artes[8] && sets[0][3] == artes[11] && sets[1][1] == artes[12] && sets[1][3] == artes[14]);
    // Once more gives the same, so both PCs of a match come to it from the same shortcuts.
    const tox2::ArteSets before = sets;
    CHECK(tox2::fillHiddenPlaces(artes, sets) == extra && sets == before);
    // The player takes shortcuts away, has one twice, or has none at all.
    sets[0][tox2::kStickPlace] = 0;
    CHECK(placed(sets, tox2::fillHiddenPlaces(artes, sets)));
    sets[0][tox2::kStickPlace] = sets[1][tox2::kStickPlace] = artes[19];
    CHECK(placed(sets, tox2::fillHiddenPlaces(artes, sets)));
    sets = {};
    extra = tox2::fillHiddenPlaces(artes, sets);
    CHECK(placed(sets, extra) && extra.size() == 13);
    // Few artes: the places that are left over are empty.
    const std::vector<std::uint16_t> few(artes.begin(), artes.begin() + 12);
    sets = {};
    sets[0][0] = sets[1][0] = sets[1][3] = 0x7ff;  // from an older loadout
    std::ranges::copy(std::span(few).first(4), sets[0].begin() + tox2::kStickPlace);
    CHECK(tox2::fillHiddenPlaces(few, sets) == std::vector<std::uint16_t>{few[11]});
    CHECK(sets[0][0] == few[4] && sets[1][0] == 0 && sets[1][3] == few[10]);
    CHECK(tox2::fillHiddenPlaces({}, sets).empty() && sets[0][0] == 0 && sets[1][3] == 0);
}

int main() {
    everyArteHasAPlace();
    ownStringsGoByTheDirections();
    ownMotionsFlow();
    turnsGoTheShortWay();
    chaseLinkFollowsTheCombo();
    chaseLinkLooksRight();
    strongAttackReachesFurther();
    upSlashGoesToWhoeverLies();
    goneArtesAreReplaced();
    wailingHavocHoldsItsHeight();
    whirlDrawsTheOpponentUp();
    hitBringsTheOpponentLevel();
    spellBoostGoesByHp();
    damageRulesStack();
    gaiusDoesLess();
    incinerationWaveDoesLess();
    player1StartsAcrossFromTheOpponent();
    comboScalingFollowsTheDraft();
    acRecoveryFollowsTheSheet();
    goingForwardIsMovingToTheOpponent();
    fullTpFollowsTheRules();
    heavyArtesHaveTheirPrice();
    onlyDodgesCountAsDodges();
    superMeterCountsInQuarters();
    swallowFuryLocksOutDemonicWrath();
    divineAscensionHasArmor();
    windBallKeepsItsFlight();
    hammerStunsToTheSideOnly();
    artesHitOncePerCombo();
    landedArtesAreCounted();
    secondKnockdownIsHard();
    mysticArteEndsInHardKnockdown();
    artesThatKnockDown();
    extraPickupOncePerCombo();
    extraPickupGoesByTheButton();
    burstsComeOutOfTheLadder();
    burstsAskForANewPress();
    tensionFollowsTheHits();
    mysticArteAsksForAHold();
    burstWindowFollowsTheHits();
    burstSignFollowsTheOffer();
    burstsRestInBetween();
    burstPullIsFast();
    blazeTurnsTheThrown();
    pressesAddJabs();
    critBonusOncePerCombo();
    startsOnDifferentCharacters();
    bothMayTakeTheSameCharacter();
    variantRowForEveryCharacter();
    ludgerSkinRowShowsHisSwords();
    inputsRowIsForGuestsWithBoth();
    arteNameStaysWhileTheArteRuns();
    talesArtesTakeTheFreePlaces();
    costumeRowFollowsTheCharacter();
    yuriStandsAfterLudger();
    twoGuestsStandAfterLudger();
    otherGuestsNeedARestart();
    yuriHasCostumesOfHisOwn();
    yuriHasSwordsOfHisOwn();
    versionCycles();
    controlRowCycles();
    levelCycles();
    versusEntryRows();
    bothReadyConfirms();
    backFromTopRowCancels();
    inputActsOncePerPressAndRepeats();
    selectIsHeldOrTapped();
    levelFillsTheRecord();
    gearSetsAreWorn();
    damageFollowsLevel();
    ludgerL1Cleared();
    yuriHitReactions();
    motionPlaysOut();
    skinRowFollowsTheCharacter();
    theWeaponSeenIsTheOneOnTheSelect();
    rulesRowsChangeAndContinue();
    backFromTopRowResumes();
    trainingSetupRows();
    std::printf("local vs tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
