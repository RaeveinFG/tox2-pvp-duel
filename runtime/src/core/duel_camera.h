#pragma once

#include <array>
#include <cstdint>
#include <numbers>

namespace tox2 {

// The camera of a duel. The game's own camera follows player 1 from behind, so player 2 plays on somebody else's camera
// and can leave the picture. This one belongs to neither: it stands beside the fight, square to the line between the
// two, with both in the picture. The rules come from RaeveinFG (2026-12-24) and from measurements of another game's
// battle camera.
//
// The sticks work relative to the picture, so the camera decides where a fighter walks. On two PCs it has to be the
// same to the last bit; nothing here goes by the clock or by a math library that may differ between them.
//
// Lengths are in the game's units (a fighter is 140 to 190 high), angles in radians.

struct CameraFighter {
    std::array<float, 3> at{};  // the feet; y is up
    float radius = 0.0f;
    float height = 0.0f;
    bool running = false;  // in free run
};

struct CameraView {
    std::array<float, 3> at{};  // the point it looks at
    float yaw = 0.0f;           // from that point the camera stands at (sin, cos) of this in x and z
    float pitch = 0.0f;         // below 0: from above
    float distance = 0.0f;
};

// Whether the second fighter is on the right in the picture. `way` leads from the first fighter to the second in x and
// z, `side` is the sine and the cosine of the camera's yaw. The picture's right is (-cos, sin): the game's x runs the
// other way than one would expect from its y and z.
constexpr bool secondOnRight(const std::array<float, 2>& way, const std::array<float, 2>& side) {
    return way[1] * side[0] - way[0] * side[1] >= 0.0f;
}

class DuelCamera {
public:
    // Where the camera wants to be. `line` is the direction from the first fighter to the second, atan2(x, z); `side`
    // the sine and the cosine of now.yaw; `pictures` the time since the last call in 60ths of a second.
    CameraView goal(const CameraView& now, const std::array<CameraFighter, 2>& fighters, float line,
                    const std::array<float, 2>& side, float pictures);

    // The way there: the place quickly, the turn calmly, and all at once after start() and leave().
    CameraView move(const CameraView& now, const CameraView& goal, float pictures);

    // The two have been put at their starts: the first fighter is on the left again, where his HP are.
    void start() { *this = DuelCamera{}; }

    // Something else is shown, such as the end of a round. After it the camera is back on the side where it was. The
    // scene of a mystic arte puts the two to places of its own; with `keeps_order` whoever was on the left of the
    // picture is there again, from whichever side that is.
    void leave(bool keeps_order = false);

private:
    // Forgets the movement under way.
    void settle();

    enum class Cut : std::uint8_t { None, Start, Return };
    Cut cut_ = Cut::Start;
    bool running_ = false;    // somebody was in free run on the last call
    bool turning_ = false;    // in free run: on the way to stand beside the fight again
    float in_line_ = 0.0f;    // how long one has stood behind the other in free run, in pictures
    float zoom_ = 0.0f;       // the part of the way that the distance goes in a picture
    float yaw_ = 0.0f;        // of the last picture
    bool first_left_ = true;  // in it the first fighter was on the left
    bool keeps_order_ = false;
    std::uint32_t turn_ = 0;  // the row of the turning speeds; it rises on the way, and falls on arrival
};

// The two players of the duel that is on have been put at their starts.
void startDuelCamera();

// The same angle within half a turn of 0.
float wrapTurn(float angle);

// For any angle within half a turn of 0, good to 0.00001. A math library may give two PCs different ones, and a view
// goes into the game's memory.
constexpr float sineOf(float angle) {
    constexpr float kHalf = std::numbers::pi_v<float>;
    const float x = angle > kHalf / 2.0f ? kHalf - angle : angle < -kHalf / 2.0f ? -kHalf - angle : angle;
    const float s = x * x;
    return x * (0.99999660f + s * (-0.16664824f + s * (0.00830629f - s * 0.00018363f)));
}
constexpr float cosineOf(float angle) {
    return sineOf(std::numbers::pi_v<float> / 2.0f - (angle < 0.0f ? -angle : angle));
}

}  // namespace tox2
