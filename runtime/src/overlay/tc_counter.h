#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>

#include "core/png_image.h"
#include "core/tc_counter.h"
#include "imgui.h"

namespace tox2 {

// The display of a TcGauge (core/tc_counter.h), in the place of the AC gear: a number on a green swirl, and rings of
// light around it when something comes back. Look and times were measured in the game the gauge comes from
// (2026-12-25). Lengths are in points: the swirl is 60 of them wide.
inline constexpr float kTcSwirlWidth = 60.0f;

// The counter against the AC gear in whose place it is: RaeveinFG wanted it a bit smaller and higher up (2026-12-25).
// Any higher and it touches the portrait's frame, the sign next to it the line under the name.
inline constexpr float kTcSize = 0.8f;
inline constexpr float kTcUp = 22.0f;  // in a picture 1080 high

// The pictures are one sheet of 64 by 204 points: the ring, the swirl under it, then the digits 0 to 9 in rows of
// three, and next to the last one the mark of a chase in small (tools/hud/tc_counter_art.py puts it together).
struct TcPiece {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
};
inline constexpr float kTcSheetWidth = 64.0f, kTcSheetHeight = 204.0f;
inline constexpr TcPiece kTcRing{0.0f, 0.0f, 64.0f, 64.0f};
inline constexpr TcPiece kTcSwirl{2.0f, 65.0f, kTcSwirlWidth, 38.0f};
constexpr TcPiece tcDigit(std::uint32_t digit) {
    return {1.0f + static_cast<float>(digit % 3u) * 21.0f, 104.0f + static_cast<float>(digit / 3u) * 25.0f, 20.0f,
            24.0f};
}

inline constexpr TcPiece kTcSign{32.0f, 179.0f, 24.0f, 24.0f};

// Where the sheet is in a texture.
struct TcPictures {
    ImTextureID texture{};
    ImVec2 from;  // texture coordinates
    ImVec2 to;
};

// The sheet for a guest fighter: kTcCounterPictures in their `folder`, else the drawing in the program.
std::optional<RgbaImage> readTcPictures(const std::filesystem::path& folder);

// The rings in one frame: half the width of each ring's picture, one of 0 is not there.
struct TcRings {
    std::array<float, 2> half{};
    float strength = 0.0f;
    std::array<float, 3> colour{};
};
constexpr TcRings tcRings(TcShown::Ring ring, std::uint32_t age) {
    // Every second frame from the second one on. With the last TC one ring closes in and one shoots out; for a basic
    // attack one closes in all the way.
    constexpr std::size_t kSteps = 8;
    constexpr std::array<float, kSteps> kClosesIn{44, 38, 33, 31, 30, 29, 27, 26};
    constexpr std::array<float, kSteps> kShootsOut{26, 40, 54, 57, 61, 64, 68, 71};
    constexpr std::array<float, kSteps> kCloses{44, 38, 33, 27, 22, 16, 11, 5};
    constexpr std::array<float, kSteps> kStrength{0.33f, 0.67f, 1.0f, 0.83f, 0.67f, 0.5f, 0.33f, 0.16f};
    constexpr std::array<std::array<float, 3>, kSteps> kColours{{{0, 255, 155},
                                                                 {0, 255, 155},
                                                                 {0, 255, 155},
                                                                 {0, 212, 171},
                                                                 {0, 170, 188},
                                                                 {0, 127, 205},
                                                                 {0, 85, 221},
                                                                 {0, 42, 238}}};
    if (ring == TcShown::Ring::None || age == 0u || age >= TcGauge::kRingFrames) return {};
    // The frames in between lie half way. Before the first step and after the last one it only gets stronger or weaker.
    const std::size_t before = std::max(age, 2u) / 2u - 1u;
    const std::size_t after = std::min<std::size_t>((age + 1u) / 2u - 1u, kSteps - 1u);
    const auto between = [&](const std::array<float, kSteps>& of) { return (of[before] + of[after]) * 0.5f; };
    TcRings rings;
    if (ring == TcShown::Ring::AllBack) {
        rings.half = {between(kClosesIn), between(kShootsOut)};
    } else {
        rings.half = {between(kCloses), 0.0f};
    }
    const bool at_an_end = age == 1u || age == TcGauge::kRingFrames - 1u;
    rings.strength = at_an_end ? between(kStrength) * 0.5f : between(kStrength);
    for (std::size_t i = 0; i < rings.colour.size(); ++i)
        rings.colour[i] = (kColours[before][i] + kColours[after][i]) * 0.5f / 255.0f;
    return rings;
}

// Draws the counter so that the middle of the swirl is at `middle` and the swirl is `across` wide on the screen, both
// as the AC gear has them. `mirrored`: for player 2; the number itself is never mirrored. Without `pictures` it is a
// plain number in a circle.
void drawTcCounter(ImDrawList* draw, const TcShown& shown, ImVec2 middle, float across, bool mirrored,
                   const std::optional<TcPictures>& pictures);

// Draws the sign next to that counter, with the same `middle`, `across` and `mirrored`, which says whether the blue
// mark can come. Lit and turning slowly: it can. Dark, and lit again from the top on like the hand of a clock goes: the
// wait for it runs. Lit and still: the mark or the link is on. `seconds`: any clock that goes on, for the turning.
void drawChaseSign(ImDrawList* draw, const ChaseSign& sign, ImVec2 middle, float across, bool mirrored,
                   const std::optional<TcPictures>& pictures, float seconds);

}  // namespace tox2
