// Tests for the file swap behind Yuri's pick (core/guest_fighter.h), on a made-up archive index.

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <new>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "core/cut_in.h"
#include "core/disc_image.h"
#include "core/fighter_packages.h"
#include "core/guest_scene.h"
#include "core/guest_fighter.h"
#include "core/guest_voice.h"
#include "core/host_file.h"
#include "core/load_list.h"
#include "core/log.h"
#include "core/region.h"
#include "core/zip_file.h"
#include "crypto/host_crypto.h"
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

// The two texts that the releases differ in: this one never reads the first and reads the second.
constexpr const char* kUnreadText = tox2::kRegion.english ? "TEXTS_A.SDBDUE" : "TEXTS_A.SDBSPA";
constexpr const char* kOtherText = tox2::kRegion.english ? "SDBSPA" : "SDBDUE";

// The archive: two halves of one name that differ in the extension's record, one file that is not replaced, a table
// whose name is not known, texts the game never reads, Ludger's hair, the two skeletons of an outfit and the list of
// what a fight loads ahead.
constexpr std::uint32_t kTableHash = 0x0badcafeu;
constexpr std::uint32_t kFirstText = 4;
constexpr std::uint32_t kFirstBody = 10;
constexpr std::array<const char*, 15> kNames{"CHR_TEST_A.TOSHPB",  "CHR_TEST_A.TOSHPS",       "OTHER.TOSHPB",
                                             "UNKNOWN.BTLDB",      "TEXTS_A.SDBPOR",          "TEXTS_B.SDBPOR",
                                             "TEXTS_A.SDBNLD",     "TEXTS_A.SDBITA",          "TEXTS_B.SDBITA",
                                             kUnreadText,          "ATT_RUT_500_HAIR.TOMDLB", "ATT_RUT_500_HAIR.TOSHPS",
                                             "CHR_RUT_600.TOHRCB", "CHR_RUT_600A.TOHRCB",     "PRE_RUT_BTL_000.FPSDAT"};
constexpr std::uint32_t kFiles = kNames.size();
std::vector<std::uint8_t> makeIndex() {
    std::vector<std::uint8_t> b(kFileArray + kFiles * kRecord);
    put32(b, 12, kFiles);
    put32(b, 16, kFileArray - 16);  // counted from this field on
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

// What the program writes into its log while `action` runs.
template <typename Action>
std::string logOf(const Action& action) {
    std::string text;
    tox2::setLogSink([&text](std::string_view line) { text.append(line) += '\n'; });
    action();
    tox2::setLogSink({});
    return text;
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
    for (const char* name : tox2::kRegion.guest_texts)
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
    for (const char* name : tox2::kRegion.guest_texts) writeFile(std::filesystem::path(kPartnerFolder) / name, 16, 't');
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
    // His bursts: the one of the element, and the plain one for those that are not there.
    CHECK(tox2::yuriBurst(tox2::BurstElement::Plain) == 0xae6u && tox2::yuriBurst(tox2::BurstElement::Flood) == 0xae7u);
    CHECK(tox2::yuriBurst(tox2::BurstElement::Storm) == 0xae6u);
    CHECK(tox2::isYuriBurst(0xae6u) && tox2::isYuriBurst(0xae7u) && !tox2::isYuriBurst(0x9d1u) &&
          !tox2::isYuriBurst(0u));
    CHECK(tox2::yuriAirHit(0xb33u) && tox2::yuriAirHit(0xc60u)->push == 10.0f);
    CHECK(!tox2::yuriAirHit(0xc60u)->draws_to && tox2::yuriAirHit(0xc61u)->draws_to == 40.0f);
    CHECK(!tox2::yuriAirHit(0xc60u)->only_in_air && !tox2::yuriAirHit(0xc61u)->only_in_air);
    // One that passes over whoever stands, with a height to draw to and without.
    CHECK(tox2::yuriAirHit(0xc62u)->only_in_air && tox2::yuriAirHit(0xc62u)->draws_to == 40.0f);
    CHECK(tox2::yuriAirHit(0xc63u)->only_in_air && !tox2::yuriAirHit(0xc63u)->draws_to);
    // One that passes over whoever lies.
    CHECK(tox2::yuriAirHit(0xc64u)->not_lying && !tox2::yuriAirHit(0xc64u)->only_in_air);
    CHECK(tox2::yuriAirHit(0xc64u)->lift == 2.0f && !tox2::yuriAirHit(0xc63u)->not_lying);
    // One that brings the opponent to a height, and one that does not say when.
    CHECK(tox2::yuriAirHit(0xc65u)->level && tox2::yuriAirHit(0xc65u)->level->height == -21.0f &&
          tox2::yuriAirHit(0xc65u)->level->frames == 15u && tox2::yuriAirHit(0xc65u)->not_lying);
    CHECK(!tox2::yuriAirHit(0xc66u)->level && !tox2::yuriAirHit(0xc64u)->level && !tox2::yuriAirHit(0xc65u)->draws_to);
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

// Two whose files do not all find a place in the game's list are not in the program together. The log says why, and the
// chosen one is there.
void roomForBoth() {
    static_assert(tox2::kGuestFilePlaces == (tox2::kRegion.english ? 3864u : 4052u));
    const std::filesystem::path hers = kPartnerFolder, his = tox2::kYuriFolder;
    std::string log;
    const auto run = [&log](std::string_view id, std::size_t places) {
        const std::vector<tox2::GuestFighter> guests = tox2::guestFighters();
        std::string names;
        log = logOf([&] {
            for (const tox2::GuestFighter& guest : tox2::guestsOfRun(guests, *tox2::chooseGuest(guests, id), places))
                names += guest.name + ";";
        });
        return names;
    };
    // His motion, his list, his script and the two files of his sword; one that stands in for the game's, a picture
    // and what is for the runtime add nothing.
    CHECK(run("yuri", 5) == "Yuri;Partner;" && log.empty());
    CHECK(run("yuri", 4) == "Yuri;" && log.contains("Yuri and Partner do not fit together"));
    CHECK(log.contains("add 5 files") && log.contains("room for 4") && log.contains("Only Yuri is in this run"));
    CHECK(run("partner", 4) == "Partner;" && log.contains("Only Partner is in this run"));
    CHECK(run("second", 0) == "Second Guest;" && log.empty());
    writeFile(hers / "BTL_MA_PC_RUT_A_A_02.SFB", 1, 'r');
    writeFile(hers / "GUI_PAR_FACE.TOTEXP", 1, 'g');
    writeFile(hers / "CHR_TEST_A.TOSHPB", 1, 'q');
    CHECK(run("yuri", 6) == "Yuri;Partner;" && run("yuri", 5) == "Yuri;");
    // The tables of the first one are in those of the second one, so they take no place of their own.
    writeFile(hers / "TEST_PAR_1.BTLDB", 1, 't');
    for (const char* name : {"TEST_YUR_1.BTLDB", "TEST_YUR_2.BTLDB"}) writeFile(his / name, 1, 't');
    writePartner(tox2::startTablesNumber(tox2::GuestFighter{}));
    CHECK(run("yuri", 7) == "Yuri;Partner;" && run("yuri", 6) == "Yuri;");
    for (const char* name : {"TEST_YUR_1.BTLDB", "TEST_YUR_2.BTLDB"}) std::filesystem::remove(his / name);
    std::filesystem::remove(hers / "TEST_PAR_1.BTLDB");
    writePartner(tox2::startTablesNumber(tox2::GuestFighter{}));
    // A sword with the same number: the list has a name only once.
    writeFile(hers / "WPN_SWO_918_RUT.CHRDAT", 1, 's');
    CHECK(run("yuri", 99) == "Yuri;" && log.contains("both of them add a file WPN_SWO_918_RUT.CHRDAT"));
    CHECK(run("partner", 99) == "Partner;");
    for (const char* name :
         {"WPN_SWO_918_RUT.CHRDAT", "BTL_MA_PC_RUT_A_A_02.SFB", "GUI_PAR_FACE.TOTEXP", "CHR_TEST_A.TOSHPB"})
        std::filesystem::remove(hers / name);
    CHECK(run("yuri", 5) == "Yuri;Partner;");
}

// A list of what a fight loads ahead: a pack and a file in it for each of the names, both with the same two parts.
std::vector<std::uint8_t> loadListOf(const std::vector<std::string>& names) {
    std::vector<std::uint8_t> list(24);
    const auto lead = [&list](std::size_t at) { put32(list, at, static_cast<std::uint32_t>(list.size() - at)); };
    const auto text = [&list](std::string_view value) {
        list.insert(list.end(), value.begin(), value.end());
        list.push_back(0);
    };
    const auto align = [&list] { list.resize((list.size() + 3) / 4 * 4); };
    const auto entries = [&](std::size_t word, std::string_view ending) {
        align();
        lead(word);
        put32(list, word + 4, static_cast<std::uint32_t>(names.size()));
        const std::size_t first = list.size();
        list.resize(first + 16 * names.size());
        for (std::size_t i = 0; i < names.size(); ++i) {
            const std::size_t at = first + 16 * i;
            lead(at);
            text(names[i] + std::string(ending));
            lead(at + 4);
            text("KIND");
            align();
            lead(at + 8);
            put32(list, at + 12, 2);
            const std::size_t parts = list.size();
            list.resize(parts + 8);
            lead(parts);
            text("ONE");
            lead(parts + 4);
            text("TWO");
        }
    };
    lead(0);
    text("TO11FPS2");
    entries(4, "_PACK");
    lead(12);
    text("a path");
    entries(16, "");
    align();
    return list;
}

void loadLists() {
    const std::vector<std::uint8_t> his = loadListOf({"GAME_1", "GAME_2", "HIS"});
    const std::vector<std::uint8_t> hers = loadListOf({"GAME_1", "HERS_1", "GAME_2", "HERS_2"});
    CHECK(tox2::joinLoadLists(his, his) == his);
    CHECK(tox2::joinLoadLists(his, hers) == loadListOf({"GAME_1", "GAME_2", "HIS", "HERS_1", "HERS_2"}));
    CHECK(tox2::joinLoadLists(his, loadListOf({})) == his);
    // One that is cut off, one that is something else, and nothing.
    CHECK(!tox2::joinLoadLists(his, std::span(hers).first(hers.size() / 2)));
    CHECK(!tox2::joinLoadLists(std::span(his).first(20), his));
    std::vector<std::uint8_t> other = his;
    other[24] = 'X';
    CHECK(!tox2::joinLoadLists(other, his) && !tox2::joinLoadLists(his, {}));
    // A count that no list has.
    other = his;
    put32(other, 8, 0xffffffffu);
    CHECK(!tox2::joinLoadLists(other, his));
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
    roomForBoth();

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
    std::ofstream(theirs / tox2::kYuriAirHits)
            << "c60 10 20\nc61 30 144 40\nc62 30 144 40 air\nc63 1 2 air\nc64 1 2 standing\nc65 1 2 level=-21:15 standing\n"
               "c66 1 2 level=30\n";
    // Without Yuri's sword the index has just room for the files of both.
    std::filesystem::remove(std::filesystem::path(tox2::kYuriFolder) / "WPN_SWO_918_RUT.CHRDAT");
    std::filesystem::remove(std::filesystem::path(tox2::kYuriFolder) / "WPN_SWO_918_RUT_L00.TOSHPS");

    // What a fight loads ahead: his list alone, hers alone although she stands in for nobody, or one list for both.
    const std::vector<std::uint8_t> his = loadListOf({"GAME", "HIS"});
    const std::vector<std::uint8_t> hers = loadListOf({"GAME", "HERS"});
    const auto write = [](const std::filesystem::path& folder, const std::vector<std::uint8_t>& list) {
        std::ofstream(folder / tox2::kLoadList, std::ios::binary)
                << std::string_view(reinterpret_cast<const char*>(list.data()), list.size());
    };
    write(tox2::kYuriFolder, his);
    write(theirs, hers);
    const auto loadedAhead = [](std::vector<tox2::GuestFighter> guests) {
        tox2::setGuestFighters(std::move(guests));
        tox2::forgetGuestFiles();
        std::vector<std::uint8_t> index = makeIndex();
        const std::vector<std::uint8_t> before = index;
        tox2::guestFighterOnHeaderRead(0, index.data(), index.size());
        constexpr std::uint32_t kList = 14;
        // The game's own while none of them is picked.
        CHECK(std::memcmp(index.data() + record(kList), before.data() + record(kList), kRecord) == 0);
        CHECK(tox2::setYuri(true));
        std::vector<std::uint8_t> bytes(get64(index, record(kList)));
        CHECK(tox2::guestFighterRead(get64(index, record(kList) + 16), bytes.data(), bytes.size()) == bytes.size());
        CHECK(tox2::setYuri(false));
        return bytes;
    };
    CHECK(loadedAhead({yuri}) == his);
    CHECK(loadedAhead({second}) == hers);
    CHECK(loadedAhead({yuri, second}) == loadListOf({"GAME", "HIS", "HERS"}));
    std::filesystem::remove(theirs / tox2::kLoadList);
    std::filesystem::remove(std::filesystem::path(tox2::kYuriFolder) / tox2::kLoadList);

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

namespace {

// The list of a cut-in: what a track has between its keys, and the lines that are left out.
void cutInList() {
    std::istringstream file(
            "# a note\nkey 1 0 0 10 -4 1\r\nkey 1 8 0.5 20 -8 3\nkey 1 8 1 0 0 1\nkey 1 4 1 0 0 1\nkey 64 0 1 0 0 1\n"
            "key 2 0 1 0\nkey 3 0 1 0 0 2 -90\nkey 3 4 1 0 0 1 10\n"
            "tint 2 1.96 0.39 0.51 5 16\ntint 3 1 1 1 0 0\ntint 4 1 1\ntint 6 1 1 1 0 16\nscene 1\n"
            "piece 1 2 20  0 100 0 1 5 6 ffffffff  1280 100 0 1 7 8 1c80ff40  640 720 0 0 9 10 000000ff\n"
            "piece 1 2 20  0 100 0 1 5 6 ffffffff  1280 100\n"
            "light 3 0 47  0 0 1 0 0 0 ffffffff  0 0 0 1 0 0 ffffffff  0 0 1 1 0 0 ffffffff\n"
            "piece 64 2 20  0 0 0 0 0 0 0  0 0 0 0 0 0 0  0 0 0 0 0 0 0\n");
    const tox2::CutIn list = tox2::readCutIn(file);
    CHECK(list.pieces.size() == 2 && list.tracks[1].size() == 2 && list.tracks[2].empty());
    if (list.pieces.size() != 2 || list.tracks[1].size() != 2) return;
    CHECK(list.pieces[1].light && !list.pieces[0].light && list.at(3, 2.0f).turn == -40.0f &&
          list.at(1, 2.0f).turn == 0.0f);
    // The looks of the glyphs, and those that say too little or are for no element.
    CHECK(list.glyphs[2] && list.glyphs[2]->tint[0] == 1.96f && list.glyphs[2]->arrow == 5u &&
          list.glyphs[2]->loop == 16.0f);
    CHECK(std::ranges::count_if(list.glyphs, [](const auto& look) { return look.has_value(); }) == 1);
    const tox2::CutInPiece& piece = list.pieces[0];
    CHECK(piece.scene == 1 && piece.track == 1 && piece.from == 2.0f && piece.until == 20.0f);
    CHECK(piece.corners[1].colour == 0x1c80ff40u && piece.corners[2].x == 640.0f);
    CHECK(piece.corners[1].x == 1280.0f && piece.corners[1].spread_y == 1.0f && piece.corners[2].v == 10.0f);
    const tox2::CutInKey half = list.at(1, 4.0f);
    CHECK(half.alpha == 0.25f && half.slide_u == 15.0f && half.slide_v == -6.0f && half.spread == 2.0f);
    CHECK(list.at(1, -1.0f).alpha == 0.0f && list.at(1, 8.0f).alpha == 0.5f && list.at(1, 90.0f).spread == 3.0f);
    CHECK(list.at(2, 5.0f).alpha == 0.0f);
}

// The lines a guest speaks by the motions of their attacks.
void ownLines() {
    std::istringstream file(
            "# a note\n505 122 8 VB01_1201 1/2\r\n505 122 1 VB01_1202 2/2\n0 50 0 VB01_0101\n4d1 102 20\n"
            "4d1 102 6 VB01_WITH_A_LONG_NAME\n4d1 102 6 VB01_1102 4/3\n4d1 102 6 VB01_1102 0/3\n"
            "4d1 102 6 VB01_1102 1\n5f0 124 75 VB01_1103\n5f0 124 0 VB01_1216\n");
    const std::vector<tox2::VoiceLine> lines = tox2::readVoiceLines(file);
    CHECK(lines.size() == 5);
    if (lines.size() != 5) return;
    CHECK(lines[0].attack == 0x505 && lines[0].motion == 122 && lines[0].frame == 8);
    CHECK(lines[0].pick == 1 && lines[0].of == 2 && lines[1].pick == 2);
    CHECK(std::string_view(lines[0].name.data()) == "VB01_1201");
    CHECK(lines[2].attack == 0 && lines[2].pick == 1 && lines[2].of == 1);

    tox2::Speech speech;
    const auto says = [&](std::uint32_t attack, std::uint32_t motion, float time, std::uint32_t draw = 0) {
        const auto line = speech.frame(lines, attack, motion, time, draw);
        return line ? std::string(line->name.data()) : std::string();
    };
    // The number of the first frame chooses, and each line comes once, also when its frame falls between two.
    CHECK(says(0x505, 122, 0.0f, 4).empty() && says(0x505, 122, 7.5f, 1).empty());
    CHECK(says(0x505, 122, 8.5f, 1) == "VB01_1201" && says(0x505, 122, 8.5f, 1).empty());
    CHECK(says(0x505, 122, 9.5f, 1).empty());
    // The same motion once more, and now the other one is chosen.
    CHECK(says(0x505, 122, 0.0f, 5).empty() && says(0x505, 122, 1.0f) == "VB01_1202");
    CHECK(says(0x505, 122, 20.0f).empty());
    // A line in the first frame, for every attack with that motion; another attack with the first motion has none.
    CHECK(says(0x583, 50, 0.0f) == "VB01_0101" && says(0x583, 50, 0.0f).empty() && says(0x583, 50, 1.0f).empty());
    CHECK(says(0x4d0, 122, 0.0f).empty() && says(0x4d0, 122, 30.0f).empty());
    // What a motion has not come to stays unsaid when another one takes its place.
    CHECK(says(0x5f0, 124, 0.0f) == "VB01_1216" && says(0x5f0, 124, 60.0f).empty() && says(0x5f0, 154, 80.0f).empty());

    // Each of three is chosen about as often, and the players do not choose together.
    std::array<int, 3> chosen{};
    int alike = 0;
    for (std::uint32_t frame = 0; frame < 3000; ++frame) {
        ++chosen[tox2::voiceDraw(frame, 0) % 3];
        alike += tox2::voiceDraw(frame, 0) % 3 == tox2::voiceDraw(frame, 1) % 3 ? 1 : 0;
    }
    for (const int times : chosen) CHECK(times > 900 && times < 1100);
    CHECK(alike > 900 && alike < 1100);
}

// How the picture looks during a mystic arte.
void sceneLook() {
    std::istringstream file(
            "# a note\nglow 2 1 1 1 0.25\r\nglow 5 0.5 0.75 1 1\nglow 9 1 1 1 1\nglow 3 1 1\nat 10 10 again 0.6 20\n"
            "at 10 0 glow 1 0\nat 10 0 size 1.25 0\nat 11 30 size 1.75 4\nat 11 30 again 0.8 0\nat 11 60 again 0\n"
            "at 11 9 other 1 1\n");
    const tox2::SceneLookList list = tox2::readSceneLook(file);
    CHECK(list.orders.size() == 5 && list.glows[0].width == 2.0f && list.glows[1].width == 5.0f);
    tox2::SceneLook look;
    const auto near = [](float a, float b) { return std::fabs(a - b) < 0.001f; };
    tox2::PictureLook now = look.frame(list, 10, 0.0f);
    CHECK(near(now.glows[0].strength, 0.25f) && near(now.glows[1].color[1], 0.75f) && now.again == 0.0f);
    CHECK(near(now.size, 1.25f) && now.shows());
    for (float frame = 1.0f; frame <= 20.0f; frame += 1.0f) now = look.frame(list, 10, frame);
    CHECK(near(now.again, 0.3f));
    for (float frame = 21.0f; frame <= 200.0f; frame += 1.0f) now = look.frame(list, 10, frame);
    CHECK(near(now.again, 0.6f));
    // The next motion goes on with it.
    now = look.frame(list, 11, 0.0f);
    CHECK(near(now.again, 0.6f) && near(now.size, 1.25f) && near(now.glows[0].strength, 0.25f));
    now = look.frame(list, 11, 30.0f);
    CHECK(near(now.again, 0.8f) && near(now.size, 1.25f));
    now = look.frame(list, 11, 32.0f);
    CHECK(near(now.size, 1.5f));
    now = look.frame(list, 11, 40.0f);
    CHECK(near(now.size, 1.75f));
    CHECK(!tox2::SceneLook{}.frame(list, 9, 5.0f).shows() && !tox2::SceneLook{}.frame({}, 10, 5.0f).shows());
    // The map gets dark within ten frames and is as always twenty after.
    tox2::DarkField field;
    field.frame(false);
    CHECK(!field.shown() && field.color() == (std::array{1.0f, 1.0f, 1.0f}));
    for (int i = 0; i < 12; ++i) field.frame(true);
    CHECK(field.shown() && field.color()[0] < 0.2f && field.color()[2] > field.color()[1] && field.color()[2] < 0.4f);
    for (int i = 0; i < 18; ++i) field.frame(false);
    CHECK(field.shown() && field.color()[0] > 0.8f);
    for (int i = 0; i < 4; ++i) field.frame(false);
    CHECK(!field.shown() && field.color() == (std::array{1.0f, 1.0f, 1.0f}));
    // That of the cast's mystic artes comes and goes softly, and there is nothing of it before and after.
    tox2::CastLook cast;
    CHECK(!cast.frame(false).shows());
    float before = 0.0f;
    for (int i = 0; i < 30; ++i) {
        const tox2::PictureLook shown = cast.frame(true);
        CHECK(shown.shows() && shown.again == 0.0f && shown.glows[1].strength >= before);
        before = shown.glows[1].strength;
    }
    CHECK(before == cast.frame(true).glows[1].strength);
    for (int i = 0; i < 39; ++i) CHECK(cast.frame(false).shows());
    for (int i = 0; i < 2; ++i) cast.frame(false);
    CHECK(!cast.frame(false).shows());
}

// The list of a mystic arte that is a scene of its own, and what its camera shows.
void sceneList() {
    std::istringstream file(
            "# a note\nmotion 171\nmoves 40\r\nshows 80\nfalls 700\nends 730\nfades 750\nstands 60\nhit 597\nhit 589\n"
            "cut 100\nshot 100 0 50 -500 180 0 0 30\nshot 80 -200 80 -2300 90 10 0 20\nshot 90 -300 90 -2300 100 0 2 20\n"
            "shot 110 0 50\nother 5\nway 100 0 0 0\nway 76 1 0 -2000\nway 86 1 10 -3000\n");
    const tox2::GuestScene scene = tox2::readGuestScene(file);
    const auto near = [](float a, float b) { return std::fabs(a - b) < 0.01f; };
    constexpr float kDegree = std::numbers::pi_v<float> / 180.0f;
    CHECK(scene.there() && scene.motion == 171u && scene.moves == 40.0f && scene.shows == 80.0f &&
          scene.falls == 700.0f);
    CHECK(scene.ends == 730.0f && scene.fades == 750.0f && scene.stands == 60.0f && scene.shots.size() == 3u);
    CHECK(scene.hits == (std::vector<float>{589.0f, 597.0f}) && near(scene.share(), 0.5f));
    // Evenly between two entries, but not over a cut, and the first and the last one stay.
    CHECK(near(scene.at(85.0f).eye[0], -250.0f) && near(scene.at(85.0f).turn, 95.0f * kDegree));
    CHECK(near(scene.at(85.0f).tilt, 5.0f * kDegree) && near(scene.at(85.0f).roll, 1.0f * kDegree));
    CHECK(near(scene.at(99.0f).eye[2], -2300.0f) && near(scene.at(100.0f).eye[2], -500.0f));
    CHECK(near(scene.at(20.0f).eye[0], -200.0f) && near(scene.at(900.0f).lens, 30.0f * kDegree));
    CHECK(!tox2::GuestScene{}.there());
    // And the guest's place, which is the spot until the first entry.
    CHECK(scene.placeAt(75.0f) == (std::array<float, 3>{}) && scene.placeAt(76.0f)[2] == -2000.0f);
    CHECK(near(scene.placeAt(81.0f)[2], -2500.0f) && near(scene.placeAt(81.0f)[1], 5.0f));
    CHECK(scene.placeAt(99.0f)[2] == -3000.0f && scene.placeAt(400.0f)[2] == 0.0f);
    // The game's camera stands at its distance from what it looks at. Whoever looks along -z has their side along x.
    const auto eyeOf = [](const tox2::CameraView& view) {
        const float flat = view.distance * std::cos(view.pitch);
        return std::array<float, 3>{view.at[0] + flat * std::sin(view.yaw),
                                    view.at[1] - view.distance * std::sin(view.pitch),
                                    view.at[2] + flat * std::cos(view.yaw)};
    };
    tox2::CameraView view = tox2::sceneView(scene.at(80.0f), {10.0f, 5.0f, 20.0f}, 0.0f);
    std::array<float, 3> eye = eyeOf(view);
    const auto about = [](float a, float b) { return std::fabs(a - b) < 0.1f; };  // the program has a sine of its own
    CHECK(about(eye[0], -190.0f) && about(eye[1], 85.0f) && about(eye[2], 2320.0f));
    CHECK(view.at[0] < eye[0] && view.at[1] > eye[1]);  // a turn by 90 looks along -x
    // Turned by a quarter: ahead is along -x, the side along -z.
    view = tox2::sceneView(scene.at(100.0f), {}, 90.0f * kDegree);
    eye = eyeOf(view);
    CHECK(about(eye[0], 500.0f) && about(eye[1], 50.0f) && about(eye[2], 0.0f) && view.at[0] > eye[0]);
}

}  // namespace

namespace {

// Fighter files: one with the files of Yuri's folder, one of another guest with a costume pack, and some that are not
// to be taken.
struct Part {
    std::string name;
    std::string bytes;
    bool deflated = false;
};

void put(std::string& to, std::uint64_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) to += static_cast<char>(value >> (8 * i));
}

// Without the check sums over the single files, which the reader leaves to the number in the manifest.
void writeZip(const std::filesystem::path& path, const std::vector<Part>& parts) {
    std::string file;
    std::string list;
    for (const Part& part : parts) {
        std::string stored = part.bytes;
        if (part.deflated) {  // one block that is not compressed, which is a deflate stream all the same
            stored = '\1';
            put(stored, part.bytes.size(), 2);
            put(stored, ~part.bytes.size(), 2);
            stored += part.bytes;
        }
        std::string about;
        put(about, 20, 2);  // the version needed
        put(about, 0, 2);
        put(about, part.deflated ? 8 : 0, 2);
        put(about, 0, 8);  // time, date and check sum
        put(about, stored.size(), 4);
        put(about, part.bytes.size(), 4);
        put(about, part.name.size(), 2);
        const std::size_t at = file.size();
        put(file, 0x04034b50, 4);
        file += about;
        put(file, 4, 2);  // an extra field that the list does not have
        file += part.name + "more" + stored;
        put(list, 0x02014b50, 4);
        put(list, 20, 2);
        list += about;
        put(list, 0, 2 + 2 + 2);  // extra field, comment and disk
        put(list, 0, 2 + 4);      // attributes
        put(list, at, 4);
        list += part.name;
    }
    const std::size_t at = file.size();
    file += list;
    put(file, 0x06054b50, 4);
    put(file, 0, 4);
    put(file, parts.size(), 2);
    put(file, parts.size(), 2);
    put(file, list.size(), 4);
    put(file, at, 4);
    put(file, 0, 2);
    std::ofstream(path, std::ios::binary) << file;
}

std::string sha256Of(const std::string& bytes, bool digits) {
    tox2::crypto::Sha256Digest sum{};
    CHECK(tox2::crypto::sha256(std::span(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()), sum));
    if (!digits) return {sum.begin(), sum.end()};
    std::string text;
    for (const std::uint8_t byte : sum) text += std::format("{:02x}", byte);
    return text;
}

std::string manifestFor(std::string_view id, std::vector<Part> parts, std::string_view game = "BLJS10188") {
    std::ranges::sort(parts, {}, &Part::name);
    std::string whole;
    for (const Part& part : parts) {
        whole += part.name + '\0';
        put(whole, part.bytes.size(), 8);
        whole += sha256Of(part.bytes, false);
    }
    return std::format(R"({{"format": 1, "fighter_id": "{}", "display_name": "Somebody", "version": "1.0",)"
                       R"( "base_slot_id": 9, "game_id": "{}", "content_sha256": "{}"}})",
                       id, game, sha256Of(whole, true));
}

void writeFighter(const std::filesystem::path& path, std::string_view id, std::vector<Part> parts,
                  std::string_view game = "BLJS10188") {
    parts.insert(parts.begin(), {.name = "manifest.json", .bytes = manifestFor(id, parts, game)});
    writeZip(path, parts);
}

std::string textOf(const std::filesystem::path& path) {
    const auto bytes = tox2::host::readFile(path);
    return bytes ? std::string(bytes->begin(), bytes->end()) : "(none)";
}

void fighterFiles() {
    namespace host = tox2::host;
    const std::filesystem::path mods = std::filesystem::absolute("fighter files");
    std::filesystem::remove_all(mods);
    // Nothing there: as if there were no such thing.
    tox2::loadFighterPackages(mods, "BLJS10188");
    CHECK(tox2::fighterPackages().ready.empty() && tox2::fighterPackages().refused.empty());
    CHECK(tox2::rosterId(tox2::fighterPackages().ready).empty());
    std::filesystem::create_directories(mods);

    const std::vector<Part> pack{{.name = "bin/guest.txt", .bytes = "name=Packed\r\nrun=540\r\n", .deflated = true},
                                 {.name = "bin/artes.txt", .bytes = "505 0 Packed Arte\n"},
                                 {.name = "hdd/191/FILEHEADER.EDAT", .bytes = "index"},
                                 {.name = "hdd/191/TLFILE.EDAT", .bytes = "0123456789", .deflated = true}};
    writeFighter(mods / "packed.zip", "packed", pack);
    std::vector<Part> his;
    for (const auto& item : std::filesystem::directory_iterator(tox2::kYuriFolder)) {
        std::ifstream file(item.path(), std::ios::binary);
        his.push_back({.name = "bin/" + item.path().filename().string(),
                       .bytes = {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()}});
    }
    writeFighter(mods / "Yuri Copy.FIGHTER", "yuri", his);
    // Those that stay out, each with its reason.
    writeFighter(mods / "z twice.fighter", "yuri", pack);
    writeFighter(mods / "z pack.fighter", "third", pack);
    writeFighter(mods / "american.fighter", "american", pack, "BLUS31397");
    writeFighter(mods / "name.fighter", "Other Name", pack);
    writeFighter(mods / "outside.fighter", "outside", {{.name = "bin/../../x", .bytes = "x"}});
    writeFighter(mods / "nothing.fighter", "nothing", {{.name = "hdd/191/FILEHEADER.EDAT", .bytes = "index"}});
    writeFighter(mods / "number.fighter", "number",
                 {{.name = "bin/guest.txt", .bytes = "x"}, {.name = "hdd/7/FILEHEADER.EDAT", .bytes = "index"}});
    std::vector<Part> changed = pack;
    changed.insert(changed.begin(), {.name = "manifest.json", .bytes = manifestFor("changed", pack)});
    changed[2].bytes = "505 1 Packed Arte\n";
    writeZip(mods / "changed.fighter", changed);
    writeZip(mods / "plain.zip", {{.name = "holiday.txt", .bytes = "sun"}});
    std::ofstream(mods / "short.fighter", std::ios::binary) << "PK";
    std::ofstream(mods / "readme.txt") << "no fighter";
    const std::string log = logOf([&mods] { tox2::loadFighterPackages(mods, "BLJS10188"); });
    const tox2::FighterPackages& all = tox2::fighterPackages();
    CHECK(all.ready.size() == 2 && all.refused.size() == 10);
    const auto refused = [&all](std::string_view file, std::string_view why) {
        const auto at = std::ranges::find(all.refused, file, &tox2::RefusedPackage::file);
        return at != all.refused.end() && at->why.contains(why);
    };
    CHECK(refused("z twice.fighter", "Yuri Copy.FIGHTER already") && refused("z pack.fighter", "same number"));
    CHECK(refused("american.fighter", "from the American copy, and this game is from the Japanese copy") &&
          refused("name.fighter", "who it is"));
    CHECK(refused("outside.fighter", "does not belong") && refused("nothing.fighter", "no files of a fighter"));
    CHECK(refused("number.fighter", "does not belong") && refused("changed.fighter", "make it again"));
    CHECK(refused("plain.zip", "manifest.json") && refused("short.fighter", "damaged"));
    CHECK(!log.contains(mods.string()));  // no path of this PC in the log
    if (all.ready.size() != 2) return;
    const tox2::FighterPackage packed = all.ready[0];
    CHECK(packed.id == "packed" && packed.version == "1.0" && packed.packs == std::vector<std::uint32_t>{191});
    CHECK(all.ready[1].id == "yuri" && all.ready[1].packs.empty() && all.ready[1].content.size() == 64);
    CHECK(tox2::fighterPacksBelongTo("BLJS10188") && !tox2::fighterPacksBelongTo("BLJS10188_INSTALL"));
    // Eight digits, whatever the order, and others for other fighters.
    const std::string roster = tox2::rosterId(all.ready);
    CHECK(roster.size() == 8 && roster != tox2::rosterId(std::span(all.ready).first(1)));
    CHECK(tox2::rosterId(std::vector<tox2::FighterPackage>{all.ready[1], all.ready[0]}) == roster);

    CHECK(all.roster == roster && log.contains("VERSUS: Roster Sync ID: " + roster));
    CHECK(tox2::rosterText(roster) == "Roster Sync ID: " + roster);
    CHECK(tox2::rosterText(roster, "") == "Roster Sync ID: " + roster + ", theirs: none");
    const std::vector<std::string> lines = tox2::fighterLines(all);
    CHECK(lines.size() == 3 && lines[0] == "Your fighters: Somebody, Somebody. Roster Sync ID: " + roster);
    CHECK(lines[1].starts_with("Left out: ") && tox2::fighterLines({}).empty());

    // The files in them, as if they lay in folders; read only, and small and large letters are the same.
    CHECK(textOf(packed.pack(191) / "TLFILE.EDAT") == "0123456789" &&
          textOf(packed.files() / "ARTES.TXT").size() == 18);
    CHECK(textOf(packed.files() / "nothing.txt") == "(none)" && textOf(packed.pack(190) / "TLFILE.EDAT") == "(none)");
    for (const char* name : {"FILEHEADER.EDAT", "TLFILE.EDAT"}) {
        auto file = host::File::open(packed.pack(191) / name, true, false, host::OpenMode::OpenExisting);
        std::array<std::uint8_t, 8> bytes{};
        CHECK(file && file->seek(3, 0) == std::uint64_t{3} && file->read(bytes.data(), 2) == std::uint64_t{2});
        CHECK(bytes[0] == (name[0] == 'F' ? 'e' : '3') && bytes[1] == (name[0] == 'F' ? 'x' : '4') && bytes[2] == 0);
        const std::uint64_t rest = name[0] == 'F' ? 0 : 5;
        CHECK(file && file->read(bytes.data(), bytes.size()) == rest &&
              file->read(bytes.data(), 1) == std::uint64_t{0});
        CHECK(file && file->info() && file->info()->size == rest + 5);
    }
    CHECK(!host::File::open(packed.files() / "artes.txt", true, true, host::OpenMode::OpenExisting));
    CHECK(host::pathKind(packed.pack(191)) == host::PathKind::Directory);
    const auto listed = host::listDirectory(packed.file);
    CHECK(listed && listed->size() == 2);

    // The fighter in the file goes before the folder with the same id. Everything they have reads the same.
    const std::vector<tox2::GuestFighter> guests = tox2::guestFighters();
    CHECK(guests.size() >= 2 && guests[0].isYuri() && guests[0].packaged == all.ready[1].files());
    const auto other = std::ranges::find(guests, "packed", &tox2::GuestFighter::id);
    CHECK(other != guests.end() && other->name == "Packed" && other->run == 540.0f);
    CHECK(tox2::startTablesNumber(guests[0]) == tox2::startTablesNumber(tox2::GuestFighter{}));
    const auto served = [](const tox2::GuestFighter& guest) {
        tox2::setGuestFighters({guest});
        tox2::forgetGuestFiles();
        std::vector<std::uint8_t> index = makeIndex();
        tox2::guestFighterOnHeaderRead(0, index.data(), index.size());
        CHECK(tox2::yuriAvailable() && tox2::setYuri(true));
        std::vector<std::uint8_t> all_bytes = index;
        for (std::uint32_t i = 0; i < kFiles; ++i) {
            std::vector<std::uint8_t> bytes(get64(index, record(i)));
            if (tox2::guestFighterRead(get64(index, record(i) + 16), bytes.data(), bytes.size()))
                all_bytes.insert(all_bytes.end(), bytes.begin(), bytes.end());
        }
        CHECK(tox2::setYuri(false));
        CHECK(tox2::readYuriArtes().size() == 9);
        return all_bytes;
    };
    CHECK(served(guests[0]) == served(tox2::GuestFighter{}));
    tox2::setGuestFighters({tox2::GuestFighter{}});
    tox2::forgetGuestFiles();

    // Another outfit in the costume pack, or another list of what is loaded ahead, is no other fighter; one more line
    // in a file of their own is.
    const auto rosterWith = [&mods](std::vector<Part> parts) {
        const std::filesystem::path folder = mods / "one";
        std::filesystem::create_directories(folder);
        writeFighter(folder / "one.fighter", "one", std::move(parts));
        tox2::loadFighterPackages(folder, "BLJS10188");
        CHECK(tox2::fighterPackages().ready.size() == 1);
        return tox2::fighterPackages().roster;
    };
    const std::string first = rosterWith(pack);
    std::vector<Part> other_parts = pack;
    other_parts[3].bytes += "one outfit more";
    other_parts.push_back({.name = "bin/" + std::string(tox2::kLoadList), .bytes = "list"});
    CHECK(first.size() == 8 && rosterWith(other_parts) == first);
    other_parts[1].bytes += "506 1 One More\n";
    CHECK(rosterWith(other_parts) != first);
    tox2::loadFighterPackages(mods / "nowhere", {});
    CHECK(textOf(packed.files() / "artes.txt") == "(none)" && tox2::guestFighters()[0].packaged.empty());
}

}  // namespace

int main() {
    ownLines();
    cutInList();
    sceneLook();
    sceneList();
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
    // For the runtime alone, like the other lists: no file of the archive that would have to be in the index.
    std::ofstream(std::filesystem::path(tox2::kYuriFolder) / tox2::kGuestLines) << "505 122 8 VB01_1201\n";
    std::ofstream(std::filesystem::path(tox2::kYuriFolder) / tox2::kSceneLook) << "glow 1 1 1 1 1\n";
    std::ofstream(std::filesystem::path(tox2::kYuriFolder) / tox2::kGuestScene) << "motion 171\n";
    std::ofstream(std::filesystem::path(tox2::kYuriFolder) / tox2::kGuestCamera) << "cut 60\n";
    std::ofstream(std::filesystem::path(tox2::kYuriFolder) / tox2::kYuriArtes)
            << "limits opener\n505 0 First Arte\n# note\n4d2 17 No Such Slot\n5f0 2\n4d2 3 tp=12 element=0 air=1 Second Arte\n"
               "508 12 tp=x Third\n4d1 16 Unassigned of=4d2 weapon=0 stun=0 of=508 range=150\n"
               "5e6 3 burst=1 Fourth\n5e7 16 burst=5 Fifth\n5e8 16 burst=0 Sixth\n5e9 16 burst=6 Seventh\n"
               "5ea 16 chase=1 Eighth\n";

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
    CHECK(artes.size() == 9);
    if (artes.size() == 9) {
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
        // Bursts and altered artes are none to pick, and neither are the moves of a chase.
        CHECK(artes[4].burst == tox2::BurstElement::Plain && artes[5].burst == tox2::BurstElement::Flood);
        CHECK(!artes[0].burst && !artes[6].burst && !artes[7].burst);
        for (std::size_t i = 0; i < artes.size(); ++i)
            CHECK(tox2::isRegularArte(artes[i]) == (i < 3 || i == 6 || i == 7));
    }

    CHECK(!tox2::yuriAvailable());
    CHECK(!tox2::setYuri(true));
    // Each release names its tables the same way everywhere, and gives none of its own texts away.
    for (const tox2::Region& region : {tox2::kJapan, tox2::kNorthAmerica}) {
        CHECK(region.guest_texts[0] == std::format("${:08X}.{}", region.arte_names, region.texts));
        for (const char* name : region.guest_texts) CHECK(std::string_view(name).ends_with(region.texts));
        CHECK(!std::ranges::contains(region.unread_texts, region.texts, &tox2::Region::UnreadTexts::extension));
    }
    // Without enough texts to take the entries of, there is no room for his own files: nothing is changed.
    // The texts of the other languages stay.
    constexpr std::array<std::array<const char*, 2>, 2> kOthers{{{"SDBJPN", "SDBENG"}, {"SDBFRA", kOtherText}}};
    for (const std::array<const char*, 2>& others : kOthers) {
        std::vector<std::uint8_t> full = makeIndex();
        for (std::size_t i = 0; i < others.size(); ++i)
            std::memcpy(full.data() + record(kFirstText + i) + 28, others[i], 6);
        const std::vector<std::uint8_t> full_before = full;
        const std::string log = logOf([&] { tox2::guestFighterOnHeaderRead(0, full.data(), full.size()); });
        CHECK(!tox2::yuriAvailable() && full == full_before);
        CHECK(log.contains("Yuri: not to be picked: 5 files to add, and the game's list has room for 4"));
    }
    // Nor is there anything to do for a name that the game has itself.
    {
        std::vector<std::uint8_t> taken = makeIndex();
        put32(taken, 40, tox2::archiveNameHash("BTL_MA_PC_YUR_A_A_02.SFB"));  // the first name in the list
        const std::vector<std::uint8_t> taken_before = taken;
        const std::string log = logOf([&] { tox2::guestFighterOnHeaderRead(0, taken.data(), taken.size()); });
        CHECK(!tox2::yuriAvailable() && taken == taken_before);
        CHECK(log.contains("the game has a file BTL_MA_PC_YUR_A_A_02.SFB already"));
    }

    // An index that ends before its file records, and one that is too short to say where they begin.
    for (const std::size_t bytes : {kFileArray - 1, std::size_t{16}}) {
        std::vector<std::uint8_t> part = makeIndex();
        part.resize(bytes);
        const std::vector<std::uint8_t> part_before = part;
        tox2::guestFighterOnHeaderRead(0, part.data(), part.size());
        CHECK(!tox2::yuriAvailable() && part == part_before);
    }

    const std::vector<std::uint8_t> disc = makeIndex();
    std::vector<std::uint8_t> index = disc;
    const std::string first_log = logOf([&] { tox2::guestFighterOnHeaderRead(0, index.data(), index.size()); });
    CHECK(tox2::yuriAvailable() && !tox2::yuriActive());
    CHECK(first_log.contains("Yuri: 5 files added to the game's list, which has room for 6"));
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
    fighterFiles();
    loadLists();
    twoGuests();
    tables();
    oneWeapon();

    std::printf("guest fighter tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
