#pragma once

// A decrypted PS3 disc image (.iso, ISO 9660 with Joliet names when present) used in place of the disc folder.
// Once mounted, host paths below the image file name the files inside it, as if the .iso were a folder:
// "<image>/PS3_GAME/PARAM.SFO". Every function of host_file.h follows that mapping, read-only, so the VFS can mount
// /dev_bdvd on the image path like on a folder. Names inside the image match without regard to case, as the
// Windows file system does for a folder.

#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace tox2::host {

// True for a path whose extension is .iso (any case).
bool isDiscImagePath(const std::filesystem::path& path);

// Reads the directory tree of `image` and mounts it; replaces an image mounted before. The tree stays in memory;
// file data is read from the image when a file is read. Call before guest code runs: lookups do not lock.
std::expected<void, std::string> mountDiscImage(const std::filesystem::path& image);
void unmountDiscImage();

namespace detail {

struct ImageExtent {
    std::uint64_t offset;
    std::uint64_t size;
};

struct ImageNode {
    bool is_dir = false;
    std::uint64_t size = 0;
    std::vector<ImageExtent> extents;                    // files only
    std::vector<std::pair<std::string, bool>> children;  // folders only: UTF-8 name and whether it is a folder
    // The contents of a file that is compressed in its image, inflated. Null: they are read from `extents`.
    std::shared_ptr<const std::vector<std::uint8_t>> bytes;
};
// By their paths below the image in small ASCII letters, with '/' between folders and "" for the image itself.
using ImageNodes = std::unordered_map<std::string, ImageNode>;

// Mounts another file whose contents are known already, beside the disc image: a fighter file (fighter_packages.h).
// Like mountDiscImage() only before guest code runs.
void addImage(const std::filesystem::path& image, ImageNodes nodes);
void removeImages();

struct ImageHit {
    const ImageNode* node = nullptr;  // null: the path is inside the image, but nothing there has that name
    std::filesystem::path image;      // the image file
};

// The entry for `host` of the mounted image it is in, or nullopt when `host` is no image and no path below one.
std::optional<ImageHit> findInImage(const std::filesystem::path& host);

}  // namespace detail
}  // namespace tox2::host
