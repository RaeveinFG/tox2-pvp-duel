#pragma once

// A guest's mystic arte that is one long scene, far away from where the two fight: when which of the two stands where,
// when it hits, and what the camera shows. Without any access to the game, so the unit tests can run it. The list is
// "mystic-scene.txt" in the guest's folder; the numbers in it are those of their own game.
//
// All frames are those of the arte's motion, 60 to a second. Places are seen from the spot where the guest stands when
// the scene begins: to the side, up and ahead, which is where the opponent is.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <istream>
#include <numbers>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "core/duel_camera.h"

namespace tox2 {

// What the camera shows at a frame. The turn counts from the way in which the guest looks, a tilt above 0 looks up.
struct SceneShot {
    float frame = 0.0f;
    std::array<float, 3> eye{};
    float turn = 0.0f, tilt = 0.0f, roll = 0.0f;  // in radians
    float lens = 0.0f;                            // from the top of the picture to its bottom, in radians
};

// Where the guest is seen from a frame on. Their model has to be there: the game draws nobody whose model is somewhere
// else than what the camera shows, however far the motion takes them.
struct SceneStep {
    float frame = 0.0f;
    std::array<float, 3> at{};
};

struct GuestScene {
    std::uint32_t motion = 0;  // 0: there is no scene
    float moves = 0.0f;        // from this frame on the two are in the middle of the field
    float shows = 0.0f;        // and from this one on the field is not drawn and the camera has the shots
    float falls = 0.0f;        // whoever has no HP left falls in this one
    float ends = 0.0f;
    float fades = 0.0f;       // what is drawn over the picture goes on until here, over the fight
    float stands = 0.0f;      // how far ahead the opponent is
    std::vector<float> hits;  // each takes the same part of the damage
    std::vector<SceneShot> shots;
    std::vector<float> cuts;  // the frames in which another shot begins
    std::vector<SceneStep> way;

    [[nodiscard]] bool there() const { return motion != 0u && !hits.empty() && !shots.empty(); }
    [[nodiscard]] float share() const { return 1.0f / static_cast<float>(hits.size()); }

    [[nodiscard]] bool cutBetween(float from, float to) const {
        return std::ranges::any_of(cuts, [&](float cut) { return cut > from && cut <= to; });
    }

    // Between two entries both change evenly, but never over a cut.
    [[nodiscard]] std::array<float, 3> placeAt(float frame) const {
        const auto next = std::ranges::find_if(way, [&](const SceneStep& step) { return step.frame > frame; });
        if (next == way.begin()) return {};
        const SceneStep& last = *(next - 1);
        if (next == way.end() || cutBetween(last.frame, next->frame)) return last.at;
        const float part = (frame - last.frame) / (next->frame - last.frame);
        std::array<float, 3> place{};
        for (std::size_t i = 0; i < place.size(); ++i) place[i] = std::lerp(last.at[i], next->at[i], part);
        return place;
    }
    [[nodiscard]] SceneShot at(float frame) const {
        const auto next = std::ranges::find_if(shots, [&](const SceneShot& shot) { return shot.frame > frame; });
        if (next == shots.begin()) return shots.front();
        const SceneShot& last = *(next - 1);
        if (next == shots.end() || cutBetween(last.frame, next->frame)) return last;
        const float part = (frame - last.frame) / (next->frame - last.frame);
        SceneShot shot{.frame = frame,
                       .turn = last.turn + wrapTurn(next->turn - last.turn) * part,
                       .tilt = std::lerp(last.tilt, next->tilt, part),
                       .roll = std::lerp(last.roll, next->roll, part),
                       .lens = std::lerp(last.lens, next->lens, part)};
        for (std::size_t i = 0; i < shot.eye.size(); ++i) shot.eye[i] = std::lerp(last.eye[i], next->eye[i], part);
        return shot;
    }
};

// "motion", "moves", "shows", "falls", "ends", "fades" and "stands" with their number, "hit FRAME", "cut FRAME",
// "way FRAME SIDE UP AHEAD" for the guest's place, and
// "shot FRAME SIDE UP AHEAD TURN TILT ROLL LENS" with the angles in degrees. Everything else is left out.
inline GuestScene readGuestScene(std::istream& file) {
    constexpr float kDegree = std::numbers::pi_v<float> / 180.0f;
    GuestScene scene;
    for (std::string text; std::getline(file, text);) {
        std::istringstream words(text);
        std::string kind;
        float value = 0.0f;
        if (!(words >> kind >> value)) continue;
        if (kind == "motion") {
            scene.motion = static_cast<std::uint32_t>(value);
        } else if (kind == "moves") {
            scene.moves = value;
        } else if (kind == "shows") {
            scene.shows = value;
        } else if (kind == "falls") {
            scene.falls = value;
        } else if (kind == "ends") {
            scene.ends = value;
        } else if (kind == "fades") {
            scene.fades = value;
        } else if (kind == "stands") {
            scene.stands = value;
        } else if (kind == "hit") {
            scene.hits.push_back(value);
        } else if (kind == "cut") {
            scene.cuts.push_back(value);
        } else if (kind == "way") {
            SceneStep step{.frame = value};
            if (words >> step.at[0] >> step.at[1] >> step.at[2]) scene.way.push_back(step);
        } else if (kind == "shot") {
            SceneShot shot{.frame = value};
            words >> shot.eye[0] >> shot.eye[1] >> shot.eye[2] >> shot.turn >> shot.tilt >> shot.roll >> shot.lens;
            if (!words) continue;
            for (float* const angle : {&shot.turn, &shot.tilt, &shot.roll, &shot.lens}) *angle *= kDegree;
            scene.shots.push_back(shot);
        }
    }
    std::ranges::sort(scene.hits);
    std::ranges::stable_sort(scene.shots, {}, &SceneShot::frame);
    std::ranges::stable_sort(scene.way, {}, &SceneStep::frame);
    return scene;
}

// What the picture shows of a scene. `frame`: the time of the guest's motion.
struct SceneView {
    CameraView view;
    float roll = 0.0f;
    float lens = 0.0f;
};
// What it shows now, and puts the guest's model there (core/versus_combo.cpp).
std::optional<SceneView> showGuestScene(std::uint8_t* base, float frame);

// A place of the scene in the arena. `spot`: where the guest stood when it began, `facing`: how.
inline std::array<float, 3> inArena(const std::array<float, 3>& place, const std::array<float, 3>& spot, float facing) {
    const float sine = sineOf(wrapTurn(facing)), cosine = cosineOf(wrapTurn(facing));
    return {spot[0] + place[0] * cosine - place[2] * sine, spot[1] + place[1],
            spot[2] - place[0] * sine - place[2] * cosine};
}

// The view of the game's camera for a shot.
inline CameraView sceneView(const SceneShot& shot, const std::array<float, 3>& spot, float facing) {
    constexpr float kAhead = 100.0f;  // the game's camera looks at a point; any distance to it shows the same
    const float yaw = wrapTurn(facing + shot.turn), flat = cosineOf(shot.tilt) * kAhead;
    const std::array<float, 3> eye = inArena(shot.eye, spot, facing);
    return {.at = {eye[0] - sineOf(yaw) * flat, eye[1] + sineOf(shot.tilt) * kAhead, eye[2] - cosineOf(yaw) * flat},
            .yaw = yaw,
            .pitch = shot.tilt,
            .distance = kAhead};
}

}  // namespace tox2
