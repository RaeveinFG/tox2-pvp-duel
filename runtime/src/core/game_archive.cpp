#include "core/game_archive.h"

#include <algorithm>
#include <cstring>
#include <utility>

#include "core/lzma_decode.h"

namespace tox2 {

namespace {

// The index: offsets of its two tables, each from its own field, and their lengths. The first table holds (hash,
// record) pairs. A record is the file's length, its stored length and its offset in the data file (u64 each), the hash,
// then the extension.
constexpr std::size_t kHashTableField = 0x08;
constexpr std::size_t kHashCountField = 0x0c;
constexpr std::size_t kRecordTableField = 0x10;
constexpr std::size_t kRecordCountField = 0x1c;
constexpr std::size_t kRecordSize = 40;
constexpr std::size_t kExtensionOffset = 0x1c;
constexpr std::size_t kExtensionSize = 10;

// The archive's name hash (TLTool's TLHash): upper-case ASCII bytes, hash ^= b + (hash << 6) + (hash >> 2) +
// 0x9e3779b9, starting from 0.
std::uint32_t nameHash(std::string_view name) {
    std::uint32_t hash = 0;
    for (const char ch : name) {
        auto b = static_cast<std::uint8_t>(ch);
        if (b >= 'a' && b <= 'z') b = static_cast<std::uint8_t>(b - 0x20);
        hash ^= b + (hash << 6) + (hash >> 2) + 0x9e3779b9u;
    }
    return hash;
}

std::uint32_t le32(const std::uint8_t* p) {
    return p[0] | (std::uint32_t{p[1]} << 8) | (std::uint32_t{p[2]} << 16) | (std::uint32_t{p[3]} << 24);
}
std::uint16_t le16(const std::uint8_t* p) { return static_cast<std::uint16_t>(p[0] | (p[1] << 8)); }

// TLZC: 0x18-byte header ("TLZC", method 4 = LZMA at byte 5, sizes at 8 and 12), the 5 LZMA properties bytes, a
// little-endian u16 compressed size per 64 KiB chunk (0 = stored), then the chunks, each a raw LZMA stream.
std::optional<std::vector<std::uint8_t>> inflate(const std::vector<std::uint8_t>& raw, std::size_t length) {
    constexpr std::size_t kHeader = 0x18;
    constexpr std::size_t kProps = 5;
    constexpr std::size_t kChunk = 0x10000;
    if (raw.size() < kHeader + kProps || std::memcmp(raw.data(), "TLZC", 4) != 0 || raw[5] != 4) {
        return std::nullopt;
    }
    const std::uint32_t usize = le32(raw.data() + 12);
    if (usize != length) return std::nullopt;
    const std::size_t chunks = (usize + kChunk - 1) / kChunk;
    const std::span<const std::uint8_t> props(raw.data() + kHeader, kProps);
    std::size_t pos = kHeader + kProps + 2 * chunks;
    if (pos > raw.size()) return std::nullopt;
    std::vector<std::uint8_t> out;
    out.reserve(usize);
    std::vector<std::uint8_t> chunk;
    for (std::size_t i = 0; i < chunks; ++i) {
        const std::size_t size = le16(raw.data() + kHeader + kProps + 2 * i);
        const std::size_t want = std::min(kChunk, usize - i * kChunk);
        const std::size_t take = size == 0 ? want : size;
        if (pos + take > raw.size()) return std::nullopt;
        const std::span<const std::uint8_t> input(raw.data() + pos, take);
        if (size == 0) {
            out.insert(out.end(), input.begin(), input.end());
        } else if (lzmaDecodeRaw(props, input, want, chunk)) {
            out.insert(out.end(), chunk.begin(), chunk.end());
        } else {
            return std::nullopt;
        }
        pos += take;
    }
    return out;
}

std::string stripRuby(std::string text) {
    for (std::size_t open = text.find("<Ruby"); open != std::string::npos; open = text.find("<Ruby", open)) {
        const std::size_t body = text.find('>', open);
        if (body == std::string::npos) break;
        text.erase(open, body + 1 - open);
    }
    for (std::size_t close = text.find("</Ruby>"); close != std::string::npos; close = text.find("</Ruby>")) {
        text.erase(close, 7);
    }
    return text;
}

}  // namespace

std::uint32_t readBe32(std::span<const std::uint8_t> data, std::size_t at) {
    if (at + 4 > data.size()) return 0;
    return (std::uint32_t{data[at]} << 24) | (std::uint32_t{data[at + 1]} << 16) | (std::uint32_t{data[at + 2]} << 8) |
           data[at + 3];
}

std::uint64_t readBe64(std::span<const std::uint8_t> data, std::size_t at) {
    return (std::uint64_t{readBe32(data, at)} << 32) | readBe32(data, at + 4);
}

std::size_t archiveRecordsAt(std::span<const std::uint8_t> index) {
    return index.size() < kRecordTableField + 4 ? 0 : kRecordTableField + readBe32(index, kRecordTableField);
}

bool GameArchive::open(const std::filesystem::path& index, const std::filesystem::path& data) {
    auto bytes = host::readFile(index);
    if (!bytes) return false;
    index_ = std::move(*bytes);
    const std::size_t hashes = kHashTableField + readBe32(index_, kHashTableField);
    const std::uint32_t hash_count = readBe32(index_, kHashCountField);
    records_ = archiveRecordsAt(index_);
    record_count_ = readBe32(index_, kRecordCountField);
    if (hash_count == 0 || hashes + std::size_t{hash_count} * 8 > index_.size() ||
        records_ + std::size_t{record_count_} * kRecordSize > index_.size()) {
        return false;
    }
    by_hash_.clear();
    for (std::uint32_t i = 0; i < hash_count; ++i) {
        const std::size_t entry = hashes + std::size_t{i} * 8;
        by_hash_.emplace(readBe32(index_, entry), readBe32(index_, entry + 4));
    }
    auto file = host::File::open(data, true, false, host::OpenMode::OpenExisting);
    if (!file) return false;
    data_ = std::move(*file);
    return true;
}

bool GameArchive::openInstall(const std::filesystem::path& usrdir) {
    return open(usrdir / "FILEHEADER.TOFHDB", usrdir / "TLFILE.TLDAT");
}

std::optional<std::vector<std::uint8_t>> GameArchive::read(std::string_view name) { return readHash(nameHash(name)); }

std::optional<std::vector<std::uint8_t>> GameArchive::readHash(std::uint32_t hash) {
    const auto found = by_hash_.find(hash);
    if (found == by_hash_.end()) return std::nullopt;
    return readRecord(found->second);
}

std::vector<std::vector<std::uint8_t>> GameArchive::readAll(std::string_view extension) {
    std::vector<std::vector<std::uint8_t>> files;
    for (std::uint32_t record = 0; record < record_count_; ++record) {
        const std::size_t at = records_ + std::size_t{record} * kRecordSize + kExtensionOffset;
        const std::string_view stored(reinterpret_cast<const char*>(index_.data()) + at, kExtensionSize);
        if (stored.substr(0, stored.find('\0')) != extension) continue;
        if (auto file = readRecord(record)) files.push_back(std::move(*file));
    }
    return files;
}

std::optional<std::vector<std::uint8_t>> GameArchive::readRecord(std::uint32_t record) {
    if (record >= record_count_) return std::nullopt;
    const std::size_t at = records_ + std::size_t{record} * kRecordSize;
    const std::uint64_t length = readBe64(index_, at);
    const std::uint64_t stored = readBe64(index_, at + 8);
    const std::uint64_t offset = readBe64(index_, at + 16);
    constexpr std::uint64_t kLimit = 16u << 20;
    if (length > kLimit || stored > kLimit) return std::nullopt;
    std::vector<std::uint8_t> raw(static_cast<std::size_t>(stored));
    if (!data_.seek(static_cast<std::int64_t>(offset), 0)) return std::nullopt;
    const auto got = data_.read(raw.data(), raw.size());
    if (!got || *got != raw.size()) return std::nullopt;
    if (length == stored) return raw;
    return inflate(raw, static_cast<std::size_t>(length));
}

std::string readGameString(std::span<const std::uint8_t> data, std::size_t at) {
    if (at >= data.size()) return {};
    const auto rest = data.subspan(at);
    const auto end = std::ranges::find(rest, std::uint8_t{0});
    if (end == rest.end()) return {};
    return {rest.begin(), end};
}

std::unordered_map<std::string, std::string> readStringTable(std::span<const std::uint8_t> table) {
    // A count at 4, then for each text the offsets of its name and of itself, each from its own field.
    std::unordered_map<std::string, std::string> texts;
    const std::uint32_t count = readBe32(table, 4);
    for (std::uint32_t i = 0; i < count && 8 + (std::size_t{i} + 1) * 8 <= table.size(); ++i) {
        const std::size_t field = 8 + std::size_t{i} * 8;
        const std::uint32_t name = readBe32(table, field);
        const std::uint32_t text = readBe32(table, field + 4);
        if (name == 0 || text == 0) continue;
        texts.emplace(readGameString(table, field + name), stripRuby(readGameString(table, field + 4 + text)));
    }
    return texts;
}

}  // namespace tox2
