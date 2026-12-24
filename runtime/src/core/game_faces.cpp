#include "core/game_faces.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <format>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>

#include "core/game_archive.h"
#include "core/log.h"
#include "lv2/vfs.h"

namespace tox2 {

bool replaceFace(FaceAtlas& atlas, int face, const RgbaImage& picture) {
    if (face < 0 || face >= kFaceCount || picture.width != kFaceWidth || picture.height != kFaceHeight) return false;
    for (std::uint32_t y = 0; y < kFaceHeight; ++y) {
        const std::size_t to = std::size_t{y} * atlas.width + kFaceWidth * static_cast<std::uint32_t>(face);
        std::memcpy(atlas.rgba.data() + to * 4, picture.pixels.data() + std::size_t{y} * kFaceWidth * 4,
                    std::size_t{kFaceWidth} * 4);
    }
    atlas.present |= 1u << face;
    return true;
}

std::optional<FaceAtlas> loadFaceAtlas(const std::filesystem::path& usrdir) {
    GameArchive archive;
    if (!archive.openInstall(usrdir)) return std::nullopt;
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

namespace {

constexpr std::uint32_t kArteDatabase = 0x61c84d2a;     // BTLDB: one 0x70-byte record per attack
constexpr std::uint32_t kArteNameStrings = 0x009a5b1d;  // STR_BTL_MA_..._NAME and the other battle strings
constexpr std::size_t kArteRecord = 0x70;

}  // namespace

std::optional<ArteCatalog> loadArteCatalog(const std::filesystem::path& usrdir) {
    GameArchive archive;
    if (!archive.openInstall(usrdir)) return std::nullopt;
    const auto database = archive.readHash(kArteDatabase);
    if (!database || database->size() < 8) return std::nullopt;
    std::unordered_map<std::string, std::string> names;
    if (const auto strings = archive.readHash(kArteNameStrings)) names = readStringTable(*strings);
    // Code names are BTL_MA_PC_<character>_<group>_<nn> (Ludger: BTL_MA_PC_RUT_<weapon>_<group>_<nn>). Group A is
    // martial artes, M arcane artes, B Mystic Artes; word 2 is the kind (2 martial, 4 to 6 arcane), word 12 the TP.
    // The codes are in the order of the character ids: LOE is Rowen (5), REI is Leia (6).
    constexpr std::array<std::string_view, 9> kCodes = {"JUR", "MIR", "ALV", "ELI", "LOE", "REI", "GAI", "MUS", "RUT"};
    ArteCatalog catalog;
    const std::uint32_t count = readBe32(*database, 4);
    for (std::uint32_t i = 0; i < count && 8 + (std::size_t{i} + 1) * kArteRecord <= database->size(); ++i) {
        const std::size_t record = 8 + std::size_t{i} * kArteRecord;
        const std::uint32_t kind = readBe32(*database, record + 8);
        if (kind != 2 && (kind < 4 || kind > 6)) continue;
        const std::string code = readGameString(*database, record + 4 + readBe32(*database, record + 4));
        if (!code.starts_with("BTL_MA_PC_") || code.size() < 14) continue;
        const auto found = std::find(kCodes.begin(), kCodes.end(), std::string_view(code).substr(10, 3));
        if (found == kCodes.end()) continue;
        const auto character = static_cast<std::size_t>(found - kCodes.begin()) + 1;
        std::uint8_t weapon = 0;
        if (character == 9) {
            // BTL_MA_PC_RUT_<A dual swords | B hammer | C guns | D Chromatus>_A_<nn>
            const char letter = code.size() > 14 ? code[14] : 'D';
            if (letter < 'A' || letter > 'C') continue;
            weapon = static_cast<std::uint8_t>(letter - 'A' + 1);
        }
        ArteInfo info;
        info.attack = static_cast<std::uint16_t>(readBe32(*database, record));
        info.weapon = weapon;
        info.tp = static_cast<std::uint16_t>(readBe32(*database, record + 48));
        const auto name = names.find("STR_" + code + "_NAME");
        info.name = name != names.end() && !name->second.empty() ? name->second : code;
        catalog.artes[character].push_back(std::move(info));
    }
    return catalog;
}

std::optional<std::vector<std::uint8_t>> readGameFileByHash(const std::filesystem::path& usrdir, std::uint32_t hash) {
    GameArchive archive;
    if (!archive.openInstall(usrdir)) return std::nullopt;
    return archive.readHash(hash);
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
