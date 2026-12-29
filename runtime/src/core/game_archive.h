#pragma once

// Reads files out of the game's own archives while the runtime runs: the portraits, arte names and item lists the
// Versus menus show come from the player's install and are never shipped.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "core/host_file.h"

namespace tox2 {

// Big-endian numbers, as the game's files hold them.
std::uint32_t readBe32(std::span<const std::uint8_t> data, std::size_t at);
std::uint64_t readBe64(std::span<const std::uint8_t> data, std::size_t at);

// One archive: an index (FILEHEADER.TOFHDB) that says where each file is in the data file (TLFILE.TLDAT). A DLC pack is
// a small one of the same form (FILEHEADER.EDAT, TLFILE.EDAT).
class GameArchive {
public:
    // False when the files cannot be read or the first one is not an index: a DLC pack that is still encrypted, say.
    bool open(const std::filesystem::path& index, const std::filesystem::path& data);
    // The archive of an install; `usrdir` holds both files.
    bool openInstall(const std::filesystem::path& usrdir);

    // The file's bytes, inflated when it is stored as a TLZC item. Nullopt when there is none or it cannot be read.
    std::optional<std::vector<std::uint8_t>> read(std::string_view name);
    std::optional<std::vector<std::uint8_t>> readHash(std::uint32_t hash);
    // Every file with this extension ("ITMDB"), in the index's order. For the small archives: it looks at each entry.
    std::vector<std::vector<std::uint8_t>> readAll(std::string_view extension);

private:
    std::optional<std::vector<std::uint8_t>> readRecord(std::uint32_t record);

    std::vector<std::uint8_t> index_;
    std::size_t records_ = 0;  // where the file records begin
    std::uint32_t record_count_ = 0;
    std::unordered_map<std::uint32_t, std::uint32_t> by_hash_;
    host::File data_;
};

// Where the file records begin in the archive's index (FILEHEADER.TOFHDB), which every release has at another place.
// 0 when `index` is too short to say.
std::size_t archiveRecordsAt(std::span<const std::uint8_t> index);

// A NUL-terminated string at `at`, or empty when there is none.
std::string readGameString(std::span<const std::uint8_t> data, std::size_t at);

// The texts of a string table (.SDBJPN, .SDBENG) by their names. The Japanese ones mark readings as
// <Ruby text="...">word</Ruby>; only the word is kept.
std::unordered_map<std::string, std::string> readStringTable(std::span<const std::uint8_t> table);

}  // namespace tox2
