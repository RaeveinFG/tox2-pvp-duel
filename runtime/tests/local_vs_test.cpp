// Self-checking tests for the Local VS character select logic (overlay/local_vs_model.h). No game, pad or ImGui.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/combo_scaling.h"
#include "core/versus_rules.h"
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

std::uint32_t framesPerPoint(bool empty, bool moving) {
    std::uint32_t frames = 0;
    for (std::uint32_t credit = 0; credit < tox2::kAcPointCredit; frames++)
        credit += tox2::acFrameCredit(empty, moving);
    return frames;
}

void acRecoveryFollowsTheSheet() {
    CHECK(framesPerPoint(false, false) == 48u);
    CHECK(framesPerPoint(false, true) == 216u);
    CHECK(framesPerPoint(true, false) == 72u);
    CHECK(framesPerPoint(true, true) == 240u);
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

void tpGainsFollowTheSheet() {
    constexpr std::uint32_t kPools[3] = {150u, 250u, 400u};
    constexpr std::uint32_t kHit[3] = {6u, 10u, 16u};
    constexpr std::uint32_t kBlock[3] = {3u, 5u, 8u};
    constexpr std::uint32_t kDodge[3] = {8u, 14u, 22u};
    for (std::size_t i = 0; i < 3u; i++) {
        CHECK(tox2::tpGain(kPools[i], false, tox2::kTpNormalHitPermille) == kHit[i]);
        CHECK(tox2::tpGain(kPools[i] * 6u / 5u, true, tox2::kTpNormalHitPermille) == kHit[i]);
        CHECK(tox2::tpGain(kPools[i], false, tox2::kTpNormalBlockPermille) == kBlock[i]);
        CHECK(tox2::tpGain(kPools[i], false, tox2::kTpPerfectDodgePermille) == kDodge[i]);
    }
    CHECK(tox2::isCaster(5u) && !tox2::isCaster(6u));  // Rowen, not Leia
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

void characterSkipsTheOtherPlayers() {
    LocalVsModel model;
    // P1 on Ludger (9) going right wraps to 1, which P2 has, so it lands on 2.
    model.apply(0, SelectAction::Right);
    CHECK(model.pick(0).character == 2);
    // P2 on 1 going left wraps to 9, now free.
    model.apply(1, SelectAction::Left);
    CHECK(model.pick(1).character == 9);
    // P2 on 9 going right wraps to 1, then skips 2 (P1's).
    model.apply(1, SelectAction::Right);
    CHECK(model.pick(1).character == 1);
    model.apply(1, SelectAction::Right);
    CHECK(model.pick(1).character == 3);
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

    // Without a save the three modes say how to get one, and nothing starts.
    tox2::VersusEntryMenu first_time(false);
    for (const tox2::VersusEntryRow mode :
         {tox2::VersusEntryRow::LocalVs, tox2::VersusEntryRow::Training, tox2::VersusEntryRow::Online}) {
        CHECK(first_time.row() == mode && !first_time.asksForSave());
        CHECK(!first_time.apply(SelectAction::Accept) && first_time.asksForSave());
        CHECK(!first_time.apply(SelectAction::Down) && first_time.row() == mode && first_time.asksForSave());
        CHECK(!first_time.apply(mode == tox2::VersusEntryRow::Training ? SelectAction::Accept : SelectAction::Back));
        CHECK(!first_time.asksForSave());
        CHECK(!first_time.apply(SelectAction::Down));
    }
    CHECK(first_time.apply(SelectAction::Accept) == tox2::VersusEntryChoice::Back && !first_time.asksForSave());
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
    // Without his files the row goes from Ludger straight back to the first character (Jude, whom P2 has, is skipped).
    model.apply(0, SelectAction::Right);
    CHECK(model.pick(0).character == 2 && !model.pick(0).yuri);
    model.apply(0, SelectAction::Left);
    CHECK(model.pick(0).character == tox2::kLudger && !model.pick(0).yuri);

    model.setYuriAvailable(true);
    // Ludger in another costume, then Yuri: Yuri starts from the default one, which his files stand in for.
    model.apply(0, SelectAction::Down);
    model.apply(0, SelectAction::Down);
    model.apply(0, SelectAction::Right);
    CHECK(model.costume(0)->item == 0x40000b0);
    model.apply(0, SelectAction::Back);
    model.apply(0, SelectAction::Right);
    CHECK(model.pick(0).yuri && model.pick(0).character == tox2::kLudger);
    CHECK(std::string(tox2::pickName(model.pick(0))) == "Yuri");
    CHECK(model.costume(0)->item == 0x4000054);
    // No costume row for him: Level leads to Version.
    model.apply(0, SelectAction::Down);
    model.apply(0, SelectAction::Down);
    CHECK(model.pick(0).row == SelectRow::Variant);
    model.apply(0, SelectAction::Back);
    // Both use Ludger's place in the party, so P2 gets neither.
    for (int i = 0; i < 12; ++i) {
        model.apply(1, SelectAction::Right);
        CHECK(model.pick(1).character != tox2::kLudger && !model.pick(1).yuri);
    }
    model.apply(0, SelectAction::Left);
    CHECK(model.pick(0).character == tox2::kLudger && !model.pick(0).yuri);
    CHECK(std::string(tox2::pickName(model.pick(0))) == "Ludger");
    model.apply(0, SelectAction::Right);
    model.setYuriAvailable(false);
    CHECK(!model.pick(0).yuri);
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
    CHECK(tox2::comboTpPermille(1) == 30u);
    CHECK(tox2::comboTpPermille(2) == 25u);
    CHECK(tox2::comboTpPermille(6) == 5u);
    CHECK(tox2::comboTpPermille(40) == 5u);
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

void damageRulesStack() {
    using tox2::DamagingHit;
    using tox2::versusDamage;
    CHECK(versusDamage(1000u, 25u, DamagingHit{.arte = true}) == 250u);
    CHECK(versusDamage(1000u, 25u, DamagingHit{.arte = false}) == 500u);
    CHECK(versusDamage(1000u, 100u, DamagingHit{.arte = false}) == 1000u);
    CHECK(versusDamage(1000u, 50u, DamagingHit{.attack = 0x3feu, .attacker_character = 7u}) == 432u);
    CHECK(versusDamage(1000u, 25u, DamagingHit{.from_behind = true}) == 150u);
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
    constexpr std::uint32_t kLying = 0x19u;
    CHECK(tox2::yuriPicksUp(tox2::yuriHit(0x4d6u), kLying) && tox2::yuriPicksUp(tox2::yuriHit(0x4dau), kLying));
    CHECK(!tox2::yuriPicksUp(tox2::yuriHit(0x4dau), 0x17u));  // on their feet: the game's own reaction
    CHECK(!tox2::yuriPicksUp(tox2::yuriHit(0x4d8u), kLying));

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

int main() {
    damageRulesStack();
    gaiusDoesLess();
    incinerationWaveDoesLess();
    player1StartsAcrossFromTheOpponent();
    comboScalingFollowsTheDraft();
    acRecoveryFollowsTheSheet();
    fullTpFollowsTheRules();
    tpGainsFollowTheSheet();
    swallowFuryLocksOutDemonicWrath();
    divineAscensionHasArmor();
    windBallKeepsItsFlight();
    hammerStunsToTheSideOnly();
    artesHitOncePerCombo();
    secondKnockdownIsHard();
    critBonusOncePerCombo();
    startsOnDifferentCharacters();
    characterSkipsTheOtherPlayers();
    variantRowForEveryCharacter();
    ludgerSkinRowShowsHisSwords();
    costumeRowFollowsTheCharacter();
    yuriStandsAfterLudger();
    yuriHasSwordsOfHisOwn();
    versionCycles();
    controlRowCycles();
    levelCycles();
    versusEntryRows();
    bothReadyConfirms();
    backFromTopRowCancels();
    inputActsOncePerPressAndRepeats();
    levelFillsTheRecord();
    gearSetsAreWorn();
    damageFollowsLevel();
    ludgerL1Cleared();
    yuriHitReactions();
    skinRowFollowsTheCharacter();
    theWeaponSeenIsTheOneOnTheSelect();
    rulesRowsChangeAndContinue();
    backFromTopRowResumes();
    trainingSetupRows();
    std::printf("local vs tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
