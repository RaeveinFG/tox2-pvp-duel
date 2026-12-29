#include "overlay/arte_names.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <span>
#include <string_view>
#include <utility>

#include "imgui_internal.h"
#include "overlay/game_look.h"

namespace tox2 {

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

// The line, for a picture 1080 high and player 1. It is beside the AC gear, which ends at 344, and the TC counter,
// whose sign ends at 367, and under the round marks, which end at 216. The help line of the training is above it as
// well.
constexpr float kFrom = 396.0f;    // where the name begins
constexpr float kMiddle = 238.0f;  // of its letters
constexpr float kLetters = 30.0f;
constexpr float kRoom = 390.0f;  // for the name; a longer one gets smaller letters
// The band behind the name: it runs out softly on both sides.
constexpr float kBefore = 34.0f, kBehind = 60.0f, kHalfBand = kLetters * 0.58f;

constexpr ImU32 rgba(int r, int g, int b, int a = 255) { return IM_COL32(r, g, b, a); }

ImU32 faded(ImU32 colour, float strength) {
    const auto alpha = static_cast<float>(colour >> IM_COL32_A_SHIFT);
    const auto kept = static_cast<ImU32>(std::clamp(alpha * strength, 0.0f, 255.0f) + 0.5f);
    return (colour & ~IM_COL32_A_MASK) | (kept << IM_COL32_A_SHIFT);
}

// From colour `a` at 0 to colour `b` at 1.
ImU32 between(ImU32 a, ImU32 b, float part) {
    ImU32 out = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        const auto from = static_cast<float>((a >> shift) & 0xffu), to = static_cast<float>((b >> shift) & 0xffu);
        out |= static_cast<ImU32>(from + (to - from) * std::clamp(part, 0.0f, 1.0f) + 0.5f) << shift;
    }
    return out;
}

// One player's side of the screen. x counts from the player's own edge.
struct Side {
    ImDrawList* draw;
    float unit;  // pixels
    float width;
    bool left;

    ImVec2 at(float x, float y) const { return {left ? x * unit : width - x * unit, y * unit}; }

    // From `from` to `to`, clear at both ends and full from `soft_from` and until `soft_to` on.
    void band(float from, float to, float top, float bottom, float soft_from, float soft_to, ImU32 colour) const {
        const ImU32 clear = colour & ~IM_COL32_A_MASK;
        const auto part = [&](float a, float b, ImU32 at_a, ImU32 at_b) {
            if (b <= a) return;
            ImVec2 first = at(a, top), second = at(b, bottom);
            if (!left) {
                std::swap(first.x, second.x);
                std::swap(at_a, at_b);
            }
            draw->AddRectFilledMultiColor(first, second, at_a, at_b, at_b, at_a);
        };
        part(from, from + soft_from, clear, colour);
        part(from + soft_from, to - soft_to, colour, colour);
        part(to - soft_to, to, colour, clear);
    }
};

// A stroke that changes its width and its colour on the way, with soft edges.
struct Dab {
    ImVec2 at;
    float half = 0.0f;  // its width there
    ImU32 colour = 0;
};
void stroke(ImDrawList* draw, std::span<const Dab> dabs) {
    constexpr float kSoft = 0.9f;  // pixels
    const auto count = static_cast<int>(dabs.size());
    const ImVec2 white = ImGui::GetFontTexUvWhitePixel();
    draw->PrimReserve((count - 1) * 18, count * 4);
    const auto first = static_cast<int>(draw->_VtxCurrentIdx);
    for (int i = 0; i + 1 < count; ++i) {
        for (int k = 0; k < 3; ++k) {
            const int a = first + i * 4 + k;
            for (const int corner : {a, a + 1, a + 5, a, a + 5, a + 4})
                draw->PrimWriteIdx(static_cast<ImDrawIdx>(corner));
        }
    }
    for (std::size_t i = 0; i < dabs.size(); ++i) {
        const Dab& dab = dabs[i];
        const ImVec2 before = dabs[i == 0 ? 0 : i - 1].at, after = dabs[std::min(i + 1, dabs.size() - 1)].at;
        const ImVec2 along(after.x - before.x, after.y - before.y);
        const float length = std::max(std::hypot(along.x, along.y), 1e-4f);
        const ImVec2 across(-along.y / length, along.x / length);
        for (const float out : {-dab.half - kSoft, -dab.half, dab.half, dab.half + kSoft}) {
            const bool edge = std::fabs(out) > dab.half;
            draw->PrimWriteVtx(ImVec2(dab.at.x + across.x * out, dab.at.y + across.y * out), white,
                               edge ? dab.colour & ~IM_COL32_A_MASK : dab.colour);
        }
    }
}

// The colours of a name in the look of the counter.
struct CounterColours {
    std::array<ImU32, 3> body;  // of the wave at its end, from the foot to the tip; the line under it has the first one
    ImU32 rim;                  // the light on the outside of the wave
    ImU32 light;                // on the line
    ImU32 band;
    ImU32 letters;
};
constexpr CounterColours kLit{.body = {rgba(30, 74, 140), rgba(34, 138, 160), rgba(74, 206, 166)},
                              .rim = rgba(190, 255, 232),
                              .light = rgba(150, 246, 220),
                              .band = rgba(2, 75, 100, 199),
                              .letters = rgba(232, 255, 248)};
// Without the motion it is duller, so that one sees at once which of the two it was (RaeveinFG, 2026-12-27).
constexpr CounterColours kCalm{.body = {rgba(26, 42, 74), rgba(34, 76, 92), rgba(50, 102, 92)},
                               .rim = rgba(96, 152, 144),
                               .light = rgba(50, 80, 116),
                               .band = rgba(12, 54, 68, 199),
                               .letters = rgba(186, 204, 208)};

// A wave at the end of a line, which runs into its foot at (x, y): it rolls up and ends in a point, and a leaf stands
// on its back.
void drawWave(const Side& side, float x, float y, float size, const CounterColours& colours, float strength) {
    std::array<Dab, 17> leaf;
    for (std::size_t i = 0; i < leaf.size(); ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(leaf.size() - 1);
        leaf[i] = {.at = side.at(x + size * (0.52f + 0.52f * t), y - size * (0.28f + 0.95f * t - 0.42f * t * t)),
                   .half = size * 0.115f * std::sin(kPi * std::pow(t, 0.8f)) * side.unit,
                   .colour = faded(between(colours.body[0], colours.body[2], t), strength)};
    }
    stroke(side.draw, leaf);

    std::array<Dab, 41> roll, rim;
    for (std::size_t i = 0; i < roll.size(); ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(roll.size() - 1);
        const float turn = kPi * (0.5f - 1.72f * t);  // from the foot over the back to the tip inside
        const float radius = size * (0.56f - 0.36f * std::pow(t, 0.9f));
        const float half = size * (0.05f + 0.13f * std::sin(kPi * std::pow(t, 0.72f))) * (1.0f - t * t * t * t);
        const auto place = [&](float away) {
            return side.at(x + away * std::cos(turn) * 1.18f, y - size * 0.56f + away * std::sin(turn));
        };
        const ImU32 colour = t < 0.5f ? between(colours.body[0], colours.body[1], t * 2.0f)
                                      : between(colours.body[1], colours.body[2], t * 2.0f - 1.0f);
        roll[i] = {.at = place(radius), .half = half * side.unit, .colour = faded(colour, strength)};
        rim[i] = {.at = place(radius + half),
                  .half = 0.5f * side.unit,
                  .colour = faded(colours.rim, strength * std::sin(kPi * std::min(t * 1.15f, 1.0f)))};
    }
    stroke(side.draw, roll);
    stroke(side.draw, rim);
}

// The font for a name in the look of the counter: the one for names in other writings if the first one has not got all
// of its letters.
ImFont* fontFor(const std::string& name, const LocalVsFonts& fonts) {
    ImFont* const font = fonts.bold != nullptr ? fonts.bold : ImGui::GetFont();
    if (fonts.names == nullptr) return font;
    const char* const end = name.data() + name.size();
    for (const char* at = name.data(); at < end;) {
        unsigned int code = 0;
        at += std::max(ImTextCharFromUtf8(&code, at, end), 1);
        if (font->FindGlyphNoFallback(static_cast<ImWchar>(code)) == nullptr) return fonts.names;
    }
    return font;
}

// The program's own letters, narrower than they are made.
class NarrowText {
public:
    // `capital`: the height of a capital letter, in pixels.
    NarrowText(ImFont* font, float capital) : font_(font) {
        const ImFontGlyph* const glyph = font->FindGlyph('H');
        const float high = glyph != nullptr ? glyph->Y1 - glyph->Y0 : 0.0f;
        size_ = high > 0.0f ? capital * font->FontSize / high : capital;
        above_ = high > 0.0f ? glyph->Y0 * size_ / font->FontSize : 0.0f;
    }

    float width(const std::string& text) const {
        return font_->CalcTextSizeA(size_, FLT_MAX, 0.0f, text.c_str()).x * kNarrow;
    }
    // `at`: the left end of the letters, and the top of a capital one.
    void draw(ImDrawList* draw, ImVec2 at, ImU32 colour, const std::string& text) const {
        const int first = draw->VtxBuffer.Size;
        draw->AddText(font_, size_, ImVec2(at.x, at.y - above_), colour, text.c_str());
        for (int i = first; i < draw->VtxBuffer.Size; ++i) {
            float& x = draw->VtxBuffer[i].pos.x;
            x = at.x + (x - at.x) * kNarrow;
        }
    }

private:
    static constexpr float kNarrow = 0.9f;
    ImFont* font_;
    float size_ = 0.0f;
    float above_ = 0.0f;  // from the top of the line to that of a capital letter
};

// Teal and navy with light letters, which goes with the TC counter.
void drawInCounterLook(const Side& side, const ArteNameLine& line, const LocalVsFonts& fonts, float strength) {
    constexpr float kCapital = kLetters * 0.683f;
    constexpr float kLineEnd = 22.0f, kThick = 3.4f;  // the line under the name goes on so far, into the wave
    const CounterColours& colours = line.by_motion ? kLit : kCalm;
    ImFont* const font = fontFor(line.name, fonts);
    const float wanted = NarrowText(font, kCapital * side.unit).width(line.name) / side.unit;
    const float smaller = std::min(1.0f, kRoom / std::max(wanted, 1.0f));
    const float capital = kCapital * smaller, end = kFrom + wanted * smaller;
    const NarrowText letters(font, capital * side.unit);

    const float top = kMiddle - kHalfBand, bottom = kMiddle + kHalfBand;
    side.band(kFrom - kBefore, end + kBehind, top, bottom, kBefore, kBehind, faded(colours.band, strength));
    side.band(kFrom - kBefore, end + kLineEnd, bottom, bottom + kThick, 26, 0, faded(colours.body[0], strength));
    side.band(kFrom - kBefore, end + kLineEnd - 2, bottom, bottom + 1.2f, 26, 30, faded(colours.light, strength));
    drawWave(side, end + kLineEnd, bottom + kThick * 0.5f, kLetters * 0.95f, colours, strength);

    const ImVec2 at = side.at(side.left ? kFrom : end, kMiddle - capital * 0.5f);
    if (line.by_motion) {
        constexpr int kCopies = 10;
        for (const float away : {1.6f, 3.2f, 5.2f}) {
            for (int i = 0; i < kCopies; ++i) {
                const float turn = 2.0f * kPi * static_cast<float>(i) / kCopies;
                letters.draw(side.draw,
                             ImVec2(at.x + std::cos(turn) * away * side.unit, at.y + std::sin(turn) * away * side.unit),
                             faded(rgba(70, 255, 208, 16), strength), line.name);
            }
        }
    }
    letters.draw(side.draw, at, faded(colours.letters, strength), line.name);
}

// The violet of the bars with the game's own letters.
void drawInBarsLook(const Side& side, const GamePage& page, const ArteNameLine& line, float strength) {
    const float to_page = side.unit / page.scale();
    const float wanted = kLetters * 1.06f * to_page;
    const float size = wanted * std::min(1.0f, kRoom * to_page / std::max(page.width(wanted, line.name), 1.0f));
    const float end = kFrom + page.width(size, line.name) / to_page;

    const float top = kMiddle - kHalfBand, bottom = kMiddle + kHalfBand;
    const auto band = [&](float from, float to, ImU32 colour) {
        side.band(kFrom - kBefore, end + kBehind, from, to, kBefore, kBehind, faded(colour, strength));
    };
    band(top, bottom, rgba(112, 54, 226, 190));
    band(bottom, bottom + 2.2f, rgba(214, 182, 255, 235));
    const TextColours colours = {faded(IM_COL32_WHITE, strength), faded(rgba(240, 230, 255), strength),
                                 faded(rgba(48, 16, 96), strength)};
    const ImVec2 at = side.at(side.left ? kFrom : end, kMiddle), origin = page.at(0, 0);
    page.text(size, (at.x - origin.x) / page.scale(), (at.y - origin.y) / page.scale() - size * 0.5f, colours,
              line.name);
}

}  // namespace

void drawArteNames(ImDrawList* draw, ImVec2 display, const std::array<ArteNameLine, 2>& lines,
                   const LocalVsFonts& fonts) {
    ImGuiViewport window;
    window.Size = display;
    const GamePage page(draw, window, fonts, 0.0);
    for (std::size_t player = 0; player < lines.size(); ++player) {
        const ArteNameLine& line = lines[player];
        const float strength = std::clamp(line.strength, 0.0f, 1.0f);
        if (strength <= 0.0f || line.name.empty()) continue;
        const Side side{.draw = draw, .unit = display.y / 1080.0f, .width = display.x, .left = player == 0};
        if (line.look == ArteNameLine::Look::Counter) {
            drawInCounterLook(side, line, fonts, strength);
        } else {
            drawInBarsLook(side, page, line, strength);
        }
    }
}

}  // namespace tox2
