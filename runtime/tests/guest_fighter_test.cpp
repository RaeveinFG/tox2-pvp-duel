// Tests for the file swap behind Yuri's pick (core/guest_fighter.h), on a made-up archive index.

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <new>
#include <optional>
#include <string>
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
// whose name is not known, and texts the game never reads.
constexpr std::uint32_t kTableHash = 0x0badcafeu;
constexpr std::array<const char*, 7> kNames{"CHR_TEST_A.TOSHPB", "CHR_TEST_A.TOSHPS", "OTHER.TOSHPB",  "UNKNOWN.BTLDB",
                                            "TEXTS_A.SDBPOR",    "TEXTS_B.SDBPOR",    "TEXTS_C.SDBPOR"};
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

// The game's arte table with one of Ludger's artes, made up in otherwise empty guest memory.
void arteRows() {
    constexpr std::uint32_t kTables = 0x01200000u;  // a variable of the program, not on the heap
    constexpr std::uint32_t kRows = 0x30001000u;
    constexpr std::uint32_t kRow = 0x30010000u;
    constexpr std::uint32_t kText = 0x30011000u;
    constexpr std::size_t kSpace = 0x30020000u;
    // Only the pages written to are ever backed by memory.
    const auto free_space = [](std::uint8_t* p) { ::operator delete(p); };
    const std::unique_ptr<std::uint8_t, decltype(free_space)> memory(static_cast<std::uint8_t*>(::operator new(kSpace)),
                                                                     free_space);
    std::uint8_t* base = memory.get();
    std::memset(base + 0x010aeb54u, 0, 4);
    std::memset(base + kTables, 0, 16);
    std::memset(base + 0x30000000u, 0, 0x20000);
    tox2::setYuriArteRows(base, true);  // before the game has its table
    tox2Write32(base, 0x010aeb54u, kTables);
    tox2Write32(base, kTables + 8u, kRows);
    tox2Write32(base, kRows + 0x4d2u * 4u, kRow);
    const std::array<const char*, 3> keys{"STR_BTL_MA_PC_RUT_A_A_02_NAME", "STR_BTL_MA_PC_RUT_A_A_02_NAME2",
                                          "STR_BTL_MA_PC_RUT_A_A_02_EXPL"};
    tox2Write32(base, kRow, 0x4d2u);
    tox2Write32(base, kRow + 7u * 4u, 5u);  // earth
    tox2Write32(base, kRow + 12u * 4u, 8u);
    tox2Write32(base, kRow + 2u * 4u, 3u);       // an arcane arte
    tox2Write32(base, kRow + 9u * 4u, 4u);       // charged
    tox2Write32(base, kRow + 11u * 4u, 65536u);  // may start while the fighter is being hit
    for (std::uint32_t i = 0; i < 3u; ++i) {
        const std::uint32_t at = kText + i * 0x40u;
        std::strcpy(reinterpret_cast<char*>(base) + at, keys[i]);
        tox2Write32(base, kRow + (25u + i) * 4u, at - (kRow + (25u + i) * 4u));
    }
    const std::vector<std::uint8_t> own(base + kRow, base + kText + 0x100u);

    CHECK(!tox2::yuriAirHit(0xb33u));
    // Without his text tables the arte keeps the texts of Ludger's: the game stops at a key that has none.
    tox2::setYuriArteRows(base, true);
    CHECK(tox2Read32(base, kRow + 12u * 4u) == 12u);
    CHECK(std::strcmp(reinterpret_cast<char*>(base) + kText, keys[0]) == 0);
    CHECK(tox2::yuriTextKey("STR_CHARACTER_RUT").empty());
    for (const char* name : {"$009A5B1D.SDBJPN", "$F09228E2.SDBJPN", "$FAB9B332.SDBJPN"})
        writeFile(std::filesystem::path(tox2::kYuriFolder) / name, 16, 't');
    tox2::setYuriArteRows(base, true);
    const std::optional<tox2::AirHit> air = tox2::yuriAirHit(0xb33u);
    CHECK(air && air->push == 160.0f && air->lift == -300.0f);
    CHECK(!tox2::yuriAirHit(0x50bu) && !tox2::yuriAirHit(0x777u));  // a line without a lift, a record that is not there
    CHECK(tox2::yuriTextKey("STR_CHARACTER_RUT") == "STR_CHARACTER_YUR");
    CHECK(tox2::yuriTextKey("STR_BTL_UNIT_PC_RUT_NAME") == "STR_BTL_UNIT_PC_YUR_NAME");
    CHECK(tox2::yuriTextKey("STR_CHARACTER_JUR").empty() && tox2::yuriTextKey("").empty());
    CHECK(tox2Read32(base, kRow + 12u * 4u) == 12u);                                            // TP
    CHECK(tox2Read32(base, kRow + 7u * 4u) == 0u && tox2Read32(base, kRow + 8u * 4u) == 64u);   // no element
    CHECK(tox2Read32(base, kRow + 5u * 4u) == 2u && tox2Read32(base, kRow + 6u * 4u) == 100u);  // in the air too
    CHECK(tox2Read32(base, kRow + 2u * 4u) == 2u && tox2Read32(base, kRow + 9u * 4u) == 0u);    // a plain arte
    CHECK(tox2Read32(base, kRow + 11u * 4u) == 0u && tox2Read32(base, kRow + 14u * 4u) == 0x3f800000u);
    CHECK(std::strcmp(reinterpret_cast<char*>(base) + kText, "STR_BTL_MA_PC_YUR_A_A_02_NAME") == 0);
    CHECK(std::strcmp(reinterpret_cast<char*>(base) + kText + 0x80, "STR_BTL_MA_PC_YUR_A_A_02_EXPL") == 0);
    tox2::setYuriArteRows(base, true);  // a rematch: nothing is taken for Ludger's own that is not
    tox2::setYuriArteRows(base, false);
    CHECK(std::equal(own.begin(), own.end(), base + kRow));
    CHECK(tox2::yuriTextKey("STR_CHARACTER_RUT").empty() && !tox2::yuriAirHit(0xb33u));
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

}  // namespace

int main() {
    const auto folder = std::filesystem::temp_directory_path() / "tox2_guest_fighter_test";
    std::filesystem::remove_all(folder / tox2::kYuriFolder);  // arteRows() of an earlier run left files there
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

    // A sword: files the archive does not have, one of them with nothing in it.
    CHECK(tox2::yuriSwordModel(918) == "WPN_SWO_918_RUT" && tox2::yuriSwordModel(900) == "WPN_SWO_900_RUT");
    writeFile(std::filesystem::path(tox2::kYuriFolder) / "WPN_SWO_918_RUT.CHRDAT", 200, 'c');
    writeFile(std::filesystem::path(tox2::kYuriFolder) / "WPN_SWO_918_RUT_L00.TOSHPS", 0, ' ');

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
    // Without enough texts to take the entries of, there is no room for the sword: nothing is changed.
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
    // So is the sword, under its own name. It took the entries of two of the texts, the other files kept theirs.
    int texts = 0;
    for (std::uint32_t i = 0; i < kFiles; ++i) {
        const std::uint32_t hash = i == 3 ? kTableHash : tox2::archiveNameHash(kNames[i]);
        const std::optional<std::size_t> at = lookUp(index, hash);
        if (i >= 4) {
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
    const std::vector<std::uint8_t> original = index;

    CHECK(tox2::setYuri(true) && tox2::yuriActive() && tox2::yuriFilesIdle());
    CHECK(get64(index, record(0)) == 300 && get64(index, record(0) + 8) == 300);
    CHECK(get64(index, record(1)) == 128 && get64(index, record(1) + 8) == 128);
    CHECK(std::memcmp(index.data() + record(2), original.data() + record(2), kRecord) == 0);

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
    arteRows();

    std::printf("guest fighter tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
