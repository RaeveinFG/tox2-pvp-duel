#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "imgui.h"
#include "overlay/local_vs_screen.h"

namespace tox2 {

// The name of the arte a player uses now, next to their life bar (RaeveinFG, 2026-12-27). One line for each player: the
// next arte takes its place.
struct ArteNameLine {
    enum class Look : std::uint8_t {
        Bars,     // violet, as the bars and the AC gear
        Counter,  // in the colours of the TC counter, for a fighter who has that in the place of the gear
    };
    std::string name;
    float strength = 1.0f;   // below 1 while it comes and goes
    bool by_motion = false;  // done with its real motion and not with a shortcut: the name glows
    Look look = Look::Bars;
};

// Both players' lines, over a window of the size `display`. They stand where drawVersusTopBar() leaves room, in the
// same measure, and player 2's is the mirror image; the letters are not mirrored.
void drawArteNames(ImDrawList* draw, ImVec2 display, const std::array<ArteNameLine, 2>& lines,
                   const LocalVsFonts& fonts);

}  // namespace tox2
