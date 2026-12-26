#pragma once

#include <array>
#include <optional>

#include "core/chase_look.h"
#include "imgui.h"

namespace tox2 {

// Where the pictures of the mark are in a texture. They lie in a square of two by two: the outer ring, the inner ring,
// the three points, the bubble.
struct MarkPictures {
    ImTextureID texture{};
    ImVec2 from;  // texture coordinates of the square
    ImVec2 to;
};

// Draws the marks and the hoops of `view` over the game's picture, which fills the area from `from` to `to`. Without
// `pictures` the mark is drawn with plain lines.
void drawChaseLinks(ImDrawList* draw, const ChaseView& view, ImVec2 from, ImVec2 to,
                    const std::optional<MarkPictures>& pictures);

}  // namespace tox2
