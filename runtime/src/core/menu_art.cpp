#include "core/menu_art.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <format>
#include <iterator>
#include <numbers>
#include <string>
#include <utility>

#include "core/game_archive.h"
#include "core/game_items.h"
#include "core/log.h"

namespace tox2 {

namespace {

std::uint32_t le32(const std::uint8_t* p) {
    return p[0] | (std::uint32_t{p[1]} << 8) | (std::uint32_t{p[2]} << 16) | (std::uint32_t{p[3]} << 24);
}
std::uint16_t le16(const std::uint8_t* p) { return static_cast<std::uint16_t>(p[0] | (p[1] << 8)); }

std::array<std::uint8_t, 3> from565(std::uint16_t c) {
    const auto wide = [](unsigned value, unsigned most) { return static_cast<std::uint8_t>(value * 255u / most); };
    return {wide(c >> 11, 31), wide((c >> 5) & 63u, 63), wide(c & 31u, 31)};
}

// The 16 points of one 4x4 block. DXT1 knows a second kind of block with three colours and black; DXT5 does not.
void decodeColours(const std::uint8_t* block, bool dxt1, std::array<std::array<std::uint8_t, 4>, 16>& out) {
    const std::uint16_t first = le16(block);
    const std::uint16_t second = le16(block + 2);
    const auto a = from565(first);
    const auto b = from565(second);
    std::array<std::array<std::uint8_t, 3>, 4> colours = {a, b};
    for (std::size_t c = 0; c < 3; ++c) {
        if (!dxt1 || first > second) {
            colours[2][c] = static_cast<std::uint8_t>((2 * a[c] + b[c]) / 3);
            colours[3][c] = static_cast<std::uint8_t>((a[c] + 2 * b[c]) / 3);
        } else {
            colours[2][c] = static_cast<std::uint8_t>((a[c] + b[c]) / 2);
            colours[3][c] = 0;
        }
    }
    const std::uint32_t which = le32(block + 4);
    for (std::size_t i = 0; i < 16; ++i) {
        const auto& colour = colours[(which >> (2 * i)) & 3u];
        std::ranges::copy(colour, out[i].begin());
        out[i][3] = 255;
    }
}

void decodeOpacity(const std::uint8_t* block, std::array<std::array<std::uint8_t, 4>, 16>& out) {
    std::array<unsigned, 8> levels = {block[0], block[1]};
    if (levels[0] > levels[1]) {
        for (unsigned i = 1; i < 7; ++i) levels[i + 1] = ((7 - i) * levels[0] + i * levels[1]) / 7;
    } else {
        for (unsigned i = 1; i < 5; ++i) levels[i + 1] = ((5 - i) * levels[0] + i * levels[1]) / 5;
        levels[6] = 0;
        levels[7] = 255;
    }
    const std::uint64_t which = le32(block + 2) | (std::uint64_t{le16(block + 6)} << 32);
    for (std::size_t i = 0; i < 16; ++i) out[i][3] = static_cast<std::uint8_t>(levels[(which >> (3 * i)) & 7u]);
}

// `points` holds the blocks from left to right, then down.
std::optional<RgbaImage> decodeBlocks(std::uint32_t width, std::uint32_t height, bool dxt1,
                                      std::span<const std::uint8_t> points) {
    const std::size_t bytes = dxt1 ? 8 : 16;
    const std::uint32_t across = (width + 3) / 4;
    const std::uint32_t down = (height + 3) / 4;
    if (points.size() < std::size_t{across} * down * bytes) return std::nullopt;
    RgbaImage image{.width = width, .height = height, .pixels = {}};
    image.pixels.resize(std::size_t{width} * height * 4);
    std::array<std::array<std::uint8_t, 4>, 16> block{};
    for (std::uint32_t by = 0; by < down; ++by) {
        for (std::uint32_t bx = 0; bx < across; ++bx) {
            const std::uint8_t* from = points.data() + (std::size_t{by} * across + bx) * bytes;
            decodeColours(dxt1 ? from : from + 8, dxt1, block);
            if (!dxt1) decodeOpacity(from, block);
            for (std::uint32_t y = 0; y < 4 && by * 4 + y < height; ++y) {
                for (std::uint32_t x = 0; x < 4 && bx * 4 + x < width; ++x) {
                    const std::size_t to = (std::size_t{by * 4 + y} * width + bx * 4 + x) * 4;
                    std::ranges::copy(block[y * 4 + x], image.pixels.begin() + static_cast<std::ptrdiff_t>(to));
                }
            }
        }
    }
    return image;
}

// Where point (x, y) is in a picture stored in Z order: the bits of both numbers take turns, as long as both have some.
std::size_t zOrder(std::uint32_t x, std::uint32_t y, int width_bits, int height_bits) {
    std::size_t at = 0;
    int bit = 0;
    for (int i = 0; i < std::max(width_bits, height_bits); ++i) {
        if (i < width_bits) at |= std::size_t{(x >> i) & 1u} << bit++;
        if (i < height_bits) at |= std::size_t{(y >> i) & 1u} << bit++;
    }
    return at;
}

}  // namespace

std::optional<GamePicture> decodeGamePicture(std::span<const std::uint8_t> meta, std::span<const std::uint8_t> points) {
    // MTEX: width at 0x0e, height at 0x10 (big-endian u16), the PS3's texture format at 0x14. 0x20 in the format says
    // that the points are in rows, 0x40 that the coordinates count in points.
    if (meta.size() < 0x15 || std::memcmp(meta.data(), "MTEX", 4) != 0) return std::nullopt;
    const std::uint32_t width = (std::uint32_t{meta[0x0e]} << 8) | meta[0x0f];
    const std::uint32_t height = (std::uint32_t{meta[0x10]} << 8) | meta[0x11];
    constexpr std::uint32_t kLargest = 4096;
    if (width == 0 || height == 0 || width > kLargest || height > kLargest) return std::nullopt;
    const bool rows = (meta[0x14] & 0x20u) != 0;
    const unsigned format = meta[0x14] & 0x9fu;
    constexpr unsigned kArgb8 = 0x85, kDxt1 = 0x86, kDxt5 = 0x88;
    if (format == kDxt1 || format == kDxt5) {
        std::optional<RgbaImage> image = decodeBlocks(width, height, format == kDxt1, points);
        if (!image) return std::nullopt;
        return GamePicture{.image = std::move(*image), .opaque = format == kDxt1};
    }
    if (format != kArgb8 || points.size() < std::size_t{width} * height * 4) return std::nullopt;
    if (!rows && (!std::has_single_bit(width) || !std::has_single_bit(height))) return std::nullopt;
    const int width_bits = std::countr_zero(width);
    const int height_bits = std::countr_zero(height);
    GamePicture picture{.image = {.width = width, .height = height, .pixels = {}}, .opaque = false};
    picture.image.pixels.resize(std::size_t{width} * height * 4);
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::size_t to = std::size_t{y} * width + x;
            const std::uint8_t* from = points.data() + (rows ? to : zOrder(x, y, width_bits, height_bits)) * 4;
            std::uint8_t* pixel = picture.image.pixels.data() + to * 4;
            pixel[0] = from[1];
            pixel[1] = from[2];
            pixel[2] = from[3];
            pixel[3] = from[0];
        }
    }
    return picture;
}

void lightToOpacity(RgbaImage& image) {
    const auto width = static_cast<std::ptrdiff_t>(image.width);
    const auto height = static_cast<std::ptrdiff_t>(image.height);
    for (std::size_t at = 0; at + 4 <= image.pixels.size(); at += 4) {
        std::uint8_t* pixel = image.pixels.data() + at;
        const unsigned brightest = std::max({pixel[0], pixel[1], pixel[2]});
        pixel[3] = static_cast<std::uint8_t>(brightest);
        if (brightest == 0) continue;
        for (int c = 0; c < 3; ++c) pixel[c] = static_cast<std::uint8_t>(pixel[c] * 255u / brightest);
    }
    // A point without light has no colour of its own. It takes its neighbours', or the picture would get a dark rim
    // where it is enlarged.
    const std::vector<std::uint8_t> before = image.pixels;
    for (std::ptrdiff_t y = 0; y < height; ++y) {
        for (std::ptrdiff_t x = 0; x < width; ++x) {
            std::uint8_t* pixel = image.pixels.data() + (y * width + x) * 4;
            if (pixel[3] != 0) continue;
            std::array<unsigned, 3> sum{};
            unsigned found = 0;
            for (std::ptrdiff_t ny = std::max<std::ptrdiff_t>(y - 1, 0); ny <= std::min(y + 1, height - 1); ++ny) {
                for (std::ptrdiff_t nx = std::max<std::ptrdiff_t>(x - 1, 0); nx <= std::min(x + 1, width - 1); ++nx) {
                    const std::uint8_t* near = before.data() + (ny * width + nx) * 4;
                    if (near[3] == 0) continue;
                    for (std::size_t c = 0; c < 3; ++c) sum[c] += near[c];
                    ++found;
                }
            }
            for (std::size_t c = 0; found != 0 && c < 3; ++c) pixel[c] = static_cast<std::uint8_t>(sum[c] / found);
        }
    }
}

namespace {

enum class Edge : std::uint8_t { Same, Around };  // what is outside of the picture: its edge, or its other side

struct Part {
    RgbaImage image;
    AtlasRect* to = nullptr;
    Edge edge = Edge::Same;
};

std::optional<GamePicture> readPicture(GameArchive& archive, const std::string& name) {
    const auto meta = archive.read(name + ".TOTEXB");
    const auto points = archive.read(name + ".TOTEXP");
    if (!meta || !points) return std::nullopt;
    return decodeGamePicture(*meta, *points);
}

RgbaImage cutOut(const RgbaImage& from, std::uint32_t left, std::uint32_t top, std::uint32_t width,
                 std::uint32_t height) {
    RgbaImage out{.width = width, .height = height, .pixels = {}};
    out.pixels.resize(std::size_t{width} * height * 4);
    for (std::uint32_t y = 0; y < height; ++y) {
        std::memcpy(out.pixels.data() + std::size_t{y} * width * 4,
                    from.pixels.data() + (std::size_t{top + y} * from.width + left) * 4, std::size_t{width} * 4);
    }
    return out;
}

// The game's font: 16 pages of 512 x 512 with 16 x 16 letters each.
class GameFont {
public:
    bool read(GameArchive& archive) {
        const auto codes = archive.read("FontCharacterList.FNTCIDB");
        const auto widths = archive.read("GUI_FNT_000.FNTTXDB");
        const auto pages = archive.read("GUI_FNT_000.TOTEXP");
        if (!codes || !widths || !pages || widths->size() < kWidthsAt + kLetters * 4 || pages->size() < kPagesBytes) {
            return false;
        }
        codes_ = *codes;
        widths_ = *widths;
        pages_ = *pages;
        return true;
    }

    // The place of a letter in the pages, or nothing when the font does not have it.
    std::optional<std::uint32_t> place(char32_t code) const {
        constexpr std::size_t kHead = 21;  // numbers before the first code's
        const std::size_t at = (kHead + code) * 4;
        if (at + 4 > codes_.size()) return std::nullopt;
        const std::uint32_t place = readBe32(codes_, at);
        return place < kLetters ? std::optional(place) : std::nullopt;
    }

    float advance(std::uint32_t place) const { return std::bit_cast<float>(readBe32(widths_, kWidthsAt + place * 4)); }

    // How much of each of the cell's 32 x 32 points the letter covers.
    std::vector<std::uint8_t> cover(std::uint32_t place) const {
        const std::uint32_t page = place / 256;
        const std::uint32_t left = place % 16 * 8;  // in blocks of 4 x 4 points
        const std::uint32_t top = place % 256 / 16 * 8;
        std::vector<std::uint8_t> out(kCell * kCell);
        std::array<std::array<std::uint8_t, 4>, 16> block{};
        for (std::uint32_t by = 0; by < 8; ++by) {
            for (std::uint32_t bx = 0; bx < 8; ++bx) {
                // Four pages are stored together, one block of each in turn.
                const std::size_t in_page = std::size_t{top + by} * 128 + left + bx;
                const std::size_t at = (std::size_t{page / 4} * 128 * 128 * 4 + in_page * 4 + page % 4) * 8;
                decodeColours(pages_.data() + at, true, block);
                for (std::uint32_t i = 0; i < 16; ++i) {
                    const std::size_t to = (std::size_t{by} * 4 + i / 4) * kCell + bx * 4 + i % 4;
                    out[to] = std::max({block[i][0], block[i][1], block[i][2]});
                }
            }
        }
        return out;
    }

    static constexpr std::uint32_t kCell = 32;

private:
    static constexpr std::size_t kLetters = 4096;
    static constexpr std::size_t kWidthsAt = 16;
    static constexpr std::size_t kPagesBytes = std::size_t{16} * 512 * 512 / 2;

    std::vector<std::uint8_t> codes_;
    std::vector<std::uint8_t> widths_;
    std::vector<std::uint8_t> pages_;
};

RgbaImage whiteWith(std::span<const std::uint8_t> opacity, std::uint32_t side) {
    RgbaImage out{.width = side, .height = side, .pixels = {}};
    out.pixels.assign(std::size_t{side} * side * 4, 255);
    for (std::size_t i = 0; i < opacity.size(); ++i) out.pixels[i * 4 + 3] = opacity[i];
    return out;
}

// The letter drawn many times around itself, for an outline: the game's outlines are soft and about 2 points wide.
std::vector<std::uint8_t> thicker(std::span<const std::uint8_t> letter) {
    constexpr int kSide = static_cast<int>(GameFont::kCell);
    constexpr int kEdge = static_cast<int>(kLetterEdge);
    constexpr int kWide = kSide + 2 * kEdge;
    struct Ring {
        float radius;
        int copies;
    };
    constexpr std::array<Ring, 2> kRings = {{{1.95f, 12}, {1.15f, 8}}};
    constexpr float kStrength = 0.34f;
    const auto cover = [&](int x, int y) {
        return x < 0 || y < 0 || x >= kSide || y >= kSide
                       ? 0.0f
                       : static_cast<float>(letter[static_cast<std::size_t>(y * kSide + x)]) / 255.0f;
    };
    std::vector<float> clear(static_cast<std::size_t>(kWide * kWide), 1.0f);
    for (const Ring& ring : kRings) {
        for (int copy = 0; copy < ring.copies; ++copy) {
            const float angle =
                    2.0f * std::numbers::pi_v<float> * static_cast<float>(copy) / static_cast<float>(ring.copies);
            const float dx = ring.radius * std::cos(angle);
            const float dy = ring.radius * std::sin(angle);
            const int x0 = static_cast<int>(std::floor(dx));
            const int y0 = static_cast<int>(std::floor(dy));
            const float fx = dx - static_cast<float>(x0);
            const float fy = dy - static_cast<float>(y0);
            for (int y = 0; y < kWide; ++y) {
                for (int x = 0; x < kWide; ++x) {
                    const int sx = x - kEdge - x0;
                    const int sy = y - kEdge - y0;
                    const float value = (cover(sx, sy) * (1 - fx) + cover(sx - 1, sy) * fx) * (1 - fy) +
                                        (cover(sx, sy - 1) * (1 - fx) + cover(sx - 1, sy - 1) * fx) * fy;
                    clear[static_cast<std::size_t>(y * kWide + x)] *= 1.0f - kStrength * value;
                }
            }
        }
    }
    std::vector<std::uint8_t> out(clear.size());
    std::ranges::transform(clear, out.begin(), [](float c) { return static_cast<std::uint8_t>((1.0f - c) * 255.0f); });
    return out;
}

// Puts the parts on shelves under the atlas and tells each of them where it is.
void pack(FaceAtlas& atlas, std::vector<Part>& parts) {
    constexpr std::uint32_t kBorder = 1;  // the points around a picture that repeat its edge
    std::ranges::stable_sort(parts, [](const Part& a, const Part& b) { return a.image.height > b.image.height; });
    std::uint32_t x = 0;
    std::uint32_t y = atlas.height;
    std::uint32_t shelf = 0;
    std::vector<std::array<std::uint32_t, 2>> at;
    for (const Part& part : parts) {
        const std::uint32_t width = part.image.width + 2 * kBorder;
        if (x + width > atlas.width) {
            x = 0;
            y += shelf;
            shelf = 0;
        }
        at.push_back({x + kBorder, y + kBorder});
        x += width;
        shelf = std::max(shelf, part.image.height + 2 * kBorder);
    }
    atlas.height = y + shelf;
    atlas.rgba.resize(std::size_t{atlas.width} * atlas.height * 4, 0);
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const RgbaImage& image = parts[i].image;
        const auto width = static_cast<int>(image.width);
        const auto height = static_cast<int>(image.height);
        for (int py = -1; py <= height; ++py) {
            for (int px = -1; px <= width; ++px) {
                const int from_x = parts[i].edge == Edge::Around ? (px + width) % width : std::clamp(px, 0, width - 1);
                const int from_y = std::clamp(py, 0, height - 1);
                const std::size_t to = ((at[i][1] + static_cast<std::size_t>(py + 1) - kBorder) * atlas.width +
                                        at[i][0] + static_cast<std::size_t>(px + 1) - kBorder) *
                                       4;
                std::memcpy(atlas.rgba.data() + to,
                            image.pixels.data() + static_cast<std::size_t>(from_y * width + from_x) * 4, 4);
            }
        }
        *parts[i].to = {.x = static_cast<float>(at[i][0]),
                        .y = static_cast<float>(at[i][1]),
                        .w = static_cast<float>(width),
                        .h = static_cast<float>(height)};
    }
}

struct Source {
    MenuArt art;
    const char* name;
    Edge edge = Edge::Same;
};
constexpr std::array<Source, kMenuArtCount> kSources = {{
        {MenuArt::Backdrop, "GUI_MNU_COM_BACK_000_TOX2"},
        {MenuArt::SoftGear, "GUI_MNU_SYS_RING_000", Edge::Around},
        {MenuArt::SmallGear, "GUI_MNU_SYS_RING_001"},
        {MenuArt::SmallerGear, "GUI_MNU_SYS_RING_002"},
        {MenuArt::GearTooth, "GUI_MNU_TOP_RING_000_00", Edge::Around},
        {MenuArt::GearLight, "GUI_MNU_TOP_RING_001_00", Edge::Around},
        {MenuArt::GearFace, "GUI_MNU_TOP_RING_002", Edge::Around},
        {MenuArt::TitleLine, "GUI_MNU_COM_LINE_TOX2"},
        {MenuArt::TitleIcon, "GUI_MNU_COM_ICN_005_000_TOX2"},
        {MenuArt::RowLight, "GUI_MNU_TOP_SELECT_TOX2"},
        {MenuArt::RowPlate, "GUI_MNU_COM_LIST_000"},
        {MenuArt::Arrow, "GUI_MNU_COM_SANKAKU"},
        {MenuArt::Window, "GUI_MNU_COM_TOPWINDOW00_TOX2"},
        {MenuArt::WindowGear, "GUI_MNU_COM_MOYOU_TOX2"},
        {MenuArt::WindowNumber, "GUI_MNU_COM_NUMBER000_TOX2"},
        {MenuArt::CursorLight, "GUI_SYS_CURSOR_TOX2_ADD"},
        {MenuArt::CursorBase, "GUI_SYS_CURSOR_TOX2_HAND_BASE"},
        {MenuArt::CursorHand, "GUI_SYS_CURSOR_TOX2_HAND"},
        {MenuArt::CursorRing, "GUI_SYS_CURSOR_TOX2_RING"},
        {MenuArt::CursorStone, "GUI_SYS_CURSOR_TOX2_STONE"},
        {MenuArt::IconArmour, "GUI_MNU_COM_ICN_002_000_TOX2"},
        {MenuArt::IconArmourLight, "GUI_MNU_COM_ICN_002_001_TOX2"},
        {MenuArt::IconArtes, "GUI_MNU_COM_ICN_001_000_TOX2"},
        {MenuArt::IconArtesLight, "GUI_MNU_COM_ICN_001_001_TOX2"},
        {MenuArt::IconArrows, "GUI_MNU_COM_ICN_008_000_TOX2"},
        {MenuArt::IconArrowsLight, "GUI_MNU_COM_ICN_008_001_TOX2"},
        {MenuArt::IconSwirl, "GUI_MNU_COM_ICN_004_000_TOX2"},
        {MenuArt::IconSwirlLight, "GUI_MNU_COM_ICN_004_001_TOX2"},
}};

// The places of the symbols in GUI_ICO_BTN_000, in ButtonSymbol's order.
struct SymbolPlace {
    std::uint32_t x, y, side;
};
constexpr std::array<SymbolPlace, static_cast<std::size_t>(ButtonSymbol::Count)> kSymbols = {
        {{120, 0, 38}, {0, 0, 38}, {40, 0, 38}, {80, 0, 38}, {288, 40, 42}, {240, 40, 42}}};

bool readColours(GameArchive& archive, const std::string& name, MenuArtSet::Colours& out) {
    const std::optional<GamePicture> strip = readPicture(archive, name);
    if (!strip || strip->image.width != out.size()) return false;
    const std::size_t row = std::size_t{strip->image.height / 2} * strip->image.width;
    for (std::size_t i = 0; i < out.size(); ++i) std::memcpy(out[i].data(), &strip->image.pixels[(row + i) * 4], 3);
    return true;
}

}  // namespace

std::optional<MenuArtSet> appendMenuArt(FaceAtlas& atlas, const std::filesystem::path& usrdir,
                                        std::span<const char32_t> more_letters) {
    GameArchive archive;
    if (atlas.width == 0 || !archive.openInstall(usrdir)) return std::nullopt;
    const auto missing = [](std::string_view what) {
        logWarn("tox2: menu art: {} could not be read, the Versus pages keep their own look", what);
        return std::nullopt;
    };
    MenuArtSet set;
    std::vector<Part> parts;
    for (const Source& source : kSources) {
        std::optional<GamePicture> picture = readPicture(archive, source.name);
        if (!picture || picture->image.width + 2 > atlas.width) return missing(source.name);
        if (picture->opaque) lightToOpacity(picture->image);
        if (source.art == MenuArt::GearLight) {
            // Only a shape: its points are black, and the game adds the colours of the strip.
            for (std::size_t at = 0; at < picture->image.pixels.size(); at += 4) {
                std::fill_n(picture->image.pixels.begin() + static_cast<std::ptrdiff_t>(at), 3, std::uint8_t{255});
            }
        }
        parts.push_back({.image = std::move(picture->image),
                         .to = &set.pieces[static_cast<std::size_t>(source.art)],
                         .edge = source.edge});
    }
    if (!readColours(archive, "GUI_MNU_TOP_RING_000_01", set.tooth_colours) ||
        !readColours(archive, "GUI_MNU_TOP_RING_001_01", set.light_colours)) {
        return missing("the gears' colours");
    }
    const std::optional<GamePicture> symbols = readPicture(archive, "GUI_ICO_BTN_000");
    if (!symbols || symbols->image.width != 512 || symbols->image.height != 256) return missing("the button symbols");
    for (std::size_t i = 0; i < kSymbols.size(); ++i) {
        const SymbolPlace& place = kSymbols[i];
        parts.push_back(
                {.image = cutOut(symbols->image, place.x, place.y, place.side, place.side), .to = &set.buttons[i]});
    }

    GameFont font;
    if (!font.read(archive)) return missing("the font");
    // Latin letters, the marks that go with them, and what the caller needs besides.
    std::vector<char32_t> codes;
    for (char32_t c = 0x20; c <= 0xff; ++c) codes.push_back(c);
    for (const char32_t c : {0x2018, 0x2019, 0x201c, 0x201d, 0x2026}) codes.push_back(c);
    std::ranges::copy(more_letters, std::back_inserter(codes));
    std::ranges::sort(codes);
    codes.erase(std::ranges::unique(codes).begin(), codes.end());
    set.letters.reserve(codes.size());  // the parts point into the map
    for (const char32_t code : codes) {
        const std::optional<std::uint32_t> place = font.place(code);
        if (!place) continue;
        FontLetter& letter = set.letters[code];
        constexpr float kSpace = 20.0f;  // the font's table does not say how wide a space is
        letter.advance = code == U' ' ? kSpace : font.advance(*place);
        if (code == U' ') continue;
        const std::vector<std::uint8_t> cover = font.cover(*place);
        parts.push_back({.image = whiteWith(cover, GameFont::kCell), .to = &letter.face});
        parts.push_back(
                {.image = whiteWith(thicker(cover), GameFont::kCell + 2 * static_cast<std::uint32_t>(kLetterEdge)),
                 .to = &letter.edge});
    }
    if (!set.letters.contains(U'A')) return missing("the font's letters");

    // Several weapons can have the same picture. Ludger's hammers and guns are left out: only his swords have skins.
    constexpr std::uint32_t kLudgersSwords = 9;
    const std::vector<GameWeapon> weapons = loadGameWeapons(archive);
    std::unordered_map<std::string, AtlasRect> pictures;  // the parts point into it
    for (const GameWeapon& weapon : weapons) {
        if (weapon.list > kLudgersSwords || weapon.picture.empty() || pictures.contains(weapon.picture)) continue;
        std::optional<GamePicture> picture = readPicture(archive, weapon.picture);
        if (!picture || picture->opaque || picture->image.width + 2 > atlas.width) continue;
        parts.push_back({.image = std::move(picture->image), .to = &pictures[weapon.picture]});
    }
    pack(atlas, parts);
    for (const GameWeapon& weapon : weapons) {
        const auto found = pictures.find(weapon.picture);
        if (found != pictures.end()) set.weapons[weapon.number] = found->second;
    }
    logInfo("tox2: menu art: {} pieces, {} letters and {} weapon pictures of the game's menus read", kMenuArtCount,
            set.letters.size(), pictures.size());
    return set;
}

}  // namespace tox2
