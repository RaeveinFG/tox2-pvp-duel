#include "core/game_items.h"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>

#include "core/game_archive.h"

namespace tox2 {

namespace {

using Strings = std::unordered_map<std::string, std::string>;

constexpr std::uint32_t kWeaponItems = 0x7ca3b20b;
constexpr std::uint32_t kWeaponNames = 0xf06a3597;
constexpr std::uint32_t kVisualItems = 0x78dfb206;  // costumes, hair and attachments
constexpr std::uint32_t kVisualNames = 0x8d88248b;

// An item list: a count at 4, then records of one size from 8. Word 0 is the item's id; words 1 and 2 are the offsets,
// each from its own field, of the item's key and of its name's key in the string table.
constexpr std::size_t kFirstItem = 8;
constexpr std::size_t kWeaponRecord = 0x6c;
constexpr std::size_t kVisualRecord = 0x5c;
constexpr std::size_t kWeaponPictureWord = 10;  // the offset of its name, like the other texts
constexpr std::size_t kVisualKindWord = 5;      // in the top byte
constexpr std::size_t kVisualUsersWord = 16;    // one bit per character id
constexpr std::uint32_t kCostumeKind = 0x20;
constexpr std::uint32_t kHairKind = 0x21;

class ItemList {
public:
    ItemList(std::span<const std::uint8_t> bytes, std::size_t record) : bytes_(bytes), record_(record) {
        const std::size_t fitting = bytes.size() < kFirstItem ? 0 : (bytes.size() - kFirstItem) / record;
        count_ = std::min<std::size_t>(readBe32(bytes, 4), fitting);
    }
    std::size_t count() const { return count_; }
    std::uint32_t word(std::size_t item, std::size_t word) const { return readBe32(bytes_, at(item, word)); }
    std::string text(std::size_t item, std::size_t word) const {
        const std::uint32_t offset = this->word(item, word);
        return offset == 0 ? std::string() : readGameString(bytes_, at(item, word) + offset);
    }

private:
    std::size_t at(std::size_t item, std::size_t word) const { return kFirstItem + item * record_ + word * 4; }

    std::span<const std::uint8_t> bytes_;
    std::size_t record_;
    std::size_t count_ = 0;
};

std::string nameFor(const Strings& strings, const std::string& key) {
    const auto found = strings.find(key);
    return found != strings.end() && !found->second.empty() ? found->second : key;
}

std::vector<GameCostume> costumesOf(const ItemList& items, const Strings& strings, std::uint32_t dlc) {
    struct Hair {
        std::uint32_t item;
        std::uint32_t users;
    };
    std::vector<Hair> hair;
    for (std::size_t i = 0; i < items.count(); ++i) {
        if (items.word(i, kVisualKindWord) >> 24 != kHairKind) continue;
        hair.push_back({items.word(i, 0), items.word(i, kVisualUsersWord)});
    }
    std::vector<std::pair<bool, GameCostume>> found;  // whether it is the character's own outfit
    for (std::size_t i = 0; i < items.count(); ++i) {
        if (items.word(i, kVisualKindWord) >> 24 != kCostumeKind) continue;
        const std::uint32_t users = items.word(i, kVisualUsersWord);
        const std::string key = items.text(i, 1);
        // The game keeps test copies of some outfits in its list.
        if (!std::has_single_bit(users) || key.contains("DUMMY")) continue;
        GameCostume costume{.item = items.word(i, 0),
                            .character = static_cast<std::uint32_t>(std::countr_zero(users)),
                            .dlc = dlc,
                            .name = shortCostumeName(nameFor(strings, items.text(i, 2)))};
        // A pack brings its own hair along; the base game's hair is worn with any outfit.
        if (dlc != 0) {
            const auto own = std::ranges::find(hair, users, &Hair::users);
            if (own != hair.end()) costume.hair = own->item;
        }
        found.emplace_back(key.contains("_DEF") && !key.contains("_TOX_"), std::move(costume));
    }
    std::ranges::stable_partition(found, [](const auto& entry) { return entry.first; });
    std::vector<GameCostume> costumes;
    for (auto& [own_outfit, costume] : found) costumes.push_back(std::move(costume));
    return costumes;
}

}  // namespace

std::vector<GameWeapon> readWeaponItems(std::span<const std::uint8_t> items, std::span<const std::uint8_t> strings) {
    // An item's key is ITEM_NO_<kind>_<number>. Each kind has one user.
    constexpr std::array<std::pair<std::string_view, std::uint32_t>, 11> kKinds = {{{"KNUCKLE", 1},
                                                                                    {"SWORD", 2},
                                                                                    {"BLADE", 3},
                                                                                    {"WAND", 4},
                                                                                    {"RAPIER", 5},
                                                                                    {"STICK", 6},
                                                                                    {"JSWORD", 7},
                                                                                    {"CHARM", 8},
                                                                                    {"DSWORD", 9},
                                                                                    {"HAMMER", 10},
                                                                                    {"GUN", 11}}};
    constexpr std::string_view kPrefix = "ITEM_NO_";
    const Strings names = readStringTable(strings);
    const ItemList list(items, kWeaponRecord);
    std::vector<GameWeapon> weapons;
    for (std::size_t i = 0; i < list.count(); ++i) {
        const std::string key = list.text(i, 1);
        if (!key.starts_with(kPrefix)) continue;
        const std::string_view rest = std::string_view(key).substr(kPrefix.size());
        const std::size_t end = rest.find('_');
        const std::string_view number = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
        const auto kind =
                std::ranges::find(kKinds, rest.substr(0, end), &std::pair<std::string_view, std::uint32_t>::first);
        // Copies for the game's own use have another word behind the number or in its place (GUN_000_SYS, SWORD_DUMMY).
        if (kind == kKinds.end() || number.contains('_') || number == "SYS" || number == "DUMMY") continue;
        weapons.push_back({.number = list.word(i, 0) & 0xffffffu,
                           .list = kind->second,
                           .first = number == "000",
                           .name = nameFor(names, list.text(i, 2)),
                           .picture = list.text(i, kWeaponPictureWord)});
    }
    return weapons;
}

std::vector<GameCostume> readCostumeItems(std::span<const std::uint8_t> items, std::span<const std::uint8_t> strings,
                                          std::uint32_t dlc) {
    return costumesOf(ItemList(items, kVisualRecord), readStringTable(strings), dlc);
}

std::string shortCostumeName(const std::string& name) {
    const std::size_t open = name.find('"');
    const std::size_t close = name.rfind('"');
    if (open != std::string::npos && close > open + 1) return name.substr(open + 1, close - open - 1);
    const std::size_t bracket = name.rfind(" (");
    if (bracket != std::string::npos && bracket > 0 && name.ends_with(')')) return name.substr(0, bracket);
    return name;
}

std::vector<GameWeapon> loadGameWeapons(const std::filesystem::path& usrdir) {
    GameArchive archive;
    return archive.openInstall(usrdir) ? loadGameWeapons(archive) : std::vector<GameWeapon>{};
}

std::vector<GameWeapon> loadGameWeapons(GameArchive& archive) {
    const auto items = archive.readHash(kWeaponItems);
    if (!items) return {};
    const auto strings = archive.readHash(kWeaponNames);
    return readWeaponItems(*items, strings ? *strings : std::vector<std::uint8_t>{});
}

std::vector<GameCostume> loadGameCostumes(const std::filesystem::path& usrdir, const std::filesystem::path& dlc_dir) {
    GameArchive archive;
    if (!archive.openInstall(usrdir)) return {};
    const auto items = archive.readHash(kVisualItems);
    if (!items) return {};
    const auto strings = archive.readHash(kVisualNames);
    std::vector<GameCostume> costumes = readCostumeItems(*items, strings ? *strings : std::vector<std::uint8_t>{});

    std::vector<std::pair<std::uint32_t, std::filesystem::path>> packs;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dlc_dir, ec)) {
        const std::string name = entry.path().filename().string();
        std::uint32_t number = 0;
        const auto parsed = std::from_chars(name.data(), name.data() + name.size(), number);
        if (parsed.ec == std::errc{} && parsed.ptr == name.data() + name.size() && number != 0) {
            packs.emplace_back(number, entry.path());
        }
    }
    std::ranges::sort(packs);
    for (const auto& [number, folder] : packs) {
        GameArchive pack;
        if (!pack.open(folder / "FILEHEADER.EDAT", folder / "TLFILE.EDAT")) continue;
        // The texts of the language the game runs in, then the English ones for what is missing there.
        Strings names;
        for (const std::string_view language : {"SDBJPN", "SDBENG"}) {
            for (const auto& table : pack.readAll(language)) names.merge(readStringTable(table));
        }
        for (const auto& list : pack.readAll("ITMDB")) {
            costumes.append_range(costumesOf(ItemList(list, kVisualRecord), names, number));
        }
    }
    return costumes;
}

}  // namespace tox2
