#include "core/zip_file.h"

#include <algorithm>
#include <limits>
#include <string_view>
#include <utility>

#include <zlib.h>

namespace tox2 {
namespace {

// The three records of a ZIP file, all numbers little endian: one per file in front of its bytes, one per file in the
// list behind them all, and the end, which says where that list is.
constexpr std::uint32_t kLocalMark = 0x04034b50;
constexpr std::uint32_t kListMark = 0x02014b50;
constexpr std::uint32_t kEndMark = 0x06054b50;
constexpr std::size_t kLocalBytes = 30;
constexpr std::size_t kListBytes = 46;
constexpr std::size_t kEndBytes = 22;
constexpr std::size_t kLongestComment = 0xffff;
constexpr std::uint16_t kEncrypted = 1;
constexpr std::uint16_t kStored = 0;
constexpr std::uint16_t kDeflated = 8;
// In the place of a number that does not fit; the real one is in a record this reader does not know.
constexpr std::uint32_t kTooLarge = 0xffffffff;
// No fighter comes near these; they keep a damaged file from asking for gigabytes.
constexpr std::uint64_t kLargestInflated = std::uint64_t{512} << 20;

std::uint16_t le16(const std::uint8_t* p) { return static_cast<std::uint16_t>(p[0] | p[1] << 8); }
std::uint32_t le32(const std::uint8_t* p) { return le16(p) | std::uint32_t{le16(p + 2)} << 16; }

constexpr const char* kDamaged = "the file is damaged or not complete";

}  // namespace

std::expected<ZipFile, std::string> ZipFile::open(const std::filesystem::path& path) {
    auto file = host::File::open(path, true, false, host::OpenMode::OpenExisting);
    if (!file) return std::unexpected("the file cannot be opened");
    ZipFile zip(std::move(*file));
    if (auto list = zip.readList(); !list) return std::unexpected(list.error());
    return zip;
}

bool ZipFile::readAt(std::uint64_t offset, std::vector<std::uint8_t>& bytes) {
    if (!file_.seek(static_cast<std::int64_t>(offset), 0)) return false;
    for (std::size_t done = 0; done < bytes.size();) {
        const auto got = file_.read(bytes.data() + done, bytes.size() - done);
        if (!got || *got == 0) return false;
        done += static_cast<std::size_t>(*got);
    }
    return true;
}

std::expected<void, std::string> ZipFile::readList() {
    const auto info = file_.info();
    if (!info || info->size < kEndBytes) return std::unexpected(kDamaged);
    std::vector<std::uint8_t> tail(
            static_cast<std::size_t>(std::min<std::uint64_t>(info->size, kEndBytes + kLongestComment)));
    if (!readAt(info->size - tail.size(), tail)) return std::unexpected(kDamaged);
    std::size_t end = tail.size() - kEndBytes;
    while (le32(tail.data() + end) != kEndMark) {
        if (end == 0) return std::unexpected(kDamaged);
        --end;
    }
    const std::size_t count = le16(tail.data() + end + 10);
    const std::uint32_t list_bytes = le32(tail.data() + end + 12);
    const std::uint32_t list_at = le32(tail.data() + end + 16);
    if (std::uint64_t{list_at} + list_bytes > info->size) return std::unexpected(kDamaged);
    std::vector<std::uint8_t> list(list_bytes);
    if (!readAt(list_at, list)) return std::unexpected(kDamaged);
    std::vector<std::uint8_t> local(kLocalBytes);
    std::size_t at = 0;
    for (std::size_t i = 0; i < count; ++i) {
        if (at + kListBytes > list.size() || le32(list.data() + at) != kListMark) return std::unexpected(kDamaged);
        const std::uint8_t* const row = list.data() + at;
        const std::size_t name_bytes = le16(row + 28);
        const std::size_t next = at + kListBytes + name_bytes + le16(row + 30) + le16(row + 32);
        if (next > list.size()) return std::unexpected(kDamaged);
        const std::uint16_t method = le16(row + 10);
        ZipEntry entry;
        entry.name.assign(reinterpret_cast<const char*>(row + kListBytes), name_bytes);
        std::ranges::replace(entry.name, '\\', '/');
        entry.stored = le32(row + 20);
        entry.size = le32(row + 24);
        entry.deflated = method == kDeflated;
        const std::uint32_t local_at = le32(row + 42);
        at = next;
        if (entry.name.ends_with('/')) continue;
        if ((le16(row + 8) & kEncrypted) != 0) return std::unexpected("it has a password");
        if (method != kStored && method != kDeflated)
            return std::unexpected("it is packed in a way that only some programs know");
        if (entry.stored == kTooLarge || entry.size == kTooLarge || local_at == kTooLarge)
            return std::unexpected("it is too large");
        // The name and the extra field in front of the bytes need not be as long as those in the list.
        if (!readAt(local_at, local) || le32(local.data()) != kLocalMark) return std::unexpected(kDamaged);
        entry.offset = std::uint64_t{local_at} + kLocalBytes + le16(local.data() + 26) + le16(local.data() + 28);
        if (entry.offset + entry.stored > info->size || (!entry.deflated && entry.stored != entry.size))
            return std::unexpected(kDamaged);
        entries_.push_back(std::move(entry));
    }
    return {};
}

std::expected<std::vector<std::uint8_t>, std::string> ZipFile::read(const ZipEntry& entry) {
    std::vector<std::uint8_t> stored(static_cast<std::size_t>(entry.stored));
    if (!readAt(entry.offset, stored)) return std::unexpected(kDamaged);
    if (!entry.deflated) return stored;
    if (entry.size > kLargestInflated) return std::unexpected("it is too large");
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(entry.size));
    z_stream stream{};
    // Negative: the bytes are a deflate stream alone, without a header of zlib's.
    if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) return std::unexpected(kDamaged);
    std::uint8_t nothing = 0;  // an empty file still has a stream, which wants a place to write to
    stream.next_in = stored.data();
    stream.avail_in = static_cast<uInt>(stored.size());
    stream.next_out = bytes.empty() ? &nothing : bytes.data();
    stream.avail_out = static_cast<uInt>(bytes.size());
    const int result = inflate(&stream, Z_FINISH);
    const bool whole = result == Z_STREAM_END && stream.total_out == bytes.size();
    inflateEnd(&stream);
    if (!whole) return std::unexpected(kDamaged);
    return bytes;
}

}  // namespace tox2
