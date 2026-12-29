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
#include "core/region.h"

namespace tox2 {

namespace {

using Strings = std::unordered_map<std::string, std::string>;

constexpr std::uint32_t kWeaponItems = 0x7ca3b20b;
constexpr std::uint32_t kVisualItems = 0x78dfb206;  // costumes, hair and attachments

// An item list: a count at 4, then records of one size from 8. Word 0 is the item's id; words 1 and 2 are the offsets,
// each from its own field, of the item's key and of its name's key in the string table.
constexpr std::size_t kFirstItem = 8;
constexpr std::size_t kWeaponRecord = 0x6c;
constexpr std::size_t kVisualRecord = 0x5c;
constexpr std::size_t kWeaponPictureWord = 10;  // the offset of its name, like the other texts
constexpr std::size_t kVisualKindWord = 5;      // in the top byte
constexpr std::size_t kVisualAboutWord = 7;     // the offset of the key of the text that describes it
constexpr std::size_t kVisualUsersWord = 16;    // one bit per character id
constexpr std::uint32_t kCostumeKind = 0x20;
constexpr std::uint32_t kHairKind = 0x21;

// The endings of the string tables in a DLC pack, one per language: Japanese, English, German, French, Italian,
// Spanish, Dutch and Portuguese.
constexpr std::array<std::string_view, 8> kLanguages{"SDBJPN", "SDBENG", "SDBDUE", "SDBFRA",
                                                     "SDBITA", "SDBSPA", "SDBNLD", "SDBPOR"};

// Parts of the words for swimwear, swimming and the beach in those languages, in small letters. One hit in any language
// is enough. Several are cut short because the ending differs.
constexpr std::string_view kSwimwearWords[] = {
        // English, also the keys of the items
        "swim", "bikini", "bathing", "beach", "trunks", "mizugi",
        // Japanese
        "水着", "みずぎ", "ビキニ", "スイム", "水泳", "競泳", "海パン", "ビーチ",
        // German; "strand" is Dutch as well
        "badeanz", "badehos", "bademod", "badekl", "badebekl", "badekost", "badeoutfit", "schwimm", "strand",
        // French
        "de bain", "natation", "nageu", "plage",
        // Italian
        "da bagno", "da mare", "spiaggia", "nuoto", "nuotat",
        // Spanish
        "bañ", "nataci", "nadador", "de playa", "la playa",
        // Dutch
        "zwem", "badpak", "badkled",
        // Portuguese
        "banho", "maiô", "biquíni", "nataç", "praia", "sunga"};
// The game's sports set has a gymnastics costume for one of its children. What is in doubt for somebody underage stays
// out until RaeveinFG has decided about it.
constexpr std::string_view kGymnasticsWords[] = {"gymnast", "leotard", "体操",   "レオタード", "turnanzug",
                                                 "turnen",  "ginnast", "gimnas", "ginást",     "ginasta"};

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

// `every_language`: under each key, what all languages have there. The names of the costumes come from `strings`.
std::vector<GameCostume> costumesOf(const ItemList& items, const Strings& strings, const Strings& every_language,
                                    std::uint32_t dlc) {
    const auto leaves_out = [&every_language](const std::string& key) {
        const auto found = every_language.find(key);
        return isLeftOutOfVersus(key) || (found != every_language.end() && isLeftOutOfVersus(found->second));
    };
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
                            .name = shortCostumeName(nameFor(strings, items.text(i, 2))),
                            .left_out = leaves_out(key) || leaves_out(items.text(i, 2)) ||
                                        leaves_out(items.text(i, kVisualAboutWord))};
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
    const Strings names = readStringTable(strings);
    return costumesOf(ItemList(items, kVisualRecord), names, names, dlc);
}

bool isLeftOutOfVersus(std::string_view text) {
    std::string small(text);
    // Letters with an accent stay as they are: none of the words above begins with one.
    std::ranges::transform(small, small.begin(),
                           [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
    const auto says = [&small](std::string_view word) { return small.contains(word); };
    return std::ranges::any_of(kSwimwearWords, says) || std::ranges::any_of(kGymnasticsWords, says);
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
    const auto strings = archive.readHash(kRegion.weapon_names);
    return readWeaponItems(*items, strings ? *strings : std::vector<std::uint8_t>{});
}

std::vector<GameCostume> loadGameCostumes(const std::filesystem::path& usrdir, const std::filesystem::path& dlc_dir,
                                          const CostumePacks& more) {
    GameArchive archive;
    if (!archive.openInstall(usrdir)) return {};
    const auto items = archive.readHash(kVisualItems);
    if (!items) return {};
    const auto strings = archive.readHash(kRegion.visual_names);
    std::vector<GameCostume> costumes = readCostumeItems(*items, strings ? *strings : std::vector<std::uint8_t>{});

    CostumePacks packs = more;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dlc_dir, ec)) {
        const std::string name = entry.path().filename().string();
        std::uint32_t number = 0;
        const auto parsed = std::from_chars(name.data(), name.data() + name.size(), number);
        if (parsed.ec == std::errc{} && parsed.ptr == name.data() + name.size() && number != 0) {
            packs.emplace(number, entry.path());
        }
    }
    for (const auto& [number, folder] : packs) {
        GameArchive pack;
        if (!pack.open(folder / "FILEHEADER.EDAT", folder / "TLFILE.EDAT")) continue;
        // The texts of the language the game runs in, then the English ones for what is missing there.
        Strings names;
        Strings english;
        Strings every_language;
        for (const std::string_view language : kLanguages) {
            for (const auto& table : pack.readAll(language)) {
                Strings texts = readStringTable(table);
                for (const auto& [key, text] : texts) every_language[key] += text + '\n';
                if (language == kRegion.texts)
                    names.merge(texts);
                else if (language == "SDBENG")
                    english.merge(texts);
            }
        }
        names.merge(english);
        for (const auto& list : pack.readAll("ITMDB")) {
            costumes.append_range(costumesOf(ItemList(list, kVisualRecord), names, every_language, number));
        }
    }
    return costumes;
}

}  // namespace tox2
