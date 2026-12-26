// Tests for the file swap behind Yuri's pick (core/guest_fighter.h), on a made-up archive index.

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/guest_fighter.h"
#include "tox2/ppu.h"

namespace {

int g_passed = 0;
int g_failed = 0;
#define CHECK(condition)                                                    \
    do {                                                                    \
        if (condition) {                                                    \
            ++g_passed;                                                     \
        } else {                                                            \
            ++g_failed;                                                     \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #condition); \
        }                                                                   \
    } while (0)

constexpr std::size_t kFileArray = 1754608;
constexpr std::size_t kRecord = 40;

void put32(std::vector<std::uint8_t>& b, std::size_t at, std::uint32_t v) {
    for (std::size_t i = 0; i < 4; ++i) b[at + i] = static_cast<std::uint8_t>(v >> (24 - 8 * i));
}
std::uint64_t get64(const std::vector<std::uint8_t>& b, std::size_t at) {
    std::uint64_t v = 0;
    for (std::size_t i = 0; i < 8; ++i) v = v << 8 | b[at + i];
    return v;
}
std::size_t record(std::size_t index) { return kFileArray + index * kRecord; }

// The archive: two halves of one name that differ in the extension's record, one file that is not replaced, a table
// whose name is not known, texts the game never reads, Ludger's hair and the two skeletons of an outfit.
constexpr std::uint32_t kTableHash = 0x0badcafeu;
constexpr std::uint32_t kFirstText = 4;
constexpr std::uint32_t kFirstBody = 10;
constexpr std::array<const char*, 14> kNames{"CHR_TEST_A.TOSHPB",  "CHR_TEST_A.TOSHPS",       "OTHER.TOSHPB",
                                             "UNKNOWN.BTLDB",      "TEXTS_A.SDBPOR",          "TEXTS_B.SDBPOR",
                                             "TEXTS_C.SDBPOR",     "TEXTS_A.SDBNLD",          "TEXTS_B.SDBNLD",
                                             "TEXTS_C.SDBNLD",     "ATT_RUT_500_HAIR.TOMDLB", "ATT_RUT_500_HAIR.TOSHPS",
                                             "CHR_RUT_600.TOHRCB", "CHR_RUT_600A.TOHRCB"};
constexpr std::uint32_t kFiles = kNames.size();
std::vector<std::uint8_t> makeIndex() {
    std::vector<std::uint8_t> b(kFileArray + kFiles * kRecord);
    put32(b, 12, kFiles);
    std::array<std::pair<std::uint32_t, std::uint32_t>, kFiles> slots;
    for (std::uint32_t i = 0; i < kFiles; ++i) {
        slots[i] = {i == 3 ? kTableHash : tox2::archiveNameHash(kNames[i]), i};
        put32(b, record(i) + 4, 1000 + i);
        put32(b, record(i) + 12, 500 + i);
        put32(b, record(i) + 20, 128 * i);
        put32(b, record(i) + 24, slots[i].first);
        const char* extension = std::strchr(kNames[i], '.') + 1;
        std::memcpy(b.data() + record(i) + 28, extension, std::strlen(extension));
        b[record(i) + 38] = 6;
    }
    std::ranges::sort(slots);
    for (std::uint32_t i = 0; i < kFiles; ++i) {
        put32(b, 40 + i * 8, slots[i].first);
        put32(b, 44 + i * 8, slots[i].second);
    }
    return b;
}
// The record of a file, looked up by its name's hash the way the game does it; nothing when it has none.
std::optional<std::size_t> lookUp(const std::vector<std::uint8_t>& b, std::uint32_t hash) {
    const auto slot = [&](std::uint32_t i) { return get64(b, 40 + i * 8); };
    std::uint32_t low = 0;
    std::uint32_t high = kFiles;
    while (low < high) {
        const std::uint32_t middle = (low + high) / 2;
        (slot(middle) >> 32 < hash ? low : high) = (slot(middle) >> 32 < hash) ? middle + 1 : middle;
    }
    if (low == kFiles || slot(low) >> 32 != hash) return std::nullopt;
    return record(static_cast<std::uint32_t>(slot(low)));
}

void writeFile(const std::filesystem::path& path, std::size_t bytes, char value) {
    std::ofstream(path, std::ios::binary) << std::string(bytes, value);
}

// A guest made to go together with Yuri: the tables in the folder were made from his, number `with_tables`.
constexpr const char* kPartnerFolder = "localvs-partner";
void writePartner(std::uint32_t with_tables) {
    std::filesystem::create_directories(kPartnerFolder);
    std::ofstream(std::filesystem::path(kPartnerFolder) / tox2::kGuestAbout)
            << "name=Partner\ntag=PAR\nnumbers=550\nsounds=SEL_PA_BTL_\noutfit=4000399\nwith=yuri\nwith_tables="
            << std::hex << with_tables << '\n';
}
tox2::GuestFighter partner() {
    const std::vector<tox2::GuestFighter> guests = tox2::guestFighters();
    const auto at = std::ranges::find(guests, "partner", &tox2::GuestFighter::id);
    CHECK(at != guests.end());
    return at == guests.end() ? tox2::GuestFighter{} : *at;
}

// The game's tables of the fighters, the artes and their attacks with Ludger's rows, made up in otherwise empty guest
// memory, and Yuri's rows next to them.
void tables() {
    constexpr std::uint32_t kTables = 0x01200000u;  // a variable of the program, not on the heap
    constexpr std::uint32_t kArteRows = 0x30001000u;
    constexpr std::uint32_t kFighterRows = 0x30006000u;
    constexpr std::uint32_t kAttackLists = 0x30007000u;
    constexpr std::uint32_t kLudgers = 0x30008000u;  // his rows
    constexpr std::uint32_t kFighter = kLudgers;
    constexpr std::uint32_t kList = kLudgers + 0x400u;
    constexpr std::uint32_t kEntries = kLudgers + 0x500u;
    constexpr std::uint32_t kArte = kLudgers + 0x800u;
    constexpr std::uint32_t kOther = kLudgers + 0x900u;
    constexpr std::uint32_t kEveryones = kLudgers + 0xa00u;
    constexpr std::uint32_t kText = kLudgers + 0x1000u;
    constexpr std::uint32_t kRoom = 0x30010000u;
    constexpr std::size_t kSpace = 0x30030000u;
    // Only the pages written to are ever backed by memory.
    const auto free_space = [](std::uint8_t* p) { ::operator delete(p); };
    const std::unique_ptr<std::uint8_t, decltype(free_space)> memory(static_cast<std::uint8_t*>(::operator new(kSpace)),
                                                                     free_space);
    std::uint8_t* base = memory.get();
    std::memset(base + 0x010aeb54u, 0, 4);
    std::memset(base + kTables, 0, 16);
    std::memset(base + 0x30000000u, 0, 0x30000);
    CHECK(tox2::yuriTablesRoom() == tox2::kYuriTablesBytes);
    tox2::setYuriTablesPlace(kRoom);
    CHECK(tox2::yuriTablesRoom() == 0u);
    CHECK(!tox2::setYuriTables(base, {true, false}));  // before the game has its tables
    CHECK(tox2::setYuriTables(base, {}));
    tox2Write32(base, 0x010aeb54u, kTables);
    tox2Write32(base, kTables + 4u, kFighterRows);
    tox2Write32(base, kTables + 8u, kArteRows);
    tox2Write32(base, kTables + 12u, kAttackLists);
    CHECK(!tox2::setYuriTables(base, {true, false}) && tox2::yuriFighterRow(0) == 0u);  // no rows of Ludger's

    std::uint32_t next_text = kText;
    const auto text = [&](std::uint32_t row, std::uint32_t word, const char* value) {
        std::strcpy(reinterpret_cast<char*>(base) + next_text, value);
        tox2Write32(base, row + word * 4u, next_text - (row + word * 4u));
        next_text += 0x40u;
    };
    const auto textAt = [&](std::uint32_t row, std::uint32_t word) {
        const std::uint32_t field = row + word * 4u;
        const std::uint32_t at = field + tox2Read32(base, field);  // the links also point back
        return std::string(reinterpret_cast<char*>(base) + at);
    };
    tox2Write32(base, kFighterRows + 9u * 4u, kFighter);
    tox2Write32(base, kFighter, 9u);
    tox2Write32(base, kFighter + 4u, 9u);
    text(kFighter, 6, "MDF_CHR_RUT_500_BTL_000");
    text(kFighter, 9, "SLA_CHR_RUT_500_BTL_000");  // the folder has none
    text(kFighter, 13, "ICON_IMG_PC_RUT");
    text(kFighter, 120, "STR_BTL_UNIT_PC_RUT_NAME");
    tox2Write32(base, kFighter + 54u * 4u, 0x43340000u);  // a number, not the distance to anything
    // How fast Ludger runs with each of his weapons.
    constexpr std::array<float, 4> kSpeeds{670.0f, 550.0f, 360.0f, 800.0f};
    constexpr std::uint32_t kSpeedsAt = kFighter + 0x300u;
    tox2Write32(base, kFighter + 36u * 4u, kSpeeds.size());
    tox2Write32(base, kFighter + 37u * 4u, kSpeedsAt - (kFighter + 37u * 4u));
    for (std::uint32_t i = 0; i < kSpeeds.size(); ++i)
        tox2Write32(base, kSpeedsAt + i * 4u, std::bit_cast<std::uint32_t>(kSpeeds[i]));
    tox2Write32(base, kAttackLists + 9u * 4u, kList);
    tox2Write32(base, kList, 9u);
    tox2Write32(base, kList + 8u, kEntries - (kList + 8u));
    constexpr std::array<std::uint32_t, 3> kAttacks{0x4d2u, 0x4d0u, 0x1ccu};
    constexpr std::array<std::uint32_t, 3> kArteRow{kArte, kOther, kEveryones};
    tox2Write32(base, kList + 12u, 3u);
    for (std::uint32_t i = 0; i < 3u; ++i) {
        tox2Write32(base, kEntries + i * 20u, kAttacks[i]);
        tox2Write32(base, kEntries + i * 20u + 4u, i);
        tox2Write32(base, kEntries + i * 20u + 12u, 0x700u);
        tox2Write32(base, kArteRows + kAttacks[i] * 4u, kArteRow[i]);
        tox2Write32(base, kArteRow[i], kAttacks[i]);
    }
    text(kArte, 1, "BTL_MA_PC_RUT_A_A_02");
    tox2Write32(base, kArte + 7u * 4u, 5u);  // earth
    tox2Write32(base, kArte + 12u * 4u, 8u);
    tox2Write32(base, kArte + 2u * 4u, 3u);       // an arcane arte
    tox2Write32(base, kArte + 9u * 4u, 4u);       // charged
    tox2Write32(base, kArte + 11u * 4u, 65536u);  // may start while the fighter is being hit
    text(kArte, 25, "STR_BTL_MA_PC_RUT_A_A_02_NAME");
    text(kArte, 26, "STR_BTL_MA_PC_RUT_A_A_02_NAME2");
    text(kArte, 27, "STR_BTL_MA_PC_RUT_A_A_02_EXPL");
    text(kOther, 1, "BTL_MA_PC_RUT_A_A_00");  // neither a script of his own nor in the list of his artes
    text(kOther, 25, "STR_BTL_MA_PC_RUT_A_A_00_NAME");
    tox2Write32(base, kOther + 12u * 4u, 6u);
    const std::vector<std::uint8_t> ludgers(base + kLudgers, base + kLudgers + 0x2000u);
    const auto rowOf = [&](std::uint32_t attack) { return tox2Read32(base, kArteRows + attack * 4u); };

    CHECK(!tox2::yuriAirHit(0xb33u));
    // Without his text tables the arte keeps the texts of Ludger's: the game stops at a key that has none.
    CHECK(tox2::setYuriTables(base, {true, false}));
    std::uint32_t arte = rowOf(0x9d2u);
    CHECK(arte >= kRoom && arte < kRoom + tox2::kYuriTablesBytes);
    CHECK(textAt(arte, 25) == "STR_BTL_MA_PC_RUT_A_A_02_NAME" && textAt(arte, 1) == "BTL_MA_PC_YUR_A_A_02");
    CHECK(tox2::yuriTextKey("STR_CHARACTER_RUT").empty());
    for (const char* name : {"$009A5B1D.SDBJPN", "$F09228E2.SDBJPN", "$FAB9B332.SDBJPN"})
        writeFile(std::filesystem::path(tox2::kYuriFolder) / name, 16, 't');
    CHECK(tox2::setYuriTables(base, {false, true}));
    const std::optional<tox2::AirHit> air = tox2::yuriAirHit(0xb33u);
    CHECK(air && air->push == 160.0f && air->lift == -300.0f);
    CHECK(!tox2::yuriAirHit(0x50bu) && !tox2::yuriAirHit(0x777u));  // a line without a lift, a record that is not there
    CHECK(tox2::yuriTextKey("STR_CHARACTER_RUT") == "STR_CHARACTER_YUR");
    CHECK(tox2::yuriTextKey("STR_BTL_UNIT_PC_RUT_NAME") == "STR_BTL_UNIT_PC_YUR_NAME");
    CHECK(tox2::yuriTextKey("STR_CHARACTER_JUR").empty() && tox2::yuriTextKey("").empty());

    // His arte: a plain one with the numbers of the list, under his own number. His texts take room before it.
    arte = rowOf(0x9d2u);
    CHECK(tox2Read32(base, arte) == 0x9d2u);
    CHECK(tox2Read32(base, arte + 12u * 4u) == 12u);                                            // TP
    CHECK(tox2Read32(base, arte + 7u * 4u) == 0u && tox2Read32(base, arte + 8u * 4u) == 64u);   // no element
    CHECK(tox2Read32(base, arte + 5u * 4u) == 2u && tox2Read32(base, arte + 6u * 4u) == 100u);  // in the air too
    CHECK(tox2Read32(base, arte + 2u * 4u) == 2u && tox2Read32(base, arte + 9u * 4u) == 0u);    // a plain arte
    CHECK(tox2Read32(base, arte + 11u * 4u) == 0u && tox2Read32(base, arte + 14u * 4u) == 0x3f800000u);
    CHECK(textAt(arte, 25) == "STR_BTL_MA_PC_YUR_A_A_02_NAME" && textAt(arte, 27) == "STR_BTL_MA_PC_YUR_A_A_02_EXPL");
    // One without files or a line of its own is Ludger's under his number; what everybody has stays shared.
    const std::uint32_t other = rowOf(0x9d0u);
    CHECK(tox2Read32(base, other) == 0x9d0u && tox2Read32(base, other + 12u * 4u) == 6u);
    CHECK(textAt(other, 1) == "BTL_MA_PC_RUT_A_A_00" && textAt(other, 25) == "STR_BTL_MA_PC_RUT_A_A_00_NAME");
    CHECK(rowOf(0x6ccu) == 0u && rowOf(0x1ccu) == kEveryones);

    // What is none of his: the change of the weapon, Ludger's own attacks, an arte that is not on his list, and normals
    // and strong attacks of the hammer and the pistols. What every fighter has is his too.
    constexpr std::uint32_t kNormal = 0u, kStrong = 1u, kPlainArte = 2u;
    constexpr std::uint32_t kSwords = 0u, kHammer = 1u, kPistols = 2u, kAnyWeapon = 0xffffffffu;
    CHECK(tox2::foreignToGuest(0, tox2::kWeaponChange, 13u, kAnyWeapon));
    CHECK(tox2::foreignToGuest(0, 0x4d2u, kPlainArte, kSwords) && tox2::foreignToGuest(0, 0x4d5u, kNormal, kSwords));
    CHECK(!tox2::foreignToGuest(0, 0x9d2u, kPlainArte, kSwords) &&
          !tox2::foreignToGuest(0, 0x9d2u, kPlainArte, kHammer));
    CHECK(tox2::foreignToGuest(0, 0x9d0u, kPlainArte, kSwords) && tox2::foreignToGuest(0, 0x9d0u, 11u, kAnyWeapon));
    CHECK(!tox2::foreignToGuest(0, 0x9d5u, kNormal, kSwords) && !tox2::foreignToGuest(0, 0xa84u, kStrong, kSwords));
    CHECK(tox2::foreignToGuest(0, 0x9dfu, kNormal, kHammer) && tox2::foreignToGuest(0, 0xa87u, kStrong, kHammer));
    CHECK(tox2::foreignToGuest(0, 0xa6bu, kStrong, kPistols) && !tox2::foreignToGuest(0, 0xa83u, kStrong, kAnyWeapon));
    CHECK(!tox2::foreignToGuest(0, 0x1ccu, 13u, kAnyWeapon) && !tox2::foreignToGuest(0, 0x456u, kPlainArte, kHammer));

    // His fighter row and his attack list, for his place in the party only.
    CHECK(tox2::yuriFighterRow(0) == 0u && tox2::yuriAttackList(0) == 0u && tox2::yuriFighterRow(7) == 0u);
    const std::uint32_t fighter = tox2::yuriFighterRow(1);
    CHECK(tox2::isYuriFighterRow(fighter) && !tox2::isYuriFighterRow(kFighter) && !tox2::isYuriFighterRow(0u));
    CHECK(tox2Read32(base, fighter) == 9u && tox2Read32(base, fighter + 4u) == 9u);
    CHECK(textAt(fighter, 6) == "MDF_CHR_YUR_500_BTL_000" && textAt(fighter, 9) == "SLA_CHR_RUT_500_BTL_000");
    CHECK(textAt(fighter, 13) == "ICON_IMG_PC_RUT" && textAt(fighter, 120) == "STR_BTL_UNIT_PC_YUR_NAME");
    CHECK(tox2Read32(base, fighter + 54u * 4u) == 0x43340000u && tox2Read32(base, fighter + 7u * 4u) == 0u);
    // He is a little slower than Ludger, whose own numbers stay.
    const std::uint32_t speeds = fighter + 37u * 4u + tox2Read32(base, fighter + 37u * 4u);
    CHECK(speeds != kSpeedsAt && std::bit_cast<float>(tox2Read32(base, speeds)) == 613.0f);
    CHECK(std::bit_cast<float>(tox2Read32(base, speeds + 12u)) == 800.0f);
    CHECK(std::bit_cast<float>(tox2Read32(base, kSpeedsAt)) == 670.0f);
    const std::uint32_t list = tox2::yuriAttackList(1);
    CHECK(tox2Read32(base, list) == 9u && tox2Read32(base, list + 12u) == 3u);
    const std::uint32_t entries = list + 8u + tox2Read32(base, list + 8u);
    for (std::uint32_t i = 0; i < 3u; ++i) {
        const std::uint32_t entry = entries + i * 20u;
        CHECK(tox2Read32(base, entry) == tox2::yuriNumber(kAttacks[i]) && tox2Read32(base, entry + 4u) == i);
        CHECK(entry + 12u + tox2Read32(base, entry + 12u) == kEntries + i * 20u + 12u + 0x700u);
    }

    // Again for a rematch: the same rows. Against Ludger, who keeps his name.
    const std::vector<std::uint8_t> made(base + kRoom, base + kRoom + tox2::kYuriTablesBytes);
    CHECK(tox2::setYuriTables(base, {true, false}, true) && tox2::yuriFighterRow(0) == fighter);
    CHECK(std::equal(made.begin(), made.end(), base + kRoom) && tox2::yuriTextKey("STR_CHARACTER_RUT").empty());
    CHECK(tox2::setYuriTables(base, {}));
    CHECK(tox2::yuriFighterRow(0) == 0u && !tox2::yuriAirHit(0xb33u));
    CHECK(std::equal(ludgers.begin(), ludgers.end(), base + kLudgers) && rowOf(0x4d2u) == kArte);
    // A guest without a list has Ludger's artes, those of the swords.
    CHECK(!tox2::foreignToGuest(0, 0x9d0u, kPlainArte, kSwords) &&
          tox2::foreignToGuest(0, 0x9f8u, kPlainArte, kHammer));

    // Two guests against each other: rows, numbers, texts and rules of their own for each. Yuri's rows stay as they
    // were.
    const std::vector<std::uint8_t> yuris(base + kRoom, base + kRoom + tox2::kYuriTablesBytes);
    tox2::setGuestFighters({tox2::GuestFighter{}, partner()});
    for (const char* name : {"$009A5B1D.SDBJPN", "$F09228E2.SDBJPN", "$FAB9B332.SDBJPN"})
        writeFile(std::filesystem::path(kPartnerFolder) / name, 16, 't');
    CHECK(tox2::setYuriTables(base, {2, 1}));
    const std::uint32_t second = tox2::yuriFighterRow(0);
    CHECK(tox2::yuriFighterRow(1) == fighter && tox2::yuriAttackList(1) == list && tox2::yuriAttackList(0) != list);
    CHECK(second >= kRoom + tox2::kYuriTablesBytes && second < kRoom + 2u * tox2::kYuriTablesBytes);
    CHECK(tox2::guestOfRow(second) == 1u && tox2::guestOfRow(fighter) == 0u && !tox2::guestOfRow(kFighter));
    CHECK(std::equal(yuris.begin(), yuris.end(), base + kRoom));
    CHECK(textAt(second, 6) == "MDF_CHR_PAR_500_BTL_000" && textAt(second, 120) == "STR_BTL_UNIT_PC_PAR_NAME");
    CHECK(textAt(fighter, 6) == "MDF_CHR_YUR_500_BTL_000" && textAt(fighter, 120) == "STR_BTL_UNIT_PC_YUR_NAME");
    const std::uint32_t theirs = rowOf(0xa22u);
    CHECK(tox2Read32(base, theirs) == 0xa22u && tox2Read32(base, theirs + 12u * 4u) == 20u);
    CHECK(textAt(theirs, 1) == "BTL_MA_PC_PAR_A_A_02" && textAt(theirs, 25) == "STR_BTL_MA_PC_PAR_A_A_02_NAME");
    CHECK(rowOf(0x9d2u) == arte && tox2Read32(base, arte + 12u * 4u) == 12u);
    CHECK(tox2Read32(base, rowOf(0xa20u)) == 0xa20u && rowOf(0x71cu) == 0u);
    CHECK(tox2::isYuriNumber(0xa22u) && tox2::isYuriNumber(0x9d2u) && !tox2::isYuriNumber(0x4d2u));
    CHECK(tox2::ludgerNumber(0xa22u) == 0x4d2u && tox2::ludgerNumber(0x9d2u) == 0x4d2u);
    CHECK(tox2::ludgerNumber(0x4d2u) == 0x4d2u && tox2::ludgerNumber(0x1ccu) == 0x1ccu);
    CHECK(!tox2::foreignToGuest(1, 0xa22u, kPlainArte, kSwords) &&
          tox2::foreignToGuest(0, 0xa22u, kPlainArte, kSwords));
    CHECK(!tox2::foreignToGuest(0, 0x9d2u, kPlainArte, kSwords) &&
          tox2::foreignToGuest(1, 0x9d2u, kPlainArte, kSwords));
    CHECK(!tox2::foreignToGuest(1, 0xa55u, kStrong, kSwords) && tox2::foreignToGuest(1, 0xa21u, kPlainArte, kSwords));
    CHECK(tox2::yuriAlteredArte(0x9d2u) == 0x9d1u && tox2::yuriAlteredArte(0xa22u) == 0u);
    CHECK(!tox2::yuriArteStuns(0x9d1u) && tox2::yuriArteStuns(0xa21u) && !tox2::yuriArteStuns(0xa20u));
    CHECK(tox2::yuriAirHit(0xb33u) && tox2::yuriAirHit(0xc60u)->push == 10.0f);
    CHECK(!tox2::yuriAirHit(0xc60u)->draws_to && tox2::yuriAirHit(0xc61u)->draws_to == 40.0f);
    CHECK(!tox2::yuriAirHit(0xc60u)->only_in_air && !tox2::yuriAirHit(0xc61u)->only_in_air);
    // One that passes over whoever stands, with a height to draw to and without.
    CHECK(tox2::yuriAirHit(0xc62u)->only_in_air && tox2::yuriAirHit(0xc62u)->draws_to == 40.0f);
    CHECK(tox2::yuriAirHit(0xc63u)->only_in_air && !tox2::yuriAirHit(0xc63u)->draws_to);
    // The moves of the chase belong to the one whose folder has them.
    CHECK(tox2::guestChaseMove(tox2::ChaseMove::Warp, 1) == 0xa55u);
    CHECK(tox2::guestChaseMove(tox2::ChaseMove::Finisher, 1) == 0xa48u);
    CHECK(tox2::guestChaseMove(tox2::ChaseMove::Warp) == 0u && tox2::guestChaseMove(tox2::ChaseMove::None, 1) == 0u);
    // The one name there is room for is that of player 1's.
    CHECK(tox2::yuriTextKey("STR_CHARACTER_RUT") == "STR_CHARACTER_PAR");
    CHECK(tox2::setYuriTables(base, {1, 2}) && tox2::yuriTextKey("STR_CHARACTER_RUT") == "STR_CHARACTER_YUR");
    CHECK(tox2::yuriFighterRow(0) == fighter && tox2::yuriFighterRow(1) == second);
    // The second one alone, then the same guest twice.
    CHECK(tox2::setYuriTables(base, {0, 2}) && tox2::yuriFighterRow(0) == 0u && tox2::yuriFighterRow(1) == second);
    CHECK(!tox2::yuriAirHit(0xb33u) && tox2::yuriAirHit(0xc60u) && tox2::yuriAlteredArte(0x9d2u) == 0u);
    CHECK(tox2::yuriTextKey("STR_CHARACTER_RUT") == "STR_CHARACTER_PAR");
    CHECK(tox2::setYuriTables(base, {2, 2}) && tox2::yuriFighterRow(0) == second);
    CHECK(tox2::yuriFighterRow(1) == second && !tox2::yuriAirHit(0xb33u));
    CHECK(std::equal(ludgers.begin(), ludgers.end(), base + kLudgers) && rowOf(0x4d2u) == kArte);
    // Against somebody else, the guest who does not fight has none of them.
    CHECK(tox2::setYuriTables(base, {1, 0}) && tox2::guestChaseMove(tox2::ChaseMove::Warp, 1) == 0u);
    tox2::setGuestFighters({tox2::GuestFighter{}});

    // The game has a row of its own where one of his belongs: he cannot fight.
    tox2Write32(base, kArteRows + 0x9d2u * 4u, kOther);
    CHECK(!tox2::setYuriTables(base, {true, false}) && tox2::yuriFighterRow(0) == 0u);
}

// The record of a guest as the game asks it: which of Ludger's weapons is in hand, and which of the four are locked.
void oneWeapon() {
    std::vector<std::uint8_t> record(0x5000);
    constexpr std::size_t kInHand = 0x4958, kWeapons = 0x4950, kWeaponBytes = 0x68, kLocked = 0xc;
    tox2Write32(record.data(), kInHand, 1u);
    for (const auto& [offset, value] : tox2::kOnlyTheFirstWeapon) tox2Write32(record.data(), offset, value);
    CHECK(tox2Read32(record.data(), kInHand) == 0u);
    for (std::size_t weapon = 0; weapon < 4; ++weapon)
        CHECK((record[kWeapons + weapon * kWeaponBytes + kLocked] != 0u) == (weapon == 1 || weapon == 2));
}

// A picture the game keeps in video memory, exchanged there.
constexpr std::size_t kPictureBytes = 384;
constexpr const char* kPicture = "GUI_TEST_FACE.TOTEXP";
void pictures() {
    constexpr std::size_t kPlace = 1280;
    constexpr std::size_t kNewPlace = 2560;
    std::vector<std::uint8_t> video(4096, 0x11);
    std::fill_n(video.begin() + kPlace, kPictureBytes, std::uint8_t{'o'});
    std::vector<std::uint8_t> own = video;
    int reads = 0;
    const tox2::GameFileReader read = [&](std::uint32_t hash) -> std::optional<std::vector<std::uint8_t>> {
        ++reads;
        if (hash != tox2::archiveNameHash(kPicture)) return std::nullopt;
        return std::vector<std::uint8_t>(kPictureBytes, 'o');
    };
    tox2::setYuriPictures(video, false, read);  // Ludger's fight before any of Yuri's
    CHECK(video == own && reads == 0);
    std::vector<std::uint8_t> yuri = own;
    std::fill_n(yuri.begin() + kPlace, kPictureBytes, std::uint8_t{'y'});
    tox2::setYuriPictures(video, true, read);
    CHECK(video == yuri);
    tox2::setYuriPictures(video, true, read);  // a rematch
    CHECK(video == yuri && reads == 1);
    tox2::setYuriPictures(video, false, read);
    CHECK(video == own);

    // The game has loaded its picture again, to another place.
    std::fill(video.begin(), video.end(), std::uint8_t{0x22});
    std::fill_n(video.begin() + kNewPlace, kPictureBytes, std::uint8_t{'o'});
    own = video;
    tox2::setYuriPictures(video, false, read);
    CHECK(video == own);
    tox2::setYuriPictures(video, true, read);
    CHECK(video[kNewPlace] == 'y' && video[kNewPlace + kPictureBytes - 1] == 'y' && video[kPlace] == 0x22);
    tox2::setYuriPictures(video, false, read);
    CHECK(video == own);
}

// What the folder of such a guest says, who is in the program then, and the files of both.
void twoGuests() {
    constexpr std::uint32_t kTablesNumber = 0x1a5935b0u;  // the CRC-32 of Yuri's one table
    CHECK(tox2::startTablesNumber(tox2::GuestFighter{}) == kTablesNumber);
    writePartner(kTablesNumber);
    const tox2::GuestFighter second = partner();
    CHECK(second.name == "Partner" && second.tag == "PAR" && second.numbers == 0x550u);
    CHECK(second.sounds == "SEL_PA_BTL_" && second.outfit == 0x4000399u && second.with == "yuri");
    CHECK(second.with_tables == kTablesNumber);
    const tox2::GuestFighter yuri;
    CHECK(yuri.tag == "YUR" && yuri.numbers == tox2::kYuriNumbers && yuri.outfit == 0u && yuri.with.empty());
    CHECK(tox2::yuriNumber(0x4d2u, second.numbers) == 0xa22u && tox2::yuriNumber(0x1ccu, second.numbers) == 0x1ccu);

    // Only a guest whose hair is a model of its own gets it on top of an outfit.
    const std::filesystem::path hair = std::filesystem::path(yuri.folder()) / "CHR_RUT_600_HAIR.TOSHPS";
    CHECK(!tox2::hasHairModel(yuri));
    writeFile(hair, 4, 'h');
    CHECK(tox2::hasHairModel(yuri) && !tox2::hasHairModel(second));
    std::filesystem::remove(hair);

    // Both are there whichever of the two is chosen, Yuri first. Everybody else is alone.
    const auto run = [](std::string_view id) {
        const std::vector<tox2::GuestFighter> guests = tox2::guestFighters();
        std::string names;
        for (const tox2::GuestFighter& guest : tox2::guestsOfRun(guests, *tox2::chooseGuest(guests, id)))
            names += guest.name + ";";
        return names;
    };
    CHECK(run("yuri") == "Yuri;Partner;" && run("partner") == "Yuri;Partner;" && run("second") == "Second Guest;");
    // Made from other tables than Yuri has now, only the chosen one is.
    writePartner(kTablesNumber + 1u);
    CHECK(run("yuri") == "Yuri;" && run("partner") == "Partner;");
    writePartner(kTablesNumber);

    const std::filesystem::path theirs = kPartnerFolder;
    writeFile(theirs / "$0BADCAFE.BTLDB", 120, 'p');    // with everything of Yuri's in it
    writeFile(theirs / "CHR_TEST_A.TOSHPB", 310, 'q');  // the guest has an outfit, so nothing gives way to this one
    writeFile(theirs / kPicture, kPictureBytes, 'z');
    writeFile(theirs / "MTN_CHR_RUT_500_BTL_000.TOANMB", 65, 'n');
    constexpr std::string_view kMotionList("\1\2MTN_CHR_RUT_500_BTL_000\0MTN_CHR_RUT_500_BTL_001\0", 50);
    std::ofstream(theirs / "MDF_CHR_RUT_500_BTL_000.TOMDFB", std::ios::binary) << kMotionList;
    writeFile(theirs / "BTL_MA_PC_RUT_A_A_02.SFB", 91, 'r');
    std::ofstream(theirs / tox2::kYuriArtes) << "4d2 1 tp=20 Theirs\n4d0 2 stun=0 Another\n"
                                             << "505 16 chase=1 Warp\n4f8 16 chase=2 Finisher\n"
                                             << "508 16 chase=3 Launch\n509 16 chase=4 Nothing\n";
    std::ofstream(theirs / tox2::kYuriAirHits) << "c60 10 20\nc61 30 144 40\nc62 30 144 40 air\nc63 1 2 air\n";
    // Without Yuri's sword the index has just room for the files of both.
    std::filesystem::remove(std::filesystem::path(tox2::kYuriFolder) / "WPN_SWO_918_RUT.CHRDAT");
    std::filesystem::remove(std::filesystem::path(tox2::kYuriFolder) / "WPN_SWO_918_RUT_L00.TOSHPS");
    tox2::setGuestFighters({yuri, second});
    tox2::forgetGuestFiles();
    const std::vector<tox2::YuriArte> moves = tox2::readYuriArtes(1);
    const auto chase_of = [&moves](std::uint32_t attack) {
        const auto move = std::ranges::find(moves, attack, &tox2::YuriArte::attack);
        CHECK(move != moves.end());
        return move == moves.end() ? tox2::ChaseMove::None : move->chase;
    };
    CHECK(chase_of(0x505u) == tox2::ChaseMove::Warp && chase_of(0x4f8u) == tox2::ChaseMove::Finisher);
    CHECK(chase_of(0x508u) == tox2::ChaseMove::Launch && chase_of(0x509u) == tox2::ChaseMove::None);
    std::vector<std::uint8_t> index = makeIndex();
    tox2::guestFighterOnHeaderRead(0, index.data(), index.size());
    CHECK(tox2::yuriAvailable());
    CHECK(get64(index, record(3)) == 120);  // the table that holds both
    const auto readFile = [&index](const char* name) {
        const std::optional<std::size_t> entry = lookUp(index, tox2::archiveNameHash(name));
        std::vector<std::uint8_t> bytes(entry ? get64(index, *entry) : 0);
        CHECK(entry && tox2::guestFighterRead(get64(index, *entry + 16), bytes.data(), bytes.size()) == bytes.size());
        return std::string(bytes.begin(), bytes.end());
    };
    CHECK(readFile("MTN_CHR_YUR_500_BTL_000.TOANMB") == std::string(64, 'm'));
    CHECK(readFile("MTN_CHR_PAR_500_BTL_000.TOANMB") == std::string(65, 'n'));
    CHECK(readFile("BTL_MA_PC_YUR_A_A_02.SFB") == std::string(90, 'a'));
    CHECK(readFile("BTL_MA_PC_PAR_A_A_02.SFB") == std::string(91, 'r'));
    CHECK(readFile("MDF_CHR_PAR_500_BTL_000.TOMDFB") ==
          std::string("\1\2MTN_CHR_PAR_500_BTL_000\0MTN_CHR_RUT_500_BTL_001\0", 50));
    CHECK(tox2::setYuri(true) && get64(index, record(0)) == 300);  // Yuri's model
    CHECK(tox2::setYuri(false));

    // The picture there is one of: one guest's after the other's, then Ludger's again.
    std::vector<std::uint8_t> video(4096, 0x11);
    std::fill_n(video.begin() + 1280, kPictureBytes, std::uint8_t{'o'});
    const std::vector<std::uint8_t> own = video;
    const tox2::GameFileReader read = [](std::uint32_t) -> std::optional<std::vector<std::uint8_t>> {
        return std::vector<std::uint8_t>(kPictureBytes, 'o');
    };
    tox2::setYuriPictures(video, true, read);
    CHECK(video[1280] == 'y');
    tox2::setYuriPictures(video, true, read, 1);
    CHECK(video[1280] == 'z' && video[1280 + kPictureBytes - 1] == 'z' && video[1279] == 0x11);
    tox2::setYuriPictures(video, true, read);
    CHECK(video[1280] == 'y');
    tox2::setYuriPictures(video, true, read, 1);
    tox2::setYuriPictures(video, false, read);
    CHECK(video == own);
    tox2::setGuestFighters({yuri});
}

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);  // a crash must not swallow the failures before it
    // In here and not in the user's temporary folder, where another copy of the project leaves other fighters.
    const auto folder = std::filesystem::current_path() / "guest_fighter_test_files";
    std::filesystem::remove_all(folder / tox2::kYuriFolder);  // tables() of an earlier run left files there
    std::filesystem::remove_all(folder / kPartnerFolder);
    std::filesystem::create_directories(folder / tox2::kYuriFolder);
    std::filesystem::current_path(folder);
    writeFile(std::filesystem::path(tox2::kYuriFolder) / "CHR_TEST_A.TOSHPB", 300, 'b');
    writeFile(std::filesystem::path(tox2::kYuriFolder) / "CHR_TEST_A.TOSHPS", 128, 's');
    writeFile(std::filesystem::path(tox2::kYuriFolder) / kPicture, kPictureBytes, 'y');
    // Read once, at the game's start; named by its hash.
    writeFile(std::filesystem::path(tox2::kYuriFolder) / "$0BADCAFE.BTLDB", 100, 't');
    std::ofstream(std::filesystem::path(tox2::kYuriFolder) / tox2::kYuriAirHits) << "b33 160 -300\n# note\n50b 7\n";
    std::ofstream(std::filesystem::path(tox2::kYuriFolder) / tox2::kYuriArtes)
            << "limits opener\n505 0 First Arte\n# note\n4d2 17 No Such Slot\n5f0 2\n4d2 3 tp=12 element=0 air=1 Second Arte\n"
               "508 12 tp=x Third\n4d1 16 Unassigned of=4d2 weapon=0 stun=0 of=508 range=150\n";

    // Another guest needs a file about them, and is one only as a folder. Yuri's says nothing about him.
    for (const char* other : {"localvs-second", "localvs-nameless", "localvs-another"})
        std::filesystem::create_directories(folder / other);
    std::ofstream("localvs-notes.txt") << "name=Notes\n";
    std::ofstream(std::filesystem::path("localvs-second") / tox2::kGuestAbout)
            << "name=Second Guest\r\nrun=540\nnote=One line,\nnote=and another.\nnote=Too many\n# no key\n"
            << "controls=dpad\r\npicture=204\nlandings=141,142\r\nnormals=own\nnormals_range=30\n"
            << "counter=tc\n";
    std::ofstream(std::filesystem::path("localvs-nameless") / tox2::kGuestAbout) << "run=700\n";
    std::ofstream(std::filesystem::path("localvs-another") / tox2::kGuestAbout)
            << "name=Another\nrun=fast\ncounter=ac\ncontrols=\npicture=9999\nlandings=141\nnormals_range=-1\ntag=LONG\n"
            << "numbers=\nsounds=SEL_TOO_LONG_BTL_\noutfit=none\nwith=\nwith_tables=x\n";
    const std::vector<tox2::GuestFighter> guests = tox2::guestFighters();
    CHECK(guests.size() == 3);
    if (guests.size() == 3) {
        CHECK(guests[0].isYuri() && guests[0].name == "Yuri" && guests[0].folder() == tox2::kYuriFolder);
        CHECK(guests[0].run == 613.0f);
        CHECK(guests[1].id == "another" && guests[1].name == "Another" && !guests[1].run && !guests[1].isYuri());
        CHECK(guests[2].name == "Second Guest" && guests[2].folder() == "localvs-second" && guests[2].run == 540.0f);
        CHECK(guests[2].note[0] == "One line," && guests[2].note[1] == "and another.");
        CHECK(guests[2].dpad_controls && guests[2].sword_picture_height == 204u);
        CHECK(!guests[1].dpad_controls && guests[1].sword_picture_height == tox2::kYuriSwordHeight);
        CHECK(guests[1].tag == "YUR" && guests[1].numbers == tox2::kYuriNumbers && guests[1].sounds == "SEL_YU_BTL_");
        CHECK(guests[1].outfit == 0u && guests[1].with.empty() && guests[1].with_tables == 0u);
        CHECK(guests[2].step_landings == (std::array<std::uint32_t, 2>{141u, 142u}));
        CHECK(guests[1].step_landings == (std::array<std::uint32_t, 2>{}));
        CHECK(guests[2].normals_range == 30.0f && !guests[1].normals_range);
        CHECK(guests[2].own_normals && !guests[1].own_normals && !guests[0].own_normals);
        CHECK(guests[2].tc_gauge && !guests[1].tc_gauge && !guests[0].tc_gauge);
        CHECK(!guests[0].dpad_controls && guests[0].sword_picture_height == tox2::kYuriSwordHeight);
        // The chosen one; Yuri when nobody or somebody unknown is; the first one there is when he is missing.
        CHECK(tox2::chooseGuest(guests, "second")->name == "Second Guest");
        CHECK(tox2::chooseGuest(guests, "")->isYuri() && tox2::chooseGuest(guests, "nobody")->isYuri());
        CHECK(tox2::chooseGuest(std::span(guests).subspan(1), "yuri")->id == "another");
        CHECK(!tox2::chooseGuest({}, "yuri"));
    }
    // The choice counts from the next start on.
    CHECK(tox2::guestFighter().isYuri());
    CHECK(tox2::chooseGuestForNextStart("second") && tox2::guestFighter().isYuri());
    std::string chosen;
    std::ifstream(tox2::kGuestChoice) >> chosen;
    CHECK(chosen == "second");
    std::filesystem::remove(tox2::kGuestChoice);

    // A bank of battle sounds with two labels.
    std::vector<std::uint8_t> bank(40, 0);
    std::memcpy(bank.data() + 16, "EHBP\0\0\0\2", 8);
    for (std::size_t i = 0; i < 2; ++i) {
        const std::uint32_t hash = tox2::archiveNameHash(i == 0 ? "SEL_YU_BTL_FIRST" : "SEL_YU_BTL_DEATH");
        for (std::size_t k = 0; k < 4; ++k) bank[24 + i * 4 + k] = static_cast<std::uint8_t>(hash >> (24 - 8 * k));
    }
    CHECK(tox2::soundBankHas(bank, "SEL_YU_BTL_FIRST") && tox2::soundBankHas(bank, "SEL_YU_BTL_DEATH"));
    CHECK(!tox2::soundBankHas(bank, "SEL_YU_BTL_OTHER"));
    // One that is cut off after the first label, one of another kind and an empty one.
    CHECK(!tox2::soundBankHas(std::span(bank).first(28), "SEL_YU_BTL_DEATH"));
    bank[16] = 'X';
    CHECK(!tox2::soundBankHas(bank, "SEL_YU_BTL_FIRST") && !tox2::soundBankHas({}, "SEL_YU_BTL_FIRST"));

    // A sword: files the archive does not have, one of them with nothing in it.
    CHECK(tox2::yuriSwordModel(918) == "WPN_SWO_918_RUT" && tox2::yuriSwordModel(900) == "WPN_SWO_900_RUT");
    writeFile(std::filesystem::path(tox2::kYuriFolder) / "WPN_SWO_918_RUT.CHRDAT", 200, 'c');
    writeFile(std::filesystem::path(tox2::kYuriFolder) / "WPN_SWO_918_RUT_L00.TOSHPS", 0, ' ');

    // His motions, their list and a script: under Ludger's names here, under his own in the archive. The list has one
    // more motion, which stays Ludger's. And the pieces of his body, made for the outfit without its hair.
    const std::filesystem::path yuri = tox2::kYuriFolder;
    writeFile(yuri / "MTN_CHR_RUT_500_BTL_000.TOANMB", 64, 'm');
    constexpr std::string_view kMotionList("\1\2MTN_CHR_RUT_500_BTL_000\0MTN_CHR_RUT_500_BTL_001\0", 50);
    std::ofstream(yuri / "MDF_CHR_RUT_500_BTL_000.TOMDFB", std::ios::binary) << kMotionList;
    writeFile(yuri / "BTL_MA_PC_RUT_A_A_02.SFB", 90, 'a');
    writeFile(yuri / "ATT_RUT_500_HAIR.TOSHPS", 70, 'h');
    writeFile(yuri / "CHR_RUT_600.TOHRCB", 80, 'x');
    writeFile(yuri / "CHR_RUT_600A.TOHRCB", 75, 's');

    // Neither the list of his swords nor their pictures count as files of the archive.
    CHECK(tox2::readYuriSwords().empty());
    std::ofstream(std::filesystem::path(tox2::kYuriFolder) / tox2::kYuriSwords)
            << "999 First Sword\r\n# note\n504 One Of Ludger's\n1000 No Such Model\n918\n926  Third   Sword\n";
    writeFile(std::filesystem::path(tox2::kYuriFolder) / tox2::kYuriSwordPictures, 64, 'p');
    const std::vector<tox2::YuriSword> swords = tox2::readYuriSwords();
    CHECK(swords.size() == 2);
    if (swords.size() == 2) {
        CHECK(swords[0].number == 999 && swords[0].name == "First Sword");
        CHECK(swords[1].number == 926 && swords[1].name == "Third Sword");
    }

    // The hash the game's own index has for Ludger's part list.
    CHECK(tox2::archiveNameHash("CHR_RUT_500.TOMDLB") == 0xa47cfab3u);
    CHECK(tox2::archiveNameHash("chr_test_a.toshpb") == tox2::archiveNameHash("CHR_TEST_A.TOSHPB"));

    // The arte list: lines that are not an arte are left out, and it does not count as a file of the archive.
    const std::vector<tox2::YuriArte> artes = tox2::readYuriArtes();
    CHECK(artes.size() == 4);
    if (artes.size() == 4) {
        CHECK(artes[0].attack == 0x505 && artes[0].slot == 0 && artes[0].name == "First Arte");
        CHECK(!artes[0].tp && !artes[0].element && !artes[0].air);
        CHECK(artes[1].attack == 0x4d2 && artes[1].slot == 3 && artes[1].name == "Second Arte");
        CHECK(artes[1].tp == 12u && artes[1].element == 0u && artes[1].air == true);
        CHECK(artes[2].attack == 0x508 && artes[2].slot == 12 && artes[2].name == "Third" && !artes[2].tp);
        CHECK(artes[3].slot == tox2::kYuriArteOnNoButton && artes[3].name == "Unassigned");
        CHECK((artes[3].altered_from == std::vector<std::uint16_t>{0x4d2, 0x508}));
        CHECK(artes[3].weapon == 0u && !artes[3].stuns && artes[3].range == 150u);
        CHECK(artes[1].altered_from.empty() && !artes[1].weapon && artes[1].stuns && !artes[1].range);
        // One version for two artes; an arte without one, and the empty slot, have none.
        CHECK(tox2::alteredVersionOf(artes, 0x4d2) == &artes[3] && tox2::alteredVersionOf(artes, 0x508) == &artes[3]);
        CHECK(tox2::alteredVersionOf(artes, 0x505) == nullptr && tox2::alteredVersionOf(artes, 0) == nullptr);
    }

    CHECK(!tox2::yuriAvailable());
    CHECK(!tox2::setYuri(true));
    // Without enough texts to take the entries of, there is no room for his own files: nothing is changed.
    std::vector<std::uint8_t> full = makeIndex();
    for (const std::uint32_t text : {4u, 5u}) std::memcpy(full.data() + record(text) + 28, "SDBJPN", 6);
    const std::vector<std::uint8_t> full_before = full;
    tox2::guestFighterOnHeaderRead(0, full.data(), full.size());
    CHECK(!tox2::yuriAvailable() && full == full_before);

    const std::vector<std::uint8_t> disc = makeIndex();
    std::vector<std::uint8_t> index = disc;
    tox2::guestFighterOnHeaderRead(0, index.data(), index.size());
    CHECK(tox2::yuriAvailable() && !tox2::yuriActive());
    // The table is in place at once and stays there, whoever is picked.
    CHECK(get64(index, record(3)) == 100 && get64(index, record(3) + 8) == 100);
    // So are the sword and the files with his own names. They took the entries of five of the texts, the other files
    // kept theirs.
    int texts = 0;
    for (std::uint32_t i = 0; i < kFiles; ++i) {
        const std::uint32_t hash = i == 3 ? kTableHash : tox2::archiveNameHash(kNames[i]);
        const std::optional<std::size_t> at = lookUp(index, hash);
        if (i >= kFirstText && i < kFirstBody) {
            texts += at ? 1 : 0;
            continue;
        }
        CHECK(at == record(i));
        const std::size_t skip = i == 3 ? 24 : 0;  // the table's new place
        CHECK(std::memcmp(index.data() + record(i) + skip, disc.data() + record(i) + skip, kRecord - skip) == 0);
    }
    CHECK(texts == 1);
    const std::uint32_t sword_hash = tox2::archiveNameHash("WPN_SWO_918_RUT.CHRDAT");
    const std::optional<std::size_t> sword = lookUp(index, sword_hash);
    const std::optional<std::size_t> nothing = lookUp(index, tox2::archiveNameHash("WPN_SWO_918_RUT_L00.TOSHPS"));
    CHECK(sword && nothing);
    if (sword && nothing) {
        CHECK(get64(index, *sword) == 200 && get64(index, *sword + 8) == 200);
        CHECK(get64(index, *sword + 24) >> 32 == sword_hash);
        const std::array<std::uint8_t, 12> kind{'C', 'H', 'R', 'D', 'A', 'T', 0, 0, 0, 0, 6, 0};
        CHECK(std::equal(kind.begin(), kind.end(), index.begin() + static_cast<std::ptrdiff_t>(*sword + 28)));
        CHECK(get64(index, *nothing) == 0 && get64(index, *nothing + 8) == 0);
    }
    const auto readFile = [&index](const char* name) {
        const std::optional<std::size_t> entry = lookUp(index, tox2::archiveNameHash(name));
        std::vector<std::uint8_t> bytes(entry ? get64(index, *entry) : 0);
        CHECK(entry && tox2::guestFighterRead(get64(index, *entry + 16), bytes.data(), bytes.size()) == bytes.size());
        return std::string(bytes.begin(), bytes.end());
    };
    CHECK(!lookUp(index, tox2::archiveNameHash("MTN_CHR_RUT_500_BTL_000.TOANMB")));
    CHECK(readFile("MTN_CHR_YUR_500_BTL_000.TOANMB") == std::string(64, 'm'));
    CHECK(readFile("BTL_MA_PC_YUR_A_A_02.SFB") == std::string(90, 'a'));
    CHECK(readFile("MDF_CHR_YUR_500_BTL_000.TOMDFB") ==
          std::string("\1\2MTN_CHR_YUR_500_BTL_000\0MTN_CHR_RUT_500_BTL_001\0", 50));
    const std::vector<std::uint8_t> original = index;

    CHECK(tox2::setYuri(true) && tox2::yuriActive());
    CHECK(get64(index, record(0)) == 300 && get64(index, record(0) + 8) == 300);
    CHECK(get64(index, record(1)) == 128 && get64(index, record(1) + 8) == 128);
    CHECK(std::memcmp(index.data() + record(2), original.data() + record(2), kRecord) == 0);

    // His skeleton is there for the outfit with its hair. Ludger keeps his hair and the other variant.
    CHECK(readFile("CHR_RUT_600.TOHRCB") == std::string(75, 's'));
    CHECK(std::memcmp(index.data() + record(10), disc.data() + record(10), 2 * kRecord) == 0);
    CHECK(std::memcmp(index.data() + record(13), disc.data() + record(13), kRecord) == 0);

    // Reads: the file, zeros up to the alignment, and nothing for offsets of the real archive.
    std::vector<std::uint8_t> got(512, 0xee);
    const std::uint64_t at = get64(index, record(0) + 16);
    CHECK(tox2::guestFighterRead(at, got.data(), got.size()) == std::uint64_t{384});
    CHECK(got[0] == 'b' && got[299] == 'b' && got[300] == 0 && got[383] == 0 && got[384] == 0xee);
    CHECK(tox2::guestFighterRead(at + 290, got.data(), 20) == std::uint64_t{20});
    CHECK(got[9] == 'b' && got[10] == 0);
    CHECK(tox2::guestFighterRead(get64(index, record(1) + 16), got.data(), 128) == std::uint64_t{128} && got[0] == 's');
    CHECK(!tox2::guestFighterRead(4096, got.data(), 128));
    if (sword) {
        const std::uint64_t sword_at = get64(index, *sword + 16);
        CHECK(tox2::guestFighterRead(sword_at, got.data(), 256) == std::uint64_t{256});
        CHECK(got[0] == 'c' && got[199] == 'c' && got[200] == 0);
    }

    CHECK(!tox2::yuriFilesIdle());  // the game may still be loading him
    CHECK(tox2::setYuri(false) && !tox2::yuriActive() && tox2::yuriFilesIdle());
    CHECK(index == original);

    // Memory that no longer holds the index is left alone.
    CHECK(tox2::setYuri(false));
    std::fill(index.begin(), index.end(), std::uint8_t{0x55});
    const std::vector<std::uint8_t> reused = index;
    CHECK(!tox2::setYuri(true) && !tox2::yuriActive());
    CHECK(index == reused);

    pictures();
    twoGuests();
    tables();
    oneWeapon();

    std::printf("guest fighter tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
