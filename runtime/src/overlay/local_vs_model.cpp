#include "overlay/local_vs_model.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <string>
#include <utility>

#include "core/arte_commands.h"

namespace tox2 {

std::vector<std::uint16_t> fillHiddenPlaces(std::span<const std::uint16_t> artes, ArteSets& sets) {
    const auto on_stick = [&sets](std::uint16_t arte) {
        return std::ranges::any_of(sets, [arte](const auto& set) {
            return std::find(set.begin() + kStickPlace, set.end(), arte) != set.end();
        });
    };
    std::vector<std::uint16_t> left;
    std::ranges::copy_if(artes, std::back_inserter(left), [&](std::uint16_t arte) { return !on_stick(arte); });
    auto next = left.begin();
    for (std::size_t place = 0; place < kGamePlaces; ++place) {
        if (place % kArteSlots >= kStickPlace) continue;
        const bool takes_one = place != kLaunchPlace && next != left.end();
        sets[place / kArteSlots][place % kArteSlots] = takes_one ? *next++ : std::uint16_t{0};
    }
    left.erase(left.begin(), next);
    return left;
}

void replaceGoneArtes(std::span<const std::uint16_t> artes, ArteSets& sets) {
    const auto has_a_place = [&sets](std::uint16_t arte) {
        return std::ranges::any_of(sets, [arte](const auto& set) { return std::ranges::find(set, arte) != set.end(); });
    };
    for (auto& set : sets) {
        for (std::uint16_t& place : set) {
            if (place == 0 || std::ranges::find(artes, place) != artes.end()) continue;
            const auto free = std::ranges::find_if_not(artes, has_a_place);
            place = free != artes.end() ? *free : std::uint16_t{0};
        }
    }
}

void clearTakenPlaces(ArteSets& sets) { std::fill_n(sets[1].begin(), kStickPlace, std::uint16_t{0}); }

void fillFreePlaces(std::span<const std::uint16_t> artes, ArteSets& sets, bool l1_taken) {
    if (l1_taken) clearTakenPlaces(sets);
    const auto on_a_button = [&sets](std::uint16_t arte) {
        return std::ranges::any_of(sets, [arte](const auto& set) { return std::ranges::contains(set, arte); });
    };
    auto next = artes.begin();
    for (std::size_t place = 0; place < 2 * kArteSlots; ++place) {
        std::uint16_t& slot = sets[place / kArteSlots][place % kArteSlots];
        const bool taken = l1_taken && place >= kArteSlots && place < kArteSlots + kStickPlace;
        if (slot != 0 || taken) continue;
        next = std::find_if_not(next, artes.end(), on_a_button);
        if (next == artes.end()) return;
        slot = *next;
    }
}

int nextArteRow(int row, int step, bool without_first) {
    constexpr int kLast = static_cast<int>(kArteSlots), kMissing = static_cast<int>(kStickPlace);
    const int next = std::clamp(row + step, 0, kLast);
    if (!without_first || next == 0 || next > kMissing) return next;
    return step > 0 ? kMissing + 1 : 0;
}

const char* characterName(std::uint32_t character) {
    static constexpr std::array<const char*, 10> kNames = {"?",     "Jude", "Milla", "Alvin", "Elize",
                                                           "Rowen", "Leia", "Gaius", "Muzet", "Ludger"};
    return character < kNames.size() ? kNames[character] : "?";
}

const char* controlModeName(ControlMode mode) {
    switch (mode) {
        case ControlMode::Auto: return "Auto";
        case ControlMode::SemiAuto: return "Semi-Auto";
        case ControlMode::Manual: return "Manual";
    }
    return "";
}

const char* inputStyleName(InputStyle inputs) { return inputs == InputStyle::Tales ? "Tales" : "Command"; }

const char* characterVersionName(std::uint32_t character, CharacterVersion version) {
    const bool ludger = character == kLudger;
    switch (version) {
        case CharacterVersion::Balanced: return ludger ? "Balanced Ludger" : "Balanced";
        case CharacterVersion::Chaos: return ludger ? "Chaos Ludger" : "Chaos";
    }
    return "?";
}

std::array<const char*, 2> characterVersionDescription(std::uint32_t character, CharacterVersion version) {
    if (character == kLudger) {
        switch (version) {
            case CharacterVersion::Balanced: return {"Versus rules. 24 artes: 3 weapons x 8,", "none with L1."};
            case CharacterVersion::Chaos:
                return {"Game's ailment rules. 48 artes, L1 too;", "artes still follow the Balanced rules."};
        }
    }
    switch (version) {
        case CharacterVersion::Balanced:
            return {"Versus rules: ailments last half as long,", "Stun limits, no Confusion."};
        case CharacterVersion::Chaos:
            return {"The game's own ailment rules (full length);", "artes still follow the Balanced rules."};
    }
    return {"", ""};
}

std::uint32_t costumeList(const PlayerPick& pick) { return pick.yuri ? guestCostumeList(pick.guest) : pick.character; }

const char* pickName(const PlayerPick& pick) { return pick.yuri ? "Yuri" : characterName(pick.character); }

LocalVsModel::LocalVsModel() {
    picks_[0].character = kLudger;
    picks_[1].character = kFirstCharacter;
}

void LocalVsModel::setWeapons(WeaponCatalog catalog) {
    weapons_ = std::move(catalog);
    for (PlayerPick& pick : picks_) pick.skin_index = 0;
}

const WeaponOption* LocalVsModel::startingWeapon(std::uint32_t list) const {
    const WeaponChoices& choices = weapons_[list];
    if (choices.options.empty()) return nullptr;
    return &choices.options[choices.default_index < choices.options.size() ? choices.default_index : 0];
}

void LocalVsModel::setCostumes(CostumeCatalog catalog) {
    costumes_ = std::move(catalog);
    for (PlayerPick& pick : picks_) pick.costume_index = 0;
}

std::vector<std::uint32_t> LocalVsModel::costumePacks() const {
    std::vector<std::uint32_t> packs;
    for (const std::vector<CostumeOption>& options : costumes_) {
        for (const CostumeOption& option : options) {
            if (option.dlc != 0u && std::ranges::find(packs, option.dlc) == packs.end()) packs.push_back(option.dlc);
        }
    }
    return packs;
}

void LocalVsModel::setYuriAvailable(bool available) {
    yuri_available_ = available;
    dropMissingGuests();
}

void LocalVsModel::setGuestNames(std::vector<std::string> names) {
    guest_names_ = std::move(names);
    if (guest_names_.size() > kMostGuests) guest_names_.resize(kMostGuests);
    dropMissingGuests();
}

void LocalVsModel::dropMissingGuests() {
    for (PlayerPick& pick : picks_) {
        if (!pick.yuri || pick.guest < guestsOnRow()) continue;
        // Ludger takes their place, whose lists are others.
        pick.yuri = false;
        pick.guest = 0;
        pick.skin_index = 0;
        pick.costume_index = 0;
    }
}

void LocalVsModel::setInputChoice(bool has_choice, std::size_t guest) {
    if (guest < input_choice_.size()) input_choice_[guest] = has_choice;
}

void LocalVsModel::setYuriSwords(std::vector<WeaponOption> swords, std::size_t guest) {
    if (guest >= yuri_swords_.size()) return;
    yuri_swords_[guest] = std::move(swords);
    for (PlayerPick& pick : picks_) {
        if (pick.yuri && pick.guest == guest) pick.skin_index = 0;
    }
}

void LocalVsModel::setOtherGuests(std::vector<OtherGuest> guests) {
    other_guests_ = std::move(guests);
    restart_for_ = nullptr;
    for (PlayerPick& pick : picks_) pick.other_guest = 0;
}

const OtherGuest* LocalVsModel::otherGuest(int player) const {
    const std::size_t place = pick(player).other_guest;
    return place == 0 || place > other_guests_.size() ? nullptr : &other_guests_[place - 1];
}

std::string LocalVsModel::name(int player) const {
    if (const OtherGuest* other = otherGuest(player)) return other->name;
    const PlayerPick& p = pick(player);
    return p.yuri && p.guest < guest_names_.size() ? guest_names_[p.guest] : pickName(p);
}

const CostumeOption* LocalVsModel::costume(int player) const {
    const PlayerPick& p = pick(player);
    if (p.other_guest != 0) return nullptr;
    const std::vector<CostumeOption>& options = costumes_[costumeList(p)];
    return p.costume_index < options.size() ? &options[p.costume_index] : nullptr;
}

const WeaponOption* LocalVsModel::skin(int player) const {
    const PlayerPick& p = pick(player);
    if (p.other_guest != 0) return nullptr;
    if (p.yuri) {
        const std::vector<WeaponOption>& swords = yuri_swords_[p.guest];
        return p.skin_index < swords.size() ? &swords[p.skin_index] : nullptr;
    }
    const std::vector<WeaponOption>& options = weapons_[p.character].options;
    return p.skin_index == 0 || p.skin_index > options.size() ? nullptr : &options[p.skin_index - 1];
}

std::optional<std::uint32_t> LocalVsModel::seenWeapon(int player) const {
    const PlayerPick& p = pick(player);
    if (p.yuri || p.other_guest != 0) return std::nullopt;
    if (const WeaponOption* picked = skin(player)) return picked->number;
    if (const std::optional<RecordFields> gear = gearFields(p.character, p.level(), p.version)) {
        const auto weapon =
                std::ranges::find(*gear, kWeaponSlotOffset, &std::pair<std::uint32_t, std::uint32_t>::first);
        if (weapon != gear->end()) return weapon->second - kWeaponItemBase;
    }
    const WeaponOption* starting = startingWeapon(p.character);
    return starting != nullptr ? std::optional(starting->number) : std::nullopt;
}

bool LocalVsModel::rowShown(const PlayerPick& pick, SelectRow row) const {
    if (pick.other_guest != 0) return row == SelectRow::Character || row == SelectRow::Ready;
    // The guests have swords of their own.
    if (pick.yuri && row == SelectRow::Skin) return yuri_swords_[pick.guest].size() > 1;
    if (row == SelectRow::Skin) return weapons_[pick.character].options.size() > 1;
    if (row == SelectRow::Costume) return costumes_[costumeList(pick)].size() > 1;
    if (row == SelectRow::Inputs) return pick.yuri && input_choice_[pick.guest];
    return true;
}

void LocalVsModel::moveRow(PlayerPick& pick, int step) {
    int row = static_cast<int>(pick.row);
    constexpr int kLast = static_cast<int>(SelectRow::Ready);
    do {
        row += step;
        if (row < 0 || row > kLast) return;  // the cursor stops at the ends
    } while (!rowShown(pick, static_cast<SelectRow>(row)));
    pick.row = static_cast<SelectRow>(row);
}

void LocalVsModel::change(int player, int step) {
    PlayerPick& pick = picks_[player];
    switch (pick.row) {
        case SelectRow::Character: {
            // The guests stand after Ludger, and after them those who are not in this run.
            constexpr auto kCharacters = static_cast<int>(kLastCharacter - kFirstCharacter + 1);
            const int others = kCharacters + static_cast<int>(guestsOnRow());
            const int count = others + static_cast<int>(other_guests_.size());
            int index = pick.yuri ? kCharacters + static_cast<int>(pick.guest)
                                  : static_cast<int>(pick.character - kFirstCharacter);
            if (pick.other_guest != 0) index = others + static_cast<int>(pick.other_guest) - 1;
            index = (index + step + count) % count;
            pick.character = index >= kCharacters ? kLudger : static_cast<std::uint32_t>(index) + kFirstCharacter;
            pick.yuri = index >= kCharacters && index < others;
            pick.guest = pick.yuri ? static_cast<std::size_t>(index - kCharacters) : 0;
            pick.other_guest = index < others ? 0 : static_cast<std::size_t>(index - others) + 1;
            pick.costume_index = 0;
            pick.skin_index = 0;
            break;
        }
        case SelectRow::Level: {
            const auto count = static_cast<int>(kLocalVsLevels.size());
            pick.level_index = static_cast<std::size_t>((static_cast<int>(pick.level_index) + step + count) % count);
            break;
        }
        case SelectRow::Variant: {
            const auto count = static_cast<int>(kCharacterVersionCount);
            pick.version = static_cast<CharacterVersion>((static_cast<int>(pick.version) + step + count) % count);
            break;
        }
        case SelectRow::Control: {
            // Right goes Semi-Auto -> Manual -> Auto, the way the game's Select does.
            const auto count = static_cast<int>(kControlModeCount);
            pick.control = static_cast<ControlMode>((static_cast<int>(pick.control) + step + count) % count);
            break;
        }
        case SelectRow::Inputs: {
            const auto count = static_cast<int>(kInputStyleCount);
            pick.inputs = static_cast<InputStyle>((static_cast<int>(pick.inputs) + step + count) % count);
            break;
        }
        case SelectRow::Skin: {
            const auto count = static_cast<int>(pick.yuri ? yuri_swords_[pick.guest].size()
                                                          : weapons_[pick.character].options.size() + 1);
            if (count == 0) break;
            pick.skin_index = static_cast<std::size_t>((static_cast<int>(pick.skin_index) + step + count) % count);
            break;
        }
        case SelectRow::Costume: {
            const auto count = static_cast<int>(costumes_[costumeList(pick)].size());
            if (count == 0) break;
            pick.costume_index =
                    static_cast<std::size_t>((static_cast<int>(pick.costume_index) + step + count) % count);
            break;
        }
        case SelectRow::Ready: break;
    }
}

bool LocalVsModel::onLists(const PlayerPick& pick) const {
    if (pick.character < kFirstCharacter || pick.character > kLastCharacter) return false;
    if (pick.level_index >= kLocalVsLevels.size()) return false;
    if (pick.yuri ? pick.guest >= guestsOnRow() || pick.character != kLudger : pick.guest != 0) return false;
    if (pick.other_guest != 0) return false;  // nobody fights as one
    // Index 0 also stands for "nothing to pick from".
    const auto listed = [](std::size_t index, std::size_t count) { return index == 0 || index < count; };
    const std::size_t skins = pick.yuri ? yuri_swords_[pick.guest].size() : weapons_[pick.character].options.size() + 1;
    return listed(pick.skin_index, skins) && listed(pick.costume_index, costumes_[costumeList(pick)].size());
}

bool LocalVsModel::setPick(int player, const PlayerPick& pick) {
    if (!onLists(pick)) return false;
    picks_[player == 0 ? 0 : 1] = pick;
    return true;
}

bool LocalVsModel::setPicks(const std::array<PlayerPick, 2>& picks) {
    if (!onLists(picks[0]) || !onLists(picks[1])) return false;
    picks_ = picks;
    return true;
}

void LocalVsModel::apply(int player, SelectAction action) {
    if (started_ || cancelled_) return;
    player = player == 0 ? 0 : 1;
    PlayerPick& pick = picks_[player];
    if (pick.ready) {
        // A ready player can only take it back.
        if (action == SelectAction::Back) pick.ready = false;
        return;
    }
    switch (action) {
        case SelectAction::Up: moveRow(pick, -1); break;
        case SelectAction::Down: moveRow(pick, 1); break;
        case SelectAction::Left: change(player, -1); break;
        case SelectAction::Right: change(player, 1); break;
        case SelectAction::Accept:
            if (pick.row == SelectRow::Ready && pick.other_guest != 0) {
                restart_for_ = otherGuest(player);
            } else if (pick.row == SelectRow::Ready) {
                pick.ready = true;
            } else {
                moveRow(pick, 1);
            }
            break;
        case SelectAction::Back:
            if (pick.row == SelectRow::Character) {
                cancelled_ = true;
            } else {
                pick.row = SelectRow::Character;
            }
            break;
    }
    // A row that a character change hid (the skin, the costume) sends a cursor still on it down to Ready.
    if (!rowShown(pick, pick.row)) pick.row = SelectRow::Ready;
}

void LocalVsModel::tick(Clock::time_point now, bool may_start) {
    if (started_) return;
    if (!bothReady()) {
        both_ready_since_.reset();
        return;
    }
    if (!both_ready_since_) both_ready_since_ = now;
    if (may_start && now - *both_ready_since_ >= kLocalVsStartDelay) started_ = true;
}

int LocalVsModel::secondsLeft(Clock::time_point now) const {
    if (started_ || !both_ready_since_ || !bothReady()) return 0;
    const auto left = kLocalVsStartDelay - (now - *both_ready_since_);
    if (left <= Clock::duration::zero()) return 0;
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(left).count();
    return static_cast<int>((ms + 999) / 1000);
}

void LocalVsModel::unready() {
    picks_[0].ready = picks_[1].ready = false;
    started_ = false;
    both_ready_since_.reset();
}

RecordFields levelFields(const LevelStats& stats, std::uint32_t level) {
    RecordFields fields = {{0x0c, level},     {0x10, stats.hp}, {0x14, stats.tp},
                           {0x20, stats.exp}, {0x24, stats.hp}, {0x28, stats.tp}};
    const std::array<std::uint32_t, 6> six = {stats.str, stats.intel, stats.vit, stats.dex, stats.agi, stats.psy};
    // The boosts from herbs: HP, TP and the six stats.
    for (const std::uint32_t boost : {0xa8u, 0xacu, 0xb4u, 0xb8u, 0xbcu, 0xc0u, 0xc4u, 0xc8u})
        fields.emplace_back(boost, 0u);
    // What the game works out of all that, and does again only when a level or a piece of gear changes.
    fields.emplace_back(0x6ef4, stats.hp);
    fields.emplace_back(0x6ef8, stats.tp);
    for (std::uint32_t i = 0; i < six.size(); ++i) {
        fields.emplace_back(0x34 + i * 4, six[i]);
        fields.emplace_back(0x6f04 + i * 4, six[i]);
    }
    return fields;
}

namespace {

struct GearSet {
    std::uint32_t character;
    std::uint32_t level;
    // Numbers of the items, without their kind.
    std::uint32_t weapon;
    std::uint32_t body;
    std::uint32_t head;
    // Ludger's other two weapons.
    std::uint32_t hammer = 0;
    std::uint32_t guns = 0;
};

constexpr std::array<GearSet, 18> kGearSets = {{
        {1, 50, 0x06, 0x08, 0x77},
        {1, 100, 0x0e, 0x0e, 0x60},
        {2, 50, 0x1d, 0x1e, 0x9b},
        {2, 100, 0x23, 0x26, 0x8c},
        {3, 50, 0x36, 0x32, 0x6f},
        {3, 100, 0x3d, 0x3c, 0x62},
        {4, 50, 0x49, 0x46, 0x84},
        {4, 100, 0x52, 0x4d, 0xa5},
        {5, 50, 0x6e, 0x1e, 0x77},
        {5, 100, 0x6a, 0x27, 0x7c},
        {6, 50, 0x78, 0x09, 0x9b},
        {6, 100, 0x7b, 0x0e, 0x8c},
        {7, 50, 0xe3, 0x32, 0x6f},
        {7, 100, 0xed, 0x3c, 0x7c},
        {8, 50, 0x8e, 0x46, 0x84},
        {8, 100, 0x96, 0x4d, 0x8a},
        {9, 50, 0x9f, 0x09, 0x6f, 0xb6, 0xd2},
        {9, 100, 0xa2, 0x10, 0x7c, 0xfe, 0x105},
}};

struct ChaosArmor {
    std::uint32_t character;
    std::uint32_t body;
    std::uint32_t head;
    std::uint32_t accessory;
};

// Chaos wore the armor of the loaded save at first. These are the pieces in the save it was tested with, from the end
// of the story, so that they no longer depend on how far a player got.
constexpr std::array<ChaosArmor, 9> kChaosArmor = {{
        {1, 0xa8, 0xb6, 0x47},
        {2, 0xac, 0xba, 0x47},
        {3, 0xaf, 0xb5, 0x47},
        {4, 0xb1, 0xbd, 0x47},
        {5, 0xab, 0xb8, 0x69},
        {6, 0xa9, 0xbb, 0x69},
        {7, 0xae, 0xb4, 0x47},
        {8, 0xb2, 0xbe, 0x47},
        {9, 0xa7, 0xb3, 0x47},
}};

}  // namespace

std::optional<RecordFields> gearFields(std::uint32_t character, std::uint32_t level, CharacterVersion version) {
    const auto set = std::ranges::find_if(
            kGearSets, [&](const GearSet& gear) { return gear.character == character && gear.level == level; });
    if (set == kGearSets.end()) return std::nullopt;
    RecordFields fields = {{kWeaponSlotOffset, kWeaponItemBase | set->weapon}};
    if (character == kLudger) {
        fields.emplace_back(kLudgerSwordsCopy, kWeaponItemBase | set->weapon);
        fields.emplace_back(ludgerArteSet(LudgerWeapon::DualSwords), kWeaponItemBase | set->weapon);
        fields.emplace_back(ludgerArteSet(LudgerWeapon::Hammer), kWeaponItemBase | set->hammer);
        fields.emplace_back(ludgerArteSet(LudgerWeapon::Guns), kWeaponItemBase | set->guns);
    }
    if (version == CharacterVersion::Balanced) {
        fields.emplace_back(kBodySlotOffset, kArmorItemBase | set->body);
        fields.emplace_back(kHeadSlotOffset, kArmorItemBase | set->head);
        fields.emplace_back(kAccessorySlotOffset, 0u);
        return fields;
    }
    const auto armor = std::ranges::find(kChaosArmor, character, &ChaosArmor::character);
    fields.emplace_back(kBodySlotOffset, kArmorItemBase | armor->body);
    fields.emplace_back(kHeadSlotOffset, kArmorItemBase | armor->head);
    fields.emplace_back(kAccessorySlotOffset, kAccessoryItemBase | armor->accessory);
    return fields;
}

std::uint32_t ludgerArteSet(LudgerWeapon weapon) {
    return kLudgerArteSetFirst + static_cast<std::uint32_t>(weapon) * kLudgerArteSetStride;
}

RecordFields ludgerL1ClearFields() {
    RecordFields fields;
    const auto clear = [&fields](std::uint32_t set) {
        for (const std::uint32_t group :
             {kArteSetL1Offset, kArteSetL1ShortcutTypesOffset, kArteSetL1ShortcutIdsOffset}) {
            for (std::uint32_t i = 0; i < 4u; ++i) fields.emplace_back(set + group + i * 4u, 0u);
        }
    };
    for (std::size_t i = 0; i < kLudgerWeaponCount; ++i) clear(ludgerArteSet(static_cast<LudgerWeapon>(i)));
    clear(kActiveArteSet);
    return fields;
}

std::string_view trainingBehaviourName(TrainingBehaviour behaviour) {
    switch (behaviour) {
        case TrainingBehaviour::Stand: return "Dummy";
        case TrainingBehaviour::Cpu: return "CPU";
        case TrainingBehaviour::RunAway: return "Run away (WIP)";
        case TrainingBehaviour::Human: return "Player 2";
    }
    return "Dummy";
}

std::string_view trainingRecoverName(TrainingRecover recover) {
    switch (recover) {
        case TrainingRecover::Dummy: return "Opponent";
        case TrainingRecover::Both: return "Both";
        case TrainingRecover::Off: return "Off";
        case TrainingRecover::Player1: return "Player 1";
    }
    return "Opponent";
}

std::optional<RulesChoice> TrainingSetup::apply(SelectAction action) {
    const auto move = [this](int delta) {
        const int count = static_cast<int>(kTrainingRowCount);
        row_ = static_cast<TrainingRow>((static_cast<int>(row_) + delta + count) % count);
    };
    const auto change = [this](int delta) {
        const auto cycle = [delta](auto value, std::size_t count) {
            const int n = static_cast<int>(count);
            return static_cast<decltype(value)>((static_cast<int>(value) + delta + n) % n);
        };
        if (row_ == TrainingRow::Behaviour) {
            behaviour_ = cycle(behaviour_, kTrainingBehaviourCount);
        } else if (row_ == TrainingRow::Recover) {
            recover_ = cycle(recover_, kTrainingRecoverCount);
        }
    };
    switch (action) {
        case SelectAction::Up: move(-1); break;
        case SelectAction::Down: move(1); break;
        case SelectAction::Left: change(-1); break;
        case SelectAction::Right: change(1); break;
        case SelectAction::Accept:
            if (row_ == TrainingRow::Continue) return RulesChoice::Continue;
            move(1);
            break;
        case SelectAction::Back: return RulesChoice::Back;
    }
    return std::nullopt;
}

const char* TrainingSetup::label(TrainingRow row) {
    switch (row) {
        case TrainingRow::Behaviour: return "Opponent";
        case TrainingRow::Recover: return "Recover HP";
        case TrainingRow::Continue: return "Continue";
    }
    return "";
}

std::string TrainingSetup::valueText(TrainingRow row) const {
    switch (row) {
        case TrainingRow::Behaviour: return std::string(trainingBehaviourName(behaviour_));
        case TrainingRow::Recover: return std::string(trainingRecoverName(recover_));
        case TrainingRow::Continue: return {};
    }
    return {};
}

std::string_view TrainingSetup::note() const {
    switch (row_) {
        case TrainingRow::Behaviour:
            switch (behaviour_) {
                case TrainingBehaviour::Stand:
                    return "A dummy: set its stance, guard and air tech on the training page (hold Select).";
                case TrainingBehaviour::Cpu: return "The game's battle AI plays the opponent.";
                case TrainingBehaviour::RunAway:
                    return "The game's battle AI plays the opponent and keeps its distance once its HP is below 75%.";
                case TrainingBehaviour::Human: return "Player 2 plays the opponent with the second controller.";
            }
            return "";
        case TrainingRow::Recover:
            switch (recover_) {
                case TrainingRecover::Dummy: return "The opponent fills up below half HP and never goes down.";
                case TrainingRecover::Both: return "Both fill up below half HP: nobody goes down.";
                case TrainingRecover::Off: return "A KO is a KO; the fighter stands up again after 3 seconds.";
                case TrainingRecover::Player1: return "Only player 1 fills up below half HP.";
            }
            return "";
        case TrainingRow::Continue: return "Next: pick both fighters. F2 in the duel: damage, TP and the other rules.";
    }
    return "";
}

std::optional<VersusEntryChoice> VersusEntryMenu::apply(SelectAction action) {
    const auto step = [this](int delta) {
        constexpr int kRows = static_cast<int>(kVersusEntryRowCount);
        row_ = static_cast<VersusEntryRow>((static_cast<int>(row_) + delta + kRows) % kRows);
    };
    switch (action) {
        case SelectAction::Up: step(-1); break;
        case SelectAction::Down: step(1); break;
        case SelectAction::Accept:
            switch (row_) {
                case VersusEntryRow::LocalVs: return VersusEntryChoice::LocalVs;
                case VersusEntryRow::Training: return VersusEntryChoice::Training;
                case VersusEntryRow::Online: return VersusEntryChoice::Online;
                default: return VersusEntryChoice::Back;
            }
        case SelectAction::Back: return VersusEntryChoice::Back;
        default: break;
    }
    return std::nullopt;
}

namespace {
// The next entry of `options` after `value` in direction `step`, wrapping; the first entry when `value` is not one.
template <std::size_t N>
std::uint32_t stepOption(const std::array<std::uint32_t, N>& options, std::uint32_t value, int step) {
    std::size_t index = 0;
    for (std::size_t i = 0; i < N; ++i) {
        if (options[i] == value) index = i;
    }
    return options[static_cast<std::size_t>(static_cast<int>(index) + static_cast<int>(N) + step) % N];
}
}  // namespace

std::optional<RulesChoice> LocalVsRules::apply(SelectAction action) {
    const auto move = [this](int delta) {
        const int count = static_cast<int>(kRulesRowCount);
        row_ = static_cast<RulesRow>((static_cast<int>(row_) + delta + count) % count);
    };
    switch (action) {
        case SelectAction::Up: move(-1); break;
        case SelectAction::Down: move(1); break;
        case SelectAction::Left: change(row_, -1); break;
        case SelectAction::Right: change(row_, 1); break;
        case SelectAction::Accept:
            if (row_ == RulesRow::Continue) return RulesChoice::Continue;
            move(1);
            break;
        case SelectAction::Back: return RulesChoice::Back;
    }
    return std::nullopt;
}

void LocalVsRules::change(RulesRow row, int step) {
    switch (row) {
        case RulesRow::Rounds: values_.rounds_to_win = values_.rounds_to_win == 2 ? 3 : 2; break;
        case RulesRow::EvenStats: values_.even_stats = !values_.even_stats; break;
        case RulesRow::Hp: values_.hp_percent = stepOption(kLocalVsHpPercents, values_.hp_percent, step); break;
        case RulesRow::Damage:
            values_.damage_percent = stepOption(kLocalVsDamagePercents, values_.damage_percent, step);
            break;
        case RulesRow::Tp: values_.infinite_tp = !values_.infinite_tp; break;
        case RulesRow::Ac: values_.ac_limit = !values_.ac_limit; break;
        case RulesRow::Continue: break;
    }
}

const char* LocalVsRules::label(RulesRow row) {
    switch (row) {
        case RulesRow::Rounds: return "Rounds";
        case RulesRow::EvenStats: return "Even Stats";
        case RulesRow::Hp: return "HP";
        case RulesRow::Damage: return "Damage";
        case RulesRow::Tp: return "TP";
        case RulesRow::Ac: return "AC";
        case RulesRow::Continue: return "Continue";
    }
    return "?";
}

std::string LocalVsRules::valueText(RulesRow row) const {
    switch (row) {
        case RulesRow::Rounds: return values_.rounds_to_win == 2 ? "Best of 3" : "Best of 5";
        case RulesRow::EvenStats: return values_.even_stats ? "On" : "Off";
        case RulesRow::Hp: return std::to_string(values_.hp_percent) + "%";
        case RulesRow::Damage:
            return values_.damage_percent == kDamageAuto ? std::string("Auto")
                                                         : std::to_string(values_.damage_percent) + "%";
        case RulesRow::Tp: return values_.infinite_tp ? "Infinite" : "Normal";
        case RulesRow::Ac: return values_.ac_limit ? "Balance" : "Chaos";
        case RulesRow::Continue: return "";
    }
    return "";
}

const char* LocalVsRules::note(RulesRow row) {
    switch (row) {
        case RulesRow::Rounds: return "Rounds a player must win to take the set.";
        case RulesRow::EvenStats: return "P2's stats are set to P1's for the whole match.";
        case RulesRow::Hp: return "Both fighters' HP, as a share of their own full HP.";
        case RulesRow::Damage:
            return "Every hit's damage, scaled. 100% is the game's damage. Auto: Lv 50 25%, Lv 100 50%, Lv 200 100%.";
        case RulesRow::Tp: return "Infinite: TP never drops below the most it has been this battle.";
        case RulesRow::Ac: return "Balance: max 5 AC, crits and dodges add. Chaos: the game's own AC.";
        case RulesRow::Continue: return "On to the character select.";
    }
    return "";
}

}  // namespace tox2
