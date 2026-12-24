#include "core/guest_fighter.h"

#include <algorithm>
#include <array>
#include <bit>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "core/log.h"
#include "tox2/ppu.h"

namespace tox2 {
namespace {

// Past the drawn labels of core/versus_labels.cpp (0x400000000).
constexpr std::uint64_t kVirtualBase = 0x500000000ull;
// The archive aligns its files to 128 bytes; the replacements keep that.
constexpr std::uint64_t kAlign = 128;
// FILEHEADER.TOFHDB: see core/versus_labels.cpp. The hash table is sorted by hash. Each record also has the hash and,
// as text, the extension.
constexpr std::size_t kSlotArray = 40;
constexpr std::size_t kSlotBytes = 8;
constexpr std::size_t kFileArray = 1754608;
constexpr std::size_t kFileRecord = 40;
constexpr std::size_t kPlaceBytes = 24;  // length, stored length, offset
constexpr std::size_t kHashAt = 24;
constexpr std::size_t kExtensionAt = 28;
constexpr std::size_t kExtensionBytes = 10;
// The game's Portuguese texts, about a thousand files the Japanese release never reads.
constexpr std::string_view kUnusedExtension = "SDBPOR";
// How the names of Yuri's sword models start, see yuriSwordModel().
constexpr std::string_view kSwordModels = "WPN_SWO_9";
constexpr std::uint32_t kFirstSword = 900;
constexpr std::uint32_t kLastSword = 999;
// The files the game reads once, at its start.
constexpr std::array<std::string_view, 3> kReadAtStart{"BTLDB", "SDBJPN", "TSDSE3"};

using Place = std::array<std::uint8_t, kPlaceBytes>;

struct Replacement {
    std::uint32_t hash = 0;
    std::string extension;
    std::string name;
    bool at_start = false;  // see kReadAtStart
    bool added = false;     // a file the archive does not have
    bool logged = false;
    std::uint64_t offset = 0;
    std::vector<std::uint8_t> bytes;
};
// A picture the game holds in video memory from its start on.
struct Picture {
    std::uint32_t hash = 0;
    std::string name;
    std::vector<std::uint8_t> yuri;
    std::vector<std::uint8_t> own;     // the game's, read when it is first needed
    std::optional<std::size_t> place;  // in video memory, once it was found there
};
struct Entry {
    std::uint8_t* record = nullptr;
    Place own{};
    Place yuri{};
};

std::mutex g_mutex;
bool g_loaded = false;
std::vector<Replacement> g_files;
std::vector<Picture> g_pictures;
// One list per copy of the index the game has read (it reads the disc's and the installed one).
std::vector<std::vector<Entry>> g_indexes;
std::atomic<bool> g_active{false};
std::optional<std::chrono::steady_clock::time_point> g_last_read;  // of any replacement file

// A row of the game's arte table that holds Yuri's texts and numbers now, with the words it had before.
constexpr std::size_t kArteRowWords = 28;
struct ArteRow {
    std::uint32_t address = 0;
    std::array<std::uint32_t, kArteRowWords> own{};
};
std::vector<ArteRow> g_arte_rows;
// The artes in that table, for the rules that ask about them, and the rule for the altered ones.
std::vector<YuriArte> g_table_artes;
std::atomic<bool> g_yuri_texts{false};  // those rows ask for his own texts
std::map<std::uint32_t, AirHit> g_air_hits;
LimitBreak g_limit_break = LimitBreak::BothTriggers;
// The game's text tables that hold his names and descriptions next to Ludger's: artes, fighters, characters. The game
// stops at a key that has no text, so without them everything keeps Ludger's texts.
constexpr std::array<const char*, 3> kTextTables{"$009A5B1D.SDBJPN", "$F09228E2.SDBJPN", "$FAB9B332.SDBJPN"};
// Ludger's name: with the fighters of a battle, and with the characters of the menus.
constexpr std::array<std::string_view, 2> kLudgerNames{"STR_BTL_UNIT_PC_RUT_NAME", "STR_CHARACTER_RUT"};
constexpr std::string_view kLimitsKey = "limits ";  // starts the line of kYuriArtes that picks the rule

std::uint32_t be32(const std::uint8_t* p) {
    return (std::uint32_t{p[0]} << 24) | (std::uint32_t{p[1]} << 16) | (std::uint32_t{p[2]} << 8) | p[3];
}
void putBe32(std::uint8_t* p, std::uint32_t value) {
    for (int i = 3; i >= 0; --i) {
        p[i] = static_cast<std::uint8_t>(value);
        value >>= 8;
    }
}
void putBe64(std::uint8_t* p, std::uint64_t value) {
    for (int i = 7; i >= 0; --i) {
        p[i] = static_cast<std::uint8_t>(value);
        value >>= 8;
    }
}

// Caller holds g_mutex.
void loadFiles() {
    if (g_loaded) return;
    g_loaded = true;
    std::error_code ec;
    std::uint64_t offset = kVirtualBase;
    for (const auto& item : std::filesystem::directory_iterator(kYuriFolder, ec)) {
        if (!item.is_regular_file(ec)) continue;
        std::ifstream in(item.path(), std::ios::binary);
        Replacement file;
        file.bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        const std::string name = item.path().filename().string();
        const std::size_t dot = name.rfind('.');
        // The pictures and the lists are for the runtime itself, not files of the archive.
        constexpr std::array<std::string_view, 5> kOwnFiles{kYuriPortrait, kYuriArtes, kYuriAirHits, kYuriSwords,
                                                            kYuriSwordPictures};
        if (dot == std::string::npos || std::ranges::find(kOwnFiles, name) != kOwnFiles.end()) continue;
        file.added = name.starts_with(kSwordModels);
        // A model has all its kinds of files, also the ones with nothing in them.
        if (file.bytes.empty() && !file.added) continue;
        file.hash = archiveNameHash(name);
        // "$018E21F4.BTLDB": the hash itself.
        constexpr std::size_t kHashDigits = 8;
        if (name[0] == '$' && dot == 1 + kHashDigits) {
            const char* end = name.data() + dot;
            if (std::from_chars(name.data() + 1, end, file.hash, 16).ptr != end) continue;
        }
        file.extension = name.substr(dot + 1);
        if (name.starts_with("GUI_") && file.extension == "TOTEXP") {
            g_pictures.push_back({.hash = file.hash, .name = name, .yuri = std::move(file.bytes)});
            continue;
        }
        file.at_start = std::ranges::find(kReadAtStart, file.extension) != kReadAtStart.end();
        file.name = name;
        file.offset = offset;
        offset += (file.bytes.size() + kAlign - 1) / kAlign * kAlign;
        g_files.push_back(std::move(file));
    }
    if (!g_files.empty()) logInfo("VERSUS: Yuri: {} files in {}", g_files.size(), kYuriFolder);
}

bool holds(const Entry& entry, const Place& place) {
    return std::memcmp(entry.record, place.data(), place.size()) == 0;
}

// Where `picture` is in video memory. The game places its textures at multiples of 128 bytes.
std::optional<std::size_t> findPicture(std::span<const std::uint8_t> video, std::span<const std::uint8_t> picture) {
    for (std::size_t at = 0; at + picture.size() <= video.size(); at += kAlign) {
        if (std::memcmp(video.data() + at, picture.data(), picture.size()) == 0) return at;
    }
    return std::nullopt;
}

}  // namespace

std::uint32_t archiveNameHash(std::string_view name) {
    std::uint32_t hash = 0;
    for (const char c : name) {
        const char upper = c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
        hash ^= static_cast<std::uint8_t>(upper) + 0x9e3779b9u + (hash << 6) + (hash >> 2);
    }
    return hash;
}

// Gives the files the archive does not have an entry each. The index has no room for more, so they take the entries of
// texts the game never reads. False when that cannot be done; the index is as it was then.
static bool addFiles(std::span<std::uint8_t> index, std::uint32_t count) {
    std::vector<const Replacement*> added;
    std::unordered_set<std::uint32_t> new_hashes;
    for (const Replacement& file : g_files) {
        if (!file.added) continue;
        if (file.extension.size() > kExtensionBytes) return false;
        added.push_back(&file);
        new_hashes.insert(file.hash);
    }
    if (added.empty()) return true;
    struct Slot {
        std::uint32_t hash = 0;
        std::uint32_t record = 0;
    };
    std::vector<Slot> slots(count);
    std::vector<std::size_t> unused;
    const auto recordOf = [&](const Slot& slot) { return kFileArray + std::size_t{slot.record} * kFileRecord; };
    for (std::size_t i = 0; i < slots.size(); ++i) {
        const std::uint8_t* at = index.data() + kSlotArray + i * kSlotBytes;
        slots[i] = {.hash = be32(at), .record = be32(at + 4)};
        if (new_hashes.contains(slots[i].hash)) return false;
        const std::size_t record = recordOf(slots[i]);
        if (unused.size() < added.size() && record + kFileRecord <= index.size() &&
            std::memcmp(index.data() + record + kExtensionAt, kUnusedExtension.data(), kUnusedExtension.size()) == 0) {
            unused.push_back(i);
        }
    }
    if (unused.size() < added.size() || new_hashes.size() < added.size()) return false;
    for (std::size_t i = 0; i < added.size(); ++i) {
        const Replacement& file = *added[i];
        Slot& slot = slots[unused[i]];
        slot.hash = file.hash;
        std::uint8_t* record = index.data() + recordOf(slot);
        putBe64(record, file.bytes.size());
        putBe64(record + 8, file.bytes.size());
        putBe64(record + 16, file.offset);
        putBe32(record + kHashAt, file.hash);
        std::memset(record + kExtensionAt, 0, kExtensionBytes);
        std::memcpy(record + kExtensionAt, file.extension.data(), file.extension.size());
    }
    std::ranges::sort(slots, {}, &Slot::hash);
    for (std::size_t i = 0; i < slots.size(); ++i) {
        std::uint8_t* at = index.data() + kSlotArray + i * kSlotBytes;
        putBe32(at, slots[i].hash);
        putBe32(at + 4, slots[i].record);
    }
    return true;
}

void guestFighterOnHeaderRead(std::uint64_t offset, std::uint8_t* data, std::uint64_t size) {
    if (offset != 0 || size < kFileArray) return;
    const std::uint32_t count = be32(data + 12);
    if (kSlotArray + std::uint64_t{count} * kSlotBytes > size) return;
    const std::lock_guard lock(g_mutex);
    loadFiles();
    if (g_files.empty()) return;
    if (!addFiles({data, static_cast<std::size_t>(size)}, count)) {
        logWarn("VERSUS: Yuri: no room in the index for his swords, he cannot be picked");
        return;
    }
    std::unordered_map<std::uint32_t, const Replacement*> by_hash;
    for (const Replacement& file : g_files) {
        if (!file.added) by_hash.emplace(file.hash, &file);
    }
    std::vector<Entry> found;
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint8_t* slot = data + kSlotArray + std::size_t{i} * kSlotBytes;
        const auto match = by_hash.find(be32(slot));
        if (match == by_hash.end()) continue;
        const Replacement& file = *match->second;
        const std::uint64_t at = kFileArray + std::uint64_t{be32(slot + 4)} * kFileRecord;
        if (at + kFileRecord > size) continue;
        std::uint8_t* record = data + at;
        if (file.extension.size() > kExtensionBytes ||
            std::memcmp(record + kExtensionAt, file.extension.data(), file.extension.size()) != 0) {
            continue;
        }
        Entry entry;
        entry.record = record;
        std::memcpy(entry.own.data(), record, kPlaceBytes);
        putBe64(entry.yuri.data(), file.bytes.size());
        putBe64(entry.yuri.data() + 8, file.bytes.size());
        putBe64(entry.yuri.data() + 16, file.offset);
        if (file.at_start) entry.own = entry.yuri;
        found.push_back(entry);
    }
    if (found.size() != by_hash.size() || found.empty()) {
        logWarn("VERSUS: Yuri: {} of {} files have an index entry, he cannot be picked", found.size(), by_hash.size());
        return;
    }
    for (const Entry& entry : found) std::memcpy(entry.record, entry.own.data(), kPlaceBytes);
    // The game may read an index again into the same place.
    std::erase_if(g_indexes, [&](const std::vector<Entry>& index) { return index[0].record == found[0].record; });
    g_indexes.push_back(std::move(found));
}

std::optional<std::uint64_t> guestFighterRead(std::uint64_t offset, std::uint8_t* data, std::uint64_t size) {
    if (offset < kVirtualBase) return std::nullopt;
    const std::lock_guard lock(g_mutex);
    for (Replacement& file : g_files) {
        // The game may round a read up to the archive's alignment; the padding reads as zeros.
        const std::uint64_t padded = (file.bytes.size() + kAlign - 1) / kAlign * kAlign;
        if (offset < file.offset || offset >= file.offset + padded) continue;
        const std::uint64_t within = offset - file.offset;
        const std::uint64_t n = std::min(size, padded - within);
        const std::uint64_t real = within < file.bytes.size() ? std::min(n, file.bytes.size() - within) : 0;
        if (real != 0) std::memcpy(data, file.bytes.data() + within, static_cast<std::size_t>(real));
        std::memset(data + real, 0, static_cast<std::size_t>(n - real));
        if (!std::exchange(file.logged, true)) logInfo("VERSUS: Yuri: {} served", file.name);
        g_last_read = std::chrono::steady_clock::now();
        return n;
    }
    return std::nullopt;
}

bool yuriAvailable() {
    const std::lock_guard lock(g_mutex);
    return !g_indexes.empty();
}

bool setYuri(bool on) {
    const std::lock_guard lock(g_mutex);
    int changed = 0;
    for (const std::vector<Entry>& index : g_indexes) {
        // A copy the game has thrown away holds something else by now: leave that memory alone.
        const bool live = std::all_of(index.begin(), index.end(),
                                      [](const Entry& e) { return holds(e, e.own) || holds(e, e.yuri); });
        if (!live) continue;
        for (const Entry& e : index) std::memcpy(e.record, (on ? e.yuri : e.own).data(), kPlaceBytes);
        ++changed;
    }
    if (on && changed == 0) return false;
    if (g_active.exchange(on) != on) logInfo("VERSUS: Yuri's files {} ({} index copies)", on ? "in" : "out", changed);
    return true;
}

bool yuriActive() { return g_active.load(); }

bool yuriFilesIdle() {
    constexpr auto kIdle = std::chrono::seconds(3);
    const std::lock_guard lock(g_mutex);
    return !g_active.load() || !g_last_read || std::chrono::steady_clock::now() - *g_last_read >= kIdle;
}

std::size_t yuriFileSize(std::string_view name) {
    const std::lock_guard lock(g_mutex);
    const auto file = std::ranges::find(g_files, archiveNameHash(name), &Replacement::hash);
    return file == g_files.end() ? 0 : file->bytes.size();
}

void setYuriPictures(std::span<std::uint8_t> video, bool on, const GameFileReader& read_game_file) {
    const std::lock_guard lock(g_mutex);
    for (Picture& picture : g_pictures) {
        // Never exchanged: nothing to put back.
        if (!on && !picture.place) continue;
        if (picture.own.empty()) {
            picture.own = read_game_file(picture.hash).value_or(std::vector<std::uint8_t>{});
            if (picture.own.empty() || picture.own.size() != picture.yuri.size()) {
                logWarn("VERSUS: Yuri: {} does not have the size of the game's own ({} and {} bytes)", picture.name,
                        picture.yuri.size(), picture.own.size());
                picture.own.clear();
                continue;
            }
        }
        const auto there = [&](const std::vector<std::uint8_t>& bytes) {
            return picture.place && *picture.place + bytes.size() <= video.size() &&
                   std::memcmp(video.data() + *picture.place, bytes.data(), bytes.size()) == 0;
        };
        const std::vector<std::uint8_t>& from = on ? picture.own : picture.yuri;
        const std::vector<std::uint8_t>& to = on ? picture.yuri : picture.own;
        if (there(to)) continue;
        if (!there(from)) {
            // The game may have loaded its own again, somewhere else.
            picture.place = on ? findPicture(video, from) : std::nullopt;
            if (!picture.place) {
                if (on) logWarn("VERSUS: Yuri: the game's own {} is not in video memory", picture.name);
                continue;
            }
        }
        std::memcpy(video.data() + *picture.place, to.data(), to.size());
        logInfo("VERSUS: Yuri: {} {} (video memory {:#x})", picture.name, on ? "in" : "out", *picture.place);
    }
}

static std::map<std::uint32_t, AirHit> readYuriAirHits() {
    std::map<std::uint32_t, AirHit> hits;
    std::ifstream file(std::filesystem::path(kYuriFolder) / kYuriAirHits);
    std::string text;
    while (std::getline(file, text)) {
        std::istringstream line(text);
        std::uint32_t record = 0;
        AirHit hit;
        if (line >> std::hex >> record >> std::dec >> hit.push >> hit.lift) hits[record] = hit;
    }
    return hits;
}

LimitBreak readYuriLimitBreak() {
    std::ifstream file(std::filesystem::path(kYuriFolder) / kYuriArtes);
    std::string text;
    while (std::getline(file, text)) {
        if (!text.starts_with(kLimitsKey)) continue;
        std::istringstream line(text.substr(kLimitsKey.size()));
        std::string word;
        return line >> word && word == "opener" ? LimitBreak::Opener : LimitBreak::BothTriggers;
    }
    return LimitBreak::BothTriggers;
}

std::vector<YuriArte> readYuriArtes() {
    std::vector<YuriArte> artes;
    std::ifstream file(std::filesystem::path(kYuriFolder) / kYuriArtes);
    std::string text;
    while (std::getline(file, text)) {
        if (text.starts_with(kLimitsKey)) continue;  // yuriLimitBreak()
        std::istringstream line(text);
        std::uint32_t attack = 0;
        std::uint32_t slot = 0;
        if (!(line >> std::hex >> attack >> std::dec >> slot)) continue;
        if (attack == 0 || attack > 0xffff || slot > kYuriArteOnNoButton) continue;
        YuriArte arte{.attack = static_cast<std::uint16_t>(attack), .slot = static_cast<std::uint8_t>(slot)};
        std::string word;
        while (line >> word) {
            const std::size_t equals = word.find('=');
            if (equals == std::string::npos) {
                arte.name += (arte.name.empty() ? "" : " ") + word;
                continue;
            }
            std::uint32_t value = 0;
            const char* end = word.data() + word.size();
            const std::string_view key = std::string_view(word).substr(0, equals);
            const int digits = key == "of" ? 16 : 10;
            if (std::from_chars(word.data() + equals + 1, end, value, digits).ptr != end) continue;
            if (key == "tp") arte.tp = value;
            if (key == "element") arte.element = value;
            if (key == "air") arte.air = value != 0;
            if (key == "weapon") arte.weapon = value;
            if (key == "range") arte.range = value;
            if (key == "stun") arte.stuns = value != 0;
            if (key == "of" && value != 0) arte.altered_from.push_back(static_cast<std::uint16_t>(value));
        }
        if (!arte.name.empty()) artes.push_back(std::move(arte));
    }
    return artes;
}

const YuriArte* alteredVersionOf(std::span<const YuriArte> artes, std::uint32_t attack) {
    const auto altered = std::ranges::find_if(
            artes, [&](const YuriArte& arte) { return std::ranges::contains(arte.altered_from, attack); });
    return altered == artes.end() ? nullptr : &*altered;
}

std::vector<YuriSword> readYuriSwords() {
    std::vector<YuriSword> swords;
    std::ifstream file(std::filesystem::path(kYuriFolder) / kYuriSwords);
    std::string text;
    while (std::getline(file, text)) {
        std::istringstream line(text);
        YuriSword sword;
        if (!(line >> sword.number) || sword.number < kFirstSword || sword.number > kLastSword) continue;
        std::string word;
        while (line >> word) sword.name += (sword.name.empty() ? "" : " ") + word;
        if (!sword.name.empty()) swords.push_back(std::move(sword));
    }
    return swords;
}

std::string yuriSwordModel(std::uint32_t number) { return std::format("WPN_SWO_{:03}_RUT", number); }

void setYuriArteRows(std::uint8_t* base, bool on) {
    // The game's arte table: a pointer per attack number to a row of words. The last three words of a row lead to the
    // keys of the arte's name, its second name and its description, counted from the word itself.
    constexpr std::uint32_t kArteTables = 0x010aeb54u;
    constexpr std::uint32_t kFirstTextWord = 25;
    constexpr std::uint32_t kWeaponWord = 3;
    constexpr std::uint32_t kGroundWord = 5;  // with the next one: 0, 0 on the ground only; 2, 100 in the air too
    constexpr std::uint32_t kElementWord = 7;
    constexpr std::uint32_t kNoElementWord = 8;
    constexpr std::uint32_t kNoElement = 64;
    constexpr std::uint32_t kTpWord = 12;
    constexpr std::uint32_t kRangeWord = 15;  // the run-up ends at this distance (a float)
    constexpr std::uint32_t kNoRunWord = 16;  // set for an arte that starts where he stands
    // Some of the numbers he borrows are special with Ludger: an arcane arte, a charged hammer arte, one that may start
    // while he is being hit. His are plain artes: the kind, the special kind (two words), the flags, and a factor that
    // is 2.0 for the first arte of the linked ones.
    constexpr std::array<std::pair<std::uint32_t, std::uint32_t>, 5> kPlainArte{
            {{2u, 2u}, {9u, 0u}, {10u, 0u}, {11u, 0u}, {14u, 0x3f800000u}}};
    const auto valid = [](std::uint32_t address) { return address >= 0x30000000u && address < 0x3ff00000u; };
    const auto renameKeys = [base](std::uint32_t row, std::string_view from, std::string_view to) {
        for (std::uint32_t word = kFirstTextWord; word < kArteRowWords; ++word) {
            const std::uint32_t field = row + word * 4u;
            char* key = reinterpret_cast<char*>(base) + field + tox2Read32(base, field);
            const std::size_t at = std::string_view(key).find(from);
            if (at != std::string_view::npos) std::memcpy(key + at, to.data(), to.size());
        }
    };
    const std::lock_guard lock(g_mutex);
    for (const ArteRow& row : std::exchange(g_arte_rows, {})) {
        if (tox2Read32(base, row.address) != row.own[0]) continue;
        for (std::uint32_t word = 0; word < kArteRowWords; ++word)
            tox2Write32(base, row.address + word * 4u, row.own[word]);
        renameKeys(row.address, "_YUR_", "_RUT_");
    }
    g_table_artes.clear();
    g_air_hits.clear();
    g_yuri_texts = false;
    g_limit_break = readYuriLimitBreak();
    if (!on) return;
    // The struct with the pointers to the tables is a variable of the program, so its address is below the heap's.
    const std::uint32_t tables = tox2Read32(base, kArteTables);
    const std::uint32_t rows = tables != 0u ? tox2Read32(base, tables + 8u) : 0u;
    if (!valid(rows)) {
        logInfo("VERSUS: Yuri: the game's arte table is not there ({:#x} {:#x})", tables, rows);
        return;
    }
    const bool texts = std::ranges::all_of(kTextTables, [](const char* name) {
        std::error_code ec;
        return std::filesystem::exists(std::filesystem::path(kYuriFolder) / name, ec);
    });
    for (const YuriArte& arte : readYuriArtes()) {
        ArteRow row{.address = tox2Read32(base, rows + arte.attack * 4u)};
        if (!valid(row.address) || tox2Read32(base, row.address) != arte.attack) continue;
        for (std::uint32_t word = 0; word < kArteRowWords; ++word)
            row.own[word] = tox2Read32(base, row.address + word * 4u);
        const auto put = [&](std::uint32_t word, std::uint32_t value) {
            tox2Write32(base, row.address + word * 4u, value);
        };
        for (const auto& [word, value] : kPlainArte) put(word, value);
        if (arte.weapon) put(kWeaponWord, *arte.weapon);
        if (arte.tp) put(kTpWord, *arte.tp);
        if (arte.range) {
            put(kRangeWord, std::bit_cast<std::uint32_t>(static_cast<float>(*arte.range)));
            put(kNoRunWord, 0u);
        }
        if (arte.element) {
            put(kElementWord, *arte.element);
            put(kNoElementWord, *arte.element == 0u ? kNoElement : 0u);
        }
        if (arte.air) {
            put(kGroundWord, *arte.air ? 2u : 0u);
            put(kGroundWord + 1u, *arte.air ? 100u : 0u);
        }
        if (texts) renameKeys(row.address, "_RUT_", "_YUR_");
        g_arte_rows.push_back(row);
        g_table_artes.push_back(arte);
    }
    g_yuri_texts = texts;
    g_air_hits = readYuriAirHits();
    logInfo("VERSUS: Yuri: {} artes in the game's arte table, {} texts, {} hits with numbers for the air",
            g_arte_rows.size(), texts ? "his own" : "no", g_air_hits.size());
}

std::string yuriTextKey(std::string_view key) {
    if (!g_yuri_texts.load() || std::ranges::find(kLudgerNames, key) == kLudgerNames.end()) return {};
    std::string own(key);
    return own.replace(own.find("_RUT"), 4, "_YUR");
}

std::uint32_t yuriAlteredArte(std::uint32_t attack) {
    const std::lock_guard lock(g_mutex);
    const YuriArte* altered = alteredVersionOf(g_table_artes, attack);
    return altered == nullptr ? 0u : altered->attack;
}

bool yuriArteAltered(std::uint32_t attack) {
    const std::lock_guard lock(g_mutex);
    const auto arte = std::ranges::find(g_table_artes, attack, &YuriArte::attack);
    return arte != g_table_artes.end() && !arte->altered_from.empty();
}

LimitBreak yuriLimitBreak() {
    const std::lock_guard lock(g_mutex);
    return g_limit_break;
}

std::optional<AirHit> yuriAirHit(std::uint32_t record) {
    const std::lock_guard lock(g_mutex);
    const auto hit = g_air_hits.find(record);
    return hit == g_air_hits.end() ? std::nullopt : std::optional(hit->second);
}

bool yuriArteStuns(std::uint32_t attack) {
    const std::lock_guard lock(g_mutex);
    const auto arte = std::ranges::find(g_table_artes, attack, &YuriArte::attack);
    return arte == g_table_artes.end() || arte->stuns;
}

}  // namespace tox2
