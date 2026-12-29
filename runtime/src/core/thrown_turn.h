#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <numbers>
#include <optional>

#include "core/duel_camera.h"

// The last hit of Blaze, Yuri's burst of fire, throws the opponent high up. The game shows its motion 17 for that, and
// every fighter has their own: Jude, Rowen, Leia, Ludger and Yuri turn once around themselves in it and lie almost flat
// in the air, the others only lean back. In Blaze the others turn and lie as Jude does (RaeveinFG, 2026-12-28).
//
// Only the picture turns: the model has the turn while a frame works its picture out, and loses it before the bodies
// push each other and hits are looked for. Where the body can be hit, how it is pushed away, its facing and the side on
// which it gets up are the same as without it.

namespace tox2 {

// The motions of a fighter who is thrown up: on the way up, and then the fall.
inline constexpr std::uint32_t kThrownMotion = 17u;
inline constexpr std::uint32_t kFallMotion = 18u;

// How the body of a fighter who does not turn by themselves lies in the first of them, measured from its first and its
// last frame: how far it leans from upright, in degrees, how high above the model's place its middle is, and how far
// before or behind it. The motion goes from one to the other almost evenly.
struct ThrownPose {
    float first_lean = 0.0f, last_lean = 0.0f;
    float height = 0.0f;
    float first_depth = 0.0f, last_depth = 0.0f;
    float frames = 20.0f;
};

// By the game's number for the fighter. None for those whose own motion turns.
constexpr std::optional<ThrownPose> thrownPose(std::uint32_t character) {
    constexpr std::uint32_t kMilla = 2u, kAlvin = 3u, kElize = 4u, kGaius = 7u, kMuzet = 8u;
    switch (character) {
        case kMilla: return ThrownPose{41.0f, 70.0f, 104.0f, 25.0f, 35.0f};
        case kAlvin: return ThrownPose{34.0f, 67.0f, 102.0f, -5.0f, 2.0f};
        case kElize: return ThrownPose{41.0f, 83.0f, 81.0f, 19.0f, 26.0f};
        case kGaius: return ThrownPose{44.0f, 72.0f, 109.0f, 13.0f, 10.0f};
        case kMuzet: return ThrownPose{39.0f, 57.0f, 136.0f, -16.0f, -11.0f, 16.0f};
        default: return std::nullopt;
    }
}
// The guest who is not Yuri. For the game a guest is Ludger, whose number says nothing about them.
inline constexpr ThrownPose kGuestThrownPose{8.0f, 96.0f, 94.0f, -19.0f, 21.0f};

// How far Jude leans and has turned in his motion for it, every four frames of the motion, in degrees. His turn is made
// a whole one, which ends in the pose that the fighter's next motion starts from.
inline constexpr std::array<float, 6> kJudesLean{58.0f, 59.0f, 58.0f, 71.0f, 86.0f, 92.0f};
inline constexpr std::array<float, 6> kJudesTurn{69.0f, 122.0f, 248.0f, 314.0f, 331.0f, 360.0f};

// The game goes over into the motion for so many frames, and then plays it so much slower than its sixty frames a
// second.
inline constexpr std::uint32_t kThrownBlend = 7u;
inline constexpr float kThrownPace = 0.531f;
// The fall begins about here. From then on the fighter goes back to how they lie by themselves, until the end.
inline constexpr std::uint32_t kThrownFalls = 42u;
inline constexpr std::uint32_t kThrownEnds = 60u;

// What the picture adds in a frame of being thrown, and how the body lies by itself, in degrees.
struct ThrownLook {
    float own_lean = 0.0f;
    float lean = 0.0f;  // on top of its own
    float turn = 0.0f;
    float depth = 0.0f;
};
constexpr ThrownLook thrownLook(const ThrownPose& pose, std::uint32_t frame) {
    constexpr float kStep = 4.0f;
    if (frame >= kThrownEnds) return {.own_lean = pose.last_lean, .lean = 0.0f, .turn = 0.0f, .depth = pose.last_depth};
    const float time = frame <= kThrownBlend ? 0.0f : static_cast<float>(frame - kThrownBlend) * kThrownPace;
    const auto judes = [&](const std::array<float, 6>& curve) {
        const auto at = std::min<std::size_t>(static_cast<std::size_t>(time / kStep), curve.size() - 1u);
        const std::size_t next = std::min<std::size_t>(at + 1u, curve.size() - 1u);
        const float between = std::min(time / kStep - static_cast<float>(at), 1.0f);
        return curve[at] + (curve[next] - curve[at]) * between;
    };
    const float part = std::min(time / pose.frames, 1.0f);
    const float comes = std::min(static_cast<float>(frame) / static_cast<float>(kThrownBlend), 1.0f);
    const float falls = frame <= kThrownFalls ? 0.0f : static_cast<float>(frame - kThrownFalls);
    const float stays = 1.0f - falls / static_cast<float>(kThrownEnds - kThrownFalls);
    const float own = pose.first_lean + (pose.last_lean - pose.first_lean) * part;
    return {.own_lean = own * comes,
            .lean = (judes(kJudesLean) - own) * comes * stays,
            .turn = judes(kJudesTurn) * comes,
            .depth = pose.first_depth + (pose.last_depth - pose.first_depth) * part};
}

// By rows, as the game has them: a point is multiplied from the left.
using GuestMatrix = std::array<float, 16>;

// A turn about an axis of length 1 through the middle of the arena.
constexpr GuestMatrix turnAbout(const std::array<float, 3>& axis, float sine, float cosine) {
    GuestMatrix matrix{};
    for (std::uint32_t row = 0; row < 3u; ++row) {
        const std::uint32_t next = (row + 1u) % 3u, last = (row + 2u) % 3u;
        for (std::uint32_t i = 0; i < 3u; ++i) matrix[row * 4u + i] = (1.0f - cosine) * axis[row] * axis[i];
        matrix[row * 4u + row] += cosine;
        matrix[row * 4u + next] += sine * axis[last];
        matrix[row * 4u + last] -= sine * axis[next];
    }
    matrix[15] = 1.0f;
    return matrix;
}

// The matrix that leans the model, which stands at `place` and faces `facing`, and turns it around the long axis of its
// body. The game multiplies the matrix of the place and the facing by it, so it is one of the arena and not of the
// model. `size`: that of the model. Two PCs get the same digits, see sineOf().
constexpr GuestMatrix thrownMatrix(const ThrownPose& pose, std::uint32_t frame, const std::array<float, 3>& place,
                                   float facing, float size) {
    constexpr float kDegree = std::numbers::pi_v<float> / 180.0f;
    const ThrownLook look = thrownLook(pose, frame);
    const float across = sineOf(facing), along = cosineOf(facing);
    const float further = look.lean * kDegree;
    const float lean = look.own_lean * kDegree + further;
    const float turn = (look.turn > 180.0f ? look.turn - 360.0f : look.turn) * kDegree;
    // Forwards along the facing first, around the axis across the body, and then the turn.
    const GuestMatrix leaned = turnAbout({along, 0.0f, -across}, sineOf(further), cosineOf(further));
    const GuestMatrix turned =
            turnAbout({across * sineOf(lean), cosineOf(lean), along * sineOf(lean)}, sineOf(turn), cosineOf(turn));
    GuestMatrix matrix{};
    for (std::uint32_t row = 0; row < 3u; ++row) {
        for (std::uint32_t i = 0; i < 3u; ++i) {
            for (std::uint32_t k = 0; k < 3u; ++k) matrix[row * 4u + i] += leaned[row * 4u + k] * turned[k * 4u + i];
        }
    }
    // The middle of the body stays where it is.
    const std::array<float, 3> middle{place[0] + across * look.depth * size, place[1] + pose.height * size,
                                      place[2] + along * look.depth * size};
    for (std::uint32_t i = 0; i < 3u; ++i) {
        matrix[12u + i] = middle[i];
        for (std::uint32_t row = 0; row < 3u; ++row) matrix[12u + i] -= middle[row] * matrix[row * 4u + i];
    }
    matrix[15] = 1.0f;
    return matrix;
}

}  // namespace tox2
