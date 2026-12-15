#include "core/guest_dump.h"

#include <array>
#include <atomic>
#include <charconv>
#include <filesystem>
#include <format>
#include <fstream>
#include <system_error>
#include <thread>
#include <vector>

#include "core/fatal.h"
#include "core/guest_memory.h"
#include "core/log.h"
#include "crypto/host_crypto.h"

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

}  // namespace

namespace {

constexpr std::uint32_t kPartyListCopies[2] = {0x33750028u, 0x337500dcu};

bool partyListValid() {
    const GuestMemory& memory = process().memory;
    for (const std::uint32_t list : kPartyListCopies) {
        if (!memory.isCommitted(list, kPartyListSlots * 4)) return false;
        for (std::uint32_t i = 0; i < kPartyListSlots; i++) {
            if (readGuestId(memory.base() + list + i * 4) > 9) return false;
        }
    }
    return true;
}

}  // namespace

std::optional<std::vector<std::uint32_t>> readPartyList() {
    if (!partyListValid()) return std::nullopt;
    std::vector<std::uint32_t> ids;
    for (std::uint32_t i = 0; i < kPartyListSlots; i++) {
        ids.push_back(readGuestId(process().memory.base() + kPartyListCopies[0] + i * 4));
    }
    return ids;
}

bool writePartyMember(std::uint32_t position, std::uint32_t character) {
    if (position >= kPartyListSlots || character > 9 || !partyListValid()) return false;
    for (const std::uint32_t list : kPartyListCopies) {
        std::uint8_t* p = process().memory.base() + list + position * 4;
        p[0] = 0;
        p[1] = 0;
        p[2] = 0;
        p[3] = static_cast<std::uint8_t>(character);
    }
    logInfo("PARTY: position {} set to character {}", position + 1, character);
    return true;
}

bool requestGuestSnapshot() {
    bool expected = false;
    if (!g_snapshot_running.compare_exchange_strong(expected, true)) return false;
    std::thread(&writeGuestSnapshot).detach();
    return true;
}

}  // namespace tox2
