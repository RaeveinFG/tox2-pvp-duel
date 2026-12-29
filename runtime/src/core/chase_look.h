#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <optional>

#include "core/burst_arte.h"
#include "core/chase_link.h"
#include "core/duel_camera.h"

namespace tox2 {

// How the pictures of a chase look in each frame: the blue mark on the opponent, and the two hoops around them whose
// colour shows how much of the link is left. Sizes and times were measured in the game the moves come from
// (2026-12-25), in the game's units and in battle frames. Only for the eyes: the fight never reads any of it, so it may
// use a math library that differs between two PCs.

inline constexpr float kMarkUp = 90.0f;      // the middle of the mark and of the hoops above the feet
inline constexpr float kMarkWidth = 103.7f;  // one picture of the mark, from edge to edge; its rim is 65 across
inline constexpr float kHoopAcross = 166.0f;

// One of the pictures that lie on top of each other.
struct MarkLayer {
    float size = 1.0f;
    float turn = 0.0f;  // clockwise, in radians
    float strength = 1.0f;
    float out = 0.0f;  // the three points only: so far from their place, away from the middle
};

struct MarkLook {
    MarkLayer ring_a;
    MarkLayer ring_b;
    MarkLayer points;
    float bubble_across = 0.0f;
    float bubble_strength = 0.0f;
};

namespace chase_look {

// The value at `at` in a row of values that are 1 apart.
template <std::size_t N>
constexpr float along(const std::array<float, N>& row, float at) {
    const float inside = std::clamp(at, 0.0f, static_cast<float>(N - 1u));
    const auto from = std::min(static_cast<std::size_t>(inside), N - 2u);
    return std::lerp(row[from], row[from + 1u], inside - static_cast<float>(from));
}

constexpr float radians(float degrees) { return degrees * std::numbers::pi_v<float> / 180.0f; }

}  // namespace chase_look

inline MarkLook markLook(const ChaseLink::Mark& mark) {
    using chase_look::along;
    using chase_look::radians;
    constexpr float kStep = 2.0f;  // frames for one picture of the original
    constexpr float kSteps = 6.0f;
    const auto age = static_cast<float>(mark.age);
    const float came = std::min(age / kStep, kSteps);
    const float missing = kSteps - came;
    const float gone = std::min(static_cast<float>(mark.breaking) / kStep, kSteps);
    const float strength = came / kSteps * (1.0f - gone / kSteps);
    MarkLook look;
    look.ring_a = {.size = 1.0f - 0.083f * missing + 0.043f * gone,
                   .turn = radians(-0.9f * age + 15.0f * missing - 30.0f * gone),
                   .strength = strength};
    look.ring_b = {.size = 1.0f + 0.087f * missing - 0.04f * gone,
                   .turn = radians(1.2f * age - 15.0f * missing + 30.0f * gone),
                   .strength = strength};
    constexpr std::array kPointsCome{32.0f, 24.3f, 16.2f, 8.1f, 5.7f, 2.8f, 0.0f};
    constexpr std::array kPointsGo{0.0f, 8.1f, 16.2f, 24.3f, 26.7f, 29.0f, 31.0f};
    constexpr std::array kPointsFade{1.0f, 1.0f, 1.0f, 1.0f, 0.67f, 0.33f, 0.0f};
    look.points = {.strength = std::min(came / 3.0f, 1.0f) * along(kPointsFade, gone),
                   .out = along(kPointsCome, came) + along(kPointsGo, gone)};
    constexpr std::array kBubbleAcross{118.0f, 130.0f, 134.0f, 136.0f, 138.0f, 140.0f, 142.0f, 144.0f, 145.0f};
    constexpr std::array kBubbleStrength{0.12f, 0.75f, 0.47f, 0.29f, 0.12f, 0.09f, 0.06f, 0.03f, 0.0f};
    look.bubble_across = along(kBubbleAcross, age / kStep);
    look.bubble_strength = mark.breaking > 0u ? 0.0f : along(kBubbleStrength, age / kStep);
    return look;
}

// A hoop is drawn by a ball of light that runs round it, with a line behind it that fades until it has gone all the way
// round. `hoop` is 0 for the one that stands upright and 1 for the one that lies across it. The place, seen from the
// middle, of the spot that lies `behind` the ball: 0 at the ball, 1 after a whole round.
inline std::array<float, 3> hoopSpot(int hoop, std::uint32_t age, float behind) {
    constexpr float kRound = 2.0f * std::numbers::pi_v<float>;
    constexpr float kFramesOfRound = 120.0f;
    constexpr float kFramesOfTurn = 240.0f;
    const auto time = static_cast<float>(age);
    const float ball = kRound * (time / kFramesOfRound - behind);
    const float tilt = kRound * time / kFramesOfTurn;
    const float across = std::cos(ball) * kHoopAcross * 0.5f, other = std::sin(ball) * kHoopAcross * 0.5f;
    if (hoop == 0) return {across * std::cos(tilt), other, across * std::sin(tilt)};
    return {across, other * std::sin(tilt), other * std::cos(tilt)};
}

// They come in over a second.
inline float hoopStrength(std::uint32_t age) { return std::min(static_cast<float>(age) / 60.0f, 1.0f); }

// Red, green and blue of the hoops: blue for the first half of the link, then over violet to red.
inline std::array<float, 3> hoopColour(float spent) {
    constexpr std::array<float, 3> kFirst{0.38f, 0.70f, 1.0f};
    constexpr std::array<float, 3> kLast{1.0f, 0.28f, 0.36f};
    const float share = std::clamp(spent * 2.0f - 1.0f, 0.0f, 1.0f);
    std::array<float, 3> colour{};
    for (std::size_t i = 0; i < colour.size(); ++i) colour[i] = std::lerp(kFirst[i], kLast[i], share);
    return colour;
}

// The three spikes that cross in the middle of the opponent. They lie flat in the picture, one upright and one to each
// side.
struct SpikesLook {
    float out = 0.0f;  // so far from their place, each along its own length towards its lower end
    float strength = 1.0f;
};

inline SpikesLook spikesLook(const ChaseLink::Spikes& spikes) {
    // They slide in from outside, slower towards the end.
    constexpr float kFramesOfComing = 8.0f, kWayOfComing = 110.0f;
    const float missing = 1.0f - std::min(static_cast<float>(spikes.age) / kFramesOfComing, 1.0f);
    // How far they are apart when they are let go, by frame. They are gone after the last one.
    constexpr std::array kApart{0.0f, 5.0f, 10.0f, 26.0f, 42.0f, 58.0f, 74.0f, 88.0f, 100.0f};
    constexpr std::array kFades{1.0f, 1.0f, 1.0f, 1.0f, 0.85f, 0.65f, 0.4f, 0.2f, 0.0f};
    const auto going = static_cast<float>(spikes.going);
    return {.out = kWayOfComing * missing * missing + chase_look::along(kApart, going),
            .strength = std::min(static_cast<float>(spikes.age + 1u) / 4.0f, 1.0f) * chase_look::along(kFades, going)};
}

// What a picture of the game shows of the links: the camera, and for each player their link and the feet of the
// opponent it is on.
struct ChaseView {
    CameraView camera;
    float lens = 0.0f;  // the angle from the top of the picture to its bottom, in radians
    std::array<ChaseLink, 2> links{};
    std::array<BurstSign, 2> signs{};  // the glyph that each player has on the opponent
    std::array<std::array<float, 3>, 2> opponents{};
};

// Where a point of the arena is in the picture.
struct PicturePoint {
    float x = 0.0f;  // from the middle to the right and downwards, in heights of the picture
    float y = 0.0f;
    float unit = 0.0f;   // the length of one of the game's units there, in heights of the picture
    float depth = 0.0f;  // the distance from the camera
};

inline std::optional<PicturePoint> inPicture(const ChaseView& view, const std::array<float, 3>& point) {
    constexpr float kNearest = 10.0f;
    const CameraView& camera = view.camera;
    const float x = point[0] - camera.at[0], y = point[1] - camera.at[1], z = point[2] - camera.at[2];
    const float towards = x * std::sin(camera.yaw) + z * std::cos(camera.yaw);
    const float right = z * std::sin(camera.yaw) - x * std::cos(camera.yaw);
    const float down = -camera.pitch;  // the camera looks down by this
    const float up = y * std::cos(down) - towards * std::sin(down);
    const float depth = camera.distance - (towards * std::cos(down) + y * std::sin(down));
    const float half = std::tan(view.lens * 0.5f);
    if (depth < kNearest || half <= 0.0f) return std::nullopt;
    const float unit = 0.5f / (depth * half);
    return PicturePoint{.x = right * unit, .y = -up * unit, .unit = unit, .depth = depth};
}

// Notes the view of the running duel, if one of its fighters has a chase. The camera has moved for this frame.
void noteChaseCamera(const std::uint8_t* base, const CameraView& camera, float lens);

// The battle notes the view of every frame and says when it asks for the picture of it to be shown; whoever draws over
// a picture gets the view that belongs to it, or nothing.
void noteChaseView(const ChaseView& view);
void forgetChaseView();
void chaseViewIsShown();
std::optional<ChaseView> chaseViewOf(std::uint64_t picture);

}  // namespace tox2
