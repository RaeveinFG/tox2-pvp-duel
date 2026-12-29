#include "core/duel_camera.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <numbers>
#include <optional>
#include <vector>

#include "core/arte_commands.h"
#include "core/burst_camera.h"
#include "core/chase_camera.h"
#include "core/chase_look.h"
#include "core/fight_state.h"
#include "core/guest_scene.h"
#include "tox2/duel_camera.h"
#include "tox2/ppu.h"
#include "tox2/versus_combo.h"

namespace tox2 {
namespace {

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kDegree = kPi / 180.0f;

// The sine of half the angle that the picture shows from side to side. A distance of x / kEdge puts a body that is x to
// the side at about seven eighths of the way to the picture's edge.
constexpr float kEdge = 0.639f;

// The same from top to bottom, as a tangent: the lowest quarter below the middle belongs to the displays.
constexpr float kLowEdge = 0.31f;

// Up to a gap of about 3.7 bodies the height decides the distance, so nothing zooms in close combat.
constexpr float kRoom = 180.0f;       // above and below a body together
constexpr float kLookHeight = 90.0f;  // about the hips
constexpr float kLookRise = 0.65f;    // of the height of the higher one: the HP bars cover the top of the picture
constexpr float kRunBack = 225.0f;    // further back in free run
constexpr float kRunNearer = 0.1f;    // in free run it looks this part of the distance in front of the middle
constexpr float kSameSpot = 40.0f;    // closer than this the line between the two means nothing

constexpr float kInLine = 60.0f * kDegree;  // further than this from beside the fight, one hides the other
constexpr float kInLineTime = 60.0f;        // in pictures

// Parts of the rest, per picture. Up and out go faster than the other ways, because a jump is over in half a second.
constexpr float kFollow = 0.1f;
constexpr float kFollowUp = 0.2f;
constexpr float kZoomIn = 0.1f;
constexpr float kZoomOut = 0.16f;
constexpr float kZoomRamp = 0.2f;    // the distance starts slowly: this part of its full speed more with each picture
constexpr float kPitchStep = 0.01f;  // per picture
constexpr float kArrived = 0.01f;    // radians
constexpr float kArrivedLength = 1.5f;

// From how far above it looks.
struct Tilt {
    float pitch;
    float sine;
    float cosine;
};
constexpr Tilt kTilt{-15.0f * kDegree, 0.2588f, 0.9659f};
constexpr Tilt kRunTilt{-25.0f * kDegree, 0.4226f, 0.9063f};

// How the camera turns, by how far it has to go: a part of the rest plus a fixed step, per picture.
struct Turn {
    float from;
    float part;
    float step;
};
constexpr std::array<Turn, 4> kTurns{{{0.0f, 0.0f, 0.2f * kDegree},
                                      {8.0f * kDegree, 0.01f, 0.4f * kDegree},
                                      {20.0f * kDegree, 0.02f, 0.4f * kDegree},
                                      {40.0f * kDegree, 0.03f, 0.6f * kDegree}}};

float towards(float now, float goal, float step) {
    return std::abs(goal - now) <= step ? goal : now + std::copysign(step, goal - now);
}

}  // namespace

float wrapTurn(float angle) { return std::remainder(angle, 2.0f * kPi); }

CameraView DuelCamera::goal(const CameraView& now, const std::array<CameraFighter, 2>& fighters, float line,
                            const std::array<float, 2>& side, float pictures) {
    const auto& [a, b] = fighters;
    const float dx = b.at[0] - a.at[0];
    const float dz = b.at[2] - a.at[2];
    const float gap = std::sqrt(dx * dx + dz * dz);
    const bool running = a.running || b.running;
    if (running != running_) settle();
    running_ = running;

    // Of the two sides the nearer one: the camera never changes sides, and when the two swap places it stays. The first
    // of the two shows the first fighter on the left.
    const float from = cut_ == Cut::Return ? yaw_ : now.yaw;
    const float left = wrapTurn(line + kPi / 2.0f - from);
    const float right = wrapTurn(line - kPi / 2.0f - from);
    const bool ordered = cut_ == Cut::Return && keeps_order_;
    const bool on_left = cut_ == Cut::Start || (ordered ? first_left_ : std::abs(left) <= std::abs(right));
    if (cut_ != Cut::Return) first_left_ = on_left;
    const float rest = on_left ? left : right;

    // The way from the point it looks at to the camera, along the ground; after a cut that is square to the line.
    const float sign = on_left ? 1.0f : -1.0f;
    const std::array<float, 2> to_camera =
            cut_ == Cut::None || gap < kSameSpot ? side : std::array<float, 2>{sign * dz / gap, -sign * dx / gap};

    CameraView goal;
    goal.at = {(a.at[0] + b.at[0]) / 2.0f, std::max(kLookHeight, std::max(a.at[1], b.at[1]) * kLookRise),
               (a.at[2] + b.at[2]) / 2.0f};
    const float up = std::max(a.at[1] + a.height, b.at[1] + b.height) + kRoom;
    goal.distance = up / kEdge;
    const float nearer = running ? kRunNearer : 0.0f;
    const Tilt& tilt = running ? kRunTilt : kTilt;
    goal.pitch = tilt.pitch;
    for (const CameraFighter& fighter : fighters) {
        const float x = fighter.at[0] - goal.at[0];
        const float z = fighter.at[2] - goal.at[2];
        const float depth = x * to_camera[0] + z * to_camera[1];
        const float across = std::abs(x * to_camera[1] - z * to_camera[0]) + fighter.radius;
        goal.distance = std::max(goal.distance, (depth + across / kEdge) / (1.0f + nearer));
        // The feet of the one in front, seen from above.
        const float low = goal.at[1] - fighter.at[1];
        const float ahead = tilt.cosine + tilt.sine / kLowEdge;
        const float below = tilt.cosine / kLowEdge - tilt.sine;
        goal.distance = std::max(goal.distance, (depth * ahead + low * below) / (1.0f + nearer * ahead));
    }
    if (running) {
        goal.distance += kRunBack;
        goal.at[0] += kRunNearer * goal.distance * to_camera[0];
        goal.at[2] += kRunNearer * goal.distance * to_camera[1];
    }

    // A held stick would run a curve if the camera turned in free run, so there it holds its direction, unless one of
    // the two has been behind the other for a while.
    if (running && !turning_) {
        in_line_ = std::abs(rest) > kInLine ? in_line_ + pictures : 0.0f;
        turning_ = in_line_ >= kInLineTime;
    }
    if (std::abs(rest) < kArrived) {
        turning_ = false;
        in_line_ = 0.0f;
    }
    const bool hold = gap < kSameSpot || (running && !turning_ && cut_ == Cut::None);
    goal.yaw = hold ? from : wrapTurn(from + rest);
    return goal;
}

CameraView DuelCamera::move(const CameraView& now, const CameraView& goal, float pictures) {
    if (cut_ != Cut::None) {
        settle();
        cut_ = Cut::None;
        keeps_order_ = false;
        yaw_ = goal.yaw;
        return goal;
    }
    CameraView next = goal;
    const std::array<float, 3> way{goal.at[0] - now.at[0], goal.at[1] - now.at[1], goal.at[2] - now.at[2]};
    if (way[0] * way[0] + way[1] * way[1] + way[2] * way[2] > kArrivedLength * kArrivedLength) {
        for (std::size_t i = 0; i < 3; ++i)
            next.at[i] = now.at[i] + way[i] * std::min((i == 1u ? kFollowUp : kFollow) * pictures, 1.0f);
    }

    const float zoom = goal.distance - now.distance;
    const float fastest = zoom > 0.0f ? kZoomOut : kZoomIn;
    if (std::abs(zoom) > kArrivedLength) {
        next.distance = now.distance + zoom * std::min(zoom_ * pictures, 1.0f);
        zoom_ = std::min(zoom_ + fastest * kZoomRamp * pictures, fastest);
    } else {
        zoom_ = 0.0f;
    }

    next.pitch = towards(now.pitch, goal.pitch, kPitchStep * pictures);

    const float rest = wrapTurn(goal.yaw - now.yaw);
    const float far = std::abs(rest);
    if (far > kArrived) {
        while (turn_ + 1u < kTurns.size() && far > kTurns[turn_ + 1u].from) ++turn_;
        const float step = (far * kTurns[turn_].part + kTurns[turn_].step) * pictures;
        next.yaw = wrapTurn(now.yaw + std::copysign(std::min(step, far), rest));
    } else {
        turn_ = 0;
    }
    yaw_ = next.yaw;
    return next;
}

void DuelCamera::settle() {
    turning_ = false;
    in_line_ = 0.0f;
    zoom_ = 0.0f;
    turn_ = 0;
}

void DuelCamera::leave(bool keeps_order) {
    if (cut_ == Cut::None) cut_ = Cut::Return;
    keeps_order_ = keeps_order_ || keeps_order;
}

}  // namespace tox2

namespace {

// The game's camera object: what it shows, and each value twice, where the camera wants to be and where it is.
constexpr std::uint32_t kState = 0x14u;
constexpr std::uint32_t kStateFight = 6u;
constexpr std::uint32_t kStateFreeRun = 5u;
constexpr std::uint32_t kGoalAt = 0x38u;
constexpr std::uint32_t kAt = 0x44u;
constexpr std::uint32_t kGoalTurn = 0x58u;  // pitch, yaw, roll
constexpr std::uint32_t kTurn = 0x64u;
constexpr std::uint32_t kGoalDistance = 0x7cu;
constexpr std::uint32_t kDistance = 0x80u;
constexpr std::uint32_t kGoalLens = 0x88u;
constexpr std::uint32_t kLens = 0x8cu;
constexpr std::uint32_t kEye = 0x94u;  // worked out from the ones above
constexpr std::uint32_t kHighestPitch = 0xacu;
// The speeds of the game's own movement.
constexpr std::array<std::uint32_t, 7> kSpeeds{0x50u, 0x54u, 0x70u, 0x74u, 0x78u, 0x84u, 0x90u};

// How long the battle frame is, in seconds.
constexpr std::uint32_t kFrameTime = 0x10f4b0cu;

tox2::DuelCamera g_camera;
[[maybe_unused]] const bool g_camera_tracked = tox2::trackFightValue(g_camera, tox2::FightScope::Fight);

// What the picture shows during a chase instead of the duel's camera. Only for the eyes, so the state of the fight does
// not have it.
tox2::ChaseCamera g_chase_camera;
std::optional<tox2::CameraView> g_chase_view;
// The same during a burst arte of Yuri's.
tox2::BurstCamera g_burst_camera;
std::optional<tox2::SceneView> g_scene_view;  // the same during a guest's mystic arte that is a scene
std::optional<tox2::CameraView> g_duel_view;  // of the duel's camera in this frame, while a burst may take the picture
float g_line = 0.0f;  // the direction from player 1 to player 2, from the game's own function

void stopChaseCamera() {
    g_chase_camera.stop();
    g_chase_view.reset();
    g_burst_camera.stop();
    g_scene_view.reset();
    g_duel_view.reset();
}

float number(const std::uint8_t* base, std::uint32_t address) {
    return std::bit_cast<float>(tox2Read32(base, address));
}

void setNumber(std::uint8_t* base, std::uint32_t address, float value) {
    tox2Write32(base, address, std::bit_cast<std::uint32_t>(value));
}

float pictures(const std::uint8_t* base) { return number(base, kFrameTime) * 60.0f; }

tox2::CameraView viewAt(const std::uint8_t* base, std::uint32_t camera, std::uint32_t at, std::uint32_t turn,
                        std::uint32_t distance) {
    return {.at = {number(base, camera + at), number(base, camera + at + 4u), number(base, camera + at + 8u)},
            .yaw = number(base, camera + turn + 4u),
            .pitch = number(base, camera + turn),
            .distance = number(base, camera + distance)};
}

void setView(std::uint8_t* base, std::uint32_t camera, std::uint32_t at, std::uint32_t turn, std::uint32_t distance,
             const tox2::CameraView& view) {
    for (std::uint32_t i = 0; i < 3u; ++i) setNumber(base, camera + at + i * 4u, view.at[i]);
    setNumber(base, camera + turn, view.pitch);
    setNumber(base, camera + turn + 4u, view.yaw);
    setNumber(base, camera + distance, view.distance);
}

tox2::CameraFighter fighterAt(const std::uint8_t* base, std::size_t player) {
    const std::uint32_t actor = tox2::versusActor(player);
    constexpr std::uint32_t kPlace = 0xe8u;
    constexpr std::uint32_t kScale = 0xe4u;
    constexpr std::uint32_t kConditions = 0x194u;
    constexpr std::uint32_t kInFreeRun = 0x10u;
    constexpr std::uint32_t kBody = 0x2a0u;
    // Whoever runs away along the line is faster than the picture opens, so it leaves more room beside them.
    constexpr float kRoomForRun = 80.0f;
    const bool along_line = tox2::runsAlongLine(player);
    const std::uint32_t body = tox2Read32(base, actor + kBody);
    const float scale = number(base, actor + kScale);
    return {.at = {number(base, actor + kPlace), number(base, actor + kPlace + 4u), number(base, actor + kPlace + 8u)},
            .radius = number(base, body + 0x50u) * scale + (along_line ? kRoomForRun : 0.0f),
            .height = number(base, body + 0x54u) * scale,
            .running = (tox2Read32(base, actor + kConditions) & kInFreeRun) != 0u && !along_line};
}

}  // namespace

void tox2::startDuelCamera() {
    g_camera.start();
    stopChaseCamera();
}

bool tox2DuelCameraWay(const std::uint8_t* base, float way[2]) {
    const std::uint32_t first = tox2::versusActor(0);
    const std::uint32_t second = tox2::versusActor(1);
    if (first == 0u || second == 0u) return false;
    const tox2::CameraFighter a = fighterAt(base, 0);
    const tox2::CameraFighter b = fighterAt(base, 1);
    way[0] = b.at[0] - a.at[0];
    way[1] = b.at[2] - a.at[2];
    if (way[0] == 0.0f && way[1] == 0.0f) way[1] = 1.0f;
    return true;
}

float tox2DuelCameraYaw(const std::uint8_t* base, std::uint32_t camera) { return number(base, camera + kTurn + 4u); }

void tox2DuelCameraGoal(std::uint8_t* base, std::uint32_t camera, float line, const float side[2]) {
    g_line = line;
    if (float way[2]; tox2DuelCameraWay(base, way))
        tox2::setSecondPlayerOnRight(tox2::secondOnRight({way[0], way[1]}, {side[0], side[1]}));
    const tox2::CameraView now = viewAt(base, camera, kAt, kTurn, kDistance);
    const tox2::CameraView goal =
            g_camera.goal(now, {fighterAt(base, 0), fighterAt(base, 1)}, line, {side[0], side[1]}, pictures(base));
    setView(base, camera, kGoalAt, kGoalTurn, kGoalDistance, goal);
}

bool tox2DuelCameraMove(std::uint8_t* base, std::uint32_t camera) {
    const std::uint32_t state = tox2Read32(base, camera + kState);
    if (tox2::versusActor(0) == 0u) {
        tox2::forgetChaseView();
        stopChaseCamera();
        return false;
    }
    // The orders of a mystic arte's script can move the camera while the state still says "fight".
    const bool wolf = tox2GuestMysticRuns(base);
    const bool scene = tox2MysticSceneRuns(base) && !wolf;
    if ((state != kStateFight && state != kStateFreeRun) || scene) {
        g_camera.leave(scene);
        tox2::forgetChaseView();
        stopChaseCamera();
        return false;
    }
    if (wolf) {
        // The duel's camera waits where it was, on its side of the two. The picture has the shots of the arte.
        g_camera.leave(true);
        tox2::forgetChaseView();
        g_chase_camera.stop();
        g_chase_view.reset();
        g_duel_view = viewAt(base, camera, kAt, kTurn, kDistance);
        return true;
    }
    tox2::CameraView goal = viewAt(base, camera, kGoalAt, kGoalTurn, kGoalDistance);
    goal.pitch = std::min(goal.pitch, number(base, camera + kHighestPitch));
    setView(base, camera, kAt, kTurn, kDistance,
            g_camera.move(viewAt(base, camera, kAt, kTurn, kDistance), goal, pictures(base)));
    if (tox2AfterMysticScene()) {
        g_camera.leave(true);
        stopChaseCamera();
    }
    constexpr std::uint32_t kRoll = 8u;
    setNumber(base, camera + kTurn + kRoll, number(base, camera + kGoalTurn + kRoll));
    setNumber(base, camera + kLens, number(base, camera + kGoalLens));
    for (const std::uint32_t speed : kSpeeds) setNumber(base, camera + speed, 0.0f);
    const tox2::CameraView view = viewAt(base, camera, kAt, kTurn, kDistance);
    tox2::noteChaseCamera(base, view, number(base, camera + kLens));
    const tox2::ChaseShot shot = tox2::chaseShot(base);
    g_chase_view = g_chase_camera.frame(shot, {fighterAt(base, 0), fighterAt(base, 1)}, g_line, view, pictures(base));
    if (shot.kind == tox2::ChaseShot::Kind::None) {
        g_duel_view = view;
    } else {
        g_burst_camera.stop();
        g_duel_view.reset();
    }
    return true;
}

void tox2BurstCamera(std::uint8_t* base, float frame) {
    g_scene_view.reset();
    if (!g_duel_view) return;
    g_scene_view = tox2::showGuestScene(base, frame);
    if (g_scene_view) {
        g_chase_view = g_scene_view->view;
        return;
    }
    const std::optional<tox2::CameraView> view =
            g_burst_camera.frame(tox2::burstMoment(base, frame), g_chase_view.value_or(*g_duel_view), pictures(base));
    if (!view) return;
    g_chase_camera.comeBackFrom(*view, *g_duel_view);
    g_chase_view = view;
}

static_assert(kTox2CameraKept == kEye + 12u - kAt);

bool tox2ShowChaseCamera(std::uint8_t* base, std::uint32_t camera, std::uint8_t* own) {
    // A mystic arte and the end of a round move the camera with other functions of the game than the one above.
    const std::uint32_t state = tox2Read32(base, camera + kState);
    if (tox2::versusActor(0) == 0u || (state != kStateFight && state != kStateFreeRun) ||
        (tox2MysticSceneRuns(base) && !tox2GuestMysticRuns(base)))
        stopChaseCamera();
    if (!g_chase_view) return false;
    std::memcpy(own, base + camera + kAt, kTox2CameraKept);
    setView(base, camera, kAt, kTurn, kDistance, *g_chase_view);
    if (g_scene_view) {
        setNumber(base, camera + kTurn + 8u, g_scene_view->roll);
        setNumber(base, camera + kLens, g_scene_view->lens);
    }
    return true;
}

void tox2HideChaseCamera(std::uint8_t* base, std::uint32_t camera, const std::uint8_t* own) {
    // The mark and the hoops are drawn over the picture, so they go by the eye as the arena's limits have left it.
    tox2::CameraView view = viewAt(base, camera, kAt, kTurn, kDistance);
    const float x = number(base, camera + kEye) - view.at[0];
    const float y = number(base, camera + kEye + 4u) - view.at[1];
    const float z = number(base, camera + kEye + 8u) - view.at[2];
    const float flat = std::sqrt(x * x + z * z);
    view.yaw = std::atan2(x, z);
    view.pitch = -std::atan2(y, flat);
    view.distance = std::sqrt(flat * flat + y * y);
    tox2::noteChaseCamera(base, view, number(base, camera + kLens));
    std::memcpy(base + camera + kAt, own, kTox2CameraKept);
}

bool tox2SceneFarAway() { return g_scene_view.has_value(); }

void tox2ShowPlace(std::uint8_t* base, std::uint32_t place) {
    // The place has its models in two lists. Each one's scene object has a bit that hides it.
    constexpr std::array<std::uint32_t, 2> kLists{0x58u, 0x5cu};
    constexpr std::uint32_t kListed = 0x04u, kFirst = 0x24u, kNext = 0x28u, kScene = 0x34u;
    constexpr std::uint32_t kFlags = 0x954u, kHidden = 8u;
    static std::vector<std::uint32_t> hidden;  // the scene objects that were shown before
    if (!g_scene_view && hidden.empty()) return;
    const auto after = [&](std::uint32_t link) { return link != 0u ? tox2Read32(base, link) : 0u; };
    for (const std::uint32_t at : kLists) {
        const std::uint32_t list = tox2Read32(base, place + at);
        if (list == 0u) continue;
        std::uint32_t model = after(tox2Read32(base, tox2Read32(base, list + kListed) + kFirst));
        for (; model != 0u; model = after(tox2Read32(base, tox2Read32(base, model + kListed) + kNext))) {
            const std::uint32_t scene = tox2Read32(base, model + kScene);
            if (scene == 0u) continue;
            const std::uint32_t flags = tox2Read32(base, scene + kFlags);
            if (!g_scene_view) {
                if (std::ranges::find(hidden, scene) != hidden.end())
                    tox2Write32(base, scene + kFlags, flags & ~kHidden);
            } else if ((flags & kHidden) == 0u) {
                tox2Write32(base, scene + kFlags, flags | kHidden);
                hidden.push_back(scene);
            }
        }
    }
    if (!g_scene_view) hidden.clear();
}

std::uint32_t tox2DuelFighter(std::uint32_t player) { return tox2::versusActor(player); }

float tox2ChasePlaceLight() { return tox2::versusActor(0) == 0u ? 1.0f : g_chase_camera.light(); }
