// Decision logic of the Local VS character select: what each player has picked, which row their cursor is on,
// and when both are ready. Pure, with no ImGui, pad or game state, so it can be tested on its own. The screen
// (local_vs_screen.h) draws it and the overlay applies the result to the game.

#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/guest_fighter.h"
#include "core/level_stats.h"
#include "core/versus_choices.h"
#include "input/select_input.h"

namespace tox2 {

// Character ids as the game's party list has them: 1 Jude .. 9 Ludger.
inline constexpr std::uint32_t kFirstCharacter = 1;
inline constexpr std::uint32_t kLastCharacter = 9;
inline constexpr std::uint32_t kLudger = 9;
// Versus is balanced for levels 50, 100 and 200 (RaeveinFG). 200 is left out until it has a level table.
inline constexpr std::array<std::uint32_t, 2> kLocalVsLevels = {50, 100};
// Ludger's weapons, in the order of their arte sets in his record.
enum class LudgerWeapon : std::uint8_t { DualSwords, Hammer, Guns };
inline constexpr std::size_t kLudgerWeaponCount = 3;
// Each player's version of their character. Balanced plays by the Versus rules (ailments halved, the Stun limits, no
// Confusion; Balanced Ludger also has 8 artes per weapon, none with L1). Chaos plays by the game's own ailment rules
// (Ludger keeps all 16 per weapon); the arte changes (use counts, guard break on fast Stun artes, no free AC) apply to
// both. Offline the two players pick freely; the ailment rules are Balanced only while both
// picked Balanced. Online both have to agree on one (not built yet).
enum class CharacterVersion : std::uint8_t { Balanced, Chaos };
inline constexpr std::size_t kCharacterVersionCount = 2;

const char* characterName(std::uint32_t character);
const char* characterVersionName(std::uint32_t character, CharacterVersion version);
// Two short lines that explain a version under its row.
std::array<const char*, 2> characterVersionDescription(std::uint32_t character, CharacterVersion version);

// The rows of one player's half, top to bottom. Skin shows when the character has weapons to take the look of (Ludger's
// are his dual swords), Costume when they have more than one; Variant is the character's version (Balanced or Chaos).
enum class SelectRow : std::uint8_t { Character, Level, Skin, Costume, Variant, Inputs, Control, Ready };

// The control modes a player can start the duel in, in the order the row and the game's own Select step through them.
// The values are the game's (0 Auto, 1 Semi-Auto, 2 Manual), so the mode goes into the game unchanged.
enum class ControlMode : std::uint8_t { Auto, SemiAuto, Manual };
inline constexpr std::size_t kControlModeCount = 3;
const char* controlModeName(ControlMode mode);

// How a fighter with controls of their own is played (RaeveinFG, 2026-12-26). Command: the D-pad moves, and every arte
// has a motion. Tales: the inputs of everybody else, and as many artes as there are buttons for.
enum class InputStyle : std::uint8_t { Command, Tales };
inline constexpr std::size_t kInputStyleCount = 2;
const char* inputStyleName(InputStyle inputs);

// One of a character's weapons: its item number (the low bits of the item id 0x01xxxxxx) and its name.
struct WeaponOption {
    std::uint32_t number = 0;
    std::string name;
};

// The weapons on each list, and the one a character starts the game with. Only their looks are picked (RaeveinFG,
// 2026-12-23): what a fighter fights with is in the gear sets (kLocalVsGearFile), or the starting weapon where they
// have none. The overlay fills it from the game's own list when the screen opens (core/game_items.h).
struct WeaponChoices {
    std::vector<WeaponOption> options;
    std::size_t default_index = 0;
};
// The weapon lists: one per character id (Ludger's is his dual swords), then Ludger's hammers and his guns.
inline constexpr std::uint32_t kLudgerHammerList = kLastCharacter + 1;
inline constexpr std::uint32_t kLudgerGunsList = kLastCharacter + 2;
using WeaponCatalog = std::array<WeaponChoices, kLudgerGunsList + 1>;

// One costume a character can wear: looks only. `item` is the full item id; `hair` is the hair that comes with it, 0
// when the character keeps their own; `dlc` is the DLC pack that holds the models, 0 for the base game. With
// `empty_hair` the hair slot is emptied: the outfit has its hair already, and the game would put another one on top.
struct CostumeOption {
    std::uint32_t item = 0;
    std::uint32_t hair = 0;
    std::uint32_t dlc = 0;
    std::string name;
    bool empty_hair = false;
};
// The costumes per character id; the first one is what the character starts on. The guests' costumes are at ids that no
// character has, see guestCostumeList(): nothing there when a guest has the one look only.
using CostumeCatalog = std::array<std::vector<CostumeOption>, kLastCharacter + kMostGuests>;
inline constexpr std::uint32_t kYuriCostumeList = 0;
static_assert(kYuriCostumeList < kFirstCharacter);
constexpr std::uint32_t guestCostumeList(std::size_t guest) {
    return guest == 0 ? kYuriCostumeList : kLastCharacter + static_cast<std::uint32_t>(guest);
}

struct PlayerPick {
    std::uint32_t character = kFirstCharacter;
    // Yuri or another guest of this run, who fight in Ludger's place: `character` is kLudger, with the guest's model
    // and animations (core/guest_fighter.h).
    bool yuri = false;
    std::size_t guest = 0;  // which one of loadedGuests(); 0 without `yuri`
    // A guest who is not in this run of the program, 1 + an index into setOtherGuests(), else 0. `character` is kLudger
    // then too. Nobody can fight as one: Ready asks for a restart instead.
    std::size_t other_guest = 0;
    std::size_t level_index = 0;  // into kLocalVsLevels
    CharacterVersion version = CharacterVersion::Balanced;
    // 0: the weapon's own look, else 1 + an index into the character's WeaponChoices::options. A guest: which of their
    // swords.
    std::size_t skin_index = 0;
    std::size_t costume_index = 0;  // into the fighter's costumes (costumeList())
    // Semi-Auto is what a new game starts on. Picked here, the mode is part of the match's start, the same for both
    // sides of an online match; the Select double tap can still change it during the duel.
    ControlMode control = ControlMode::SemiAuto;
    InputStyle inputs = InputStyle::Command;  // counts only for a fighter that has the choice
    SelectRow row = SelectRow::Character;
    bool ready = false;

    std::uint32_t level() const { return kLocalVsLevels[level_index]; }
    bool operator==(const PlayerPick&) const = default;
};

// A fighter's artes: a set per weapon for Ludger, the plain and the L1 artes for everyone else. Each set holds the arte
// button's four directions (neutral, up, side, down), then the right stick's four shortcuts; 0 is an empty place.
inline constexpr std::size_t kArteSlots = 8;
inline constexpr std::size_t kStickPlace = 4;  // in a set, the first of the right stick
using ArteSets = std::array<std::array<std::uint16_t, kArteSlots>, 3>;

// For a fighter whose artes come out with their own motion and button only (see core/arte_commands.h): the player picks
// the shortcuts of the right stick, and `artes` that are on none of them go onto the places of the arte button, in
// their order, so that their motions have something to start. The place of the launch stays empty. Gives back those
// that are left over then, which lie on the extra places.
std::vector<std::uint16_t> fillHiddenPlaces(std::span<const std::uint16_t> artes, ArteSets& sets);

// For a loadout from before a guest's list of artes changed: every place that holds something else than one of `artes`
// gets the first of them that lies nowhere yet, or is empty when all have a place. Empty places stay empty.
void replaceGoneArtes(std::span<const std::uint16_t> artes, ArteSets& sets);

// The same fighter with everybody's inputs: the arte button, the right stick, and L1 with the right stick. L1 and the
// arte button is the start of their chase, so those places stay empty.
void clearTakenPlaces(ArteSets& sets);
// Puts `artes` that are on no button yet onto the empty places, in their order: what the fighter starts with.
// `l1_taken`: the places of L1 and the arte button are none.
void fillFreePlaces(std::span<const std::uint16_t> artes, ArteSets& sets, bool l1_taken);
// The row of the artes page that Up (-1) or Down (1) leads to; row 0 is the tabs. `without_first`: the four rows of the
// arte button are not there.
int nextArteRow(int row, int step, bool without_first);

// The list of the catalog that the picked fighter's costumes are on.
std::uint32_t costumeList(const PlayerPick& pick);

// The name of the picked fighter; Yuri's for a guest, as online picks can have no other.
const char* pickName(const PlayerPick& pick);

// A guest the program could have had instead of its own (GuestFighter in core/guest_fighter.h).
struct OtherGuest {
    std::string id;
    std::string name;
};

// How long both players stay ready before the picks go through; either can still back out meanwhile.
inline constexpr std::chrono::milliseconds kLocalVsStartDelay{3000};

class LocalVsModel {
public:
    using Clock = std::chrono::steady_clock;

    // P1 starts on Ludger and P2 on Jude.
    LocalVsModel();

    // Sets the weapons whose looks there are to choose from.
    void setWeapons(WeaponCatalog catalog);
    // The weapon a character starts the game with, by list (a character id, kLudgerHammerList or kLudgerGunsList), or
    // nothing when that list is empty.
    const WeaponOption* startingWeapon(std::uint32_t list) const;
    // The weapon whose looks `player` picked for their weapon (Ludger: for his swords), or nothing for its own look.
    // Yuri: the sword in his hand, or nothing when there is no list of them.
    const WeaponOption* skin(int player) const;
    // The item number of the weapon `player`'s fighter is seen with: the picked skin, else the weapon of the gear set
    // for the level, else the starting weapon. Nothing for Yuri, and when the character has no list.
    std::optional<std::uint32_t> seenWeapon(int player) const;

    // Sets the costumes to choose from and puts both players on their character's first one.
    void setCostumes(CostumeCatalog catalog);
    // The DLC packs that costumes are from, each once.
    std::vector<std::uint32_t> costumePacks() const;
    // The costume `player` has picked, or nothing (no costume known for the character).
    const CostumeOption* costume(int player) const;

    // Whether the guests of this run are on the character row, after Ludger: Yuri, unless setGuestNames() says others.
    void setYuriAvailable(bool available);
    // Their names, in the order of loadedGuests(). Leave out who cannot be picked, from the end of the list.
    void setGuestNames(std::vector<std::string> names);
    // The swords on a guest's skin row; they start with the first one. `number` is the one of its model
    // (yuriSwordModel()), not of an item.
    void setYuriSwords(std::vector<WeaponOption> swords, std::size_t guest = 0);

    // Whether a guest has both versions of InputStyle, and so the row for it.
    void setInputChoice(bool has_choice, std::size_t guest);

    // The guests after them on the character row, each at the price of a restart. Leave them out online.
    void setOtherGuests(std::vector<OtherGuest> guests);
    // The one `player` has on the character row, else nothing.
    const OtherGuest* otherGuest(int player) const;
    // The one a player pressed Ready on; nothing until then, and again after forgetRestart().
    const OtherGuest* restartFor() const { return restart_for_; }
    void forgetRestart() { restart_for_ = nullptr; }
    // The name of the fighter `player` picks.
    std::string name(int player) const;

    // Applies one action of `player` (0 or 1). Ignored once the select has started or is cancelled.
    void apply(int player, SelectAction action);

    // Online, the other player picks on their own PC. This takes over their pick as it arrived; false when this PC's
    // lists do not have it.
    bool setPick(int player, const PlayerPick& pick);
    // Takes over both picks exactly as they are.
    bool setPicks(const std::array<PlayerPick, 2>& picks);

    const PlayerPick& pick(int player) const { return picks_[player == 0 ? 0 : 1]; }
    // Whether `player`'s half has that row.
    bool shows(int player, SelectRow row) const { return rowShown(pick(player), row); }
    // Both players are ready: the countdown runs.
    bool bothReady() const { return picks_[0].ready && picks_[1].ready; }
    // Advances the countdown to `now`: it starts when both are ready and resets when either backs out. Online, only
    // the host's countdown starts anything; the guest's is there to be seen.
    void tick(Clock::time_point now, bool may_start = true);
    // Both stayed ready for kLocalVsStartDelay: the picks are final.
    bool started() const { return started_; }
    // Whole seconds left on the countdown, rounded up (3, 2, 1); 0 when it is not running.
    int secondsLeft(Clock::time_point now) const;
    // Takes both players' Ready back, for when the picks could not be applied.
    void unready();
    // A player backed out of the screen from the top row before being ready.
    bool cancelled() const { return cancelled_; }
    // Back on the screen after leaving it (the rules page in between): the picks are kept.
    void resume() { cancelled_ = false; }

private:
    bool onLists(const PlayerPick& pick) const;
    bool rowShown(const PlayerPick& pick, SelectRow row) const;
    void moveRow(PlayerPick& pick, int step);
    void change(int player, int step);
    // How many guests of this run are on the character row.
    std::size_t guestsOnRow() const { return yuri_available_ ? guest_names_.size() : 0; }
    void dropMissingGuests();

    std::array<PlayerPick, 2> picks_{};
    WeaponCatalog weapons_{};
    bool yuri_available_ = false;
    std::array<std::vector<WeaponOption>, kMostGuests> yuri_swords_;
    std::vector<std::string> guest_names_{"Yuri"};
    std::array<bool, kMostGuests> input_choice_{};
    std::vector<OtherGuest> other_guests_;
    const OtherGuest* restart_for_ = nullptr;
    CostumeCatalog costumes_{};
    bool cancelled_ = false;
    bool started_ = false;
    std::optional<Clock::time_point> both_ready_since_;
};

// The match rules both players agree on before the character select. The values are the trainer's own match
// settings (core/threads.h); the overlay reads them in when the page opens and writes them back on Continue.
struct LocalVsRuleValues {
    std::uint32_t rounds_to_win = 3;  // 2 best of 3, 3 best of 5
    bool even_stats = false;
    std::uint32_t hp_percent = 100;                              // of each fighter's own full HP
    std::uint32_t damage_percent = kVersusDefaultDamagePercent;  // kDamageAuto: by level
    bool infinite_tp = false;
    bool ac_limit = true;  // Balance; false is Chaos

    bool operator==(const LocalVsRuleValues&) const = default;
};

enum class RulesRow : std::uint8_t { Rounds, EvenStats, Hp, Damage, Tp, Ac, Continue };
inline constexpr std::size_t kRulesRowCount = 7;
enum class RulesChoice : std::uint8_t { Continue, Back };

class LocalVsRules {
public:
    explicit LocalVsRules(LocalVsRuleValues values = {}) : values_(values) {}
    // Up/Down move between the rows, Left/Right change the value, Accept goes to the next row (on Continue it
    // continues), Back leaves Local VS.
    std::optional<RulesChoice> apply(SelectAction action);
    RulesRow row() const { return row_; }
    const LocalVsRuleValues& values() const { return values_; }

    static const char* label(RulesRow row);
    // The row's value as shown, empty for Continue.
    std::string valueText(RulesRow row) const;
    // One short line under the selected row.
    static const char* note(RulesRow row);
    // Left/Right on `row` (wrapping); nothing on Continue.
    void change(RulesRow row, int step);

private:
    LocalVsRuleValues values_;
    RulesRow row_ = RulesRow::Rounds;
};

// What one pad holds this frame, already reduced to the select's six inputs (d-pad or left stick, Cross, Circle).
// The Versus menu that replaces the title's Download Shop: Local VS, Training, Online and Back.
enum class VersusEntryRow : std::uint8_t { LocalVs, Training, Online, Back };
inline constexpr std::size_t kVersusEntryRowCount = 4;
enum class VersusEntryChoice : std::uint8_t { LocalVs, Training, Online, Back };

class VersusEntryMenu {
public:
    // Up/Down move between the rows, Accept picks one, Back leaves.
    std::optional<VersusEntryChoice> apply(SelectAction action);
    VersusEntryRow row() const { return row_; }

private:
    VersusEntryRow row_ = VersusEntryRow::LocalVs;
};

// What the training opponent does: stands still, holds guard, or is played by the game's own battle AI.
enum class TrainingBehaviour : std::uint8_t { Stand, Cpu, RunAway, Human };
inline constexpr std::size_t kTrainingBehaviourCount = 4;
std::string_view trainingBehaviourName(TrainingBehaviour behaviour);

// Who gets HP back during training: the opponent only (it never goes down), both players, or nobody (a KO is a KO
// and the round revive stands the fighter up). Refills happen below half HP.
enum class TrainingRecover : std::uint8_t { Dummy, Both, Off, Player1 };
inline constexpr std::size_t kTrainingRecoverCount = 4;
std::string_view trainingRecoverName(TrainingRecover recover);

// The training setup page, shown in place of the rules: the opponent's behaviour and HP recovery, then Continue to
// the character select, where player 1 picks both fighters. The Versus rules (damage, TP, ...) are changed during
// the duel in the F2 window. Up/Down move, Left/Right change, Accept moves down a row until Continue, Back leaves.
enum class TrainingRow : std::uint8_t { Behaviour, Recover, Continue };
inline constexpr std::size_t kTrainingRowCount = 3;

struct TrainingValues {
    TrainingBehaviour behaviour = TrainingBehaviour::Stand;
    TrainingRecover recover = TrainingRecover::Dummy;
};

class TrainingSetup {
public:
    explicit TrainingSetup(TrainingValues values = {}) : behaviour_(values.behaviour), recover_(values.recover) {}
    std::optional<RulesChoice> apply(SelectAction action);
    TrainingRow row() const { return row_; }
    TrainingBehaviour behaviour() const { return behaviour_; }
    TrainingValues values() const { return {behaviour_, recover_}; }

    static const char* label(TrainingRow row);
    // The row's value as shown, empty for Continue.
    std::string valueText(TrainingRow row) const;
    // The note line under the rows for the selected row.
    std::string_view note() const;

private:
    TrainingBehaviour behaviour_;
    TrainingRecover recover_;
    TrainingRow row_ = TrainingRow::Behaviour;
};

// Words to write into a character's record: (offset, value).
using RecordFields = std::vector<std::pair<std::uint32_t, std::uint32_t>>;

// Puts a character on `level` with the values the game gives there (core/level_stats.h), without the boosts from herbs:
// Versus fighters start equal. HP and TP are full.
RecordFields levelFields(const LevelStats& stats, std::uint32_t level);

// Raven's gear for a character at a level (signed off on 2026-12-21): one weapon, body and head piece, no accessory.
// Chaos has the same weapon with stronger armor and an accessory, whatever the level. Nullopt when there is no set for
// the level.
std::optional<RecordFields> gearFields(std::uint32_t character, std::uint32_t level, CharacterVersion version);

// A character's weapon in the record: the item id 0x01000000 | item number at +0xf0. The game works out the
// weapon's values from it every frame, so writing it equips the weapon.
inline constexpr std::uint32_t kWeaponSlotOffset = 0xf0;
inline constexpr std::uint32_t kWeaponItemBase = 0x01000000;
// The other three pieces of gear, as full item ids like the weapon.
inline constexpr std::uint32_t kBodySlotOffset = 0xf4;
inline constexpr std::uint32_t kHeadSlotOffset = 0xf8;
inline constexpr std::uint32_t kAccessorySlotOffset = 0xfc;  // 0 for none
inline constexpr std::uint32_t kArmorItemBase = 0x02000000;
inline constexpr std::uint32_t kAccessoryItemBase = 0x03000000;
// The worn costume and hair in the record, as full item ids. The game loads the models for the ids it finds here when
// a battle starts.
inline constexpr std::uint32_t kCostumeSlotOffset = 0x47e0;
inline constexpr std::uint32_t kHairSlotOffset = 0x47e4;
// Ludger: each weapon's arte set (ludgerArteSet) starts with that weapon's item id, and +0x6f9c holds a second copy of
// the dual swords in hand. Item numbers of his first ones from the game's weapon list (DSWORD_000, HAMMER_000,
// GUN_000); kLudgerStartSwords also stands in for a weapon list that cannot be read.
inline constexpr std::uint32_t kLudgerSwordsCopy = 0x6f9c;
inline constexpr std::uint32_t kLudgerStartSwords = 0x89;
inline constexpr std::uint32_t kLudgerStartHammer = 0x8c;
inline constexpr std::uint32_t kLudgerStartGuns = 0x88;

// Ludger's arte sets in his character record: one stored set per weapon, kLudgerArteSetStride apart, each a header
// word then the slot words: 4 for the arte button's directions, 4 for the same with L1 held, then 8 right stick
// shortcut types and 8 shortcut arte ids (4 plain, then 4 with L1 held). The active set, what the weapon in hand
// uses, has the same layout at kActiveArteSet. Found with snapshots; the L1 halves of the shortcuts are inferred.

inline constexpr std::uint32_t kLudgerArteSetFirst = 0x4960;
inline constexpr std::uint32_t kLudgerArteSetStride = 0x68;
inline constexpr std::uint32_t kActiveArteSet = 0x4614;
inline constexpr std::uint32_t kArteSetL1Offset = 0x14;               // arte button with L1: 4 words
inline constexpr std::uint32_t kArteSetL1ShortcutTypesOffset = 0x34;  // right stick with L1: 4 type words
inline constexpr std::uint32_t kArteSetL1ShortcutIdsOffset = 0x54;    // right stick with L1: 4 arte id words
inline constexpr std::uint32_t kArteSetL1Words = 12;                  // the three groups of 4

std::uint32_t ludgerArteSet(LudgerWeapon weapon);

// The record words that empty everything Ludger uses with L1 held, for Balanced Ludger: in each weapon's set and the
// active set.
RecordFields ludgerL1ClearFields();

}  // namespace tox2
