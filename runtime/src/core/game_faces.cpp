#include "core/game_faces.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <format>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <system_error>
#include <unordered_map>

#include "core/log.h"
#include "core/lzma_decode.h"
#include "lv2/vfs.h"

namespace tox2 {
namespace {

// FILEHEADER.TOFHDB of BLJS10188: the hash table (hash, index pairs) from byte 40, its length at byte 12; the file
// records (length, stored length, offset: big-endian u64 each) are 40 bytes apart from kFileArray.
constexpr std::size_t kFileArray = 1754608;
constexpr std::size_t kFileRecord = 40;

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

std::uint32_t be32(const std::uint8_t* p) {
    return (std::uint32_t{p[0]} << 24) | (std::uint32_t{p[1]} << 16) | (std::uint32_t{p[2]} << 8) | p[3];
}
std::uint64_t be64(const std::uint8_t* p) { return (std::uint64_t{be32(p)} << 32) | be32(p + 4); }
std::uint32_t le32(const std::uint8_t* p) {
    return p[0] | (std::uint32_t{p[1]} << 8) | (std::uint32_t{p[2]} << 16) | (std::uint32_t{p[3]} << 24);
}
std::uint16_t le16(const std::uint8_t* p) { return static_cast<std::uint16_t>(p[0] | (p[1] << 8)); }

class Archive {
public:
    bool open(const std::filesystem::path& usrdir) {
        std::ifstream header(usrdir / "FILEHEADER.TOFHDB", std::ios::binary);
        if (!header) return false;
        header_.assign(std::istreambuf_iterator<char>(header), {});
        if (header_.size() < kFileArray) return false;
        const std::uint32_t count = be32(header_.data() + 12);
        if (40 + std::size_t{count} * 8 > header_.size()) return false;
        for (std::uint32_t i = 0; i < count; ++i) {
            const std::uint8_t* entry = header_.data() + 40 + std::size_t{i} * 8;
            index_.emplace(be32(entry), be32(entry + 4));
        }
        data_.open(usrdir / "TLFILE.TLDAT", std::ios::binary);
        return static_cast<bool>(data_);
    }

    // The file's bytes, inflated when it is stored as a TLZC item.
    std::optional<std::vector<std::uint8_t>> read(std::string_view name) {
        const auto found = index_.find(nameHash(name));
        if (found == index_.end()) return std::nullopt;
        const std::size_t at = kFileArray + std::size_t{found->second} * kFileRecord;
        if (at + 24 > header_.size()) return std::nullopt;
        const std::uint64_t length = be64(header_.data() + at);
        const std::uint64_t stored = be64(header_.data() + at + 8);
        const std::uint64_t offset = be64(header_.data() + at + 16);
        constexpr std::uint64_t kLimit = 16u << 20;
        if (length > kLimit || stored > kLimit) return std::nullopt;
        std::vector<std::uint8_t> raw(static_cast<std::size_t>(stored));
        data_.clear();
        data_.seekg(static_cast<std::streamoff>(offset));
        if (!data_.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(raw.size()))) {
            return std::nullopt;
        }
        if (length == stored) return raw;
        return inflate(raw, static_cast<std::size_t>(length));
    }

private:
    // TLZC: 0x18-byte header ("TLZC", method 4 = LZMA at byte 5, sizes at 8 and 12), the 5 LZMA properties bytes, a
    // little-endian u16 compressed size per 64 KiB chunk (0 = stored), then the chunks, each a raw LZMA stream.
    static std::optional<std::vector<std::uint8_t>> inflate(const std::vector<std::uint8_t>& raw, std::size_t length) {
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

    std::vector<std::uint8_t> header_;
    std::unordered_map<std::uint32_t, std::uint32_t> index_;
    std::ifstream data_;
};

}  // namespace

std::optional<FaceAtlas> loadFaceAtlas(const std::filesystem::path& usrdir) {
    Archive archive;
    if (!archive.open(usrdir)) return std::nullopt;
    FaceAtlas atlas;
    atlas.width = kFaceWidth * kFaceCount;
    atlas.height = kFaceHeight;
    atlas.rgba.assign(std::size_t{atlas.width} * atlas.height * 4, 0);
    for (int face = 0; face < kFaceCount; ++face) {
        const std::string base = std::format("GUI_MNU_COM_CHARA{:02}_TOX2", face);
        // The meta file (MTEX): width at 0x0e, height at 0x10 (big-endian u16), PS3 texture format at 0x14.
        const auto meta = archive.read(base + ".TOTEXB");
        const auto pixels = archive.read(base + ".TOTEXP");
        if (!meta || !pixels || meta->size() < 0x15 || std::memcmp(meta->data(), "MTEX", 4) != 0) continue;
        const std::uint32_t width = (std::uint32_t{(*meta)[0x0e]} << 8) | (*meta)[0x0f];
        const std::uint32_t height = (std::uint32_t{(*meta)[0x10]} << 8) | (*meta)[0x11];
        // 0x85 is A8R8G8B8 (bytes A, R, G, B); 0x20 marks a linear (not swizzled) layout.
        constexpr std::uint8_t kLinearArgb8 = 0xa5;
        const std::uint8_t format = (*meta)[0x14] & 0xbf;
        if (format != kLinearArgb8 || width != kFaceWidth || height != kFaceHeight ||
            pixels->size() < std::size_t{width} * height * 4) {
            logWarn("tox2: faces: {} is {}x{} format {:#x}, not a linear 152x104 ARGB picture", base, width, height,
                    format);
            continue;
        }
        for (std::uint32_t y = 0; y < height; ++y) {
            for (std::uint32_t x = 0; x < width; ++x) {
                const std::uint8_t* src = pixels->data() + (std::size_t{y} * width + x) * 4;
                std::uint8_t* dst =
                        atlas.rgba.data() +
                        (std::size_t{y} * atlas.width + kFaceWidth * static_cast<std::uint32_t>(face) + x) * 4;
                dst[0] = src[1];
                dst[1] = src[2];
                dst[2] = src[3];
                dst[3] = src[0];
            }
        }
        atlas.present |= 1u << face;
    }
    if (atlas.present == 0) return std::nullopt;
    return atlas;
}

std::optional<std::filesystem::path> gameUsrdir() {
    for (const std::string_view guest : {"/dev_hdd0/game/BLJS10188_INSTALL/USRDIR", "/dev_bdvd/PS3_GAME/USRDIR"}) {
        const VfsResolution resolved = resolveVfs(guest);
        std::error_code ec;
        if (resolved.status == VfsStatus::Ok && std::filesystem::exists(resolved.host / "TLFILE.TLDAT", ec)) {
            return resolved.host;
        }
    }
    return std::nullopt;
}

}  // namespace tox2
