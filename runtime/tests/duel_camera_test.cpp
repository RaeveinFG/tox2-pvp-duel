// The camera of a duel (core/duel_camera.h): where it wants to be, and how it gets there.

#include "core/duel_camera.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <numbers>

namespace {

using tox2::CameraFighter;
using tox2::CameraView;
using tox2::DuelCamera;

int g_passed = 0;
int g_failed = 0;

#define CHECK(condition)                                                \
    do {                                                                \
        if (condition) {                                                \
            ++g_passed;                                                 \
        } else {                                                        \
            ++g_failed;                                                 \
            std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
        }                                                               \
    } while (false)

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kDegree = kPi / 180.0f;

CameraFighter at(float x, float z, float y = 0.0f, bool running = false) {
    return {.at = {x, y, z}, .radius = 40.0f, .height = 170.0f, .running = running};
}

// The camera with the game around it: one picture at a time, without the arena's limits.
struct Watch {
    DuelCamera camera;
    CameraView now;
    CameraView goal;

    void step(const CameraFighter& a, const CameraFighter& b, float pictures = 1.0f) {
        const float line = std::atan2(b.at[0] - a.at[0], b.at[2] - a.at[2]);
        goal = camera.goal(now, {a, b}, line, {std::sin(now.yaw), std::cos(now.yaw)}, pictures);
        now = camera.move(now, goal, pictures);
    }
    void steps(int count, const CameraFighter& a, const CameraFighter& b) {
        for (int i = 0; i < count; ++i) step(a, b);
    }
};

bool near(float a, float b, float off = 0.02f) { return std::abs(a - b) <= off; }
bool nearTurn(float a, float b) { return near(tox2::wrapTurn(a - b), 0.0f); }

// The first fighter on the left: the picture's right is the camera's own left, because the game's x runs the other way.
bool firstOnTheLeft(const CameraView& view, const CameraFighter& a, const CameraFighter& b) {
    const float right_x = -std::cos(view.yaw);
    const float right_z = std::sin(view.yaw);
    const std::array<float, 2> way{b.at[0] - a.at[0], b.at[2] - a.at[2]};
    const bool left = way[0] * right_x + way[1] * right_z > 0.0f;
    // The motions of command artes go by the same side.
    CHECK(tox2::secondOnRight(way, {std::sin(view.yaw), std::cos(view.yaw)}) == left);
    return left;
}

void testStartsAndReturns() {
    Watch watch;
    // A start: there at once, whatever it showed before, with player 1 on the left.
    for (const float z : {-300.0f, 0.0f, 300.0f}) {
        const CameraFighter a = at(250, z);
        const CameraFighter b = at(-250, -z);
        watch.now.yaw = 2.0f;
        watch.camera.start();
        watch.step(a, b);
        CHECK(watch.now.yaw == watch.goal.yaw && watch.now.distance == watch.goal.distance);
        CHECK(firstOnTheLeft(watch.now, a, b));
        CHECK(near(std::sin(watch.now.yaw) * (b.at[0] - a.at[0]) + std::cos(watch.now.yaw) * (b.at[2] - a.at[2]), 0.0f,
                   1.0f));
    }
    // They swap sides, then a mystic arte shows something else: afterwards the camera is back at once, on the same
    // side.
    watch.steps(100, at(-250, 0), at(250, 0));
    const float before = watch.now.yaw;
    CHECK(!firstOnTheLeft(watch.now, at(-250, 0), at(250, 0)));
    watch.camera.leave();
    watch.now = CameraView{.at = {0.0f, 900.0f, 0.0f}, .yaw = before + 2.5f, .pitch = 1.0f, .distance = 90.0f};
    watch.step(at(-250, 0), at(250, 0));
    CHECK(nearTurn(watch.now.yaw, before) && watch.now.distance > 500.0f && watch.now.at[1] == 90.0f);
    // From there on it moves as always.
    watch.step(at(-250, 0), at(250, 300));
    CHECK(watch.now.yaw != watch.goal.yaw);
}

void testStandsBeside() {
    Watch watch;
    watch.steps(1, at(200, 50), at(-200, 50));  // the start of a round
    // One left, one right: the camera looks along z, from the side it was nearer to.
    watch.steps(300, at(-200, 50), at(200, 50));
    CHECK(nearTurn(watch.now.yaw, 0.0f));
    CHECK(near(watch.now.at[0], 0.0f, 2.0f) && near(watch.now.at[2], 50.0f, 2.0f));
    CHECK(near(watch.now.pitch, -15.0f * kDegree));
    // Swapping places does not turn it.
    watch.steps(300, at(200, 50), at(-200, 50));
    CHECK(nearTurn(watch.now.yaw, 0.0f));

    Watch behind;
    behind.steps(1, at(-200, 0), at(200, 0));
    behind.steps(300, at(-200, 0), at(200, 0));
    CHECK(nearTurn(behind.now.yaw, kPi));
}

void testDistance() {
    Watch watch;
    watch.steps(200, at(-60, 0), at(60, 0));
    const float close = watch.now.distance;
    watch.steps(200, at(-280, 0), at(280, 0));
    CHECK(near(watch.now.distance, close, 2.0f));  // calm in close combat
    watch.steps(200, at(-800, 0), at(800, 0));
    CHECK(watch.now.distance > 2.0f * close);
    // Both are inside the picture: 45 degrees from top to bottom, 16:9.
    CHECK(840.0f < watch.now.distance * std::tan(22.5f * kDegree) * 16.0f / 9.0f);
    // A fighter in the air is, too.
    watch.steps(200, at(-60, 0), at(60, 0, 600.0f));
    const float top = 770.0f - watch.now.at[1];
    CHECK(top < watch.now.distance * std::tan(22.5f * kDegree));
}

void testTurnsCalmly() {
    Watch watch;
    watch.steps(100, at(-200, 0), at(200, 0));
    const float start = watch.now.yaw;
    float before = start;
    float fastest = 0.0f;
    int pictures = 0;
    // The line between the two turns by 80 degrees at once.
    const CameraFighter a = at(-200 * std::cos(80 * kDegree), -200 * std::sin(80 * kDegree));
    const CameraFighter b = at(200 * std::cos(80 * kDegree), 200 * std::sin(80 * kDegree));
    while (pictures < 600) {
        watch.step(a, b);
        ++pictures;
        fastest = std::max(fastest, std::abs(tox2::wrapTurn(watch.now.yaw - before)));
        before = watch.now.yaw;
        if (nearTurn(watch.now.yaw, watch.goal.yaw)) break;
    }
    CHECK(pictures > 40 && pictures < 75);  // about a second
    CHECK(fastest < 3.2f * kDegree);
    CHECK(near(std::abs(tox2::wrapTurn(watch.now.yaw - start)), 80 * kDegree));
}

void testHoldsInFreeRun() {
    Watch watch;
    watch.steps(100, at(-200, 0), at(200, 0));
    const float before = watch.now.yaw;
    // Player 2 runs a little way around player 1.
    watch.steps(200, at(-200, 0), at(100, 200, 0, true));
    CHECK(watch.now.yaw == before);
    CHECK(near(watch.now.pitch, -25.0f * kDegree));
    // He stops: the camera goes beside the fight again.
    watch.steps(200, at(-200, 0), at(100, 200));
    CHECK(!near(watch.now.yaw, before, 0.3f));
    CHECK(near(watch.now.pitch, -15.0f * kDegree));
}

void testHidesNobodyInFreeRun() {
    Watch watch;
    watch.steps(100, at(-200, 0), at(200, 0));
    const float before = watch.now.yaw;
    // Player 1 runs to a place behind player 2 and goes on running there.
    watch.steps(55, at(200, -400, 0, true), at(200, 0));
    CHECK(watch.now.yaw == before);
    watch.steps(150, at(200, -400, 0, true), at(200, 0));
    CHECK(near(std::abs(tox2::wrapTurn(watch.now.yaw - before)), kPi / 2.0f));
    // Now it holds that direction.
    const float after = watch.now.yaw;
    watch.steps(100, at(0, -350, 0, true), at(200, 0));
    CHECK(watch.now.yaw == after);
}

// How far below the middle of the picture the feet are, as a part of the way to its lower edge.
float low(const CameraView& view, const CameraFighter& fighter) {
    const float x = fighter.at[0] - view.at[0];
    const float z = fighter.at[2] - view.at[2];
    const float depth = x * std::sin(view.yaw) + z * std::cos(view.yaw);
    const float height = view.at[1] - fighter.at[1];
    const float down = height * std::cos(view.pitch) - depth * std::sin(view.pitch);
    const float away = view.distance - depth * std::cos(view.pitch) - height * std::sin(view.pitch);
    return away > 0.0f ? down / away / std::tan(22.5f * kDegree) : 9.0f;
}

// A launched fighter stays below the HP bars, and the one below him above the lower displays.
void testShowsTheOneInTheAir() {
    for (const float height : {200.0f, 400.0f, 600.0f, 900.0f}) {
        Watch watch;
        const CameraFighter below = at(-60, 0);
        const CameraFighter launched = at(60, 0, height);
        watch.steps(200, below, launched);
        CameraFighter head = launched;
        head.at[1] += head.height;
        CHECK(low(watch.now, head) > -0.75f);
        CHECK(low(watch.now, below) < 0.75f);
    }
}

void testKeepsTheNearOneInThePicture() {
    Watch watch;
    watch.steps(100, at(200, 0), at(-200, 0));
    // Player 1 runs towards the camera, far away from player 2.
    const CameraFighter runner = at(100, 900, 0, true);
    const CameraFighter other = at(-200, -100);
    watch.steps(50, runner, other);
    CHECK(near(watch.now.yaw, 0.0f));
    CHECK(low(watch.now, runner) > 0.2f && low(watch.now, runner) < 0.8f);
    CHECK(low(watch.now, other) < 0.0f && low(watch.now, other) > -0.6f);
}

void testSameSpot() {
    Watch watch;
    watch.steps(100, at(-200, 0), at(200, 0));
    const float before = watch.now.yaw;
    watch.steps(100, at(200, -10), at(200, 10));
    CHECK(watch.now.yaw == before);
}

// Half the time per picture gives nearly the same way.
void testCountsInTime() {
    Watch whole;
    Watch half;
    for (int i = 0; i < 40; ++i) {
        whole.step(at(0, -300), at(20, 300));
        half.step(at(0, -300), at(20, 300), 0.5f);
        half.step(at(0, -300), at(20, 300), 0.5f);
    }
    CHECK(near(whole.now.distance, half.now.distance, 20.0f));
    CHECK(near(whole.now.yaw, half.now.yaw, 0.05f));
}

}  // namespace

int main() {
    testStartsAndReturns();
    testStandsBeside();
    testDistance();
    testTurnsCalmly();
    testHoldsInFreeRun();
    testHidesNobodyInFreeRun();
    testShowsTheOneInTheAir();
    testKeepsTheNearOneInThePicture();
    testSameSpot();
    testCountsInTime();
    std::printf("duel camera tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
