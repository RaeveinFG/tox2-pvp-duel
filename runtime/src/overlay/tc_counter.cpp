#include "overlay/tc_counter.h"

#include <cmath>
#include <format>
#include <fstream>
#include <iterator>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include "core/log.h"

namespace tox2 {

namespace {

#include "overlay/tc_counter_art.inc"

constexpr std::uint32_t kMaxSide = 4096;

bool isSheet(const RgbaImage& picture) {
    const auto width = static_cast<std::uint32_t>(kTcSheetWidth), height = static_cast<std::uint32_t>(kTcSheetHeight);
    return picture.width != 0u && picture.width % width == 0u && picture.width / width * height == picture.height;
}

ImU32 colour(const std::array<float, 3>& rgb, float alpha) {
    return ImGui::ColorConvertFloat4ToU32(ImVec4(rgb[0], rgb[1], rgb[2], alpha));
}

// The texture coordinates of a point of the sheet.
ImVec2 inTexture(const TcPictures& pictures, float x, float y) {
    return {pictures.from.x + (pictures.to.x - pictures.from.x) * x / kTcSheetWidth,
            pictures.from.y + (pictures.to.y - pictures.from.y) * y / kTcSheetHeight};
}

// A piece of the sheet around `middle`, `half` of its size to each side.
void drawPiece(ImDrawList* draw, const TcPictures& pictures, const TcPiece& piece, ImVec2 middle, ImVec2 half,
               bool mirrored, ImU32 tint) {
    ImVec2 from = inTexture(pictures, piece.x, piece.y),
           to = inTexture(pictures, piece.x + piece.width, piece.y + piece.height);
    if (mirrored) std::swap(from.x, to.x);
    draw->AddImage(pictures.texture, ImVec2(middle.x - half.x, middle.y - half.y),
                   ImVec2(middle.x + half.x, middle.y + half.y), from, to, tint);
}

// The part of the sign that the hand of a clock has gone over, from the top on: `part` from 0 to 1, clockwise or,
// mirrored, the other way round. `turn` turns the whole sign, in radians.
void drawSweptSign(ImDrawList* draw, const TcPictures& pictures, ImVec2 middle, float half, float part, bool mirrored,
                   float turn, ImU32 tint) {
    constexpr float kPi = std::numbers::pi_v<float>;
    const float sine = std::sin(turn), cosine = std::cos(turn);
    // A point of the sign, from -1 to 1 to each side: on the screen, and in the texture.
    const auto place = [&](const ImVec2& at) {
        return ImVec2(middle.x + (at.x * cosine - at.y * sine) * half, middle.y + (at.x * sine + at.y * cosine) * half);
    };
    const auto texture = [&](const ImVec2& at) {
        return inTexture(pictures, kTcSign.x + kTcSign.width * 0.5f * (1.0f + at.x),
                         kTcSign.y + kTcSign.height * 0.5f * (1.0f + at.y));
    };
    // Where the hand meets the edge of the square.
    const auto edge = [&](float angle) {
        const float x = std::sin(angle), y = -std::cos(angle), reach = std::max(std::fabs(x), std::fabs(y));
        return ImVec2((mirrored ? -x : x) / reach, y / reach);
    };
    // From the top over the four corners back to the top. Between two of them the edge is straight.
    constexpr std::array<float, 6> kStops{0.0f, 0.25f * kPi, 0.75f * kPi, 1.25f * kPi, 1.75f * kPi, 2.0f * kPi};
    const float end = std::clamp(part, 0.0f, 1.0f) * 2.0f * kPi;
    const ImVec2 centre(0.0f, 0.0f);
    for (std::size_t i = 0; i + 1u < kStops.size() && kStops[i] < end; ++i) {
        const ImVec2 a = edge(kStops[i]), b = edge(std::min(kStops[i + 1u], end));
        draw->AddImageQuad(pictures.texture, place(centre), place(a), place(b), place(centre), texture(centre),
                           texture(a), texture(b), texture(centre), tint);
    }
}

}  // namespace

std::optional<RgbaImage> readTcPictures(const std::filesystem::path& folder) {
    std::ifstream file(folder / kTcCounterPictures, std::ios::binary);
    if (const std::vector<std::uint8_t> png{std::istreambuf_iterator<char>(file), {}}; !png.empty()) {
        if (std::optional<RgbaImage> own = decodePngRgba8(png, kMaxSide); own && isSheet(*own)) return own;
        logWarn("VERSUS: {} is no sheet of {} by {} parts, the drawing of the program takes its place",
                kTcCounterPictures, kTcSheetWidth, kTcSheetHeight);
    }
    return decodePngRgba8(kTcCounterPng, kMaxSide);
}

void drawTcCounter(ImDrawList* draw, const TcShown& shown, ImVec2 middle, float across, bool mirrored,
                   const std::optional<TcPictures>& pictures) {
    constexpr float kDigitAside = 5.0f;  // the number lies so far towards the outer side of the screen
    constexpr std::array<float, 3> kWhite{1.0f, 1.0f, 1.0f};
    const float point = across / kTcSwirlWidth;
    const std::uint32_t digit = std::min(shown.tc, 9u);
    const TcRings rings = tcRings(shown.ring, shown.ring_age);
    if (!pictures) {
        constexpr std::array<float, 3> kGreen{0.24f, 0.78f, 0.6f};
        const std::string number = std::format("{}", digit);
        const float size = 24.0f * point;
        const ImVec2 extent = ImGui::GetFont()->CalcTextSizeA(size, 1e6f, 0.0f, number.c_str());
        draw->AddCircle(middle, 19.0f * point, colour(kGreen, 1.0f), 48, std::max(2.0f * point, 1.0f));
        draw->AddText(ImGui::GetFont(), size, ImVec2(middle.x - extent.x * 0.5f, middle.y - extent.y * 0.5f),
                      colour(kWhite, 1.0f), number.c_str());
        for (const float half : rings.half) {
            if (half > 0.0f)
                draw->AddCircle(middle, half * point, colour(rings.colour, rings.strength), 64, 3.0f * point);
        }
        return;
    }
    const auto half_of = [point](const TcPiece& piece) {
        return ImVec2(piece.width * 0.5f * point, piece.height * 0.5f * point);
    };
    drawPiece(draw, *pictures, kTcSwirl, middle, half_of(kTcSwirl), mirrored, colour(kWhite, 1.0f));
    const TcPiece number = tcDigit(digit);
    drawPiece(draw, *pictures, number, ImVec2(middle.x + (mirrored ? kDigitAside : -kDigitAside) * point, middle.y),
              half_of(number), false, colour(kWhite, 1.0f));
    for (const float half : rings.half) {
        if (half > 0.0f)
            drawPiece(draw, *pictures, kTcRing, middle, ImVec2(half * point, half * point), false,
                      colour(rings.colour, rings.strength));
    }
}

void drawChaseSign(ImDrawList* draw, const ChaseSign& sign, ImVec2 middle, float across, bool mirrored,
                   const std::optional<TcPictures>& pictures, float seconds) {
    constexpr float kAside = 41.0f;  // it lies so far from the middle of the swirl, towards the middle of the screen
    constexpr float kSocket = 0.7f, kGlow = 0.95f;  // the discs behind it, seen from the size of the picture
    constexpr float kSecondsOfTurn = 9.0f;
    constexpr std::array<float, 3> kBlack{0.02f, 0.03f, 0.09f}, kLight{0.12f, 0.45f, 1.0f};
    constexpr std::array<float, 3> kLit{1.0f, 1.0f, 1.0f}, kDark{0.3f, 0.34f, 0.46f};
    constexpr float kTurn = 2.0f * std::numbers::pi_v<float>;
    const float point = across / kTcSwirlWidth;
    const float half = kTcSign.width * 0.5f * point;
    const ImVec2 at(middle.x + (mirrored ? -kAside : kAside) * point, middle.y);
    const bool on = sign.mark || sign.link;
    const float lit = on || sign.ready ? 1.0f : std::clamp(sign.waited, 0.0f, 1.0f);
    draw->AddCircleFilled(at, half * kSocket, colour(kBlack, 0.55f), 40);
    if (on || sign.ready) {  // light around it, weaker towards the outside
        constexpr int kSteps = 6;
        for (int i = 1; i <= kSteps; ++i) {
            const float share = static_cast<float>(i) / static_cast<float>(kSteps);
            draw->AddCircleFilled(at, half * kGlow * share, colour(kLight, 0.12f), 40);
        }
    }
    if (!pictures) {
        constexpr std::array<float, 3> kBlue{0.35f, 0.75f, 1.0f};
        const float radius = half * 0.66f, thick = std::max(1.5f * point, 1.0f);
        draw->AddCircle(at, radius, colour(kDark, 1.0f), 40, thick);
        if (lit > 0.0f) {
            const float top = -0.25f * kTurn, end = top + (mirrored ? -lit : lit) * kTurn;
            draw->PathArcTo(at, radius, top, end, 40);
            draw->PathStroke(colour(kBlue, 1.0f), ImDrawFlags_None, thick);
        }
        return;
    }
    if (lit < 1.0f) drawSweptSign(draw, *pictures, at, half, 1.0f, false, 0.0f, colour(kDark, 1.0f));
    const float turn = on || !sign.ready ? 0.0f : std::fmod(seconds, kSecondsOfTurn) / kSecondsOfTurn * kTurn;
    drawSweptSign(draw, *pictures, at, half, lit, mirrored, mirrored ? -turn : turn, colour(kLit, 1.0f));
}

}  // namespace tox2
