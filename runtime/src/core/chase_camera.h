#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <optional>

#include "core/chase_link.h"
#include "core/duel_camera.h"

namespace tox2 {

// The camera of a chase: a hard cut to a low view close by when the link starts, and one to a view from above for the
// Finisher, while the place gets dark.
//
// It is only for the eyes. The duel's own camera moves on as if there were no cut, and the fight goes by that one: the
// sticks, the D-pad, and on which side the opponent is. So no direction turns over during a cut, and two PCs agree on
// the fight whatever they show. Nothing in here belongs to the state of the fight.
//
// Lengths are those of the game the moves come from times 1.13, by which the duel's camera is further away in this game
// as well. The close view there has a wider lens (60 degrees, from the size of the fighters in its pictures); here the
// lens stays the duel's, and the distances are longer by as much.

// Whether the view also cuts at every attack that throws the opponent inside a link. RaeveinFG missed it there
// (2026-12-26).
inline constexpr bool kCutsInLink = true;

// Frames after the start of the Finisher: the view from above ends 8 after its hit, and the place gets light again when
// the clip is over.
inline constexpr std::uint32_t kFinisherShotEnds = 51u;
inline constexpr std::uint32_t kFinisherLightens = 79u;

// What the links of the duel ask of the picture in this frame.
struct ChaseShot {
    enum class Kind : std::uint8_t { None, Start, Throw, Finisher };
    Kind kind = Kind::None;
    std::size_t player = 0;   // whose link it is
    std::uint32_t frame = 0;  // of this shot, from 1 on
    float throws = 0.0f;      // how far up the hit throws the opponent; below 0: steeply down
    bool dark = false;        // the place is dark, which lasts longer than the view from above
    bool operator==(const ChaseShot&) const = default;
};

// What the link of one player asks for. `flight`: how it moves the opponent. `finisher`: the frame of the Finisher the
// player is in, if they are.
inline ChaseShot chaseShotOf(std::size_t player, const ChaseLink& chase, const ChaseFlight& flight,
                             std::optional<std::uint32_t> finisher, bool cuts_in_link = kCutsInLink) {
    // Whoever is thrown away out of the air comes down as well, but in a long arc.
    ChaseShot shot{.player = player, .throws = flight.by.up - (flight.by.drops ? 0.0f : flight.by.down)};
    if (const std::uint32_t stood = chase.stood(); stood > 0u) {
        shot.kind = ChaseShot::Kind::Start;
        shot.frame = stood;
    } else if (finisher) {
        // In its first frame the fighter is put in front of the opponent. The spikes hold them from then on.
        if (*finisher < kFinisherArrives || (*finisher == kFinisherArrives && !chase.pinned())) return shot;
        shot.dark = *finisher < kFinisherLightens;
        if (*finisher >= kFinisherShotEnds) return shot;
        shot.kind = ChaseShot::Kind::Finisher;
        shot.frame = *finisher;
    } else if (const std::uint32_t again = cuts_in_link ? chase.stoodAgain() : 0u; again > 0u) {
        shot.kind = ChaseShot::Kind::Throw;
        shot.frame = again;
    }
    return shot;
}

class ChaseCamera {
public:
    // Once per battle frame, after the duel's camera has moved to `normal`. `line` is the direction from the first
    // fighter to the second, atan2(x, z), `pictures` the time since the last call in 60ths of a second. Gives the view
    // to show, or nothing when that is `normal`.
    std::optional<CameraView> frame(const ChaseShot& shot, const std::array<CameraFighter, 2>& fighters, float line,
                                    const CameraView& normal, float pictures) {
        constexpr float kFramesToDark = 12.0f;
        constexpr float kFramesToLight = 13.0f;
        // However slowly the attack goes on, the duel's camera is on its way back after so many frames.
        constexpr int kLongest = 120;
        dark_ = shot.dark ? std::min(dark_ + pictures / kFramesToDark, 1.0f)
                          : std::max(dark_ - pictures / kFramesToLight, 0.0f);
        const bool cuts = shot.kind != ChaseShot::Kind::None && (shot.kind != kind_ || shot.frame < frame_);
        kind_ = shot.kind;
        frame_ = std::max(shot.frame, 1u);
        if (cuts) {
            shown_for_ = 0;
            cut(shot, fighters, line, normal);
        }
        if (kind_ != ChaseShot::Kind::None && shown_for_ < kLongest) {
            ++shown_for_;
            const CameraView view = shownView();
            away_ = {.at = {view.at[0] - normal.at[0], view.at[1] - normal.at[1], view.at[2] - normal.at[2]},
                     .yaw = wrapTurn(view.yaw - normal.yaw),
                     .pitch = view.pitch - normal.pitch,
                     .distance = view.distance - normal.distance};
            is_away_ = true;
            // A new one goes to its first goal at once; from then on it moves.
            way_back_ = DuelCamera{};
            way_back_.move({}, {}, 1.0f);
            return view;
        }
        if (!is_away_) return std::nullopt;
        // Back without a cut, at the speeds of the duel's camera: what the view is away from it goes to nothing.
        away_ = way_back_.move(away_, {}, pictures);
        // Whoever is thrown up rises faster than that, and so does the winner after the Finisher.
        const bool turns = away_.yaw != 0.0f || away_.pitch != 0.0f || away_.distance != 0.0f;
        if (turns) away_.at[1] += higherForHeads(awayFrom(normal), fighters);
        is_away_ = turns || away_.at != std::array<float, 3>{};
        if (!is_away_) return std::nullopt;
        return awayFrom(normal);
    }

    // The duel's camera and the light are back at once: the two are at their starts, or something else is shown.
    void stop() { *this = ChaseCamera{}; }

    // How bright the place is, 1 as always. The fighters keep their light.
    [[nodiscard]] float light() const {
        constexpr float kDarkest = 0.35f;
        return 1.0f - dark_ * (1.0f - kDarkest);
    }

private:
    static constexpr float kDegree = std::numbers::pi_v<float> / 180.0f;
    // The feet stay above the displays and the heads below the HP bars: so far from the middle of the picture, as a
    // tangent.
    static constexpr float kInside = 0.31f;
    // The close view: it rushes in within its first frames and stays at the last distance.
    static constexpr std::array<float, 4> kRush{1100.0f, 790.0f, 550.0f, 470.0f};

    // From how far below it looks (above: less than 0). The sine and the cosine are written out, because a math library
    // may give two PCs different ones, and the view goes into the game's memory.
    struct Tilt {
        float pitch;
        float sine;
        float cosine;
    };

    // The same for any angle within half a turn of 0, good to 0.00001.
    static constexpr float sineOf(float angle) {
        constexpr float kHalf = std::numbers::pi_v<float>;
        const float x = angle > kHalf / 2.0f ? kHalf - angle : angle < -kHalf / 2.0f ? -kHalf - angle : angle;
        const float s = x * x;
        return x * (0.99999660f + s * (-0.16664824f + s * (0.00830629f - s * 0.00018363f)));
    }
    static constexpr float cosineOf(float angle) {
        return sineOf(std::numbers::pi_v<float> / 2.0f - (angle < 0.0f ? -angle : angle));
    }

    // The height to look at for a point at the height `y`, so much `nearer` than the middle, to be `up` in the picture.
    static float heightFor(const Tilt& tilt, float distance, float y, float nearer, float up) {
        return y - (up * distance - nearer * (up * tilt.cosine + tilt.sine)) / (tilt.cosine - up * tilt.sine);
    }

    // By how much higher `view` has to look for both heads to stay below the HP bars, as far as all feet stay above the
    // displays.
    static float higherForHeads(const CameraView& view, const std::array<CameraFighter, 2>& fighters) {
        // Lower than the bars begin, because motions lift a head above the height of a fighter.
        constexpr float kBelowBars = 0.25f;
        const Tilt tilt{view.pitch, sineOf(view.pitch), cosineOf(view.pitch)};
        const std::array<float, 2> to_camera{sineOf(view.yaw), cosineOf(view.yaw)};
        float for_feet = std::numeric_limits<float>::max();
        float for_heads = std::numeric_limits<float>::lowest();
        for (const CameraFighter& fighter : fighters) {
            const float nearer =
                    (fighter.at[0] - view.at[0]) * to_camera[0] + (fighter.at[2] - view.at[2]) * to_camera[1];
            for_feet = std::min(for_feet, heightFor(tilt, view.distance, fighter.at[1], nearer, -kInside));
            for_heads = std::max(for_heads,
                                 heightFor(tilt, view.distance, fighter.at[1] + fighter.height, nearer, kBelowBars));
        }
        return std::max(std::min(for_feet, for_heads) - view.at[1], 0.0f);
    }

    [[nodiscard]] CameraView awayFrom(const CameraView& normal) const {
        return {.at = {normal.at[0] + away_.at[0], normal.at[1] + away_.at[1], normal.at[2] + away_.at[2]},
                .yaw = wrapTurn(normal.yaw + away_.yaw),
                .pitch = normal.pitch + away_.pitch,
                .distance = normal.distance + away_.distance};
    }

    void cut(const ChaseShot& shot, const std::array<CameraFighter, 2>& fighters, float line,
             const CameraView& normal) {
        constexpr float kSameSpot = 40.0f;  // closer than this the line between the two means nothing
        const auto& [a, b] = fighters;
        const float dx = b.at[0] - a.at[0];
        const float dz = b.at[2] - a.at[2];
        const float gap = std::sqrt(dx * dx + dz * dz);
        view_ = {.at = {(a.at[0] + b.at[0]) / 2.0f, 0.0f, (a.at[2] + b.at[2]) / 2.0f}, .yaw = normal.yaw};

        // Beside the two, on the side where the duel's camera is, so that they keep their sides in the picture.
        // `beside` and `attacker` lead from the middle to there and to whoever hits, in x and z; `turn` is the sign of
        // a turn from the first to the second.
        std::array<float, 2> beside{};
        std::array<float, 2> attacker{};
        float turn = 0.0f;
        if (gap >= kSameSpot) {
            constexpr float kQuarter = std::numbers::pi_v<float> / 2.0f;
            const float left = wrapTurn(line + kQuarter);
            const float right = wrapTurn(line - kQuarter);
            const bool on_left = std::abs(wrapTurn(left - normal.yaw)) <= std::abs(wrapTurn(right - normal.yaw));
            const float side = on_left ? 1.0f : -1.0f;
            const float way = shot.player == 0u ? -1.0f : 1.0f;
            beside = {side * dz / gap, -side * dx / gap};
            attacker = {way * dx / gap, way * dz / gap};
            turn = -way * side;
            view_.yaw = on_left ? left : right;
        }
        if (shot.kind == ChaseShot::Kind::Finisher) {
            lookFromAbove(fighters[1u - shot.player], attacker, turn);
        } else {
            lookFromCloseBy(shot, fighters, beside, attacker, turn);
        }
    }

    // Towards the opponent, who is in front of the attacker then. In its first frame the game still tells where the
    // attacker was before they were put in front of the opponent, so the middle between the two comes from that rule
    // and not from their place. The direction is the same.
    void lookFromAbove(const CameraFighter& opponent, const std::array<float, 2>& attacker, float turn) {
        constexpr float kRound = 25.0f * kDegree;
        constexpr float kLookUp = 113.0f;  // above their feet
        view_.at = {opponent.at[0] + attacker[0] * kFinisherAhead / 2.0f, opponent.at[1] + kLookUp,
                    opponent.at[2] + attacker[1] * kFinisherAhead / 2.0f};
        view_.yaw = wrapTurn(view_.yaw - turn * kRound);
        view_.pitch = -40.0f * kDegree;
        view_.distance = 565.0f;
    }

    // Towards whoever hits: they stand large in front, half turned away, and the opponent behind them.
    void lookFromCloseBy(const ChaseShot& shot, const std::array<CameraFighter, 2>& fighters,
                         const std::array<float, 2>& beside, const std::array<float, 2>& attacker, float turn) {
        constexpr float kRound = 60.0f * kDegree;
        constexpr float kRoundSine = 0.8660f;
        constexpr float kRoundCosine = 0.5f;
        constexpr Tilt kThrownUp{10.0f * kDegree, 0.1736f, 0.9848f};
        constexpr Tilt kThrownAway{5.0f * kDegree, 0.0872f, 0.9962f};
        constexpr Tilt kThrownDown{-20.0f * kDegree, -0.3420f, 0.9397f};
        constexpr float kInTheAir = 20.0f;
        // Whoever strikes down out of the air stretches far above their height, and both are at the top of the picture.
        constexpr float kWellBelowBars = 0.2f;
        const std::size_t opponent = 1u - shot.player;
        const bool down = shot.throws < 0.0f && fighters[opponent].at[1] > kInTheAir;
        const Tilt& tilt = shot.throws > 0.0f ? kThrownUp : down ? kThrownDown : kThrownAway;

        const std::array<float, 2> to_camera{kRoundCosine * beside[0] + kRoundSine * attacker[0],
                                             kRoundCosine * beside[1] + kRoundSine * attacker[1]};
        right_ = {-to_camera[1], to_camera[0]};
        view_.yaw = wrapTurn(view_.yaw + turn * kRound);
        view_.pitch = tilt.pitch;
        view_.distance = kRush.back();
        const auto lookAt = [&](float y, float nearer, float up) {
            return heightFor(tilt, view_.distance, y, nearer, up);
        };
        float for_feet = std::numeric_limits<float>::max();
        float for_heads = std::numeric_limits<float>::lowest();
        float for_ground = 0.0f;
        for (std::size_t i = 0; i < 2u; ++i) {
            const CameraFighter& fighter = fighters[i];
            const float nearer =
                    (fighter.at[0] - view_.at[0]) * to_camera[0] + (fighter.at[2] - view_.at[2]) * to_camera[1];
            for_feet = std::min(for_feet, lookAt(fighter.at[1], nearer, -kInside));
            for_heads = std::max(for_heads, lookAt(fighter.at[1] + fighter.height, nearer, kWellBelowBars));
            if (i == opponent) for_ground = lookAt(0.0f, nearer, -kInside);
        }
        // Whoever is thrown down needs the ground in the picture, as far as both heads leave room for it.
        view_.at[1] = down ? std::min(for_feet, std::max(for_heads, for_ground)) : for_feet;
        higher_ = std::max(tilt.sine, 0.0f);
    }

    // The view of the cut in this frame. The one from above stands perfectly still.
    [[nodiscard]] CameraView shownView() const {
        // A very light shake: a new offset every second frame, to the side and up, as parts of its strength.
        constexpr float kShake = 5.6f;
        constexpr std::array<std::array<float, 2>, 16> kOffsets{{{0.7f, -0.4f},
                                                                 {-0.9f, 0.6f},
                                                                 {0.3f, 0.9f},
                                                                 {-0.5f, -0.8f},
                                                                 {1.0f, 0.2f},
                                                                 {-0.2f, -0.6f},
                                                                 {0.6f, 0.7f},
                                                                 {-1.0f, -0.1f},
                                                                 {0.4f, -0.9f},
                                                                 {-0.6f, 0.4f},
                                                                 {0.9f, -0.7f},
                                                                 {-0.3f, 1.0f},
                                                                 {0.1f, -0.3f},
                                                                 {-0.8f, 0.8f},
                                                                 {0.5f, 0.1f},
                                                                 {-0.4f, -1.0f}}};
        CameraView view = view_;
        if (kind_ == ChaseShot::Kind::Finisher) return view;
        view.distance = kRush[std::min<std::size_t>(frame_ - 1u, kRush.size() - 1u)];
        view.at[1] += (view.distance - view_.distance) * higher_;
        const auto& [side, up] = kOffsets[frame_ / 2u % kOffsets.size()];
        view.at[0] += right_[0] * side * kShake;
        view.at[1] += up * kShake;
        view.at[2] += right_[1] * side * kShake;
        return view;
    }

    ChaseShot::Kind kind_ = ChaseShot::Kind::None;
    std::uint32_t frame_ = 1;  // of the shot
    int shown_for_ = 0;        // battle frames of it
    CameraView view_;          // the cut, at its last distance
    // By how much higher it looks for each unit that it is further away than that. A camera that looks up from far away
    // would be under the ground otherwise.
    float higher_ = 0.0f;
    std::array<float, 2> right_{};  // the picture's right in it, in x and z
    bool is_away_ = false;          // the view shown is not the duel's
    CameraView away_;               // by how much
    DuelCamera way_back_;
    float dark_ = 0.0f;  // 1 at the darkest
};

// What the links of the duel that is on ask for (core/versus_combo.cpp).
ChaseShot chaseShot(const std::uint8_t* base);

}  // namespace tox2
