#include "core/guest_dump.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#include "core/fatal.h"
#include "core/guest_memory.h"
#include "core/level_stats.h"
#include "core/log.h"
#include "core/versus_fighters.h"
#include "crypto/host_crypto.h"
#include "tox2/second_record.h"

namespace tox2 {
namespace {

// Filled before any guest thread runs and only read by the stop hook afterwards.
std::vector<GuestDumpSpec> g_dumps;

bool parseNumber(std::string_view text, std::uint64_t& value) {
    int base = 10;
    if (text.starts_with("0x") || text.starts_with("0X")) {
        text.remove_prefix(2);
        base = 16;
    }
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value, base);
    return !text.empty() && ec == std::errc{} && end == text.data() + text.size();
}

std::string sha256Hex(const std::uint8_t* data, std::size_t size) {
    crypto::Sha256Digest digest{};
    if (!crypto::sha256({data, size}, digest)) return {};
    std::string hex;
    for (const std::uint8_t byte : digest) hex += std::format("{:02x}", byte);
    return hex;
}

void writeDump(const GuestDumpSpec& dump) {
    const std::uint64_t end = static_cast<std::uint64_t>(dump.addr) + dump.size;
    const std::string range = std::format("{:#010x}..{:#010x} -> {}", dump.addr, end, dump.file);
    const GuestMemory& memory = process().memory;
    if (!memory.isCommitted(dump.addr, dump.size)) {
        logInfo("tox2: dump: {} not committed", range);
        return;
    }
    // A copy, so that the hash and the file describe the same bytes while other threads still run.
    const std::vector<std::uint8_t> bytes(memory.base() + dump.addr, memory.base() + end);

    std::ofstream file(dump.file, std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    file.close();
    if (!file) {
        logInfo("tox2: dump: {} write failed", range);
        return;
    }

    std::string text;
    if (dump.size <= 16) {
        text = " bytes";
        for (const std::uint8_t byte : bytes) text += std::format(" {:02x}", byte);
    }
    logInfo("tox2: dump: {} sha256 {}{}", range, sha256Hex(bytes.data(), bytes.size()), text);
}

void writeDumps() {
    for (const GuestDumpSpec& dump : g_dumps) writeDump(dump);
}

// Snapshot state: the counter advances only on the worker thread that writes a snapshot, and the
// flag keeps a second request from starting another while one is still being written.
std::atomic<bool> g_snapshot_running{false};
std::atomic<std::uint32_t> g_snapshot_count{0};

// The logical page the commit bitmap tracks; snapshot runs are built from it.
constexpr std::uint32_t kSnapshotPage = 0x1000;

void writeGuestSnapshot() {
    const std::uint32_t number = g_snapshot_count.fetch_add(1) + 1;
    const std::filesystem::path dir = "snapshots";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const GuestMemory& memory = process().memory;
    const GuestRegion regions[3] = {kMainRegion, kUser1mRegion, kUser64kRegion};
    std::string index = std::format("snapshot {}\n", number);
    std::uint64_t total = 0;
    bool ok = !ec;
    for (const GuestRegion& region : regions) {
        if (!ok) break;
        std::ofstream out(dir / std::format("snap{}_{}.bin", number, region.name), std::ios::binary);
        if (!out) {
            ok = false;
            break;
        }
        index += std::format("region {} {:#010x} {:#010x}\n", region.name, region.begin, region.end);
        // Only committed pages are written: the regions are mostly uncommitted address space, and
        // a full 256 MiB per region would bury the diff in zeros. The index records each run of
        // committed pages, so the bytes in the file map back to guest addresses.
        std::uint64_t offset = 0;
        std::uint32_t addr = region.begin;
        while (addr < region.end) {
            if (!memory.isCommitted(addr, kSnapshotPage)) {
                addr += kSnapshotPage;
                continue;
            }
            const std::uint32_t run = addr;
            while (addr < region.end && memory.isCommitted(addr, kSnapshotPage)) addr += kSnapshotPage;
            const std::uint32_t size = addr - run;
            // A copy, for the same reason as writeDump: the file then describes one moment while
            // other threads still run.
            const std::vector<std::uint8_t> bytes(memory.base() + run, memory.base() + addr);
            out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            if (!out) {
                ok = false;
                break;
            }
            index += std::format("run {:#010x} {:#x} {:#x}\n", run, offset, size);
            offset += size;
            total += size;
        }
        out.close();
        if (!out) ok = false;
    }
    if (ok) {
        std::ofstream index_file(dir / std::format("snap{}.txt", number));
        index_file << index;
        index_file.close();
        ok = static_cast<bool>(index_file);
    }
    if (ok) {
        logInfo("SNAPSHOT: wrote snap{} (3 regions, {} bytes)", number, total);
    } else {
        logInfo("SNAPSHOT: snap{} write failed", number);
    }
    g_snapshot_running.store(false);
}

}  // namespace

std::optional<GuestDumpSpec> parseGuestDumpSpec(std::string_view text, std::string& error) {
    const std::size_t first = text.find(':');
    const std::size_t second = first == std::string_view::npos ? first : text.find(':', first + 1);
    if (second == std::string_view::npos) {
        error = "expected ADDR:SIZE:FILE";
        return std::nullopt;
    }
    std::uint64_t addr = 0;
    std::uint64_t size = 0;
    if (!parseNumber(text.substr(0, first), addr) || addr > 0xFFFFFFFFull) {
        error = "ADDR must be a 32-bit number";
        return std::nullopt;
    }
    if (!parseNumber(text.substr(first + 1, second - first - 1), size) || size == 0 || addr + size > 0x100000000ull) {
        error = "SIZE must be at least 1 and the range must end within the 32-bit guest space";
        return std::nullopt;
    }
    const std::string_view file = text.substr(second + 1);
    if (file.empty()) {
        error = "FILE is empty";
        return std::nullopt;
    }
    return GuestDumpSpec{static_cast<std::uint32_t>(addr), static_cast<std::uint32_t>(size), std::string(file)};
}

bool addGuestDump(GuestDumpSpec spec) {
    if (g_dumps.empty() && !addStopHook(&writeDumps)) return false;
    g_dumps.push_back(std::move(spec));
    return true;
}

namespace {

std::uint32_t readGuestId(const std::uint8_t* p) {
    return (std::uint32_t{p[0]} << 24) | (std::uint32_t{p[1]} << 16) | (std::uint32_t{p[2]} << 8) | p[3];
}

void writeGuestWord(std::uint8_t* p, std::uint32_t value) {
    p[0] = static_cast<std::uint8_t>(value >> 24);
    p[1] = static_cast<std::uint8_t>(value >> 16);
    p[2] = static_cast<std::uint8_t>(value >> 8);
    p[3] = static_cast<std::uint8_t>(value);
}

}  // namespace

namespace {

// Holds the address of the word that points at the party manager; the manager's second word points at the party block.
constexpr std::uint32_t kPartyManagerPointer = 0x010d35f8u;
// The block's address with the game's own data tables, used while the pointers are not set yet.
constexpr std::uint32_t kUsualPartyBlock = 0x33750020u;
// Where the two copies of the party list are in the block.
constexpr std::uint32_t kPartyListOffsets[2] = {0x8u, 0xbcu};

bool partyListValid() {
    const GuestMemory& memory = process().memory;
    for (const std::uint32_t offset : kPartyListOffsets) {
        const std::uint32_t list = partyBlock() + offset;
        if (!memory.isCommitted(list, kPartyListSlots * 4)) return false;
        for (std::uint32_t i = 0; i < kPartyListSlots; i++) {
            if (readGuestId(memory.base() + list + i * 4) > 9) return false;
        }
    }
    return true;
}

}  // namespace

std::uint32_t partyBlock() {
    const GuestMemory& memory = process().memory;
    std::uint32_t at = kPartyManagerPointer;
    for (const std::uint32_t next : {0u, 4u, 0u}) {
        if (at == 0 || !memory.isCommitted(at, 4)) return kUsualPartyBlock;
        at = readGuestId(memory.base() + at);
        if (at != 0) at += next;
    }
    return at != 0 ? at : kUsualPartyBlock;
}

std::uint32_t characterRecord(std::uint32_t character) {
    return partyBlock() + kCharacterRecordsOffset + (character - 1u) * kCharacterRecordStride;
}

std::optional<std::vector<std::uint32_t>> readPartyList() {
    if (!partyListValid()) return std::nullopt;
    std::vector<std::uint32_t> ids;
    for (std::uint32_t i = 0; i < kPartyListSlots; i++) {
        ids.push_back(readGuestId(process().memory.base() + partyBlock() + kPartyListOffsets[0] + i * 4));
    }
    return ids;
}

bool writePartyMember(std::uint32_t position, std::uint32_t character) {
    if (position >= kPartyListSlots || character > 9 || !partyListValid()) return false;
    for (const std::uint32_t offset : kPartyListOffsets) {
        std::uint8_t* p = process().memory.base() + partyBlock() + offset + position * 4;
        p[0] = 0;
        p[1] = 0;
        p[2] = 0;
        p[3] = static_cast<std::uint8_t>(character);
    }
    logInfo("PARTY: position {} set to character {}", position + 1, character);
    return true;
}
namespace {

constexpr std::uint32_t kCharacterCount = 9;
constexpr std::array<char, 4> kRecordsMagic = {'X', '2', 'C', 'R'};
// Bytes copied on load: everything before the record's trailing container.
constexpr std::uint32_t kCharacterRecordCopyBytes = 0x6fa0u;
// Words of a record that hold addresses inside the record itself. The first one is always kRecordOwnPart into it.
constexpr std::array<std::uint32_t, 4> kRecordOwnAddresses = {0x6e80u, 0x6e84u, 0x6f6cu, 0x6f70u};
constexpr std::uint32_t kRecordOwnPart = 0x53d4u;

// A record is used only when it is committed and carries its own id at +0x08.
bool characterRecordValid(std::uint32_t character) {
    const GuestMemory& memory = process().memory;
    const std::uint32_t record = characterRecord(character);
    return memory.isCommitted(record, kCharacterRecordBytes) &&
           readGuestId(memory.base() + record + 0x08u) == character;
}

// Puts a stored record at `record`. The addresses inside it move along when it was stored somewhere else. One that
// leads out of the record is not taken over: the record may come from another PC (online).
void placeRecordAt(std::uint32_t record, const std::uint8_t* stored) {
    const std::uint32_t old_record = readGuestId(stored + kRecordOwnAddresses[0]) - kRecordOwnPart;
    std::uint8_t* to = process().memory.base() + record;
    std::array<std::uint32_t, kRecordOwnAddresses.size()> addresses{};
    for (std::size_t i = 0; i < addresses.size(); ++i) {
        const std::uint32_t inside = readGuestId(stored + kRecordOwnAddresses[i]) - old_record;
        addresses[i] = inside < kCharacterRecordBytes ? record + inside : readGuestId(to + kRecordOwnAddresses[i]);
    }
    std::memcpy(to, stored, kCharacterRecordCopyBytes);
    for (std::size_t i = 0; i < addresses.size(); ++i) writeGuestWord(to + kRecordOwnAddresses[i], addresses[i]);
}

void placeCharacterRecord(std::uint32_t character, const std::uint8_t* stored) {
    placeRecordAt(characterRecord(character), stored);
}

// Player 2's record (kSecondRecord) and the fighter the game last built with it. The character is 0 while the players
// have different ones. Written on the renderer's thread before the battle, read by the game's thread in it.
std::array<std::uint8_t, kCharacterRecordCopyBytes> g_second_record{};
std::atomic<std::uint32_t> g_second_character{0};
std::atomic<std::uint32_t> g_second_actor{0};
std::atomic<std::uint32_t> g_second_live{0};
// Where a record holds the outfit, the hair and three attachments, an item number each, and player 1's while player 2's
// are in their place.
constexpr std::uint32_t kWorn = 0x47e0;
std::array<std::uint8_t, 5 * sizeof(std::uint32_t)> g_first_look{};

constexpr std::uint32_t kActorCharacter = 0x2cu;
constexpr std::uint32_t kActorPosition = 0x30u;
constexpr std::uint32_t kActorSide = 0x34u;
constexpr std::uint32_t kActorRecord = 0x4cu;

// The record of player 2's fighter in the running battle, or nothing. The game empties a fighter's first word when it
// takes them out of its table.
std::uint8_t* liveSecondRecord() {
    const std::uint32_t actor = g_second_actor.load();
    const std::uint32_t record = g_second_live.load();
    const GuestMemory& memory = process().memory;
    if (actor == 0 || record == 0 || !memory.isCommitted(actor, kActorRecord + 4u) ||
        !memory.isCommitted(record, kCharacterRecordBytes)) {
        return nullptr;
    }
    const std::uint8_t* fighter = memory.base() + actor;
    std::uint8_t* found = memory.base() + record;
    const bool alive = readGuestId(fighter) != 0 && readGuestId(fighter + kActorRecord) == record &&
                       readGuestId(found + 0x08u) == g_second_character.load();
    return alive ? found : nullptr;
}

}  // namespace

bool startSecondRecord(std::uint32_t character) {
    if (character < 1u || character > kCharacterCount || !characterRecordValid(character)) return false;
    std::memcpy(g_second_record.data(), process().memory.base() + characterRecord(character), g_second_record.size());
    g_second_actor.store(0);
    g_second_live.store(0);
    g_second_character.store(character);
    logInfo("CHARACTERS: both players have character {}, player 2 gets a record of their own", character);
    return true;
}

void endSecondRecord() {
    if (g_second_character.exchange(0) == 0) return;
    g_second_actor.store(0);
    g_second_live.store(0);
    logInfo("CHARACTERS: player 2's own record is over");
}

bool secondRecordOn() { return g_second_character.load() != 0; }

std::uint32_t recordOfPlayer(std::size_t player, std::uint32_t character) {
    return player == 1 && secondRecordOn() ? kSecondRecord : character;
}

bool saveCharacterRecords(const std::string& path) {
    for (std::uint32_t c = 1; c <= kCharacterCount; c++) {
        if (!characterRecordValid(c)) {
            logInfo("CHARACTERS: record {} not found, nothing saved", c);
            return false;
        }
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(kRecordsMagic.data(), kRecordsMagic.size());
    for (std::uint32_t c = 1; c <= kCharacterCount; c++) {
        const std::uint8_t* p = process().memory.base() + characterRecord(c);
        out.write(reinterpret_cast<const char*>(p), kCharacterRecordBytes);
        logInfo("CHARACTERS: saved {} level {} weapon 0x{:x}", c, readGuestId(p + 0x0cu), readGuestId(p + 0xf0u));
    }
    if (!out) {
        logInfo("CHARACTERS: writing {} failed", path);
        return false;
    }
    logInfo("CHARACTERS: saved 9 records to {}", path);
    return true;
}

bool loadCharacterRecords(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::array<char, 4> magic{};
    std::vector<std::uint8_t> bytes(std::size_t{kCharacterCount} * kCharacterRecordBytes);
    in.read(magic.data(), magic.size());
    in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!in || magic != kRecordsMagic) {
        logInfo("CHARACTERS: {} missing or not a record file", path);
        return false;
    }
    for (std::uint32_t c = 1; c <= kCharacterCount; c++) {
        const std::uint8_t* stored = bytes.data() + std::size_t{c - 1u} * kCharacterRecordBytes;
        if (readGuestId(stored + 0x08u) != c || !characterRecordValid(c)) {
            logInfo("CHARACTERS: record {} does not check out, nothing loaded", c);
            return false;
        }
    }
    for (std::uint32_t c = 1; c <= kCharacterCount; c++) {
        const std::uint8_t* stored = bytes.data() + std::size_t{c - 1u} * kCharacterRecordBytes;
        // The record ends in a container (+0x6fac: type word, count, then begin/end pointers into the game's heap)
        // whose pointers belong to the save that is loaded; copying another save's pointers crashed the game.
        placeCharacterRecord(c, stored);
        logInfo("CHARACTERS: loaded {} level {} weapon 0x{:x}", c, readGuestId(stored + 0x0cu),
                readGuestId(stored + 0xf0u));
    }
    return true;
}

bool requestGuestSnapshot() {
    bool expected = false;
    if (!g_snapshot_running.compare_exchange_strong(expected, true)) return false;
    std::thread(&writeGuestSnapshot).detach();
    return true;
}

namespace {

std::atomic<bool> g_pvp_characters{false};
// Set when switching off could not put the save's own records back: memory still holds the loaded ones, so saving
// stays blocked until the game loads a save (pvp80 saved level-200 characters into slot 1 this way).
std::atomic<bool> g_records_unrestored{false};
std::vector<std::uint8_t> g_kept_records;    // the save's own records while PvP characters are on
std::vector<std::uint8_t> g_loaded_records;  // what was loaded, to see whether the save changed since

std::vector<std::uint8_t> copyRecords() {
    std::vector<std::uint8_t> out(std::size_t{kCharacterCount} * kCharacterRecordCopyBytes);
    for (std::uint32_t c = 1; c <= kCharacterCount; c++) {
        std::memcpy(out.data() + std::size_t{c - 1u} * kCharacterRecordCopyBytes,
                    process().memory.base() + characterRecord(c), kCharacterRecordCopyBytes);
    }
    return out;
}

}  // namespace

bool pvpCharactersOn() { return g_pvp_characters.load(); }

bool setPvpCharacters(bool on, const std::string& path) {
    if (on == g_pvp_characters.load()) return true;
    if (on) {
        for (std::uint32_t c = 1; c <= kCharacterCount; c++) {
            if (!characterRecordValid(c)) {
                logInfo("CHARACTERS: record {} not found, PvP characters stay off", c);
                return false;
            }
        }
        std::vector<std::uint8_t> kept = copyRecords();
        if (!loadCharacterRecords(path)) return false;
        g_kept_records = std::move(kept);
        g_loaded_records = copyRecords();
        g_pvp_characters.store(true);
        logInfo("CHARACTERS: PvP characters on");
        return true;
    }
    g_pvp_characters.store(false);
    bool same = true;
    for (std::uint32_t c = 1; c <= kCharacterCount && same; c++) {
        const std::uint8_t* now = process().memory.base() + characterRecord(c);
        const std::uint8_t* loaded = g_loaded_records.data() + std::size_t{c - 1u} * kCharacterRecordCopyBytes;
        same = characterRecordValid(c) && readGuestId(now + 0x0cu) == readGuestId(loaded + 0x0cu) &&
               readGuestId(now + 0xf0u) == readGuestId(loaded + 0xf0u);
    }
    if (!same) {
        logInfo("CHARACTERS: records changed since loading (another save?), the kept ones are not put back; saving stays blocked until a save is loaded");
        g_records_unrestored.store(true);
    } else {
        for (std::uint32_t c = 1; c <= kCharacterCount; c++) {
            placeCharacterRecord(c, g_kept_records.data() + std::size_t{c - 1u} * kCharacterRecordCopyBytes);
        }
        logInfo("CHARACTERS: PvP characters off, the save's own characters put back");
    }
    g_kept_records.clear();
    g_loaded_records.clear();
    return true;
}
namespace {

std::vector<std::uint8_t> g_kept_items;  // the table before the first change, empty when unchanged
// Set by any item change and cleared only by loading a save: putting the table back does not take off gear a
// character equipped from the given items (pvp87: Atropos stayed on Ludger after the undo).
bool g_items_touched = false;

std::uint32_t g_item_table = 0;  // where the table was last found
std::chrono::steady_clock::time_point g_item_search_at{};

// The table's header: begin and end pointers around the table, then the size word 0x3970.
bool itemTableAt(std::uint32_t table) {
    const GuestMemory& memory = process().memory;
    if (table < 0x10u || !memory.isCommitted(table - 0x10u, kItemIds * 2u + 0x10u)) return false;
    const std::uint8_t* p = memory.base() + table;
    const std::uint32_t begin = readGuestId(p - 0x10u);
    const std::uint32_t end = readGuestId(p - 0x0cu);
    return readGuestId(p - 0x08u) == 0x3970u && begin < table && table < end;
}

// The table moves between runs (0x33829160 in one, 0x33829190 in the next), and lies 0x20000 further from the party
// block when the game runs without its update and DLC. So it is searched for around the usual place, at most once a
// second while it is not found.
std::uint32_t itemTable() {
    if (g_item_table != 0 && itemTableAt(g_item_table)) return g_item_table;
    g_item_table = 0;
    const auto now = std::chrono::steady_clock::now();
    if (now < g_item_search_at) return 0;
    g_item_search_at = now + std::chrono::seconds(1);
    const std::uint32_t usual = partyBlock() + kItemTableOffset;
    constexpr std::uint32_t kReach = 0x40000;
    for (std::uint32_t table = usual - kReach; table < usual + kReach; table += 0x10u) {
        if (itemTableAt(table)) {
            g_item_table = table;
            logInfo("ITEMS: table at 0x{:x}", table);
            break;
        }
    }
    return g_item_table;
}

}  // namespace

std::optional<std::uint32_t> itemCount(std::uint32_t id) {
    const std::uint32_t table = itemTable();
    if (id >= kItemIds || table == 0) return std::nullopt;
    return process().memory.base()[table + id * 2u];
}

bool setItemCount(std::uint32_t id, std::uint32_t count) {
    const std::uint32_t at = itemTable();
    if (id >= kItemIds || count > 99u || at == 0) return false;
    std::uint8_t* table = process().memory.base() + at;
    if (g_kept_items.empty()) g_kept_items.assign(table, table + kItemIds * 2u);
    g_items_touched = true;
    table[id * 2u] = static_cast<std::uint8_t>(count);
    logInfo("ITEMS: id 0x{:x} count {}", id, count);
    return true;
}

namespace {

constexpr std::uint32_t kLifeBottle = 0x7u;
std::atomic<bool> g_bottle_lent{false};

}  // namespace

bool lendLifeBottle() {
    const std::uint32_t at = itemTable();
    if (at == 0) {
        logInfo("ITEMS: no item table, no Life Bottle lent");
        return false;
    }
    std::uint8_t& count = process().memory.base()[at + kLifeBottle * 2u];
    if (count != 0) return true;
    // Not marked as an item change: the revive uses the bottle up, and returnLifeBottle() takes back an unused one,
    // so the bag ends as it was.
    count = 1;
    g_bottle_lent.store(true);
    logInfo("ITEMS: Life Bottle lent for a round revive");
    return true;
}

void returnLifeBottle() {
    if (!g_bottle_lent.exchange(false)) return;
    const std::uint32_t at = itemTable();
    if (at == 0) return;
    std::uint8_t& count = process().memory.base()[at + kLifeBottle * 2u];
    if (count == 1) {
        count = 0;
        logInfo("ITEMS: lent Life Bottle not used, taken back");
    }
}

namespace {

constexpr std::uint32_t kGearFirst = 0x100u;
constexpr std::uint32_t kGearLast = 0x3ffu;
// Nine of each piece: one per character.
constexpr std::uint8_t kGearCount = 9u;
std::atomic<bool> g_all_gear{false};

}  // namespace

int giveAllGear() {
    const std::uint32_t at = itemTable();
    if (at == 0) return 0;
    std::uint8_t* table = process().memory.base() + at;
    int given = 0;
    for (std::uint32_t id = kGearFirst; id <= kGearLast; ++id) {
        if (table[id * 2u] != 0) continue;
        table[id * 2u] = kGearCount;
        ++given;
    }
    g_all_gear.store(true);
    logInfo("ITEMS: all gear given, {} ids changed", given);
    return given;
}

int removeAllGear() {
    const std::uint32_t at = itemTable();
    if (at == 0) return 0;
    std::uint8_t* table = process().memory.base() + at;
    int removed = 0;
    for (std::uint32_t id = kGearFirst; id <= kGearLast; ++id) {
        if (table[id * 2u] != kGearCount) continue;
        table[id * 2u] = 0;
        ++removed;
    }
    g_all_gear.store(false);
    logInfo("ITEMS: all gear removed, {} ids changed", removed);
    return removed;
}

bool allGearGiven() { return g_all_gear.load(); }

int giveAllItems() {
    constexpr std::uint32_t kConsumableFirst = 0x001u;
    constexpr std::uint32_t kConsumableLast = 0x0ffu;
    const std::uint32_t at = itemTable();
    if (at == 0) return 0;
    std::uint8_t* table = process().memory.base() + at;
    int raised = 0;
    for (std::uint32_t id = kConsumableFirst; id <= kConsumableLast; ++id) {
        if (table[id * 2u] >= kItemStackMax) continue;
        table[id * 2u] = kItemStackMax;
        ++raised;
    }
    logInfo("ITEMS: all items given, {} ids raised to {}", raised, kItemStackMax);
    return raised;
}

bool restoreItems() {
    if (g_kept_items.empty()) return true;
    const std::uint32_t at = itemTable();
    if (at == 0) return false;
    std::memcpy(process().memory.base() + at, g_kept_items.data(), g_kept_items.size());
    g_kept_items.clear();
    logInfo("ITEMS: table put back");
    return true;
}

bool itemsChanged() { return !g_kept_items.empty(); }

namespace {

// Set by a level or EXP change and cleared only by loading a save, like g_items_touched.
bool g_records_touched = false;

std::uint8_t* recordPointer(std::uint32_t character) {
    if (character == kSecondRecord) return secondRecordOn() ? g_second_record.data() : nullptr;
    if (character < 1u || character > 9u) return nullptr;
    const std::uint32_t at = characterRecord(character);
    GuestMemory& memory = process().memory;
    if (!memory.isCommitted(at, 0x30u)) return nullptr;
    std::uint8_t* record = memory.base() + at;
    return readGuestId(record + 0x08u) == character ? record : nullptr;
}

// Whether `bytes` at `offset` of the record that recordPointer(character) found are there.
bool recordHolds(std::uint32_t character, std::uint32_t offset, std::uint32_t bytes) {
    if (character == kSecondRecord) return offset <= g_second_record.size() && bytes <= g_second_record.size() - offset;
    return offset <= kCharacterRecordBytes && bytes <= kCharacterRecordBytes - offset &&
           process().memory.isCommitted(characterRecord(character) + offset, bytes);
}

}  // namespace

std::optional<CharacterProgress> characterProgress(std::uint32_t character) {
    const std::uint8_t* record = recordPointer(character);
    if (record == nullptr) return std::nullopt;
    return CharacterProgress{readGuestId(record + 0x0cu), readGuestId(record + 0x20u)};
}

bool setCharacterLevelField(std::uint32_t character, std::uint32_t level) {
    std::uint8_t* record = recordPointer(character);
    if (record == nullptr || level < 1u || level > 200u) return false;
    writeGuestWord(record + 0x0cu, level);
    g_records_touched = true;
    logInfo("CHARACTERS: {} level field set to {}", character, level);
    return true;
}

std::optional<std::vector<std::uint32_t>> readCharacterWords(std::uint32_t character, std::uint32_t offset,
                                                             std::uint32_t count) {
    const std::uint8_t* record = recordPointer(character);
    if (record == nullptr || offset % 4u != 0u || count > kCharacterRecordBytes / 4u ||
        offset > kCharacterRecordBytes - count * 4u) {
        return std::nullopt;
    }
    if (!recordHolds(character, offset, count * 4u)) return std::nullopt;
    std::vector<std::uint32_t> words(count);
    for (std::uint32_t i = 0; i < count; ++i) words[i] = readGuestId(record + offset + i * 4u);
    return words;
}

std::optional<std::uint32_t> readGuestWord(std::uint32_t address) {
    GuestMemory& memory = process().memory;
    if (address % 4u != 0u || !memory.isCommitted(address, 4u)) return std::nullopt;
    return readGuestId(memory.base() + address);
}

namespace {
std::atomic<bool> g_ludger_l1_lock{false};
}  // namespace

void setLudgerL1Lock(bool on) { g_ludger_l1_lock.store(on); }

bool ludgerL1Lock() { return g_ludger_l1_lock.load(); }

bool writeCharacterFields(std::uint32_t character, std::span<const std::pair<std::uint32_t, std::uint32_t>> fields,
                          bool blocks_saving) {
    std::uint8_t* record = recordPointer(character);
    if (record == nullptr) return false;
    for (const auto& [offset, value] : fields) {
        if (!recordHolds(character, offset, 4u)) return false;
    }
    std::uint8_t* const live = character == kSecondRecord ? liveSecondRecord() : nullptr;
    for (const auto& [offset, value] : fields) {
        writeGuestWord(record + offset, value);
        if (live != nullptr) writeGuestWord(live + offset, value);
    }
    if (blocks_saving) g_records_touched = true;
    logInfo("CHARACTERS: {} record fields written ({})", character, fields.size());
    return true;
}

namespace {

// The game copies names into this field of a record with a limit of 0x40 bytes, the closing zero included.
constexpr std::uint32_t kNameOffset = 0x479du;
constexpr std::size_t kNameBytes = 0x40u;

std::uint8_t* namePointer(std::uint32_t character) {
    std::uint8_t* record = recordPointer(character);
    if (record == nullptr || !process().memory.isCommitted(characterRecord(character) + kNameOffset, kNameBytes)) {
        return nullptr;
    }
    return record + kNameOffset;
}

}  // namespace

bool writeCharacterName(std::uint32_t character, std::string_view name) {
    std::uint8_t* field = namePointer(character);
    if (field == nullptr || name.size() >= kNameBytes) return false;
    std::memset(field, 0, kNameBytes);
    std::memcpy(field, name.data(), name.size());
    g_records_touched = true;
    logInfo("CHARACTERS: {} is named {}", character, name);
    return true;
}

std::string readCharacterName(std::uint32_t character) {
    const std::uint8_t* field = namePointer(character);
    if (field == nullptr) return {};
    return {field, std::find(field, field + kNameBytes, std::uint8_t{0})};
}

namespace {

// The weapon item file as the game keeps it in memory: {8, record count}, then the records. Text offsets in a record
// count from their own field.
constexpr std::uint32_t kWeaponFileCount = 0x14bu;
constexpr std::uint32_t kWeaponFileFirstItem = 0x01000089u;
constexpr std::uint32_t kWeaponFileRecord = 0x6cu;
constexpr std::uint32_t kWeaponFileModelName = 0x3cu;
constexpr std::uint32_t kWeaponFileBytes = 0x18538u;
// Seen at 0x337b.... in one run; heap blocks move a little between runs, so it is searched for around there.
constexpr std::uint32_t kWeaponFileSearchFirst = 0x33600000u;
constexpr std::uint32_t kWeaponFileSearchEnd = 0x33a00000u;

std::uint32_t g_weapon_file = 0;
struct OwnLook {
    std::uint32_t address = 0;
    std::vector<std::uint8_t> bytes;  // what was there before the first change
};
std::vector<OwnLook> g_own_looks;

// Writes `bytes` at `address` in the list, and keeps what was there for resetWeaponLooks().
void changeLook(std::uint32_t address, std::span<const std::uint8_t> bytes) {
    std::uint8_t* at = process().memory.base() + address;
    g_own_looks.push_back({.address = address, .bytes = {at, at + bytes.size()}});
    std::ranges::copy(bytes, at);
}

bool weaponFileAt(std::uint32_t at) {
    const GuestMemory& memory = process().memory;
    if (!memory.isCommitted(at, kWeaponFileBytes)) return false;
    const std::uint8_t* p = memory.base() + at;
    return readGuestId(p) == 8u && readGuestId(p + 4u) == kWeaponFileCount &&
           readGuestId(p + 8u) == kWeaponFileFirstItem;
}

std::uint32_t weaponFile() {
    if (g_weapon_file != 0 && weaponFileAt(g_weapon_file)) return g_weapon_file;
    g_weapon_file = 0;
    const GuestMemory& memory = process().memory;
    constexpr std::uint32_t kPage = 0x1000u;
    for (std::uint32_t page = kWeaponFileSearchFirst; page < kWeaponFileSearchEnd; page += kPage) {
        if (!memory.isCommitted(page, kPage)) continue;
        for (std::uint32_t at = page; at < page + kPage; at += 4u) {
            if (readGuestId(memory.base() + at) != 8u || !weaponFileAt(at)) continue;
            g_weapon_file = at;
            logInfo("ITEMS: weapon list at 0x{:x}", at);
            return at;
        }
    }
    return 0;
}

// Where the record of `item` is, or 0.
std::uint32_t weaponRecord(std::uint32_t file, std::uint32_t item) {
    const std::uint8_t* base = process().memory.base();
    for (std::uint32_t i = 0; i < kWeaponFileCount; ++i) {
        const std::uint32_t record = file + 8u + i * kWeaponFileRecord;
        if (readGuestId(base + record) == item) return record;
    }
    return 0;
}

// Where the model name offset of `item` is, or 0.
std::uint32_t weaponModelField(std::uint32_t file, std::uint32_t item) {
    const std::uint32_t record = weaponRecord(file, item);
    return record != 0 ? record + kWeaponFileModelName : 0;
}

// The model name of the item with that field; empty when it does not lead into the list.
std::string weaponModelName(std::uint32_t file, std::uint32_t field) {
    const std::uint8_t* base = process().memory.base();
    const std::uint32_t name = field + readGuestId(base + field);
    if (name < file || name >= file + kWeaponFileBytes) return {};
    const std::uint8_t* const end = base + file + kWeaponFileBytes;
    return {base + name, std::find(base + name, end, std::uint8_t{0})};
}

}  // namespace

bool setWeaponLook(std::uint32_t item, std::uint32_t look) {
    const std::uint32_t file = weaponFile();
    if (file == 0) {
        logInfo("ITEMS: weapon list not found, no weapon skin");
        return false;
    }
    const std::uint32_t field = weaponModelField(file, item);
    const std::uint32_t from = weaponModelField(file, look);
    if (field == 0 || from == 0) return false;
    const std::uint32_t name = from + readGuestId(process().memory.base() + from);
    if (name < file || name >= file + kWeaponFileBytes) return false;
    std::array<std::uint8_t, 4> offset{};
    writeGuestWord(offset.data(), name - field);
    changeLook(field, offset);
    logInfo("ITEMS: weapon {:#x} looks like {:#x}", item, look);
    return true;
}

bool setWeaponModel(std::uint32_t item, std::string_view model) {
    const std::uint32_t file = weaponFile();
    const std::uint32_t field = file != 0 ? weaponModelField(file, item) : 0;
    if (field == 0) return false;
    const std::uint8_t* base = process().memory.base();
    const std::uint32_t name = field + readGuestId(base + field);
    if (name < file || name + model.size() >= file + kWeaponFileBytes) return false;
    const std::uint8_t* end = base + name + model.size();
    if (std::find(base + name, end, std::uint8_t{0}) != end || *end != 0) return false;
    const std::string own(reinterpret_cast<const char*>(base) + name, model.size());
    changeLook(name, {reinterpret_cast<const std::uint8_t*>(model.data()), model.size()});
    logInfo("ITEMS: weapon {:#x} has the model {} instead of {}", item, model, own);
    return true;
}

bool copyWeapon(std::uint32_t from, std::uint32_t item) {
    // The other texts of a record: keys, pictures, effects.
    constexpr std::array<std::uint32_t, 9> kTexts = {0x04u, 0x08u, 0x1cu, 0x28u, 0x30u, 0x38u, 0x54u, 0x5cu, 0x68u};
    const std::uint32_t file = weaponFile();
    const std::uint32_t source = file != 0 ? weaponRecord(file, from) : 0;
    const std::uint32_t target = file != 0 ? weaponRecord(file, item) : 0;
    if (source == 0 || target == 0 || source == target) return false;
    const std::string model = weaponModelName(file, source + kWeaponFileModelName);
    const std::string own_model = weaponModelName(file, target + kWeaponFileModelName);
    if (model.empty() || model.size() != own_model.size()) return false;
    const std::uint8_t* base = process().memory.base();
    std::array<std::uint8_t, kWeaponFileRecord> record{};
    std::copy_n(base + source, record.size(), record.begin());
    writeGuestWord(record.data(), item);
    for (const std::uint32_t text : kTexts) {
        if (const std::uint32_t offset = readGuestId(record.data() + text); offset != 0) {
            writeGuestWord(record.data() + text, source + offset - target);
        }
    }
    // The model name is written over by setWeaponModel(), so it stays in the item's own place.
    const std::uint32_t name = readGuestId(base + target + kWeaponFileModelName);
    writeGuestWord(record.data() + kWeaponFileModelName, name);
    changeLook(target, record);
    changeLook(target + kWeaponFileModelName + name,
               {reinterpret_cast<const std::uint8_t*>(model.data()), model.size()});
    logInfo("ITEMS: weapon {:#x} is a copy of {:#x}", item, from);
    return true;
}

void resetWeaponLooks() {
    // Loading another save may have moved the list; its fresh copy holds the own models again.
    if (!g_own_looks.empty() && g_weapon_file != 0 && weaponFileAt(g_weapon_file)) {
        // Backwards, so a weapon changed twice ends on what it had first.
        for (const OwnLook& own : std::views::reverse(g_own_looks)) {
            std::ranges::copy(own.bytes, process().memory.base() + own.address);
        }
    }
    g_own_looks.clear();
}

bool setCharacterExp(std::uint32_t character, std::uint32_t exp) {
    std::uint8_t* record = recordPointer(character);
    if (record == nullptr) return false;
    // The game adds each level's growth when the EXP crosses it and never takes growth away, so lowering EXP and
    // crossing the same levels again would add their growth twice.
    const std::uint32_t current = readGuestId(record + 0x20u);
    if (exp <= current) {
        logInfo("CHARACTERS: {} total EXP {} not lowered to {}", character, current, exp);
        return false;
    }
    writeGuestWord(record + 0x20u, exp);
    g_records_touched = true;
    logInfo("CHARACTERS: {} total EXP set to {}", character, exp);
    return true;
}

int levelCharactersTo(std::uint32_t level) {
    // Only characters on the party list: giving EXP to one who has not joined yet crashed the game at the end of
    // the next battle (pvp90), while the same jump for party members levels them normally (pvp91).
    const std::optional<std::vector<std::uint32_t>> party = readPartyList();
    if (!party) return 0;
    int raised = 0;
    for (const std::uint32_t character : *party) {
        if (character == 0u) continue;
        const std::optional<CharacterProgress> progress = characterProgress(character);
        const std::optional<LevelStats> target = levelStats(growthTable(character), level);
        if (!progress || !target) continue;
        if (progress->level >= level || progress->exp >= target->exp) continue;
        if (setCharacterExp(character, target->exp)) ++raised;
    }
    logInfo("CHARACTERS: EXP raised to level {} for {} characters; they level up after the next battle", level, raised);
    return raised;
}

namespace {

std::atomic<bool> g_max_ac_changed{false};
std::atomic<bool> g_max_ac_forgotten{false};

}  // namespace

void setMaxAcChanged(bool changed) { g_max_ac_changed.store(changed); }

bool takeMaxAcForgotten() { return g_max_ac_forgotten.exchange(false); }

namespace {

constexpr std::array<char, 4> kBuildMagic = {'X', '2', 'V', 'B'};
constexpr std::uint32_t kBuildVersion = 1;
constexpr std::size_t kBuildHeaderBytes = 8;  // the four letters and the version
constexpr std::size_t kBuildRecordsBytes = std::size_t{kCharacterCount} * kCharacterRecordCopyBytes;
constexpr std::size_t kBuildItemBytes = std::size_t{kItemIds} * 2u;

// FNV-1a over the build's bytes: a short value both players can compare in their logs.
std::uint64_t buildHash(std::span<const std::uint8_t> bytes) {
    std::uint64_t hash = 0xcbf29ce484222325ull;
    for (const std::uint8_t byte : bytes) hash = (hash ^ byte) * 0x100000001b3ull;
    return hash;
}

// Whether `file` is a build of this version with every character in its place.
bool buildChecksOut(std::span<const std::uint8_t> file, std::string_view from) {
    if (file.size() != kBuildHeaderBytes + kBuildRecordsBytes + kBuildItemBytes ||
        std::memcmp(file.data(), kBuildMagic.data(), kBuildMagic.size()) != 0 ||
        readGuestId(file.data() + kBuildMagic.size()) != kBuildVersion) {
        logInfo("BUILD: {} missing or not a version {} build", from, kBuildVersion);
        return false;
    }
    for (std::uint32_t c = 1; c <= kCharacterCount; c++) {
        const std::size_t record = kBuildHeaderBytes + std::size_t{c - 1u} * kCharacterRecordCopyBytes;
        if (readGuestId(file.data() + record + 0x08u) != c) {
            logInfo("BUILD: record {} in {} does not check out", c, from);
            return false;
        }
    }
    return true;
}

bool allRecordsValid() {
    for (std::uint32_t c = 1; c <= kCharacterCount; c++) {
        if (!characterRecordValid(c)) {
            logInfo("BUILD: record {} not found", c);
            return false;
        }
    }
    return true;
}

}  // namespace

std::size_t versusBuildSize() { return kBuildHeaderBytes + kBuildRecordsBytes + kBuildItemBytes; }

std::optional<std::vector<std::uint8_t>> makeVersusBuild(
        const std::array<std::span<const std::uint16_t>, kCharacterCount>& artes) {
    const std::uint32_t items = itemTable();
    if (!allRecordsValid() || items == 0) {
        logInfo("BUILD: the loaded save's characters or items are not there, no build made");
        return std::nullopt;
    }
    std::vector<std::uint8_t> file(kBuildMagic.begin(), kBuildMagic.end());
    file.insert(file.end(), {0, 0, 0, static_cast<std::uint8_t>(kBuildVersion)});
    const std::vector<std::uint8_t> records = copyRecords();
    file.insert(file.end(), records.begin(), records.end());
    for (std::uint32_t c = 1; c <= kCharacterCount; c++) {
        const std::span<std::uint8_t> record = std::span(file).subspan(
                kBuildHeaderBytes + std::size_t{c - 1u} * kCharacterRecordCopyBytes, kCharacterRecordCopyBytes);
        makeVersusFighter(record, artes[c - 1u]);
        // Neither a name a player has typed nor where this run keeps the records may make a difference.
        std::ranges::fill(record.subspan(kNameOffset, kNameBytes), std::uint8_t{0});
        const std::uint32_t here = readGuestId(record.data() + kRecordOwnAddresses[0]) - kRecordOwnPart;
        for (const std::uint32_t at : kRecordOwnAddresses) {
            writeGuestWord(record.data() + at, readGuestId(record.data() + at) - here);
        }
    }
    // An empty bag; All Gear fills it. Its first entry stands for no item and is never 0.
    file.resize(versusBuildSize());
    std::memcpy(file.data() + kBuildHeaderBytes + kBuildRecordsBytes, process().memory.base() + items, 2);
    return file;
}

bool applyVersusBuild(std::span<const std::uint8_t> file, std::string_view from) {
    if (!buildChecksOut(file, from)) return false;
    const std::span<const std::uint8_t> bytes = file.subspan(kBuildHeaderBytes);
    const std::uint32_t items = itemTable();
    if (!allRecordsValid() || items == 0) {
        logInfo("BUILD: the loaded save's characters or items are not there, nothing applied");
        return false;
    }
    for (std::uint32_t c = 1; c <= kCharacterCount; c++) {
        const std::uint8_t* record = bytes.data() + std::size_t{c - 1u} * kCharacterRecordCopyBytes;
        std::array<std::uint8_t, kNameBytes> name{};
        std::uint8_t* const field = record[kNameOffset] == 0 ? namePointer(c) : nullptr;
        if (field != nullptr) std::memcpy(name.data(), field, name.size());
        // Only up to the trailing container: its pointers belong to the loaded save (see loadCharacterRecords).
        placeCharacterRecord(c, record);
        if (field != nullptr) std::memcpy(field, name.data(), name.size());
    }
    std::uint8_t* table = process().memory.base() + items;
    if (g_kept_items.empty()) g_kept_items.assign(table, table + kBuildItemBytes);
    std::memcpy(table, bytes.data() + kBuildRecordsBytes, kBuildItemBytes);
    g_records_touched = true;
    g_items_touched = true;
    // The records hold the build's own max AC now. Putting back what the last duel's fighters had would change it, and
    // online on one side only: there the last duel may have been a training alone, with this PC's own build.
    g_max_ac_forgotten.store(true);
    g_all_gear.store(false);  // the bag is the build's now
    logInfo("BUILD: {} applied, hash {:016x}", from, buildHash(bytes));
    return true;
}

bool savingBlocked() {
    return g_pvp_characters.load() || g_records_unrestored.load() || g_items_touched || g_records_touched ||
           g_max_ac_changed.load();
}

namespace {
std::atomic<std::uint32_t> g_save_loads{0};
std::atomic<bool> g_save_in_memory{false};
}  // namespace

std::uint32_t saveLoadCount() { return g_save_loads.load(); }

void mapReached() { g_save_in_memory.store(true); }

void saveLoaded() {
    g_save_in_memory.store(false);
    g_save_loads.fetch_add(1);
    if (g_pvp_characters.load()) return;  // a load while on is caught by the level and weapon check when switching off
    g_records_unrestored.store(false);
    g_ludger_l1_lock.store(false);  // the loaded Ludger is the save's own
    g_kept_items.clear();
    g_items_touched = false;
    g_records_touched = false;
    g_all_gear.store(false);  // the loaded bag is the save's own
    g_max_ac_changed.store(false);
    g_max_ac_forgotten.store(true);
}

namespace {

struct Story {
    std::uint32_t load = 0;  // saveLoadCount() of the save it belongs to
    std::vector<std::uint8_t> records;
    std::vector<std::uint8_t> items;
    std::vector<std::uint32_t> party;
    // Whether the trainer had changed something before.
    bool records_unrestored = false;
    bool records_touched = false;
    bool items_touched = false;
    bool all_gear = false;
    std::vector<std::uint8_t> kept_items;
};
std::optional<Story> g_story;

}  // namespace

bool keepStory() {
    if (g_story && g_story->load == saveLoadCount()) return true;
    g_story.reset();
    if (!g_save_in_memory.load()) return false;
    const std::uint32_t items = itemTable();
    const std::optional<std::vector<std::uint32_t>> party = readPartyList();
    if (!allRecordsValid() || items == 0 || !party) return false;
    const std::uint8_t* const table = process().memory.base() + items;
    g_story = Story{.load = saveLoadCount(),
                    .records = copyRecords(),
                    .items = {table, table + kBuildItemBytes},
                    .party = *party,
                    .records_unrestored = g_records_unrestored.load(),
                    .records_touched = g_records_touched,
                    .items_touched = g_items_touched,
                    .all_gear = g_all_gear.load(),
                    .kept_items = g_kept_items};
    logInfo("STORY: the save's characters, bag and party are kept");
    return true;
}

void putStoryLooksBack() {
    if (!g_story || g_story->load != saveLoadCount() || !allRecordsValid()) return;
    for (std::uint32_t c = 1; c <= kCharacterCount; c++) {
        const std::uint8_t* const own = g_story->records.data() + std::size_t{c - 1u} * kCharacterRecordCopyBytes;
        std::memcpy(process().memory.base() + characterRecord(c) + kWorn, own + kWorn, g_first_look.size());
    }
}

bool putStoryBack() {
    if (!g_story || g_story->load != saveLoadCount()) {
        g_story.reset();
        return true;
    }
    if (pvpCharactersOn()) setPvpCharacters(false, {});
    const std::uint32_t items = itemTable();
    if (!allRecordsValid() || items == 0) {
        logWarn("STORY: the characters or the bag are not there, nothing put back; saving stays blocked");
        return false;
    }
    for (std::uint32_t c = 1; c <= kCharacterCount; c++) {
        placeCharacterRecord(c, g_story->records.data() + std::size_t{c - 1u} * kCharacterRecordCopyBytes);
    }
    std::uint8_t* const table = process().memory.base() + items;
    std::ranges::copy(g_story->items, table);
    if (const auto now = readPartyList(); now && now->size() == g_story->party.size()) {
        for (std::uint32_t position = 0; position < now->size(); ++position) {
            if ((*now)[position] != g_story->party[position]) writePartyMember(position, g_story->party[position]);
        }
    }
    if (copyRecords() != g_story->records || !std::ranges::equal(g_story->items, std::span(table, kBuildItemBytes)) ||
        readPartyList() != g_story->party) {
        logWarn("STORY: not everything is the save's again; saving stays blocked until a save is loaded");
        return false;
    }
    g_records_unrestored.store(g_story->records_unrestored);
    g_records_touched = g_story->records_touched;
    g_items_touched = g_story->items_touched;
    g_all_gear.store(g_story->all_gear);
    g_kept_items = std::move(g_story->kept_items);
    g_ludger_l1_lock.store(false);
    // The rules would write the max AC of the last match's fighters back into these records.
    g_max_ac_changed.store(false);
    g_max_ac_forgotten.store(true);
    g_story.reset();
    logInfo("STORY: the save's characters, bag and party are back{}", savingBlocked() ? "" : ", saving works");
    return true;
}
}  // namespace tox2

bool tox2SecondRecordOn() { return tox2::secondRecordOn(); }

bool tox2IsSecondOne(const std::uint8_t* base, std::uint32_t actor) {
    const std::uint32_t character = tox2::g_second_character.load();
    return character != 0 && actor != 0 && tox2::readGuestId(base + actor + tox2::kActorCharacter) == character &&
           tox2::readGuestId(base + actor + tox2::kActorPosition) == kTox2SecondPosition &&
           tox2::readGuestId(base + actor + tox2::kActorSide) == 0;
}

void tox2FillSecondRecord(std::uint32_t actor, std::uint32_t record) {
    tox2::placeRecordAt(record, tox2::g_second_record.data());
    tox2::g_second_actor.store(actor);
    tox2::g_second_live.store(record);
    tox2::logInfo("CHARACTERS: player 2's fighter at 0x{:x} has their own record at 0x{:x}", actor, record);
}

bool tox2LendSecondLook(std::uint32_t actor) {
    const std::uint32_t character = tox2::g_second_character.load();
    if (character == 0 || actor == 0 || actor != tox2::g_second_actor.load()) return false;
    std::uint8_t* worn = tox2::process().memory.base() + tox2::characterRecord(character) + tox2::kWorn;
    std::memcpy(tox2::g_first_look.data(), worn, tox2::g_first_look.size());
    std::memcpy(worn, tox2::g_second_record.data() + tox2::kWorn, tox2::g_first_look.size());
    return true;
}

void tox2TakeSecondLookBack() {
    const std::uint32_t character = tox2::g_second_character.load();
    if (character == 0) return;
    std::uint8_t* worn = tox2::process().memory.base() + tox2::characterRecord(character) + tox2::kWorn;
    std::memcpy(worn, tox2::g_first_look.data(), tox2::g_first_look.size());
}
