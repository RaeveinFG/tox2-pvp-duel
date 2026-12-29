// The camera of a duel (core/duel_camera.h): where it wants to be, and how it gets there. And the shots of Yuri's burst
// artes in its place (core/burst_camera.h).

#include "core/duel_camera.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <numbers>
#include <optional>
#include <sstream>
#include <vector>

#include "core/burst_arte.h"
#include "core/burst_camera.h"
#include "core/savage_wolf.h"
#include "guest_camera_list.h"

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
    // The scene of a mystic arte puts them down the other way round: whoever was on the left is there again.
    for (const float x : {-250.0f, 250.0f, -250.0f}) {
        watch.steps(300, at(-250, 0), at(250, 0));
        const bool left = firstOnTheLeft(watch.now, at(-250, 0), at(250, 0));
        watch.camera.leave(true);
        watch.camera.leave();
        watch.now = CameraView{.at = {0.0f, 900.0f, 0.0f}, .yaw = 2.5f, .pitch = 1.0f, .distance = 90.0f};
        const CameraFighter a = at(x, 0), b = at(x + (x < 0.0f ? 900.0f : -900.0f), 40);
        watch.step(a, b);
        CHECK(firstOnTheLeft(watch.now, a, b) == left && watch.now.yaw == watch.goal.yaw);
        const float yaw = watch.now.yaw;
        watch.steps(5, a, b);
        CHECK(nearTurn(watch.now.yaw, yaw));
        watch.steps(300, a, b);
    }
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

// Yuri in a level of a burst, and what the picture shows.
struct Burst {
    tox2::BurstCamera camera;
    tox2::BurstMoment moment;
    CameraView duel{.at = {0.0f, 90.0f, 0.0f}, .yaw = 0.0f, .pitch = -0.26f, .distance = 700.0f};
    std::optional<CameraView> shown;

    explicit Burst(std::uint32_t motion, float facing = -90.0f * kDegree)
        : moment{.shots = shotsOfTheList(0x4fcu, motion), .at = {-150.0f, 0.0f, 0.0f}, .facing = facing} {}
    void step() { shown = camera.frame(moment, shown.value_or(duel), 1.0f); }
    void until(float frame) {
        for (; moment.frame < frame; moment.frame += 1.0f) step();
        step();
    }
    // From behind him and to a side, in degrees.
    [[nodiscard]] float round() const { return tox2::wrapTurn(shown->yaw - moment.facing) / kDegree; }
    // How far in front of him the camera stands, and how far to his side.
    [[nodiscard]] std::array<float, 2> stands() const {
        const float flat = shown->distance * std::cos(shown->pitch);
        const float x = shown->at[0] + flat * std::sin(shown->yaw) - moment.at[0];
        const float z = shown->at[2] + flat * std::cos(shown->yaw) - moment.at[2];
        const float sine = std::sin(moment.facing);
        const float cosine = std::cos(moment.facing);
        return {-x * sine - z * cosine, x * cosine - z * sine};
    }
};

void testBurstShots() {
    const tox2::GuestCamera& list = *cameraOfTheList();
    CHECK(shotsOfTheList(0x4fcu, 145) != nullptr && shotsOfTheList(0x4fcu, 147) == nullptr);
    CHECK(shotsOfTheList(0x502u, 145) == nullptr && !tox2::GuestCamera{}.shotsOf(0x4fcu, 145));
    // Every level has its own, also where they share a motion.
    CHECK(list.shots.size() == 12u);
    for (const std::uint32_t level : {1u, 2u, 3u}) {
        const auto shots = shotsOfTheList(0x5c8u, 169, level);
        CHECK(shots != nullptr && shots->level == level &&
              shotsOfTheList(0x4fcu, 145, level) == (level == 1u ? shotsOfTheList(0x4fcu, 145) : nullptr));
    }
    CHECK(shotsOfTheList(0x5c8u, 169, 2)->ends != shotsOfTheList(0x5c8u, 169, 3)->ends);
    for (const tox2::MotionShots& shots : list.shots)
        CHECK(std::ranges::is_sorted(shots.orders, {}, &tox2::CameraOrder::frame));
    // What the numbers of a line are, and what a line leaves out.
    const auto low = shotsOfTheList(tox2::kSavageWolf.attack, tox2::kWolfLowFinish);
    const tox2::CameraOrder look = low->orders[11], shake = shotsOfTheList(0x5c8u, 169, 3)->orders[1];
    CHECK(look.what == tox2::CameraOrder::What::LookAt && look.frame == 147.0f && look.value == 200.0f);
    CHECK(look.pace == 0.1f && look.ahead == 150.0f && look.side == 100.0f && low->orders[4].side == 0.0f);
    CHECK(shake.what == tox2::CameraOrder::What::Shake && shake.value == 10.0f && shake.pace == 8.0f &&
          shake.ahead == 20.0f && shake.swings == 2.0f);
    CHECK(low->orders.size() == 15u && low->level == 0u && low->ends == 900.0f && list.wolf.legs.size() == 18u);
    CHECK(list.wolf.there() && !tox2::WolfWay{}.there());
    std::istringstream half("cut 50\nleg 170 50  0 0 0  0 0 0  90\nlook 0 1 2 3\n");
    const tox2::GuestCamera part = tox2::readGuestCamera(half);
    CHECK(!part.wolf.there() && part.wolf.legs.size() == 1u && part.shots.empty());
    // He looks along x, to the opponent, and the duel's camera stands beside the two. It glides from there to behind
    // his shoulder, on its side, and nothing jumps.
    for (const float beside : {0.0f, 180.0f}) {
        for (const float facing : {-90.0f, 90.0f}) {
            Burst burst(145, facing * kDegree);
            burst.duel.yaw = beside * kDegree;
            burst.step();
            CHECK(burst.shown && near(burst.shown->distance, 670.0f, 0.1f) && near(burst.shown->at[1], 90.0f, 0.1f));
            const bool one_side = burst.round() > 0.0f;
            CHECK(std::abs(burst.round()) > 80.0f && std::abs(burst.round()) < 90.0f);
            CameraView before = *burst.shown;
            for (; burst.moment.frame < 100.0f; burst.moment.frame += 1.0f) {
                burst.step();
                CHECK(std::abs(tox2::wrapTurn(burst.shown->yaw - before.yaw)) < 6.0f * kDegree);
                CHECK(std::abs(burst.shown->distance - before.distance) < 40.0f);
                before = *burst.shown;
            }
            CHECK(near(burst.round(), one_side ? 60.0f : -60.0f, 0.1f) && near(burst.shown->distance, 400.0f, 0.1f));
            CHECK(near(burst.shown->pitch, -10.0f * kDegree, 0.001f) && near(burst.shown->at[1], 90.0f, 0.1f));
            CHECK(near(burst.stands()[0], 40.0f - 400.0f * std::cos(burst.shown->pitch) * 0.5f, 1.0f));
            CHECK((burst.stands()[1] > 0.0f) == one_side);
        }
    }
    // Level 1 is over at 120, and the picture is the duel's again. So it is when he is hit out of it.
    Burst whole(145);
    whole.until(119.0f);
    CHECK(whole.shown);
    whole.until(120.0f);
    CHECK(!whole.shown);
    Burst broken(145);
    broken.until(60.0f);
    broken.moment.shots = nullptr;
    broken.step();
    CHECK(!broken.shown);
}

void testBurstFollowsHim() {
    // Level 2: right behind him in the dash, and with him all the way.
    Burst dash(141);
    dash.until(109.0f);
    for (float frame = 0.0f; frame < 40.0f; frame += 1.0f) {
        dash.moment.at[0] += 56.0f;
        dash.until(110.0f + frame);
    }
    CHECK(std::abs(dash.round()) < 3.0f && near(dash.shown->distance, 500.0f, 1.0f));
    CHECK(near(dash.stands()[0], -500.0f * std::cos(dash.shown->pitch), 12.0f));
    // Level 3: then he turns round to the opponent he has passed. The camera doesn't, and looks at the place in front
    // of him, so that it sees him from the front.
    Burst turn(142);
    turn.until(140.0f);
    const float before = turn.shown->yaw;
    for (int i = 0; i < 12; ++i) {
        turn.moment.facing = tox2::wrapTurn(turn.moment.facing + 15.0f * kDegree);
        turn.until(turn.moment.frame + 1.0f);
    }
    CHECK(std::abs(tox2::wrapTurn(turn.shown->yaw - before)) < 2.0f * kDegree);
    turn.until(199.0f);
    CHECK(std::abs(tox2::wrapTurn(turn.shown->yaw - before)) < 2.0f * kDegree && turn.stands()[0] > 650.0f);
    // At other times it goes round with him, but slower than he does.
    Burst round(145);
    round.until(60.0f);
    const float old = round.shown->yaw;
    round.moment.facing += 90.0f * kDegree;
    round.step();
    CHECK(near(tox2::wrapTurn(round.shown->yaw - old), 9.0f * kDegree, 0.01f));
    round.until(110.0f);
    CHECK(near(std::abs(round.round()), 60.0f, 1.0f));
}

void testBurstInTheAir() {
    using tox2::CameraOrder;
    using enum CameraOrder::What;
    // He is up in the air and comes down ahead: it looks at that place, and no longer goes up and down with him.
    const std::vector<CameraOrder> orders{
            CameraOrder{0.0f, LookAt, 80.0f, 1.0f, 50.0f},
            CameraOrder{0.0f, Tilt, 0.0f, 1.0f},
            CameraOrder{0.0f, Turn, 45.0f, 1.0f},
            CameraOrder{0.0f, Distance, 350.0f, 1.0f},
            CameraOrder{40.0f, WhereHeLands, 50.0f, 0.1f, 0.5f},
            CameraOrder{100.0f, Shake, 20.0f, 16.0f, 10.0f, 2.0f},
            CameraOrder{150.0f, Turn, 5.0f, 10.0f},
    };
    Burst air(145);
    air.moment.shots = std::make_shared<const tox2::MotionShots>(tox2::MotionShots{0x4fcu, 1u, orders, 200.0f});
    air.moment.at[1] = 300.0f;
    air.moment.ground = 10.0f;
    air.step();
    CHECK(near(air.shown->at[1], 380.0f) && near(air.shown->distance, 350.0f) && near(air.round(), 45.0f, 0.1f));
    air.until(39.0f);
    const float before = air.shown->at[1];
    air.moment.frame = 40.0f;
    air.step();
    CHECK(near(air.shown->at[1], before + (60.0f - before) * 0.1f, 0.1f));
    air.until(99.0f);
    air.moment.at[1] = 10.0f;
    air.step();
    CHECK(near(air.shown->at[1], 60.0f, 1.0f) && near(air.shown->at[0], air.moment.at[0] + 145.0f, 1.0f));
    // The shake: to both sides and up and down, smaller every time, and then over.
    const std::array<float, 3> still = air.shown->at;
    std::array<float, 2> low{};
    std::array<float, 2> high{};
    for (std::size_t half = 0; half < 2u; ++half) {
        for (int i = 0; i < 8; ++i) {
            air.moment.frame += i == 0 && half == 0u ? 1.0f : 0.5f;
            air.step();
            low[half] = std::min(low[half], air.shown->at[1] - still[1]);
            high[half] = std::max(high[half], air.shown->at[1] - still[1]);
        }
    }
    CHECK(high[0] > 5.0f && high[0] <= 10.0f && low[0] < -3.0f && low[1] > low[0] && high[1] < high[0]);
    air.until(120.0f);
    CHECK(near(air.shown->at[0], still[0], 0.5f) && near(air.shown->at[1], still[1], 0.5f));
    // In so many frames, evenly.
    air.until(149.0f);
    air.moment.frame = 150.0f;
    for (int i = 1; i <= 12; ++i) {
        air.step();
        CHECK(near(air.round(), i < 10 ? 45.0f - 4.0f * static_cast<float>(i) : 5.0f, 0.1f));
    }
}

void testSavageWolfGoesItsWay() {
    constexpr float kLooksAlong = -std::numbers::pi_v<float> / 2.0f;  // along x
    const tox2::WolfWay& way = cameraOfTheList()->wolf;
    const auto near = [](float a, float b) { return std::fabs(a - b) < 0.1f; };
    // Up to the cut he is where the fight was, and so he is in the pose, which has a motion of its own.
    CHECK(!way.placeAt(tox2::kWolfStrikes, 49.0f, kLooksAlong) && !way.placeAt(147u, 100.0f, kLooksAlong));
    const auto first = way.placeAt(tox2::kWolfStrikes, way.cut, kLooksAlong);
    CHECK(first && near(first->at[0], -600.0f) && near(first->at[1], 0.0f) && near(first->at[2], 0.0f) &&
          near(first->facing, kLooksAlong));
    const auto aside = way.placeAt(tox2::kWolfStrikes, 68.0f, kLooksAlong);
    CHECK(aside && near(aside->at[0], -120.0f) && near(aside->at[2], -300.0f));
    const auto falls = way.placeAt(tox2::kWolfStrikes, 110.0f, kLooksAlong);
    CHECK(falls && near(falls->at[1], 300.0f) && near(std::fabs(falls->facing), -kLooksAlong));
    // The last dash goes through the opponent, who is at 0, and ends beyond them. Whatever way he looked.
    for (const float turn : {0.0f, 1.0f, -2.5f, 3.0f}) {
        const auto from = way.placeAt(tox2::kWolfFinish, 0.0f, kLooksAlong + turn);
        const auto to = way.placeAt(tox2::kWolfFinish, 50.0f, kLooksAlong + turn);
        CHECK(from && to && near(from->at[0], -to->at[0]) && near(from->at[2], -to->at[2]));
        CHECK(near(std::hypot(to->at[0], to->at[2]), 600.0f) && near(to->at[0], 600.0f * std::cos(turn)));
        CHECK(near(tox2::wrapTurn(to->facing - kLooksAlong - turn), 0.0f));
    }
    // All strikes together are the whole, with and without the taps, and only the finish can be the last one.
    for (std::uint32_t taps = 0; taps <= tox2::kMostWolfTaps; ++taps) {
        tox2::MysticHits hits;
        std::uint32_t damage = 0;
        bool low = false;
        const auto strikes = [&](std::uint32_t motion, float frame) {
            damage += hits.next(tox2::kSavageWolf.percent, way.share(motion, frame, low), 2500u, 950u - damage);
        };
        const auto dashes = [&] {
            for (int i = 0; i < 18; ++i) strikes(tox2::kWolfStrikes, 72.0f);
            for (std::uint32_t i = 0; i < taps; ++i) strikes(tox2::kWolfTaps + i, 7.0f);
        };
        dashes();
        strikes(tox2::kWolfFinish, 6.0f);
        CHECK(damage < 950u - 50u);
        strikes(tox2::kWolfFinish, 92.0f);
        CHECK(damage == 950u);
        // The ending for few HP takes as much, and more of it at the end.
        hits = {};
        damage = 0;
        low = true;
        dashes();
        strikes(tox2::kWolfLowFinish, 6.0f);
        CHECK(damage < 950u * 60u / 100u);
        strikes(tox2::kWolfLowFinish, 80.0f);
        const std::uint32_t before = damage;
        strikes(tox2::kWolfLowFinish, 160.0f);
        CHECK(damage - before == 950u * 20u / 100u || damage - before == 950u * 20u / 100u + 1u);
        strikes(tox2::kWolfLowFinish, 170.0f);
        CHECK(damage == 950u);
    }
    CHECK(tox2::wolfEndsLow(250u, 1000u) && !tox2::wolfEndsLow(251u, 1000u) && tox2::wolfEndsLow(1u, 1000u));
    // That ending: the same dash, then up over the place where it took him, round to the opponent, and he stays there.
    float height = 0.0f;
    for (float frame = 0.0f; frame < 200.0f; frame += 1.0f) {
        const auto place = way.placeAt(tox2::kWolfLowFinish, frame, kLooksAlong);
        const auto finish = way.placeAt(tox2::kWolfFinish, frame, kLooksAlong);
        CHECK(place && finish);
        if (!place || !finish) continue;
        if (frame < 95.0f) CHECK(place->at == finish->at && place->facing == finish->facing);
        CHECK(std::fabs(place->at[1] - height) < 32.0f);  // in one go
        height = place->at[1];
        if (frame >= 147.0f)
            CHECK(near(std::fabs(tox2::wrapTurn(place->facing - kLooksAlong)), std::numbers::pi_v<float>));
    }
    CHECK(height > 600.0f && height < 700.0f);
}

// The pose over his shoulder, then a cut to the middle of the field, and from there one ride that nobody's way changes.
void testSavageWolfRide() {
    Burst fury(145);
    const auto shots = [](std::uint32_t motion) { return shotsOfTheList(tox2::kSavageWolf.attack, motion); };
    // Also after a burst, whose level stays noted for the rest of the fight.
    for (const tox2::MotionShots& line : cameraOfTheList()->shots)
        for (std::uint32_t level = 0; level <= 3u && line.arte == tox2::kSavageWolf.attack; ++level)
            CHECK(cameraOfTheList()->shotsOf(line.arte, line.motion, level) == &line);
    fury.moment.shots = shots(tox2::kWolfStrikes);
    fury.until(49.0f);
    CHECK(near(fury.shown->distance, 400.0f, 2.0f) && near(std::abs(fury.round()), 60.0f, 0.5f));
    fury.moment.frame = 50.0f;
    fury.step();
    CHECK(near(fury.shown->at[0], 0.0f) && near(fury.shown->at[1], 90.0f) && near(fury.shown->at[2], 0.0f));
    CHECK(near(fury.shown->distance, 1000.0f) && near(fury.round(), -40.0f, 0.1f));
    const float facing = fury.moment.facing;
    fury.moment.at = {300.0f, 200.0f, -300.0f};
    fury.moment.facing += 2.0f;
    for (float frame = 51.0f; frame < 251.0f; frame += 1.0f) {
        fury.moment.frame = frame;
        fury.step();
    }
    const auto round = [&] { return tox2::wrapTurn(fury.shown->yaw - facing) / kDegree; };
    CHECK(near(round(), 40.0f, 0.5f) && near(fury.shown->distance, 850.0f, 0.5f) && fury.shown->at[0] == 0.0f);
    // A motion without orders goes on with those before it.
    CHECK(shots(tox2::kWolfTaps) != nullptr && shots(tox2::kWolfTaps)->orders.empty());
    fury.moment.shots = shots(tox2::kWolfTaps);
    fury.moment.frame = 0.0f;
    fury.step();
    CHECK(near(round(), 40.4f, 0.3f));
    fury.moment.shots = shots(tox2::kWolfFinish);
    for (int i = 0; i < 40; ++i) {
        fury.moment.frame = static_cast<float>(i);
        fury.step();
    }
    CHECK(near(round(), 120.0f, 0.5f) && near(fury.shown->distance, 750.0f, 0.5f));
    CHECK(near(fury.shown->pitch, 0.0f, 0.001f));
}

// The ending for few HP: the picture goes up with him, stops, and then looks down at the opponent, all without a cut.
void testSavageWolfLowRide() {
    Burst fury(145);
    const auto shots = [](std::uint32_t motion) { return shotsOfTheList(tox2::kSavageWolf.attack, motion); };
    const float facing = fury.moment.facing;
    fury.moment.shots = shots(tox2::kWolfStrikes);
    fury.until(449.0f);
    fury.moment.shots = shots(tox2::kWolfLowFinish);
    CameraView before = *fury.shown;
    float highest = 0.0f;
    for (float frame = 0.0f; frame < 220.0f; frame += 1.0f) {
        const auto place = cameraOfTheList()->wolf.placeAt(tox2::kWolfLowFinish, frame, facing);
        fury.moment.frame = frame;
        fury.moment.at = place->at;
        fury.moment.facing = place->facing;
        fury.step();
        const CameraView& now = *fury.shown;
        CHECK(std::hypot(now.at[0] - before.at[0], now.at[1] - before.at[1], now.at[2] - before.at[2]) < 100.0f);
        CHECK(std::fabs(tox2::wrapTurn(now.yaw - before.yaw)) < 12.0f * kDegree);
        CHECK(std::fabs(now.distance - before.distance) < 60.0f && std::fabs(now.pitch - before.pitch) < 0.16f);
        if (frame == 129.0f) highest = now.at[1];
        if (frame > 131.0f && frame < 146.0f) CHECK(now.at[1] <= highest + 40.0f);
        before = now;
    }
    CHECK(highest > 500.0f && near(fury.shown->at[1], 200.0f, 5.0f) && near(fury.shown->distance, 900.0f, 5.0f));
    CHECK(near(fury.shown->pitch, -40.0f * kDegree, 0.01f));
    // Where the fight is counts, and not where he looks now.
    const float x = -fury.shown->at[0] * std::sin(facing) - fury.shown->at[2] * std::cos(facing);
    CHECK(near(x, 150.0f, 5.0f) && near(tox2::wrapTurn(fury.shown->yaw - facing) / kDegree, -120.0f, 1.0f));
}

void testSavageWolfTaps() {
    constexpr tox2::WolfTapRule kRule{.open = 5, .hammers = 3, .even = 1};
    tox2::WolfTaps taps;
    const auto frame = [&](bool held, bool lands) { taps.frame(held, lands, kRule); };
    const auto frames = [&](int count, bool held = false) {
        for (int i = 0; i < count; ++i) frame(held, false);
    };
    frame(true, false);  // the button that is down from the start is no tap
    frame(true, true);
    CHECK(taps.taps() == 0u);
    frames(20);
    frame(true, false);  // before the strike
    frames(3);
    frame(false, true);
    CHECK(taps.taps() == 0u);
    frames(3);
    frame(true, false);  // the fourth frame after it
    CHECK(taps.taps() == 1u);
    frames(1);
    frame(true, false);  // one for each strike
    CHECK(taps.taps() == 1u);
    frames(20);
    frame(false, true);
    frames(4);
    frame(true, false);  // too late
    CHECK(taps.taps() == 1u);
    frames(20);
    frame(true, true);  // together with it
    CHECK(taps.taps() == 2u);
    frames(20);
    for (int i = 0; i < 40; ++i) frame(i % 3 < 1, i % 20 == 13);  // hammering
    CHECK(taps.taps() == 2u);
    for (int i = 0; i < 5; ++i) {
        frames(20);
        frame(true, true);
    }
    CHECK(taps.taps() == tox2::kMostWolfTaps);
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
    testBurstShots();
    testBurstFollowsHim();
    testBurstInTheAir();
    testSavageWolfGoesItsWay();
    testSavageWolfRide();
    testSavageWolfLowRide();
    testSavageWolfTaps();
    std::printf("duel camera tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
