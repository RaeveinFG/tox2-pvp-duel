#pragma once

// How the finished picture of a fight looks before the texts go over it. Plain numbers, so that whoever decides on them
// needs nothing of the renderer.

#include <algorithm>
#include <array>
#include <functional>

namespace tox2 {

// The picture once more, blurred and in a color, laid over itself. Per color the brighter of the two stays, so nothing
// gets darker and what is bright spreads out.
struct PictureGlow {
    float width = 0.0f;  // of the blur, as the sigma of a Gaussian in pixels of a picture 320 wide
    std::array<float, 3> color{};
    float strength = 0.0f;  // 0 leaves the picture as it is, 1 lays all of it over
};

struct PictureLook {
    static constexpr std::size_t kGlows = 2;
    std::array<PictureGlow, kGlows> glows{};
    // The share that the last picture keeps in the new one, `size` times as large, so that it leaves trails which run
    // to the edges.
    float again = 0.0f;
    float size = 1.0f;
    // The game leaves out what an effect has below the ground. In a scene without the ground everything is drawn.
    bool below_ground = false;

    [[nodiscard]] bool glowsAtAll() const {
        return std::ranges::any_of(glows, [](const PictureGlow& glow) { return glow.strength > 0.0f; });
    }
    [[nodiscard]] bool shows() const { return again > 0.0f || glowsAtAll(); }
};

// Asked by the renderer once per picture, on its own thread.
using PictureLookSource = std::function<PictureLook()>;

}  // namespace tox2
