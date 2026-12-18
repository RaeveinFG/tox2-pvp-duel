#pragma once

// The characters' portraits, read from the player's own game install while the runtime runs and kept in memory
// only. Each is the menus' texture GUI_MNU_COM_CHARA<nn>_TOX2 (nn = character - 1, as in the Artes menu): a 152x104
// picture, head and shoulders.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

namespace tox2 {

inline constexpr int kFaceCount = 10;  // GUI_MNU_COM_CHARA00_TOX2 .. 09_TOX2
inline constexpr std::uint32_t kFaceWidth = 152;
inline constexpr std::uint32_t kFaceHeight = 104;

// All portraits side by side: kFaceCount * 152 wide, 104 high, RGBA8. A portrait the install lacks stays
// transparent.
struct FaceAtlas {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba;
    std::uint32_t present = 0;  // bit n: portrait n was read
};

// `usrdir` holds FILEHEADER.TOFHDB and TLFILE.TLDAT. Nullopt when neither file can be read or no face is found.
std::optional<FaceAtlas> loadFaceAtlas(const std::filesystem::path& usrdir);

// The install's USRDIR on the host, through the VFS: the hdd install first, then the disc folder.
std::optional<std::filesystem::path> gameUsrdir();

}  // namespace tox2
