// The camera of a chase (core/chase_camera.h): what the links ask for, the two views, and the way back.

#include "core/chase_camera.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <numbers>
#include <optional>

#include "core/chase_look.h"

namespace {

using tox2::CameraFighter;
using tox2::CameraView;
using tox2::ChaseCamera;
using tox2::ChaseFlight;
using tox2::ChaseLink;
using tox2::ChaseShot;
using tox2::DuelCamera;
using Kind = tox2::ChaseShot::Kind;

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
constexpr float kUp = 320.0f;
constexpr float kDown = -320.0f;

CameraFighter at(float x, float z, float y = 0.0f) {
    return {.at = {x, y, z}, .radius = 45.0f, .height = 170.0f, .running = false};
}

// Two fighters `gap` apart around a middle, the line between them turned by `angle`.
std::array<CameraFighter, 2> pair(float gap, float angle, float y_first = 0.0f, float y_second = 0.0f) {
    const float x = std::sin(angle) * gap / 2.0f, z = std::cos(angle) * gap / 2.0f;
    return {at(120.0f - x, -80.0f - z, y_first), at(120.0f + x, -80.0f + z, y_second)};
}

// The duel's camera and the one of the link, one battle frame at a time.
struct Watch {
    DuelCamera duel;
    CameraView normal;
    ChaseCamera chase;
    std::optional<CameraView> shown;

    void step(const std::array<CameraFighter, 2>& fighters, const ChaseShot& shot = {}) {
        const auto& [a, b] = fighters;
        const float line = std::atan2(b.at[0] - a.at[0], b.at[2] - a.at[2]);
        const CameraView goal = duel.goal(normal, fighters, line, {std::sin(normal.yaw), std::cos(normal.yaw)}, 1.0f);
        normal = duel.move(normal, goal, 1.0f);
        shown = chase.frame(shot, fighters, line, normal, 1.0f);
    }
    void steps(int count, const std::array<CameraFighter, 2>& fighters) {
        for (int i = 0; i < count; ++i) step(fighters);
    }
    [[nodiscard]] CameraView seen() const { return shown.value_or(normal); }
};

bool near(float a, float b, float off = 0.001f) { return std::abs(a - b) <= off; }
bool nearTurn(float a, float b, float off = 0.001f) { return near(tox2::wrapTurn(a - b), 0.0f, off); }

bool same(const CameraView& a, const CameraView& b) {
    return a.at == b.at && a.yaw == b.yaw && a.pitch == b.pitch && a.distance == b.distance;
}

tox2::PicturePoint inPicture(const CameraView& view, const CameraFighter& fighter, float up) {
    const tox2::ChaseView picture{.camera = view, .lens = 45.0f * kDegree, .links = {}, .opponents = {}};
    const std::optional<tox2::PicturePoint> point =
            tox2::inPicture(picture, {fighter.at[0], fighter.at[1] + up, fighter.at[2]});
    CHECK(point.has_value());
    return point.value_or(tox2::PicturePoint{.x = 9.0f, .y = 9.0f});
}

// From the head to the feet, and above the displays.
bool isInside(const CameraView& view, const CameraFighter& fighter) {
    constexpr float kSide = 0.5f * 16.0f / 9.0f;
    constexpr float kDisplays = 0.374f + 0.025f;  // 0.31 / tan(22.5 degrees) / 2, and the shake
    const tox2::PicturePoint feet = inPicture(view, fighter, 0.0f);
    const tox2::PicturePoint head = inPicture(view, fighter, fighter.height);
    return std::abs(feet.x) + fighter.radius * feet.unit < kSide && std::abs(head.x) < kSide && feet.y < kDisplays &&
           head.y > -0.5f;
}

// Whether both heads are below the HP bars on the way back to `normal`. They may be higher when the feet of one are as
// low as they may be, and when they are no lower in the duel's camera itself.
bool headsAreClear(const CameraView& view, const CameraView& normal, const std::array<CameraFighter, 2>& fighters) {
    constexpr float kLens = 0.41421f * 2.0f;  // from a tangent to heights of the picture
    constexpr float kBars = 0.25f / kLens, kDisplays = 0.31f / kLens, kOff = 0.002f;
    float head = 1.0f;
    float feet = -1.0f;
    float usual = 1.0f;
    for (const CameraFighter& fighter : fighters) {
        head = std::min(head, inPicture(view, fighter, fighter.height).y);
        feet = std::max(feet, inPicture(view, fighter, 0.0f).y);
        usual = std::min(usual, inPicture(normal, fighter, fighter.height).y);
    }
    return head > std::min(-kBars, usual) - kOff || feet > kDisplays - kOff;
}

bool secondOnRight(const CameraView& view, const std::array<CameraFighter, 2>& fighters) {
    const auto& [a, b] = fighters;
    return tox2::secondOnRight({b.at[0] - a.at[0], b.at[2] - a.at[2]}, {std::sin(view.yaw), std::cos(view.yaw)});
}

float eyeHeight(const CameraView& view) { return view.at[1] - view.distance * std::sin(view.pitch); }

ChaseShot start(std::size_t player, std::uint32_t frame, float throws) {
    return {.kind = Kind::Start, .player = player, .frame = frame, .throws = throws};
}
ChaseShot finisher(std::size_t player, std::uint32_t frame) {
    ChaseShot shot{.player = player, .frame = frame, .dark = frame < tox2::kFinisherLightens};
    if (frame < tox2::kFinisherShotEnds) shot.kind = Kind::Finisher;
    return shot;
}

void testWhatTheLinkAsksFor() {
    ChaseLink chase;
    ChaseFlight flight{.by = *tox2::chaseThrow(tox2::kThrowsUp), .on = true};
    const auto shot = [&](std::optional<std::uint32_t> frame_of_finisher = {}, bool cuts_in_link = false) {
        return tox2::chaseShotOf(1u, chase, flight, frame_of_finisher, cuts_in_link);
    };
    const auto frame = [&] { chase.frame(9u, ChaseLink::kMarkArtes); };
    CHECK(shot().kind == Kind::None);
    frame();
    CHECK(chase.marked() && shot().kind == Kind::None);
    // The hit that starts the link, and as long as both stand still.
    CHECK(chase.strongAttackHit());
    for (std::uint32_t i = 1; i <= ChaseLink::kStandstill; ++i) {
        CHECK((shot() == ChaseShot{.kind = Kind::Start, .player = 1u, .frame = i, .throws = kUp}));
        CHECK(shot({}, true).kind == Kind::Start);
        frame();
    }
    CHECK(shot().kind == Kind::None && !shot().dark && chase.running() && chase.stood() == 0u);
    CHECK(shot({}, true).kind == Kind::None);

    // A later throw makes both stand still again, for a shorter time, and cuts only when that is on.
    for (int i = 0; i < 40; ++i) frame();
    chase.standAgain();
    for (std::uint32_t i = 1; i <= ChaseLink::kShortStandstill; ++i) {
        CHECK(shot().kind == Kind::None);
        CHECK((shot({}, true) == ChaseShot{.kind = Kind::Throw, .player = 1u, .frame = i, .throws = kUp}));
        frame();
    }
    CHECK(shot({}, true).kind == Kind::None && chase.stoodAgain() == 0u && chase.running());

    // Where the hit throws them: down only when it is steep.
    flight.by = *tox2::chaseThrow(tox2::kThrowsDown);
    flight.by.down = 57.0f;
    CHECK(shot().throws == -57.0f);
    flight.by = *tox2::chaseThrow(0x4e0u);
    flight.by.down = 57.0f;
    CHECK(shot().throws == 0.0f);
    flight.by = *tox2::chaseThrow(0x583u);
    CHECK(shot().throws == 0.0f);

    // The Finisher: from the frame on in which she is in front of the opponent.
    CHECK(shot(0u).kind == Kind::None && !shot(0u).dark);
    CHECK(shot(1u).kind == Kind::None && !shot(1u).dark);
    chase.pin();
    CHECK(shot(1u).kind == Kind::Finisher && shot(1u).frame == 1u && shot(1u).dark);
    chase.end();  // it hit
    CHECK(shot(44u).kind == Kind::Finisher && shot(50u).kind == Kind::Finisher && shot(50u).dark);
    CHECK(shot(51u).kind == Kind::None && shot(51u).dark && shot(78u).dark && !shot(79u).dark);
}

// The close view, for both players, from all sides, on the ground and in the air.
void testCloseView() {
    for (const float angle : {0.0f, 37.0f, 90.0f, 120.0f, 200.0f, 301.0f}) {
        for (const float gap : {96.0f, 161.0f, 240.0f}) {
            for (const float height : {0.0f, 57.0f, 200.0f}) {
                for (const std::size_t player : {0u, 1u}) {
                    for (const float throws : {kUp, 0.0f, kDown}) {
                        const auto fighters = pair(gap, angle * kDegree, player == 0u ? height * 1.2f : height,
                                                   player == 0u ? height : height * 1.2f);
                        Watch watch;
                        watch.steps(100, fighters);
                        const bool order = secondOnRight(watch.normal, fighters);
                        const CameraView before = watch.normal;
                        constexpr std::array kDistances{1100.0f, 790.0f, 550.0f, 470.0f, 470.0f};
                        for (std::uint32_t frame = 1; frame <= ChaseLink::kStandstill; ++frame) {
                            watch.step(fighters, start(player, frame, throws));
                            CHECK(watch.shown.has_value());
                            const CameraView view = watch.seen();
                            CHECK(view.distance == kDistances[std::min<std::size_t>(frame - 1u, 4u)]);
                            CHECK(secondOnRight(view, fighters) == order);
                            CHECK(eyeHeight(view) > 30.0f);
                            const bool down = throws < 0.0f && height > 20.0f;
                            const float wanted = throws > 0.0f ? 10.0f : down ? -20.0f : 5.0f;
                            CHECK(near(view.pitch, wanted * kDegree));
                            CHECK(near(std::abs(tox2::wrapTurn(view.yaw - watch.normal.yaw)), 60.0f * kDegree, 0.02f));
                            if (frame < 4u) continue;
                            for (const CameraFighter& fighter : fighters) CHECK(isInside(view, fighter));
                            // Thrown down, both are at the top, and their heads leave room for the HP bars, unless the
                            // feet of one are as low as they may be. The shake comes on top.
                            constexpr float kLens = 0.82843f, kShake = 0.025f;
                            const auto& [a, b] = fighters;
                            const float head = std::min(inPicture(view, a, a.height).y, inPicture(view, b, b.height).y);
                            const float feet = std::max(inPicture(view, a, 0.0f).y, inPicture(view, b, 0.0f).y);
                            CHECK(!down || head > -0.2f / kLens - kShake || feet > 0.31f / kLens - kShake);
                            // Whoever hits is in front.
                            CHECK(inPicture(view, fighters[player], 90.0f).depth <
                                  inPicture(view, fighters[1u - player], 90.0f).depth);
                        }
                        // The duel's camera has stood where it was.
                        CHECK(same(watch.normal, before) || near(watch.normal.distance, before.distance, 2.0f));
                    }
                }
            }
        }
    }
}

// Afterwards the view goes back without a cut while the opponent flies.
void testWayBackFromTheStart() {
    for (const float throws : {kUp, 0.0f}) {
        auto fighters = pair(161.0f, 90.0f * kDegree);
        Watch watch;
        watch.steps(100, fighters);
        for (std::uint32_t frame = 1; frame <= ChaseLink::kStandstill; ++frame)
            watch.step(fighters, start(0u, frame, throws));
        ChaseFlight flight{.by = *tox2::chaseThrow(throws > 0.0f ? tox2::kThrowsUp : 0x583u),
                           .direction = {1.0f, 0.0f},
                           .on = true};
        CameraView before = watch.seen();
        int frames = 0;
        bool wide = false;
        while (frames < 200) {
            const std::array<float, 3> speed = flight.step(1.0f);
            for (std::size_t i = 0; i < 3u; ++i) fighters[1].at[i] += speed[i] / 60.0f;
            watch.step(fighters);
            ++frames;
            const CameraView view = watch.seen();
            CHECK(std::abs(tox2::wrapTurn(view.yaw - before.yaw)) < 4.0f * kDegree);
            CHECK(std::abs(view.pitch - before.pitch) < 1.3f * kDegree);
            CHECK(std::abs(view.distance - before.distance) < 90.0f);
            for (std::size_t i = 0; i < 3u; ++i) CHECK(std::abs(view.at[i] - before.at[i]) < 60.0f);
            CHECK(eyeHeight(view) > 30.0f);
            for (const CameraFighter& fighter : fighters) {
                const tox2::PicturePoint hips = inPicture(view, fighter, 85.0f);
                CHECK(std::abs(hips.x) < 0.5f * 16.0f / 9.0f && std::abs(hips.y) < 0.5f);
            }
            CHECK(headsAreClear(view, watch.normal, fighters));
            // By then it has backed off most of the way.
            if (frames == 14) wide = view.distance > 470.0f + 0.7f * (watch.normal.distance - 470.0f);
            before = view;
            if (!watch.shown) break;
        }
        CHECK(wide);
        CHECK(frames > 35 && frames < 80);
        CHECK(same(watch.seen(), watch.normal));
    }
}

void testFinisher() {
    for (const float height : {0.0f, 320.0f}) {
        for (const std::size_t player : {0u, 1u}) {
            for (const float angle : {90.0f, 250.0f}) {
                auto fighters = pair(tox2::kFinisherAhead, angle * kDegree, height, height);
                Watch watch;
                watch.steps(120, fighters);
                const bool order = secondOnRight(watch.normal, fighters);
                // In the first frame the game still has her where she came from, on the same line.
                Watch late = watch;
                auto before_that = fighters;
                for (std::size_t i = 0; i < 3u; i += 2u)
                    before_that[player].at[i] += 2.2f * (fighters[player].at[i] - fighters[1u - player].at[i]);
                late.step(before_that, finisher(player, 1u));
                watch.step(fighters, finisher(player, 1u));
                const CameraView first = watch.seen();
                for (std::size_t i = 0; i < 3u; ++i) CHECK(near(late.seen().at[i], first.at[i], 0.1f));
                CHECK(nearTurn(late.seen().yaw, first.yaw));
                CHECK(near(first.pitch, -40.0f * kDegree) && first.distance == 565.0f);
                CHECK(near(first.at[1], height + 113.0f, 0.1f));
                CHECK(near(std::abs(tox2::wrapTurn(first.yaw - watch.normal.yaw)), 25.0f * kDegree, 0.02f));
                CHECK(secondOnRight(first, fighters) == order);
                for (const CameraFighter& fighter : fighters) CHECK(isInside(first, fighter));
                // The opponent is in front.
                CHECK(inPicture(first, fighters[1u - player], 90.0f).depth <
                      inPicture(first, fighters[player], 90.0f).depth);
                // It stands still although she comes closer and rises.
                for (std::uint32_t frame = 2; frame < tox2::kFinisherShotEnds; ++frame) {
                    const std::array<float, 2> way{fighters[1u - player].at[0] - fighters[player].at[0],
                                                   fighters[1u - player].at[2] - fighters[player].at[2]};
                    fighters[player].at[0] += way[0] * 0.012f;
                    fighters[player].at[1] += 1.0f;
                    fighters[player].at[2] += way[1] * 0.012f;
                    watch.step(fighters, finisher(player, frame));
                    CHECK(same(watch.seen(), first));
                }
                // Then back, in about 45 frames. Her hit takes her up again, and the view follows.
                CameraView before = first;
                std::uint32_t frame = tox2::kFinisherShotEnds;
                for (; frame < 200u && watch.shown; ++frame) {
                    if (frame < tox2::kFinisherShotEnds + 12u) fighters[player].at[1] += 8.0f;
                    watch.step(fighters, finisher(player, frame));
                    const CameraView view = watch.seen();
                    CHECK(headsAreClear(view, watch.normal, fighters));
                    CHECK(std::abs(view.at[1] - before.at[1]) < 60.0f);
                    CHECK(std::abs(tox2::wrapTurn(view.yaw - before.yaw)) < 3.0f * kDegree);
                    CHECK(std::abs(view.pitch - before.pitch) < 1.3f * kDegree);
                    // From a high throw the duel's camera is far away, and it goes there by 16 percent a frame.
                    CHECK(std::abs(view.distance - before.distance) < 95.0f);
                    before = view;
                }
                CHECK(frame - tox2::kFinisherShotEnds > 30u && frame - tox2::kFinisherShotEnds < 65u);
            }
        }
    }
}

void testDarkness() {
    const auto fighters = pair(tox2::kFinisherAhead, 90.0f * kDegree);
    Watch watch;
    watch.steps(50, fighters);
    CHECK(watch.chase.light() == 1.0f);
    watch.step(fighters, start(0u, 1u, kUp));
    CHECK(watch.chase.light() == 1.0f);
    float before = 1.0f;
    for (std::uint32_t frame = 1; frame < 120u; ++frame) {
        watch.step(fighters, finisher(0u, frame));
        const float light = watch.chase.light();
        CHECK(light >= 0.35f - 0.0001f && light <= 1.0f && std::abs(light - before) < 0.06f);
        if (frame == 4u) CHECK(near(light, 0.75f, 0.05f));
        if (frame == 10u) CHECK(near(light, 0.45f, 0.05f));
        if (frame >= 12u && frame < tox2::kFinisherLightens) CHECK(near(light, 0.35f));
        if (frame == tox2::kFinisherLightens + 8u) CHECK(near(light, 0.8f, 0.05f));
        if (frame >= tox2::kFinisherLightens + 13u) CHECK(light == 1.0f);
        before = light;
    }
}

// A round's end or a restart in the middle: the duel's camera and the light are back in the same frame.
void testStops() {
    const auto fighters = pair(161.0f, 90.0f * kDegree);
    for (const std::uint32_t frame : {1u, 20u, 60u}) {
        for (const bool from_start : {true, false}) {
            Watch watch;
            watch.steps(50, fighters);
            for (std::uint32_t i = 1; i <= frame; ++i)
                watch.step(fighters, !from_start                   ? finisher(0u, i)
                                     : i <= ChaseLink::kStandstill ? start(0u, i, 0.0f)
                                                                   : ChaseShot{});
            CHECK(watch.shown.has_value());
            watch.chase.stop();
            CHECK(watch.chase.light() == 1.0f);
            watch.step(fighters);
            CHECK(!watch.shown);
        }
    }
    // An attack that never gets on: the view goes back by itself, and does not cut again.
    Watch watch;
    watch.steps(50, fighters);
    for (int i = 0; i < 120; ++i) watch.step(fighters, finisher(0u, 40u));
    CHECK(watch.shown.has_value());
    for (int i = 0; i < 70; ++i) watch.step(fighters, finisher(0u, 40u));
    CHECK(!watch.shown);
    // The next one cuts as always, also out of the way back.
    watch.step(fighters);
    watch.step(fighters, start(0u, 1u, 0.0f));
    CHECK(watch.shown && watch.shown->distance == 1100.0f);
    for (int i = 0; i < 5; ++i) watch.step(fighters);
    CHECK(watch.shown.has_value());
    watch.step(fighters, finisher(0u, 1u));
    CHECK(watch.shown && watch.shown->distance == 565.0f);
}

// Something else has taken the picture: from there it comes back as it does after a cut.
void testComesBackFromOthers() {
    const auto fighters = pair(300.0f, 60.0f * kDegree);
    Watch watch;
    watch.steps(50, fighters);
    CHECK(!watch.shown);
    CameraView other = watch.normal;
    other.yaw = tox2::wrapTurn(other.yaw + 60.0f * kDegree);
    other.distance = 350.0f;
    watch.chase.comeBackFrom(other, watch.normal);
    watch.step(fighters);
    CHECK(watch.shown && std::abs(watch.shown->distance - other.distance) < 60.0f);
    CHECK(std::abs(tox2::wrapTurn(watch.shown->yaw - other.yaw)) < 4.0f * kDegree);
    watch.steps(150, fighters);
    CHECK(!watch.shown);
}

// Whatever is shown, the duel's camera goes its own way: the sticks work relative to it.
void testDuelCameraGoesOn() {
    auto fighters = pair(161.0f, 60.0f * kDegree);
    Watch with, without;
    for (std::uint32_t i = 1; i < 400u; ++i) {
        fighters[1].at[0] += std::sin(static_cast<float>(i) * 0.05f) * 9.0f;
        fighters[0].at[2] += std::cos(static_cast<float>(i) * 0.03f) * 7.0f;
        const std::uint32_t frame = i % 150u;
        with.step(fighters, frame > 0u && frame <= 32u     ? start(i % 2u, frame, kUp)
                            : frame >= 60u && frame < 145u ? finisher(i % 2u, frame - 59u)
                                                           : ChaseShot{});
        without.step(fighters);
        CHECK(same(with.normal, without.normal));
        CHECK(!without.shown);
    }
}

void testSameSpot() {
    const std::array<CameraFighter, 2> fighters{at(10.0f, 10.0f), at(10.0f, 12.0f)};
    Watch watch;
    watch.steps(20, pair(161.0f, 90.0f * kDegree));
    watch.steps(5, fighters);
    watch.step(fighters, start(1u, 6u, kUp));
    CHECK(watch.shown && nearTurn(watch.shown->yaw, watch.normal.yaw) && std::isfinite(watch.shown->at[1]));
    watch.step(fighters, finisher(1u, 2u));
    CHECK(watch.shown && nearTurn(watch.shown->yaw, watch.normal.yaw));
}

}  // namespace

int main() {
    testWhatTheLinkAsksFor();
    testCloseView();
    testWayBackFromTheStart();
    testFinisher();
    testDarkness();
    testStops();
    testComesBackFromOthers();
    testDuelCameraGoesOn();
    testSameSpot();
    std::printf("chase camera tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
