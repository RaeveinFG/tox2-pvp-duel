#include "overlay/game_look.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <format>
#include <numbers>
#include <span>
#include <utility>

#include "core/guest_fighter.h"
#include "imgui_internal.h"
#include "overlay/overlay_panels.h"

namespace tox2 {

namespace {

constexpr float kPageWidth = 1280.0f;
constexpr float kPageHeight = 720.0f;

std::uint64_t g_texture = 0;
float g_atlas_width = 1.0f;
float g_atlas_height = 1.0f;
MenuArtSet g_art;

const AtlasRect& pieceOf(MenuArt art) { return g_art.pieces[static_cast<std::size_t>(art)]; }

constexpr ImU32 rgba(int r, int g, int b, int a = 255) { return IM_COL32(r, g, b, a); }

ImU32 faded(ImU32 colour, float strength) {
    const auto alpha = static_cast<float>(colour >> IM_COL32_A_SHIFT);
    const auto kept = static_cast<ImU32>(std::clamp(alpha * strength, 0.0f, 255.0f) + 0.5f);
    return (colour & ~IM_COL32_A_MASK) | (kept << IM_COL32_A_SHIFT);
}

// The game's own named text colours (RenderStringBaseColors, RenderStringOutlineColors).
constexpr ImU32 kHelpColour = rgba(200, 200, 200);  // Mnu_Help
constexpr ImU32 kDarkEdge = rgba(16, 8, 24);        // ours, around a name that crosses a picture
constexpr ImU32 kPurple = rgba(130, 56, 240);       // Select, outline
constexpr ImU32 kRed = rgba(208, 28, 80);           // Select_Red, outline
constexpr TextColours kChosen = {IM_COL32_WHITE, IM_COL32_WHITE, kPurple};                      // Select
constexpr TextColours kManual = {rgba(226, 255, 255), rgba(0, 220, 255), rgba(35, 70, 208)};    // Btl_Manual
constexpr TextColours kSemiAuto = {rgba(255, 255, 140), rgba(232, 172, 0), rgba(148, 74, 10)};  // Btl_Semiauto
constexpr TextColours kAuto = {rgba(255, 220, 220), rgba(255, 88, 114), rgba(180, 26, 52)};     // Btl_Auto
constexpr TextColours kNumber = {rgba(219, 219, 219), rgba(219, 219, 219), rgba(26, 13, 13)};

constexpr float kBaseline = 26.5f / kLetterCell;  // of a letter's cell, from its top
constexpr float kMirrorLine = 0.86f;              // where the mirror image under a title begins
constexpr float kMirrorDepth = 0.42f;             // and how far it goes down
constexpr float kMirrorStrength = 80.0f / 255.0f;

// How strongly a line has to shrink to fit into `room`.
float shrunk(const GamePage& page, float size, std::string_view text, float room) {
    const float width = page.width(size, text);
    return width > room ? size * room / width : size;
}

}  // namespace

void setMenuArt(std::uint64_t texture, std::uint32_t width, std::uint32_t height, MenuArtSet art) {
    g_texture = texture;
    g_atlas_width = static_cast<float>(std::max(width, 1u));
    g_atlas_height = static_cast<float>(std::max(height, 1u));
    g_art = std::move(art);
}

bool gameLookLoaded() { return g_texture != 0 && !g_art.letters.empty(); }

GamePage::GamePage(ImDrawList* draw, const ImGuiViewport& viewport, const LocalVsFonts& fonts, double seconds)
    : draw_(draw),
      fonts_(fonts),
      screen_from_(viewport.Pos),
      screen_to_(viewport.Pos.x + viewport.Size.x, viewport.Pos.y + viewport.Size.y),
      scale_(std::min(viewport.Size.x / kPageWidth, viewport.Size.y / kPageHeight)),
      seconds_(seconds) {
    origin_ = ImVec2(viewport.Pos.x + (viewport.Size.x - kPageWidth * scale_) * 0.5f,
                     viewport.Pos.y + (viewport.Size.y - kPageHeight * scale_) * 0.5f);
}

void GamePage::quad(const AtlasRect& piece, const std::array<Corner, 4>& corners) const {
    if (piece.w <= 0.0f) return;
    draw_->PushTextureID(static_cast<ImTextureID>(g_texture));
    draw_->PrimReserve(6, 4);
    const auto first = static_cast<ImDrawIdx>(draw_->_VtxCurrentIdx);
    for (const int i : {0, 1, 2, 0, 2, 3}) draw_->PrimWriteIdx(static_cast<ImDrawIdx>(first + i));
    for (const Corner& corner : corners) {
        draw_->PrimWriteVtx(
                at(corner.x, corner.y),
                ImVec2((piece.x + corner.u * piece.w) / g_atlas_width, (piece.y + corner.v * piece.h) / g_atlas_height),
                corner.colour);
    }
    draw_->PopTextureID();
}

void GamePage::piece(const AtlasRect& piece, float x, float y, float w, float h, ImU32 colour) const {
    quad(piece,
         {{{x, y, 0, 0, colour}, {x + w, y, 1, 0, colour}, {x + w, y + h, 1, 1, colour}, {x, y + h, 0, 1, colour}}});
}

void GamePage::piece(MenuArt art, float x, float y, float w, float h, ImU32 colour) const {
    piece(pieceOf(art), x, y, w, h, colour);
}

void GamePage::slice(MenuArt art, float x, float y, float w, float h, float u0, float u1, ImU32 colour) const {
    quad(pieceOf(art), {{{x, y, u0, 0, colour},
                         {x + w, y, u1, 0, colour},
                         {x + w, y + h, u1, 1, colour},
                         {x, y + h, u0, 1, colour}}});
}

void GamePage::ring(const Ring& ring) const {
    constexpr float kStep = 3.75f;  // degrees
    const float tile = 360.0f / static_cast<float>(ring.repeats);
    const int steps = std::max(1, static_cast<int>(std::ceil(tile / kStep - 0.01f)));
    struct Spoke {
        ImVec2 outer, inner;
        ImU32 colour;
    };
    // `angle` runs clockwise from the right, as the page's y goes down.
    const auto spoke = [&](float angle) {
        const float radians = angle * std::numbers::pi_v<float> / 180.0f;
        const float c = std::cos(radians);
        const float s = std::sin(radians);
        Spoke out{.outer = ImVec2(ring.x + ring.outer * c, ring.y + ring.outer * s),
                  .inner = ImVec2(ring.x + ring.inner * c, ring.y + ring.inner * s),
                  .colour = IM_COL32_WHITE};
        if (ring.colours == nullptr) return out;
        // The colours stand still while the ring turns. They go by the height above the middle, on both sides alike.
        const float height = std::atan2(-s, std::abs(c)) * 180.0f / std::numbers::pi_v<float>;
        const float place = std::clamp(ring.colour_at + height * ring.colour_step, 0.0f, 1.0f);
        const auto index = static_cast<std::size_t>(place * static_cast<float>(MenuArtSet::kColours - 1));
        const auto& colour = (*ring.colours)[index];
        const int brightest = std::max({colour[0], colour[1], colour[2], std::uint8_t{1}});
        // Light, laid over the page like the pieces that lightToOpacity() changed.
        out.colour =
                rgba(colour[0] * 255 / brightest, colour[1] * 255 / brightest, colour[2] * 255 / brightest, brightest);
        return out;
    };
    const float left = (screen_from_.x - origin_.x) / scale_;
    const float right = (screen_to_.x - origin_.x) / scale_;
    for (int i = 0; i < ring.repeats; ++i) {
        for (int k = 0; k < steps; ++k) {
            const float u0 = static_cast<float>(k) / static_cast<float>(steps);
            const float u1 = static_cast<float>(k + 1) / static_cast<float>(steps);
            const float start = ring.turned + static_cast<float>(i) * tile;
            const Spoke a = spoke(start + u0 * tile);
            const Spoke b = spoke(start + u1 * tile);
            const float most_left = std::min({a.outer.x, a.inner.x, b.outer.x, b.inner.x});
            const float most_right = std::max({a.outer.x, a.inner.x, b.outer.x, b.inner.x});
            if (most_right < left || most_left > right) continue;
            const float ua = ring.mirrored ? 1.0f - u0 : u0;
            const float ub = ring.mirrored ? 1.0f - u1 : u1;
            quad(pieceOf(ring.art), {{{a.outer.x, a.outer.y, ua, ring.v_outer, a.colour},
                                      {b.outer.x, b.outer.y, ub, ring.v_outer, b.colour},
                                      {b.inner.x, b.inner.y, ub, ring.v_inner, b.colour},
                                      {a.inner.x, a.inner.y, ua, ring.v_inner, a.colour}}});
        }
    }
}

void GamePage::bigGears() const {
    // Turning as measured on the game's page: the rim clockwise, the inside the other way and faster.
    constexpr double kRimSpeed = 1.5, kInsideSpeed = 6.0;  // degrees a second
    constexpr float kOutside = 224.0f;                     // how far the middles are outside of the page
    const auto rim = static_cast<float>(std::fmod(seconds_ * kRimSpeed, 360.0));
    const auto inside = static_cast<float>(-std::fmod(seconds_ * kInsideSpeed, 360.0));
    // On a wider window the gears stay at its edges.
    const std::array<float, 2> middles = {(screen_from_.x - origin_.x) / scale_ - kOutside,
                                          (screen_to_.x - origin_.x) / scale_ + kOutside};
    for (const float x : middles) {
        ring({.art = MenuArt::GearFace, .x = x, .y = 360, .inner = 200, .outer = 380, .repeats = 12, .turned = inside});
        ring({.art = MenuArt::GearLight,
              .x = x,
              .y = 360,
              .inner = 380,
              .outer = 420,
              .repeats = 24,
              .turned = rim + 7.5f,
              .colours = &g_art.light_colours,
              .colour_at = 0.5105f,
              .colour_step = -0.00353f});
        ring({.art = MenuArt::GearTooth,
              .x = x,
              .y = 360,
              .inner = 380,
              .outer = 420,
              .repeats = 24,
              .turned = rim + 7.5f,
              .colours = &g_art.tooth_colours,
              .colour_at = 0.503f,
              .colour_step = -0.00496f});
    }
}

void GamePage::backdrop() const {
    // The game freezes the field under its menu and darkens it; under this page the title or the field goes on.
    constexpr ImU32 kDark = rgba(0, 0, 0, 205);
    draw_->AddRectFilled(screen_from_, screen_to_, kDark);
    for (const ImVec2 middle : {ImVec2(72.8f, -21.9f), ImVec2(207.0f, 356.6f), ImVec2(1215.4f, 720.7f),
                                ImVec2(349.3f, 533.5f), ImVec2(112.1f, 686.7f)}) {
        ring({.art = MenuArt::SoftGear,
              .x = middle.x,
              .y = middle.y,
              .inner = 56.0f,
              .outer = 103.6f,
              .repeats = 12,
              .turned = 3.0f,
              .v_outer = 0.25f,
              .v_inner = 0.9976f,
              .mirrored = true});
        ring({.art = MenuArt::SoftGear,
              .x = middle.x,
              .y = middle.y,
              .inner = 105.4f,
              .outer = 120.0f,
              .repeats = 12,
              .turned = 3.0f,
              .v_outer = 0.0117f,
              .v_inner = 0.2465f,
              .mirrored = true});
    }
    const AtlasRect& back = pieceOf(MenuArt::Backdrop);
    const ImVec2 from((screen_from_.x - origin_.x) / scale_, (screen_from_.y - origin_.y) / scale_);
    const ImVec2 to((screen_to_.x - origin_.x) / scale_, (screen_to_.y - origin_.y) / scale_);
    piece(back, from.x, from.y, to.x - from.x, to.y - from.y);
    piece(MenuArt::SmallGear, 349.1f, 155.2f, 120, 120);
    piece(MenuArt::SmallerGear, 251.0f, 591.1f, 64, 64);
    piece(MenuArt::SmallerGear, -19.4f, 479.3f, 64, 64);
    piece(MenuArt::SmallerGear, 1066.5f, 583.6f, 56, 56);
    bigGears();
}

void GamePage::header(const char* title, std::string_view explanation) const {
    const float left = std::min(-10.0f, (screen_from_.x - origin_.x) / scale_);
    piece(MenuArt::TitleLine, left, 90, 990 - left, 8);
    piece(MenuArt::TitleIcon, 90, 50, 48, 48);
    constexpr float kTitle = 32, kExplanation = 26;
    const float title_end = 144 + mirroredText(kTitle, 144, 54.5f, IM_COL32_WHITE, title);
    const float x = std::max(372.0f, title_end + 28);
    constexpr float kEnd = 1176;  // the right gear begins behind it
    const float size = shrunk(*this, kExplanation, explanation, kEnd - x);
    mirroredText(size, x, 63 + (kExplanation - size) * kBaseline, IM_COL32_WHITE, explanation);
}

ImFont* GamePage::spareFont(char32_t code) const {
    if (code > 0xff && fonts_.names != nullptr) return fonts_.names;
    return fonts_.regular != nullptr ? fonts_.regular : ImGui::GetFont();
}

// Calls `each` with every letter: its code, the game's letter (null when the game has none) and where its cell begins.
// Returns the width of the line.
template <typename Each>
float GamePage::eachLetter(float size, std::string_view text, const Each& each) const {
    constexpr float kSpareSize = 0.86f;  // the overlay's fonts next to the game's
    float x = 0;
    const char* at = text.data();
    const char* const end = at + text.size();
    while (at < end) {
        unsigned int code = 0;
        const int bytes = ImTextCharFromUtf8(&code, at, end);
        if (bytes <= 0) break;
        const auto found = g_art.letters.find(static_cast<char32_t>(code));
        if (found != g_art.letters.end()) {
            each(static_cast<char32_t>(code), &found->second, std::string_view(at, static_cast<std::size_t>(bytes)), x,
                 0.0f);
            // The font's space is made for Japanese lines; between English words it leaves holes.
            constexpr float kSpaceKept = 0.7f;
            x += found->second.advance * size / kLetterCell * (code == ' ' ? kSpaceKept : 1.0f);
        } else {
            const float spare = size * kSpareSize;
            each(static_cast<char32_t>(code), nullptr, std::string_view(at, static_cast<std::size_t>(bytes)), x, spare);
            x += spareFont(static_cast<char32_t>(code))
                         ->CalcTextSizeA(spare * scale_, FLT_MAX, 0.0f, at, at + bytes)
                         .x /
                 scale_;
        }
        at += bytes;
    }
    return x;
}

float GamePage::width(float size, std::string_view text) const {
    return eachLetter(size, text, [](char32_t, const FontLetter*, std::string_view, float, float) {});
}

float GamePage::text(float size, float x, float y, const TextColours& colours, std::string_view text,
                     Align align) const {
    const float whole = width(size, text);
    if (align == Align::Right) x -= whole;
    if (align == Align::Middle) x -= whole * 0.5f;
    const float edge = kLetterEdge * size / kLetterCell;
    // A letter the game's font does not have, from the overlay's: its baseline goes on the others'.
    const auto spare = [&](char32_t code, std::string_view letter, float from, float letter_size, ImU32 colour,
                           ImVec2 moved) {
        ImFont* font = spareFont(code);
        const float pixels = letter_size * scale_;
        const ImVec2 cell = at(x + from + moved.x, y + size * kBaseline + moved.y);
        draw_->AddText(font, pixels, ImVec2(cell.x, cell.y - font->Ascent / font->FontSize * pixels), colour,
                       letter.data(), letter.data() + letter.size());
    };
    if (colours.outline != 0) {
        eachLetter(
                size, text,
                [&](char32_t code, const FontLetter* letter, std::string_view bytes, float from, float spare_size) {
                    if (letter != nullptr) {
                        piece(letter->edge, x + from - edge, y - edge, size + 2 * edge, size + 2 * edge,
                              colours.outline);
                        return;
                    }
                    for (const ImVec2 moved : {ImVec2(-1.4f, 0), ImVec2(1.4f, 0), ImVec2(0, -1.4f), ImVec2(0, 1.4f)}) {
                        spare(code, bytes, from, spare_size, faded(colours.outline, 0.7f), moved);
                    }
                });
    }
    eachLetter(size, text,
               [&](char32_t code, const FontLetter* letter, std::string_view bytes, float from, float spare_size) {
                   if (letter == nullptr) {
                       spare(code, bytes, from, spare_size, colours.top, ImVec2(0, 0));
                       return;
                   }
                   const float left = x + from;
                   quad(letter->face, {{{left, y, 0, 0, colours.top},
                                        {left + size, y, 1, 0, colours.top},
                                        {left + size, y + size, 1, 1, colours.bottom},
                                        {left, y + size, 0, 1, colours.bottom}}});
               });
    return whole;
}

float GamePage::shadedText(float size, float x, float y, ImU32 colour, std::string_view text, Align align) const {
    constexpr ImU32 kShadow = rgba(0, 0, 0, 128);
    this->text(size, x + 1.2f, y + 1.2f, {kShadow, kShadow}, text, align);
    return this->text(size, x, y, {colour, colour}, text, align);
}

float GamePage::mirroredText(float size, float x, float y, ImU32 colour, std::string_view text, Align align) const {
    const float whole = this->text(size, x, y, {colour, colour}, text, align);
    if (align == Align::Right) x -= whole;
    if (align == Align::Middle) x -= whole * 0.5f;
    const float top = y + size * kMirrorLine;
    const float bottom = top + size * kMirrorDepth;
    eachLetter(size, text, [&](char32_t, const FontLetter* letter, std::string_view, float from, float) {
        if (letter == nullptr) return;
        const float left = x + from;
        const ImU32 strong = faded(colour, kMirrorStrength);
        const ImU32 gone = faded(colour, 0.0f);
        const float v = kMirrorLine - kMirrorDepth;
        quad(letter->face, {{{left, top, 0, kMirrorLine, strong},
                             {left + size, top, 1, kMirrorLine, strong},
                             {left + size, bottom, 1, v, gone},
                             {left, bottom, 0, v, gone}}});
    });
    return whole;
}

void GamePage::fighter(float x, float y, float width, const Fighter& fighter) const {
    constexpr float kHeight = 88, kEnd = 40;
    constexpr float kMiddleFrom = 40.0f / 88.0f, kMiddleTo = 48.0f / 88.0f;  // the part of the picture that stretches
    const ImU32 white = faded(IM_COL32_WHITE, fighter.strength);
    // Ready lights the window up: the same piece once more, as it is light.
    for (int light = 0; light < (fighter.ready ? 2 : 1); ++light) {
        slice(MenuArt::Window, x, y, kEnd, kHeight, 0, kMiddleFrom, white);
        slice(MenuArt::Window, x + kEnd, y, width - 2 * kEnd, kHeight, kMiddleFrom, kMiddleTo, white);
        slice(MenuArt::Window, x + width - kEnd, y, kEnd, kHeight, kMiddleTo, 1, white);
    }
    piece(MenuArt::WindowGear, x, y - 10, 136, 96, white);
    if (versusFaceLoaded(fighter.face)) {
        // The faces lie side by side at the top of the same texture, without a border around them.
        const AtlasRect face{.x = static_cast<float>((fighter.face - 1) * kFaceWidth) + 0.5f,
                             .y = 0.5f,
                             .w = static_cast<float>(kFaceWidth) - 1.0f,
                             .h = static_cast<float>(kFaceHeight) - 1.0f};
        piece(face, x - 2, y - 20, 152, 104, white);
    }
    // Without a picture of the weapon its place stays empty.
    constexpr float kWeaponSide = 82, kWeaponLeft = 144, kWeaponTop = 3;
    if (fighter.weapon) {
        const auto picture = g_art.weapons.find(*fighter.weapon);
        if (picture != g_art.weapons.end()) {
            piece(picture->second, x + kWeaponLeft, y + kWeaponTop, kWeaponSide, kWeaponSide, white);
        }
    } else if (fighter.yuri_sword) {
        drawYuriSwordDiagonal(draw_, at(x + kWeaponLeft, y + kWeaponTop), kWeaponSide * scale_, *fighter.yuri_sword);
    }
    if (fighter.number > 0) {
        piece(MenuArt::WindowNumber, x - 16, y + 54, 48, 32, white);
        text(24, x + 7, y + 58, kNumber, std::to_string(fighter.number), Align::Middle);
    }
    if (fighter.name_beside) {
        constexpr float kNameSize = 30, kNameLeft = 144;
        const float size = shrunk(*this, kNameSize, fighter.name, width - kNameLeft - 30);
        mirroredText(size, x + kNameLeft, y + 26 + (kNameSize - size) * kBaseline, white, fighter.name);
    } else {
        text(25, x + 42, y + 61, {white, white, faded(kPurple, fighter.strength)}, fighter.name);
    }
    if (!fighter.level.empty()) {
        text(22, x + width - fighter.level_label_end, y + 12, {kHelpColour, kHelpColour}, fighter.level_label,
             Align::Right);
        text(32, x + width - 46, y + 6, {}, fighter.level, Align::Right);
    }
    if (!fighter.player.empty()) {
        // The name stands right of the weapon. A long one goes over the weapon before it gets too small to read; its
        // dark outline keeps the letters apart from the picture.
        constexpr float kNameSize = 24, kSmallest = 17, kRight = 50;
        constexpr float kBesideWeapon = 228, kOverWeapon = 146;
        float size = shrunk(*this, kNameSize, fighter.player, width - kRight - kBesideWeapon);
        if (size < kSmallest) size = shrunk(*this, kSmallest, fighter.player, width - kRight - kOverWeapon);
        text(size, x + width - kRight, y + 46 + (kNameSize - size) * kBaseline, {kHelpColour, kHelpColour, kDarkEdge},
             fighter.player, Align::Right);
    }
}

void GamePage::rowLight(float x, float y, float width, float height) const {
    // The gear and the soft end keep their shape, only the middle between them stretches.
    constexpr float kWidth = 328, kHeight = 64, kGearMiddle = 36, kGearEnd = 84, kSoftEnd = 110;
    const float k = height / kHeight;
    const float left = x - kGearMiddle * k;
    const float top = y - height * 0.5f;
    slice(MenuArt::RowLight, left, top, kGearEnd * k, height, 0, kGearEnd / kWidth, IM_COL32_WHITE);
    slice(MenuArt::RowLight, left + kGearEnd * k, top, width - (kGearEnd + kSoftEnd) * k, height, kGearEnd / kWidth,
          1 - kSoftEnd / kWidth, IM_COL32_WHITE);
    slice(MenuArt::RowLight, left + width - kSoftEnd * k, top, kSoftEnd * k, height, 1 - kSoftEnd / kWidth, 1,
          IM_COL32_WHITE);
}

void GamePage::wordLight(float x, float y, float width, float height) const {
    constexpr float kFrom = 84.0f / 328.0f, kTo = 218.0f / 328.0f;  // the even middle of the picture
    constexpr float kOver = 0.16f;                                  // the glow above and under it
    slice(MenuArt::RowLight, x, y - height * kOver, width, height * (1 + 2 * kOver), kFrom, kTo, IM_COL32_WHITE);
}

void GamePage::plate(float x, float y, float width, float height) const {
    piece(MenuArt::RowPlate, x, y, width, height);
}

void GamePage::cursor(float x, float y, float size) const {
    // It nods along its own direction twice a second, back slowly and forward fast, as measured on the game's page.
    constexpr double kNod = 0.5, kBack = 0.32, kWay = 4.1;
    const double t = std::fmod(seconds_, kNod);
    const double away = t < kBack ? 0.5 - 0.5 * std::cos(std::numbers::pi * t / kBack)
                                  : 0.5 + 0.5 * std::cos(std::numbers::pi * (t - kBack) / (kNod - kBack));
    const auto lifted = static_cast<float>(away * kWay);
    constexpr double kGlow = 2.0;  // seconds from bright to bright
    const auto glow = static_cast<float>(0.65 + 0.35 * std::cos(2 * std::numbers::pi * seconds_ / kGlow));
    struct Part {
        MenuArt art;
        float x, y, w, h;  // from the tip, before it is turned
        float strength;
    };
    const std::array<Part, 5> parts = {{{MenuArt::CursorRing, -24.5f, -81, 48, 48, 1},
                                        {MenuArt::CursorBase, -12, -81, 24, 80, 1},
                                        {MenuArt::CursorHand, -12, -81, 24, 80, 1},
                                        {MenuArt::CursorStone, -12.5f, -69, 24, 24, 1},
                                        {MenuArt::CursorLight, -28, -85, 56, 88, glow}}};
    constexpr float kTurn = std::numbers::sqrt2_v<float> * 0.5f;  // 45 degrees to the left
    for (const Part& part : parts) {
        const auto corner = [&](float dx, float dy, float u, float v) {
            const float px = dx * size;
            const float py = dy * size - lifted;
            return Corner{x + (px + py) * kTurn, y + (py - px) * kTurn, u, v, faded(IM_COL32_WHITE, part.strength)};
        };
        quad(pieceOf(part.art),
             {{corner(part.x, part.y, 0, 0), corner(part.x + part.w, part.y, 1, 0),
               corner(part.x + part.w, part.y + part.h, 1, 1), corner(part.x, part.y + part.h, 0, 1)}});
    }
}

void GamePage::arrow(float x, float y, bool left) const {
    // The piece points down: turned a quarter.
    constexpr float kHalfWidth = 5, kHalfHeight = 8;
    const float tip = left ? x + kHalfWidth : x - kHalfWidth;
    const float back = left ? x - kHalfWidth : x + kHalfWidth;
    quad(pieceOf(MenuArt::Arrow), {{{back, y - kHalfHeight, 0, 0, IM_COL32_WHITE},
                                    {back, y + kHalfHeight, 1, 0, IM_COL32_WHITE},
                                    {tip, y + kHalfHeight, 1, 1, IM_COL32_WHITE},
                                    {tip, y - kHalfHeight, 0, 1, IM_COL32_WHITE}}});
}

void GamePage::direction(char digit, float x, float y, float size, ImU32 colour) const {
    const int number = digit - '1';
    if (number < 0 || number > 8 || digit == '5') return;
    ImVec2 way(static_cast<float>(number % 3 - 1), static_cast<float>(1 - number / 3));
    if (way.x != 0.0f && way.y != 0.0f) way = ImVec2(way.x * 0.7071f, way.y * 0.7071f);
    const ImVec2 side(-way.y, way.x);
    const float half = size * 0.5f;
    const auto place = [&](float along, float across) {
        return at(x + (way.x * along + side.x * across) * half, y + (way.y * along + side.y * across) * half);
    };
    draw_->AddLine(place(-1.0f, 0.0f), place(0.3f, 0.0f), colour, size * 0.2f * scale_);
    draw_->AddTriangleFilled(place(1.0f, 0.0f), place(0.0f, 0.75f), place(0.0f, -0.75f), colour);
}

void GamePage::icon(MenuArt icon, float x, float y, float side, bool chosen) const {
    const float half = side * 0.5f;
    // Every icon's glow comes right after it.
    if (chosen) piece(static_cast<MenuArt>(static_cast<int>(icon) + 1), x - half, y - half, side, side);
    piece(icon, x - half, y - half, side, side);
}

float GamePage::symbol(std::string_view button, float x, float y, float height) const {
    constexpr std::array<std::pair<std::string_view, ButtonSymbol>, 6> kNames = {
            {{"cross", ButtonSymbol::Cross},
             {"circle", ButtonSymbol::Circle},
             {"square", ButtonSymbol::Square},
             {"triangle", ButtonSymbol::Triangle},
             {"updown", ButtonSymbol::UpDown},
             {"leftright", ButtonSymbol::LeftRight}}};
    for (const auto& [name, which] : kNames) {
        if (name == button) {
            piece(g_art.buttons[static_cast<std::size_t>(which)], x, y, height, height);
            return height;
        }
    }
    return 0.0f;
}

void GamePage::helpLine(const std::vector<Help>& entries) const {
    constexpr float kSize = 26, kSymbol = 30, kAfterSymbol = 2, kGap = 22, kTop = 635;
    // A key without a symbol is written out.
    const auto drawn = [&](const Help& entry, float x, bool only_measure) {
        const bool picture = entry.button == "updown" || entry.button == "leftright" || entry.button == "cross" ||
                             entry.button == "circle" || entry.button == "square" || entry.button == "triangle";
        float width = 0;
        if (picture) {
            if (!only_measure) symbol(entry.button, x, kTop - 2, kSymbol);
            width = kSymbol + kAfterSymbol;
        } else {
            width = this->width(kSize, entry.button) + 8;
            if (!only_measure) text(kSize, x, kTop, kChosen, entry.button);
        }
        if (!only_measure) shadedText(kSize, x + width, kTop, kHelpColour, entry.text);
        return width + this->width(kSize, entry.text);
    };
    float whole = -kGap;
    for (const Help& entry : entries) whole += drawn(entry, 0, true) + kGap;
    float x = (kPageWidth - whole) * 0.5f;
    for (const Help& entry : entries) x += drawn(entry, x, false) + kGap;
}

namespace {

// A window over the whole screen that takes no input: the page is drawn into it.
class PageWindow {
public:
    explicit PageWindow(const char* id) {
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(viewport->Pos);
        ImGui::SetNextWindowSize(viewport->Size);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::Begin(id, nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoBackground);
    }
    ~PageWindow() {
        ImGui::End();
        ImGui::PopStyleVar(2);
    }
    PageWindow(const PageWindow&) = delete;
    PageWindow& operator=(const PageWindow&) = delete;
};

constexpr float kTextSize = 28;

// A line in the middle of the page, smaller when it does not fit between the gears.
void middleLine(const GamePage& page, float size, float y, const TextColours& colours, std::string_view text) {
    constexpr float kRoom = 960;
    const float fitting = shrunk(page, size, text, kRoom);
    if (colours.outline != 0) {
        page.text(fitting, kPageWidth * 0.5f, y, colours, text, Align::Middle);
    } else {
        page.shadedText(fitting, kPageWidth * 0.5f, y, colours.top, text, Align::Middle);
    }
}

// The rows of a list, one step apart; the chosen one has the light and the cursor.
struct ListRow {
    std::string label;
    std::string value;
    TextColours value_colours = {};
    bool chosen = false;
    bool changes = false;  // left and right change the value
    TextColours label_colours = {kHelpColour, kHelpColour};
};

constexpr float kRowStep = 39;
constexpr float kRowPad = 26;

void drawRowText(const GamePage& page, const ListRow& row, float x, float y, float width) {
    const float top = y + 2;
    const float right = x + width - kRowPad;
    float label_width = 0;
    if (row.chosen) {
        label_width = page.text(kTextSize, x + kRowPad, top, kChosen, row.label);
    } else if (row.label_colours.outline != 0) {
        label_width = page.text(kTextSize, x + kRowPad, top, row.label_colours, row.label);
    } else {
        label_width = page.shadedText(kTextSize, x + kRowPad, top, row.label_colours.top, row.label);
    }
    if (row.value.empty()) return;
    constexpr float kBetween = 34;  // the label and the value, with the left arrow in it
    const float size = shrunk(page, kTextSize, row.value, right - x - kRowPad - label_width - kBetween);
    const float value_top = top + (kTextSize - size) * kBaseline;
    float value_width = 0;
    if (row.value_colours.outline != 0) {
        value_width = page.text(size, right, value_top, row.value_colours, row.value, Align::Right);
    } else if (row.chosen) {
        value_width = page.text(size, right, value_top, kChosen, row.value, Align::Right);
    } else {
        value_width = page.shadedText(size, right, value_top, row.value_colours.top, row.value, Align::Right);
    }
    if (!row.chosen || !row.changes) return;
    constexpr float kArrowAway = 13, kArrowDown = 0.55f;
    page.arrow(right + kArrowAway, top + kTextSize * kArrowDown, false);
    page.arrow(right - value_width - kArrowAway, top + kTextSize * kArrowDown, true);
}

// Returns the y under the last row.
float drawList(const GamePage& page, std::span<const ListRow> rows, float x, float y, float width) {
    // The light of a row reaches over the next ones, so all of it comes before the letters.
    float top = y;
    for (const ListRow& row : rows) {
        page.plate(x, top, width, kRowStep - 4);
        if (row.chosen) page.rowLight(x - 6, top + kRowStep * 0.5f - 2, width + 50, 48);
        top += kRowStep;
    }
    top = y;
    for (const ListRow& row : rows) {
        drawRowText(page, row, x, top, width);
        top += kRowStep;
    }
    return top;
}

}  // namespace

void drawVersusEntryInGameLook(const VersusEntryMenu& menu, std::string_view enter, std::string_view back,
                               const LocalVsFonts& fonts, bool in_field) {
    const std::array<VersusEntryText, kVersusEntryRowCount> entries = versusEntryTexts(in_field);
    constexpr std::array<MenuArt, kVersusEntryRowCount> kIcons = {MenuArt::IconArmour, MenuArt::IconArtes,
                                                                  MenuArt::IconArrows, MenuArt::IconSwirl};
    const PageWindow window("##versusentry");
    const GamePage page(ImGui::GetWindowDrawList(), *ImGui::GetMainViewport(), fonts, ImGui::GetTime());
    page.backdrop();

    if (menu.asksForSave()) {
        page.header("Versus", kVersusSaveWhy[0]);
        middleLine(page, kTextSize, 138, kChosen, kVersusSaveWhy[1]);
        constexpr float kLeft = 262, kTop = 200, kStep = 62, kNumberSize = 26;
        for (std::size_t i = 0; i < kVersusSaveSteps.size(); ++i) {
            const float y = kTop + kStep * static_cast<float>(i);
            page.text(kNumberSize + 6, kLeft, y - 3, kChosen, std::to_string(i + 1), Align::Middle);
            page.shadedText(kNumberSize, kLeft + 34, y, IM_COL32_WHITE, kVersusSaveSteps[i]);
        }
        page.helpLine({{back, "Back"}});
        return;
    }

    std::size_t chosen = 0;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].row == menu.row()) chosen = i;
    }
    page.header("Versus", entries[chosen].note);
    // The rows follow the left gear, as on the game's own main menu.
    constexpr std::array<ImVec2, kVersusEntryRowCount> kPlaces = {
            {ImVec2(228, 267), ImVec2(236, 329), ImVec2(236, 391), ImVec2(228, 453)}};
    const ImVec2 lit = kPlaces[chosen];
    page.rowLight(lit.x - 52, lit.y, 328, 64);
    constexpr float kIconSide = 60, kWordSize = 36;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const ImVec2 at = kPlaces[i];
        page.icon(kIcons[i], at.x, at.y, kIconSide, i == chosen);
        page.mirroredText(kWordSize, at.x + 34, at.y - 21, IM_COL32_WHITE, entries[i].label);
    }
    // Everybody there is to fight with, where the game shows the party.
    std::vector<std::pair<std::uint32_t, std::string>> everybody;
    const auto add = [&everybody](std::uint32_t face, std::string name) {
        if (versusFaceLoaded(face)) everybody.emplace_back(face, std::move(name));
    };
    for (std::uint32_t face = kFirstCharacter; face <= kLastCharacter; ++face) add(face, characterName(face));
    // Without guests, place 10 holds one of the game's own portraits.
    const std::span<const GuestFighter> guests = loadedGuests();
    for (std::size_t guest = 0; yuriAvailable() && guest < guests.size(); ++guest)
        add(guestFace(guest), guests[guest].name);
    // A sixth row moves the others closer together, up to the line under the heading.
    constexpr float kLeft = 512, kAcross = 274, kBetween = 14;
    const bool crowded = everybody.size() > 10;
    const float top = crowded ? 126 : 142, down = crowded ? 84 : 94;
    for (std::size_t place = 0; place < everybody.size(); ++place) {
        const float x = kLeft + static_cast<float>(place % 2) * (kAcross + kBetween);
        const float y = top + static_cast<float>(place / 2) * down;
        page.fighter(
                x, y, kAcross,
                {.face = everybody[place].first, .number = 0, .name = everybody[place].second, .name_beside = true});
    }
    page.cursor(lit.x - 14, lit.y - 12);
    page.helpLine({{"updown", "Row"}, {enter, "OK"}, {back, "Back"}});
}

namespace {

constexpr float kHalfWidth = 386;
constexpr std::array<float, 2> kHalfLeft = {222, 668};
constexpr float kWindowTop = 118;
constexpr float kListTop = 226;

std::vector<ListRow> selectRows(const LocalVsModel& model, int player, std::string_view back) {
    const PlayerPick& pick = model.pick(player);
    std::vector<ListRow> rows;
    const auto add = [&](SelectRow row, std::string label, std::string value) -> ListRow& {
        const bool chosen = !pick.ready && pick.row == row;
        rows.push_back({.label = std::move(label), .value = std::move(value), .chosen = chosen, .changes = true});
        return rows.back();
    };
    add(SelectRow::Character, "Character", model.name(player));
    if (model.shows(player, SelectRow::Level)) add(SelectRow::Level, "Level", std::format("{}", pick.level()));
    const WeaponOption* skin = model.skin(player);
    if (model.shows(player, SelectRow::Skin)) add(SelectRow::Skin, "Skin", skin != nullptr ? skin->name : "Default");
    const CostumeOption* costume = model.costume(player);
    if (costume != nullptr) add(SelectRow::Costume, "Costume", costume->name);
    if (model.otherGuest(player) == nullptr) {
        add(SelectRow::Variant, "Version",
            characterVersionName(pick.yuri ? kFirstCharacter : pick.character, pick.version));
        ListRow& control = add(SelectRow::Control, "Control", controlModeName(pick.control));
        switch (pick.control) {
            case ControlMode::Auto: control.value_colours = kAuto; break;
            case ControlMode::SemiAuto: control.value_colours = kSemiAuto; break;
            case ControlMode::Manual: control.value_colours = kManual; break;
        }
    }
    ListRow& ready = add(SelectRow::Ready, pick.ready ? "READY" : "Ready", "");
    ready.changes = false;
    ready.label_colours = {IM_COL32_WHITE, IM_COL32_WHITE};
    if (pick.ready) {
        ready.label_colours = kManual;
        ready.value = std::format("{}: cancel", back);
        ready.value_colours = {kHelpColour, kHelpColour};
    }
    return rows;
}

void drawHalf(const GamePage& page, const LocalVsModel& model, int player, const std::string& name,
              std::string_view back) {
    const PlayerPick& pick = model.pick(player);
    const float x = kHalfLeft[static_cast<std::size_t>(player)];
    page.fighter(x, kWindowTop, kHalfWidth,
                 {.face = selectFace(model, player),
                  .number = player + 1,
                  .name = model.name(player),
                  .level = model.shows(player, SelectRow::Level) ? std::format("{}", pick.level()) : std::string(),
                  .player = name,
                  .weapon = model.seenWeapon(player),
                  .yuri_sword = pick.yuri ? std::optional(YuriSwordPicture{pick.guest, pick.skin_index}) : std::nullopt,
                  .ready = pick.ready});
    const std::vector<ListRow> rows = selectRows(model, player, back);
    float under = drawList(page, rows, x, kListTop, kHalfWidth);
    // The chosen version, explained, so players know what they pick.
    constexpr float kNoteSize = 22, kNoteStep = 25;
    const std::array<std::string, 2> note = selectNote(model, player);
    under += 2;
    // Both lines in the same size, the one the longer line needs.
    float size = kNoteSize;
    for (const std::string& line : note)
        size = std::min(size, shrunk(page, kNoteSize, line, kHalfWidth - 2 * kRowPad + 24));
    for (const std::string& line : note) {
        page.shadedText(size, x + kRowPad - 12, under, kHelpColour, line);
        under += kNoteStep;
    }
}

// The cursors come last, on top of both halves.
void drawSelectCursor(const GamePage& page, const LocalVsModel& model, int player, std::string_view back) {
    float y = kListTop;
    for (const ListRow& row : selectRows(model, player, back)) {
        if (row.chosen) page.cursor(kHalfLeft[static_cast<std::size_t>(player)] + 6, y + 15, 0.8f);
        y += kRowStep;
    }
}

}  // namespace

void drawLocalVsInGameLook(const LocalVsModel& model, std::uint32_t rounds_to_win, const std::string& status,
                           std::string_view enter, std::string_view back, const LocalVsFonts& fonts,
                           const OnlineSelectInfo* online) {
    const std::string kind = rounds_to_win == 0 ? "Training" : std::format("Best of {}", rounds_to_win * 2 - 1);
    const char* title = "Local VS";
    std::string explanation = std::format("Pick your fighter. {}.", kind);
    if (online != nullptr) {
        title = "Online";
        explanation = std::format("You are P{}. {}. {}", online->player + 1, kind, online->line);
    } else if (rounds_to_win == 0) {
        title = "Training";
        explanation = "Pick your fighter, then the opponent.";
    }
    std::string back_name(back);
    if (!back_name.empty()) back_name[0] = static_cast<char>(ImToUpper(back_name[0]));

    const PageWindow window("##localvs");
    const GamePage page(ImGui::GetWindowDrawList(), *ImGui::GetMainViewport(), fonts, ImGui::GetTime());
    page.backdrop();
    page.header(title, explanation);
    for (int player = 0; player < 2; ++player) {
        const std::string name = online != nullptr ? online->names[static_cast<std::size_t>(player)] : std::string();
        drawHalf(page, model, player, name, back_name);
    }
    page.text(38, 632, 138, {IM_COL32_WHITE, IM_COL32_WHITE, kRed}, "VS", Align::Middle);
    for (int player = 0; player < 2; ++player) drawSelectCursor(page, model, player, back_name);

    constexpr float kLineTop = 572, kLineSize = 25;
    const int seconds = model.secondsLeft(LocalVsModel::Clock::now());
    if (!status.empty()) {
        middleLine(page, kLineSize, kLineTop, {IM_COL32_WHITE, IM_COL32_WHITE, kRed}, status);
    } else if (seconds > 0) {
        middleLine(page, kLineSize + 5, kLineTop - 3, kChosen,
                   std::format("Starting in {}...  {} cancels", seconds, back_name));
    } else if (model.pick(0).version == CharacterVersion::Chaos || model.pick(1).version == CharacterVersion::Chaos) {
        middleLine(page, kLineSize, kLineTop, kSemiAuto,
                   "A player picked Chaos: the game's own ailment rules for both. Artes stay Balanced.");
    } else {
        middleLine(page, kLineSize, kLineTop, {kHelpColour, kHelpColour},
                   "Artes: set on the next page, after both players are ready.");
    }
    page.helpLine({{"updown", "Row"}, {"leftright", "Change"}, {enter, "Next"}, {back, "Back"}, {"F6", "Close"}});
}

namespace {

// The artes page has more rows than the fighters' page, so they are lower and the letters smaller.
constexpr float kArteLeft = 212, kArteBetween = 442, kArteWidth = 414;
constexpr float kTabsTop = 212, kTabHeight = 32;
constexpr float kArteTop = 250, kArteStep = 31, kArteSize = 24;
constexpr float kStickGap = 24;  // between the arte button's rows and the right stick's, with a line of words in it
constexpr std::size_t kButtonRows = 4;

float arteRowTop(std::size_t slot) {
    return kArteTop + kArteStep * static_cast<float>(slot) + (slot >= kButtonRows ? kStickGap : 0.0f);
}

void drawArteTabs(const GamePage& page, const ArteSelectHalf& half, float x) {
    const float width = kArteWidth / static_cast<float>(half.tabs.size());
    for (std::size_t i = 0; i < half.tabs.size(); ++i) {
        constexpr float kGap = 3, kSize = 24;
        const float left = x + width * static_cast<float>(i);
        const bool open = static_cast<int>(i) == half.tab;
        page.plate(left, kTabsTop, width - kGap, kTabHeight);
        if (open) page.wordLight(left, kTabsTop, width - kGap, kTabHeight);
        const float size = shrunk(page, kSize, half.tabs[i], width - kGap - 16);
        const float middle = left + (width - kGap) * 0.5f;
        const float top = kTabsTop + 2 + (kSize - size) * kBaseline;
        if (open) {
            page.text(size, middle, top, kChosen, half.tabs[i], Align::Middle);
        } else {
            page.shadedText(size, middle, top, kHelpColour, half.tabs[i], Align::Middle);
        }
    }
}

// What starts an arte: the directions of its motion and the button at the end, from `left` on. Gives how wide it is.
constexpr float kDirectionStep = 10.5f, kCommandButton = 16;
float commandWidth(std::string_view command) {
    return command.empty() ? 0.0f : kDirectionStep * static_cast<float>(command.size() - 1) + kCommandButton + 4;
}
void drawCommand(const GamePage& page, std::string_view command, float left, float middle, bool chosen) {
    constexpr ImU32 kWhite = IM_COL32_WHITE, kShade = rgba(0xc8, 0xc0, 0xd8, 255);
    for (const char digit : command.substr(0, command.size() - 1)) {
        page.direction(digit, left + kDirectionStep * 0.5f, middle, kDirectionStep - 1.5f, chosen ? kWhite : kShade);
        left += kDirectionStep;
    }
    const char button = command.back();
    page.symbol(button == 'a'   ? "cross"
                : button == 'g' ? "square"
                                : "circle",
                left, middle - kCommandButton * 0.5f, kCommandButton);
}

// Every arte of a fighter with what starts it, in the place of the rows.
void drawCommandList(const GamePage& page, const ArteSelectHalf& half, float x) {
    constexpr float kPad = 14, kNamePlace = 112, kTpPlace = 52, kSize = 21, kSmall = 16, kGap = 8;
    const float bottom = arteRowTop(half.slots.size());
    const float step = std::min(kArteStep, (bottom - kArteTop) / static_cast<float>(half.list.size()));
    const float right = x + kArteWidth - kPad;
    float top = kArteTop;
    for (const ArteSelectHalf::Command& entry : half.list) {
        page.plate(x, top, kArteWidth, step - 2);
        drawCommand(page, entry.command, x + kPad, top + step * 0.5f - 1, true);
        const float text_top = top + (step - 2 - kSize) * 0.5f;
        const float air = entry.in_air ? page.width(kSmall, "air") + kGap : 0.0f;
        const float room = kArteWidth - 2 * kPad - kNamePlace - kTpPlace - air;
        const float size = shrunk(page, kSize, entry.arte, room);
        page.shadedText(size, x + kPad + kNamePlace, text_top + (kSize - size) * kBaseline, IM_COL32_WHITE, entry.arte);
        const float small_top = text_top + (kSize - kSmall) * kBaseline;
        page.shadedText(kSmall, right, small_top, kHelpColour, std::format("{} TP", entry.tp), Align::Right);
        if (entry.in_air) page.shadedText(kSmall, right - kTpPlace, small_top, kManual.top, "air", Align::Right);
        top += step;
    }
}

void drawArteRow(const GamePage& page, const ArteSelectHalf& half, std::size_t slot, float x) {
    // The right stick order after Up follows the record's slots and is not confirmed in game yet.
    constexpr std::array<const char*, 8> kDirections = {"Neutral", "Up", "Side", "Down", "Up", "Left", "Right", "Down"};
    constexpr float kPad = 24, kTpPlace = 74, kTpSize = 19, kLabelPlace = 116, kArrowAway = 11;
    const bool chosen = !half.ready && half.row == static_cast<int>(slot) + 1;
    const float top = arteRowTop(slot) + 1;
    // With shortcuts only, both groups are directions of the right stick.
    const char* label = kDirections[half.stick_only && slot < kButtonRows ? slot + kButtonRows : slot];
    if (chosen) {
        page.text(kArteSize, x + kPad, top, kChosen, label);
    } else {
        page.shadedText(kArteSize, x + kPad, top, kHelpColour, label);
    }
    const std::string& name = half.slots[slot];
    const float right = x + kArteWidth - kPad - kTpPlace;
    // Right behind the longest label: a long motion leaves little room for the name.
    constexpr float kCommandPlace = 72;
    const float command_width = commandWidth(half.commands[slot]);
    const float label_width = command_width > 0.0f ? kCommandPlace + command_width : kLabelPlace;
    const float room = right - x - kPad - label_width - (chosen ? 2 * kArrowAway : 0.0f);
    const std::string_view shown = name.empty() ? std::string_view("-") : std::string_view(name);
    const float size = shrunk(page, kArteSize, shown, room);
    const float name_top = top + (kArteSize - size) * kBaseline;
    const float width = chosen ? page.text(size, right, name_top, kChosen, shown, Align::Right)
                               : page.shadedText(size, right, name_top, name.empty() ? kHelpColour : IM_COL32_WHITE,
                                                 shown, Align::Right);
    if (!name.empty()) {
        const float small_top = top + (kArteSize - kTpSize) * kBaseline;
        page.shadedText(kTpSize, x + kArteWidth - kPad + 8, small_top, kHelpColour, std::format("{} TP", half.tp[slot]),
                        Align::Right);
    }
    // R2 turns this arte into another one: a mark here, its name under the rows once this row is the chosen one.
    if (!half.altered[slot].empty()) {
        constexpr float kMarkSize = 15;
        page.text(kMarkSize, x + kPad + 92, top + (kArteSize - kMarkSize) * kBaseline, kManual, "R2");
    }
    // The motion that starts it, and the button at its end.
    if (command_width > 0.0f)
        drawCommand(page, half.commands[slot], x + kPad + kCommandPlace, top + kArteSize * 0.55f, chosen);
    if (!chosen) return;
    page.arrow(right - width - kArrowAway, top + kArteSize * 0.55f, true);
    page.arrow(right + kArrowAway, top + kArteSize * 0.55f, false);
}

void drawArteHalf(const GamePage& page, const ArteSelectHalf& half, int player, std::string_view enter,
                  std::string_view back) {
    const float x = kArteLeft + kArteBetween * static_cast<float>(player);
    page.fighter(x, kWindowTop, kHalfWidth,
                 {.face = half.face,
                  .number = player + 1,
                  .name = half.fighter,
                  .level = half.loadout != 0 ? std::to_string(half.loadout) : std::string(),
                  .level_label = "Loadout",
                  .level_label_end = 74,  // one digit follows, and the weapon's picture stands before it
                  .player = half.player,
                  .weapon = half.weapon,
                  .yuri_sword = half.yuri_sword,
                  .ready = half.ready});
    if (half.away) {
        // The other player's artes stay their secret until the fight.
        constexpr float kTop = 340, kSize = 30;
        const float middle = x + kArteWidth * 0.5f;
        if (half.ready) {
            page.text(kSize, middle, kTop, kManual, "READY", Align::Middle);
        } else {
            page.shadedText(kSize, middle, kTop, kHelpColour, "Picks their artes...", Align::Middle);
        }
        return;
    }
    if (!half.tabs.empty()) drawArteTabs(page, half, x);
    // The light of a row reaches over the next ones, so all of it comes before the letters.
    const float ready_top = arteRowTop(half.slots.size()) + 3;
    for (std::size_t slot = 0; slot < half.slots.size() && half.list.empty(); ++slot) {
        const float top = arteRowTop(slot);
        page.plate(x, top, kArteWidth, kArteStep - 3);
        if (!half.ready && half.row == static_cast<int>(slot) + 1)
            page.rowLight(x - 6, top + (kArteStep - 3) * 0.5f, kArteWidth + 40, 40);
    }
    page.plate(x, ready_top, kArteWidth, kArteStep - 3);
    if (half.list.empty()) {
        constexpr float kStickSize = 18;
        page.shadedText(kStickSize, x + 14, arteRowTop(kButtonRows) - kStickSize - 4, kHelpColour,
                        half.stick_only ? "L1 + right stick" : "Right stick");
        for (std::size_t slot = 0; slot < half.slots.size(); ++slot) drawArteRow(page, half, slot, x);
    } else {
        drawCommandList(page, half, x);
    }

    constexpr float kPad = 24;
    const std::string button = std::format("{}: {}", half.ready ? back : enter, half.ready ? "change again" : "ready");
    page.text(kArteSize, x + kPad, ready_top + 1, half.ready ? kManual : TextColours{},
              half.ready ? "READY" : "Ready?");
    page.shadedText(kArteSize - 3, x + kArteWidth - kPad, ready_top + 3, kHelpColour, button, Align::Right);

    // Under the rows: what R2 makes of the chosen arte, then how this fighter's artes work.
    constexpr float kNoteSize = 19, kNoteStep = 21;
    float under = ready_top + kArteStep + 1;
    if (!half.ready && half.row > 0 && !half.altered[static_cast<std::size_t>(half.row - 1)].empty()) {
        const std::string line = "R2:  " + half.altered[static_cast<std::size_t>(half.row - 1)];
        page.text(shrunk(page, kNoteSize, line, kArteWidth - 20), x + 14, under, kManual, line);
        under += kNoteStep;
    }
    for (const std::string& line : half.note) {
        page.shadedText(shrunk(page, kNoteSize, line, kArteWidth - 20), x + 14, under, kHelpColour, line);
        under += kNoteStep;
    }
}

}  // namespace

void drawArteSelectInGameLook(const std::array<ArteSelectHalf, 2>& halves, std::string_view enter,
                              std::string_view back, const LocalVsFonts& fonts) {
    const auto capital = [](std::string_view name) {
        std::string out(name);
        if (!out.empty()) out[0] = static_cast<char>(ImToUpper(out[0]));
        return out;
    };
    const PageWindow window("##artes");
    const GamePage page(ImGui::GetWindowDrawList(), *ImGui::GetMainViewport(), fonts, ImGui::GetTime());
    page.backdrop();
    page.header("Artes", "One for each direction, with the Versus balance changes.");
    for (int player = 0; player < 2; ++player)
        drawArteHalf(page, halves[static_cast<std::size_t>(player)], player, capital(enter), capital(back));
    page.text(38, kArteLeft + (kArteBetween + kHalfWidth) * 0.5f, 138, {IM_COL32_WHITE, IM_COL32_WHITE, kRed}, "VS",
              Align::Middle);
    // The cursors come last, on top of both halves.
    for (int player = 0; player < 2; ++player) {
        const ArteSelectHalf& half = halves[static_cast<std::size_t>(player)];
        if (half.ready || half.away) continue;
        const float x = kArteLeft + kArteBetween * static_cast<float>(player);
        if (half.row == 0 && !half.tabs.empty()) {
            const float tab = kArteWidth / static_cast<float>(half.tabs.size()) * static_cast<float>(half.tab);
            page.cursor(x + tab + 8, kTabsTop + 14, 0.8f);
        } else if (half.row > 0) {
            page.cursor(x + 6, arteRowTop(static_cast<std::size_t>(half.row - 1)) + 12, 0.8f);
        }
    }
    page.helpLine({{"updown", "Row"},
                   {"leftright", "Change"},
                   {"L1/R1", "Tab"},
                   {"L2/R2", "Loadout"},
                   {enter, "Ready"},
                   {back, "Back"}});
}

}  // namespace tox2
