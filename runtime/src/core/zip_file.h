#pragma once

// Reads the list of a ZIP file and the files in it. Only what a fighter file needs (core/fighter_packages.h): files
// stored as they are or deflated, up to 4 GB, nothing encrypted.

#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <vector>

#include "core/host_file.h"

namespace tox2 {

struct ZipEntry {
    std::string name;          // with '/' between folders
    std::uint64_t offset = 0;  // of its bytes in the ZIP file
    std::uint64_t stored = 0;  // so many bytes there
    std::uint64_t size = 0;    // so many when inflated
    bool deflated = false;     // else `stored` equals `size` and the bytes can be read where they are
};

class ZipFile {
public:
    // Why not, in a few words, when it is not a whole ZIP file. Entries for folders are left out.
    static std::expected<ZipFile, std::string> open(const std::filesystem::path& path);

    const std::vector<ZipEntry>& entries() const { return entries_; }
    std::expected<std::vector<std::uint8_t>, std::string> read(const ZipEntry& entry);

private:
    explicit ZipFile(host::File file) : file_(std::move(file)) {}
    bool readAt(std::uint64_t offset, std::vector<std::uint8_t>& bytes);
    std::expected<void, std::string> readList();

    host::File file_;
    std::vector<ZipEntry> entries_;
};

}  // namespace tox2
