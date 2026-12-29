// Tests for what is read from the game's own files: item lists (core/game_items.h), archives (core/game_archive.h) and
// growth tables (core/level_stats.h), with made-up ones.

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/game_archive.h"
#include "core/game_items.h"
#include "core/level_stats.h"
#include "core/region.h"

namespace {

int g_passed = 0;
int g_failed = 0;

#define CHECK(condition)                                               \
    do {                                                               \
        if (condition) {                                               \
            ++g_passed;                                                \
        } else {                                                       \
            ++g_failed;                                                \
            std::printf("FAILED line %d: %s\n", __LINE__, #condition); \
        }                                                              \
    } while (0)

using Bytes = std::vector<std::uint8_t>;

void put32(Bytes& bytes, std::size_t at, std::uint32_t value) {
    for (int i = 0; i < 4; ++i)
        bytes[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(value >> (24 - 8 * i));
}
void put64(Bytes& bytes, std::size_t at, std::uint64_t value) {
    put32(bytes, at, static_cast<std::uint32_t>(value >> 32));
    put32(bytes, at + 4, static_cast<std::uint32_t>(value));
}

// Appends the text and lets the word at `field` point to it, counted from the word itself.
void putText(Bytes& bytes, std::size_t field, std::string_view text) {
    put32(bytes, field, static_cast<std::uint32_t>(bytes.size() - field));
    bytes.insert(bytes.end(), text.begin(), text.end());
    bytes.push_back(0);
}

Bytes stringTable(const std::vector<std::pair<std::string, std::string>>& texts) {
    Bytes bytes(8 + texts.size() * 8);
    put32(bytes, 4, static_cast<std::uint32_t>(texts.size()));
    for (std::size_t i = 0; i < texts.size(); ++i) {
        putText(bytes, 8 + i * 8, texts[i].first);
        putText(bytes, 8 + i * 8 + 4, texts[i].second);
    }
    return bytes;
}

struct Item {
    std::uint32_t id = 0;
    std::string key;
    std::string name_key;
    std::uint32_t kind = 0;
    std::uint32_t users = 0;
    std::string picture = {};
    std::string about_key = {};
};

Bytes itemList(const std::vector<Item>& items, std::size_t record) {
    Bytes bytes(8 + items.size() * record);
    put32(bytes, 0, 8);
    put32(bytes, 4, static_cast<std::uint32_t>(items.size()));
    for (std::size_t i = 0; i < items.size(); ++i) {
        const std::size_t at = 8 + i * record;
        put32(bytes, at, items[i].id);
        putText(bytes, at + 4, items[i].key);
        putText(bytes, at + 8, items[i].name_key);
        put32(bytes, at + 5 * 4, items[i].kind << 24);
        put32(bytes, at + 16 * 4, items[i].users);
        if (!items[i].picture.empty()) putText(bytes, at + 10 * 4, items[i].picture);
        if (!items[i].about_key.empty()) putText(bytes, at + 7 * 4, items[i].about_key);
    }
    return bytes;
}

constexpr std::size_t kWeaponRecord = 0x6c;
constexpr std::size_t kVisualRecord = 0x5c;

void weaponsAreSortedToTheirUsers() {
    const Bytes items = itemList({{0x01000089, "ITEM_NO_DSWORD_000", "S0", 0, 0, "SWORDS_PICTURE"},
                                  {0x0100008a, "ITEM_NO_DSWORD_001", "S1"},
                                  {0x01000001, "ITEM_NO_KNUCKLE_004", "K4"},
                                  {0x01000002, "ITEM_NO_KNUCKLE_000", "K0"},
                                  {0x01000003, "ITEM_NO_GUN_000_SYS", "G"},
                                  {0x01000004, "ITEM_NO_SWORD_DUMMY", "D"},
                                  {0x01000005, "ITEM_NO_SPOON_000", "X"},
                                  {0x01000006, "SOMETHING_ELSE", "X"},
                                  {0x0100008c, "ITEM_NO_HAMMER_000", "H0"}},
                                 kWeaponRecord);
    const Bytes strings = stringTable(
            {{"S0", "First Swords"}, {"S1", "<Ruby text=\"reading\">Word</Ruby> Two"}, {"K4", "Fist"}, {"H0", ""}});
    const std::vector<tox2::GameWeapon> expected = {{0x89, 9, true, "First Swords", "SWORDS_PICTURE"},
                                                    {0x8a, 9, false, "Word Two", ""},
                                                    {0x01, 1, false, "Fist", ""},
                                                    {0x02, 1, true, "K0", ""},  // no text: its key
                                                    {0x8c, 10, true, "H0", ""}};
    CHECK(tox2::readWeaponItems(items, strings) == expected);
    CHECK(tox2::readWeaponItems(items, {}).size() == 5);
}

void costumesAreThoseOfOneCharacter() {
    const Bytes items = itemList({{0x4000055, "COSTUME_JUR_OTHER", "A", 0x20, 1u << 1},
                                  {0x400006a, "COSTUME_TOX_DEF_JUR", "B", 0x20, 1u << 1},
                                  {0x400004c, "COSTUME_JUR_DEF", "C", 0x20, 1u << 1},
                                  {0x4000060, "HAIR_JUR", "H", 0x21, 1u << 1},
                                  {0x40000de, "COSTUME_EVERYBODY", "E", 0x20, 0x3fe},
                                  {0x40000df, "COSTUME_RUT_DUMMY", "D", 0x20, 1u << 9},
                                  {0x4000099, "ATTACHMENT", "F", 0x1f, 1u << 1},
                                  {0x4000054, "COSTUME_RUT_DEF", "G", 0x20, 1u << 9}},
                                 kVisualRecord);
    const Bytes strings =
            stringTable({{"A", "Outfit (Jude)"}, {"B", "Jude \"Old\" Costume"}, {"C", "Usual"}, {"G", "Suit"}});
    const std::vector<tox2::GameCostume> expected = {{0x400004c, 0, 1, 0, "Usual"},
                                                     {0x4000054, 0, 9, 0, "Suit"},
                                                     {0x4000055, 0, 1, 0, "Outfit"},
                                                     {0x400006a, 0, 1, 0, "Old"}};
    CHECK(tox2::readCostumeItems(items, strings) == expected);
    // From a pack, with the hair in it.
    const auto pack = tox2::readCostumeItems(items, strings, 111);
    CHECK(pack.size() == 4 && pack[0].hair == 0x4000060 && pack[0].dlc == 111);
    CHECK(pack[1].hair == 0 && pack[1].character == 9);
}

void costumeNamesAreShort() {
    CHECK(tox2::shortCostumeName("Jude \"Yuri\" Costume") == "Yuri");
    CHECK(tox2::shortCostumeName("Pajamas (Ludger)") == "Pajamas");
    CHECK(tox2::shortCostumeName("Color Variation") == "Color Variation");
    CHECK(tox2::shortCostumeName("A \" alone") == "A \" alone");
    CHECK(tox2::shortCostumeName("\"\"") == "\"\"");
    CHECK(tox2::shortCostumeName("") == "");
}

void brokenListsAreEmpty() {
    CHECK(tox2::readWeaponItems({}, {}).empty());
    const Bytes three = {1, 2, 3};
    CHECK(tox2::readWeaponItems(three, three).empty() && tox2::readCostumeItems(three, three).empty());
    // A count far beyond the file, and texts that would lie behind its end.
    Bytes items = itemList({{0x01000089, "ITEM_NO_DSWORD_000", "S0"}}, kWeaponRecord);
    put32(items, 4, 0xffffffffu);
    CHECK(tox2::readWeaponItems(items, {}).size() == 1);
    put32(items, 8 + 4, 0xfffffff0u);
    CHECK(tox2::readWeaponItems(items, {}).empty());
}

// The game's own texts are in the language of its release.
const std::string kTexts(tox2::kRegion.texts);

// An archive with these files: (name hash, extension, contents), stored as they are.
struct ArchiveFile {
    std::uint32_t hash = 0;
    std::string extension;
    Bytes contents;
};

void writeArchive(const std::filesystem::path& index_path, const std::filesystem::path& data_path,
                  const std::vector<ArchiveFile>& files) {
    constexpr std::size_t kHashes = 40;
    const std::size_t records = kHashes + files.size() * 8;
    Bytes index(records + files.size() * 40);
    Bytes data(16);
    put32(index, 0x08, kHashes - 0x08);
    put32(index, 0x0c, static_cast<std::uint32_t>(files.size()));
    put32(index, 0x10, static_cast<std::uint32_t>(records - 0x10));
    put32(index, 0x1c, static_cast<std::uint32_t>(files.size()));
    for (std::size_t i = 0; i < files.size(); ++i) {
        put32(index, kHashes + i * 8, files[i].hash);
        put32(index, kHashes + i * 8 + 4, static_cast<std::uint32_t>(i));
        const std::size_t record = records + i * 40;
        put64(index, record, files[i].contents.size());
        put64(index, record + 8, files[i].contents.size());
        put64(index, record + 16, data.size());
        put32(index, record + 0x18, files[i].hash);
        std::ranges::copy(files[i].extension, index.begin() + static_cast<std::ptrdiff_t>(record + 0x1c));
        data.insert(data.end(), files[i].contents.begin(), files[i].contents.end());
    }
    const auto write = [](const std::filesystem::path& path, const Bytes& bytes) {
        std::filesystem::create_directories(path.parent_path());
        std::ofstream(path, std::ios::binary)
                .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    };
    write(index_path, index);
    write(data_path, data);
}

void installAndPacksAreRead() {
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "tox2_game_items_test";
    std::filesystem::remove_all(folder);
    const std::filesystem::path usrdir = folder / "game";
    const std::filesystem::path dlc = folder / "dlc";
    writeArchive(usrdir / "FILEHEADER.TOFHDB", usrdir / "TLFILE.TLDAT",
                 {{0x7ca3b20b, "ITMDB", itemList({{0x01000002, "ITEM_NO_KNUCKLE_000", "K0"}}, kWeaponRecord)},
                  {tox2::kRegion.weapon_names, kTexts, stringTable({{"K0", "Fist"}})},
                  {0x78dfb206, "ITMDB", itemList({{0x400004c, "COSTUME_JUR_DEF", "C", 0x20, 2}}, kVisualRecord)},
                  {tox2::kRegion.visual_names, kTexts, stringTable({{"C", "Usual"}})}});
    writeArchive(dlc / "111" / "FILEHEADER.EDAT", dlc / "111" / "TLFILE.EDAT",
                 {{1, "SDBENG", stringTable({{"P", "English"}, {"Q", "Only English"}})},
                  {2, "SDBJPN", stringTable({{"P", "Own"}})},
                  {3, "ITMDB",
                   itemList({{0x40001bc, "COSTUME_JUR", "P", 0x20, 2}, {0x40001bd, "COSTUME_MIR", "Q", 0x20, 4}},
                            kVisualRecord)}});
    // Not packs: a folder with another name, one without files and one whose index is something else.
    std::filesystem::create_directories(dlc / "notes");
    std::filesystem::create_directories(dlc / "112");
    std::filesystem::create_directories(dlc / "113");
    for (const char* name : {"FILEHEADER.EDAT", "TLFILE.EDAT"}) {
        std::ofstream(dlc / "113" / name, std::ios::binary) << "NPD" << std::string(400, '\x7f');
    }

    const std::vector<tox2::GameWeapon> weapons = tox2::loadGameWeapons(usrdir);
    CHECK(weapons == (std::vector<tox2::GameWeapon>{{2, 1, true, "Fist", ""}}));
    const std::vector<tox2::GameCostume> costumes = tox2::loadGameCostumes(usrdir, dlc);
    CHECK(costumes == (std::vector<tox2::GameCostume>{{0x400004c, 0, 1, 0, "Usual"},
                                                      {0x40001bc, 0, 1, 111, kTexts == "SDBENG" ? "English" : "Own"},
                                                      {0x40001bd, 0, 2, 111, "Only English"}}));
    CHECK(tox2::loadGameCostumes(usrdir, folder / "nowhere").size() == 1);
    CHECK(tox2::loadGameWeapons(folder / "nowhere").empty());

    tox2::GameArchive archive;
    CHECK(archive.openInstall(usrdir));
    CHECK(!archive.readHash(0x12345678) && archive.readAll("ITMDB").size() == 2 && archive.readAll("ITM").empty());
    archive = {};
    std::filesystem::remove_all(folder);
}

// One word in one language is enough, in the name of an outfit, in what the game says about it or in a key.
void swimwearIsLeftOutOfVersus() {
    for (const char* text : {"\"Swimsuit\" Costume",
                             "SWIMWEAR",
                             "Beach Outfit",
                             "Swim Trunks",
                             "「水着」衣装",
                             "競泳",
                             "Badeanzug",
                             "Rote Badehose",
                             "Strandkleidung",
                             "Maillot de bain",
                             "Tenue de plage",
                             "Costume da bagno",
                             "Costume da mare",
                             "Traje de baño",
                             "Bañador",
                             "Zwempak",
                             "Fato de banho",
                             "Biquíni",
                             "\"Gymnastics\" Costume",
                             "体操",
                             "ITEM_NO_DLC_COSTUME_SWIM"}) {
        CHECK(tox2::isLeftOutOfVersus(text));
    }
    // Names of the game's own costumes, and words that only look alike.
    for (const char* text :
         {"", "Jude \"Yuri\" Costume", "Milla \"Tennis\" Costume", "Gaius \"Judo\" Costume", "Pajamas (Ludger)",
          "Business Outfit", "ルドガー「通常」衣装", "海賊", "Bathrobe", "Bademantel", "Costume urbain",
          "Maillot de football", "Playable", "ITEM_NO_VISUAL_COSTUME_RUT_DIR"}) {
        CHECK(!tox2::isLeftOutOfVersus(text));
    }

    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "tox2_game_items_left_out_test";
    std::filesystem::remove_all(folder);
    const std::filesystem::path usrdir = folder / "game";
    const std::filesystem::path pack = folder / "dlc" / "114";
    writeArchive(
            usrdir / "FILEHEADER.TOFHDB", usrdir / "TLFILE.TLDAT",
            {{0x78dfb206, "ITMDB",
              itemList({{0x400004c, "COSTUME_JUR_DEF", "C", 0x20, 2}, {0x400004d, "COSTUME_GAI", "S", 0x20, 1u << 7}},
                       kVisualRecord)},
             {tox2::kRegion.visual_names, kTexts, stringTable({{"C", "Usual"}, {"S", "水着"}})}});
    writeArchive(pack / "FILEHEADER.EDAT", pack / "TLFILE.EDAT",
                 {{1, kTexts, stringTable({{"N", "First"}, {"M", "Second"}, {"O", "Third"}})},
                  {2, "SDBDUE", stringTable({{"N", "Badeanzug"}, {"O", "Anzug"}})},
                  {3, "SDBENG", stringTable({{"T", "For a day at the beach."}, {"U", "For a day at the office."}})},
                  {4, "ITMDB",
                   itemList({{0x40001be, "COSTUME_GAI", "N", 0x20, 1u << 7},
                             {0x40001bf, "COSTUME_ALV", "M", 0x20, 1u << 3, "", "T"},
                             {0x40001c0, "COSTUME_ALV", "O", 0x20, 1u << 3, "", "U"}},
                            kVisualRecord)}});
    CHECK(tox2::loadGameCostumes(usrdir, folder / "dlc") ==
          (std::vector<tox2::GameCostume>{{0x400004c, 0, 1, 0, "Usual"},
                                          {0x400004d, 0, 7, 0, "水着", true},
                                          {0x40001be, 0, 7, 114, "First", true},
                                          {0x40001bf, 0, 3, 114, "Second", true},
                                          {0x40001c0, 0, 3, 114, "Third"}}));
    std::filesystem::remove_all(folder);
}

void levelsAddUp() {
    constexpr std::size_t kRow = 0x2c;
    Bytes table(8 + 3 * kRow);
    put32(table, 0, 8);
    put32(table, 4, 3);
    // EXP, HP, TP, two words of AC, then strength, vitality, intelligence, psyche, agility, dexterity.
    const std::array<std::array<std::uint32_t, 11>, 3> rows = {{{0, 100, 10, 3, 3, 1, 2, 3, 4, 5, 6},
                                                                {450, 30, 2, 0, 0, 10, 20, 30, 40, 50, 60},
                                                                {700, 31, 1, 0, 0, 100, 200, 300, 400, 500, 600}}};
    for (std::size_t row = 0; row < rows.size(); ++row) {
        for (std::size_t word = 0; word < 11; ++word) put32(table, 8 + row * kRow + word * 4, rows[row][word]);
    }
    const tox2::LevelStats first{
            .exp = 0, .hp = 100, .tp = 10, .str = 1, .intel = 3, .vit = 2, .dex = 6, .agi = 5, .psy = 4};
    CHECK(tox2::levelStats(table, 1) == first);
    const tox2::LevelStats third{
            .exp = 700, .hp = 161, .tp = 13, .str = 111, .intel = 333, .vit = 222, .dex = 666, .agi = 555, .psy = 444};
    CHECK(tox2::levelStats(table, 3) == third);
    CHECK(!tox2::levelStats(table, 0) && !tox2::levelStats(table, 4) && !tox2::levelStats({}, 1));
    // A table that says it is longer than it is.
    put32(table, 4, 200);
    CHECK(!tox2::levelStats(table, 4) && tox2::levelStats(table, 3) == third);
}

}  // namespace

int main() {
    levelsAddUp();
    weaponsAreSortedToTheirUsers();
    costumesAreThoseOfOneCharacter();
    costumeNamesAreShort();
    brokenListsAreEmpty();
    installAndPacksAreRead();
    swimwearIsLeftOutOfVersus();
    std::printf("game items tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
