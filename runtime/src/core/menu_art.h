#pragma once

// The pieces the game's own menus are drawn with: background, gears, cursor, windows, icons, button symbols, the
// letters of its font and the pictures of the weapons. They are read from the player's own game install while the
// runtime runs, kept in memory only and never shipped. The Versus pages in the game's look (overlay/game_look.h) are
// drawn with them.

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "core/game_faces.h"
#include "core/png_image.h"

namespace tox2 {

// Where a picture is in the atlas, in pixels. Its edge is repeated outside of it, so it can be stretched.
struct AtlasRect {
    float x = 0, y = 0, w = 0, h = 0;
};

enum class MenuArt : std::uint8_t {
    Backdrop,      // laid over the frozen game
    SoftGear,      // one tooth of the blurred gears behind it, repeated around the circle
    SmallGear,     // the sharp little gears on it
    SmallerGear,   //
    GearTooth,     // one tooth of the big gears' rim, repeated around the circle
    GearLight,     // the same tooth as a glow
    GearFace,      // one part of the big gears' inside, repeated around the circle
    TitleLine,     // the line under the title
    TitleIcon,     // the chequered flag next to it
    RowLight,      // behind the chosen row, with a gear at its left end
    RowPlate,      // behind a row of a list
    Arrow,         // points down
    Window,        // a member of the party: stretched in its middle
    WindowGear,    // behind the face
    WindowNumber,  // the red gear with the number
    CursorLight,   // the four parts of the cursor and their glow
    CursorBase,    //
    CursorHand,    //
    CursorRing,    //
    CursorStone,   //
    IconArmour,    // icons of the main menu, each followed by its glow
    IconArmourLight,
    IconArtes,
    IconArtesLight,
    IconArrows,
    IconArrowsLight,
    IconSwirl,
    IconSwirlLight,
    Count
};
inline constexpr std::size_t kMenuArtCount = static_cast<std::size_t>(MenuArt::Count);

// The symbols of the pad's buttons, as in the game's help lines.
enum class ButtonSymbol : std::uint8_t { Cross, Circle, Square, Triangle, UpDown, LeftRight, Count };

// One letter of the game's font. A cell is 32 x 32; `advance` is how far the next letter is, for that size.
struct FontLetter {
    AtlasRect face;
    AtlasRect edge;  // the same letter made thicker, for a coloured outline; larger than the cell by kLetterEdge
    float advance = 0;
};
inline constexpr float kLetterCell = 32.0f;
inline constexpr float kLetterEdge = 4.0f;  // on each side

struct MenuArtSet {
    std::array<AtlasRect, kMenuArtCount> pieces{};
    std::array<AtlasRect, static_cast<std::size_t>(ButtonSymbol::Count)> buttons{};
    // The colours along the rim of the big gears and along its glow, from purple to pink.
    static constexpr std::size_t kColours = 256;
    using Colours = std::array<std::array<std::uint8_t, 3>, kColours>;
    Colours tooth_colours{};
    Colours light_colours{};
    std::unordered_map<char32_t, FontLetter> letters;
    // The pictures of the weapons a fighter can hold, by item number (GameWeapon::number); Ludger's are his swords.
    std::unordered_map<std::uint32_t, AtlasRect> weapons;
};

// Reads the pieces and adds them under what `atlas` holds already. Nullopt, with the atlas as it was, when one of them
// is missing or not what is expected: the pages are then drawn without them. A weapon's picture may be missing. Latin
// letters are always read; `more_letters` are those of the game's names, which a Japanese install has some 500 of. Runs
// on any thread.
std::optional<MenuArtSet> appendMenuArt(FaceAtlas& atlas, const std::filesystem::path& usrdir,
                                        std::span<const char32_t> more_letters = {});

// A picture of the game (.TOTEXB says what it is, .TOTEXP holds the points). Reads the uncompressed format, in rows or
// in Z order, and DXT1 and DXT5. `opaque` tells that the format has no opacity: light, which the game adds to the page.
struct GamePicture {
    RgbaImage image;
    bool opaque = false;
};
std::optional<GamePicture> decodeGamePicture(std::span<const std::uint8_t> meta, std::span<const std::uint8_t> points);

// Light turned into a picture that can be laid over the page instead of being added to it: the brightest colour becomes
// the opacity. On the dark pages of the menus this looks the same.
void lightToOpacity(RgbaImage& image);

}  // namespace tox2
