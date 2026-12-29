#pragma once

// The camera of Yuri's burst artes and of his mystic arte, shot by shot as the scripts of his own game move it, without
// any access to the game, so the unit tests can run it. None of his other artes and basic attacks has shots.
//
// It is only for the eyes, like the camera of a chase (core/chase_camera.h), which also brings the picture back to the
// duel's camera afterwards: the sticks and the fight go by the duel's camera all the time, and nothing in here belongs
// to the state of the fight.
//
// The shots are not in here: they are in "camera.txt" in his folder, which the maker writes out of the player's copy of
// that game. Without them the picture keeps the duel's camera.
//
// What their numbers mean: the turn is the direction in which the camera looks, counted from the one in which he looks,
// so 0 is over his shoulder. A tilt above 0 looks down. Lengths are the same as here, he is 180 high in both games.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <istream>
#include <memory>
#include <numbers>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/duel_camera.h"
#include "core/savage_wolf.h"

namespace tox2 {

// One order of a script to its camera.
struct CameraOrder {
    enum class What : std::uint8_t {
        LookAt,       // so far above his feet, so far ahead of him and so far to the side
        Tilt,         // in degrees
        Turn,         // in degrees
        Distance,     // from what it looks at
        FollowsTurn,  // 0: from now on it doesn't turn when he turns
        // From now on so far above the ground and not above his feet, and ahead of him by so many times his height
        // above the ground, which is where he comes down.
        WhereHeLands,
        StaysAsHigh,  // from now on it doesn't follow his height any more
        // From now on it doesn't follow him any more. It looks at the middle of the field, where the mystic arte has
        // taken the fight, and ahead is where he looked at that time.
        Stays,
        Follows,  // it follows him again
        Shake,    // so far to the sides and `ahead` up and down, for `pace` frames
    };
    float frame = 0.0f;  // of the motion, 60 to a second
    What what = What::LookAt;
    float value = 0.0f;
    // Below 1: goes this part of the rest in every frame. From 1 on: is there after so many frames.
    float pace = 0.1f;
    float ahead = 0.0f;
    float swings = 0.0f;  // of a shake
    float side = 0.0f;    // of LookAt
};

// The shots during one motion of an arte.
struct MotionShots {
    std::uint16_t arte = 0;  // by Ludger's number for it
    std::uint16_t motion = 0;
    std::vector<CameraOrder> orders;  // in the order of their frames
    float ends = 0.0f;                // the frame in which the duel's camera comes back
    std::uint8_t level = 0;           // of the burst; some levels share their motion
};

// The numbers of a guest's own game for the artes that take the picture or the place of the fight.
struct GuestCamera {
    std::vector<MotionShots> shots;
    WolfWay wolf;

    // The shots of a burst in a motion, at a level (0: whichever has that motion), or none. The mystic arte has no
    // levels, so its shots count whatever the level of the last burst was.
    [[nodiscard]] const MotionShots* shotsOf(std::uint32_t arte, std::uint32_t motion, std::uint32_t level = 0) const {
        const auto line = std::ranges::find_if(shots, [&](const MotionShots& one) {
            return one.arte == arte && one.motion == motion && (level == 0u || one.level == 0u || one.level == level);
        });
        return line == shots.end() ? nullptr : &*line;
    }
};

// Reads "camera.txt". Everything that is not one of these lines is left out:
//   shots ARTE MOTION LEVEL ENDS   the shots of a motion, ARTE by Ludger's number, in hex. The orders below are
//                                  its own, each with its frame first; what is in brackets may be missing:
//     look FRAME UP PACE AHEAD [SIDE]
//     tilt, turn, distance FRAME VALUE PACE
//     lands FRAME UP PACE AHEAD
//     shake FRAME SIDE PACE UP SWINGS
//     follows_turn FRAME 0 or 1
//     as_high, stays, follows FRAME
//   leg MOTION FROM X Y Z WAY WAY WAY FACING [PULL PULL PULL TURN]   a WolfLeg
//   scale, cut, holds       one number each
//   cut_in, falls, low_holds   two
//   low_shot SHOT EXPLODES     the frames of both
//   taps, parts                the three of WolfTapRule and the six of WolfParts
inline GuestCamera readGuestCamera(std::istream& file) {
    using enum CameraOrder::What;
    struct Kind {
        std::string_view name;
        CameraOrder::What what;
        int least;  // so many numbers after the frame
    };
    static constexpr std::array kKinds{
            Kind{"look", LookAt, 3},       Kind{"tilt", Tilt, 2},          Kind{"turn", Turn, 2},
            Kind{"distance", Distance, 2}, Kind{"shake", Shake, 4},        Kind{"follows_turn", FollowsTurn, 1},
            Kind{"stays", Stays, 0},       Kind{"lands", WhereHeLands, 3}, Kind{"as_high", StaysAsHigh, 0},
            Kind{"follows", Follows, 0},
    };
    GuestCamera camera;
    WolfWay& wolf = camera.wolf;
    for (std::string text; std::getline(file, text);) {
        std::istringstream words(text);
        std::string word;
        if (!(words >> word)) continue;
        if (word == "shots") {
            MotionShots shots;
            std::uint32_t level = 0;
            if (words >> std::hex >> shots.arte >> std::dec >> shots.motion >> level >> shots.ends) {
                shots.level = static_cast<std::uint8_t>(level);
                camera.shots.push_back(std::move(shots));
            }
            continue;
        }
        std::vector<float> numbers;
        for (float number = 0.0f; words >> number;) numbers.push_back(number);
        const auto has = [&](std::size_t count) { return numbers.size() >= count; };
        if (const auto kind = std::ranges::find(kKinds, word, &Kind::name); kind != kKinds.end()) {
            if (camera.shots.empty() || !has(1u + static_cast<std::size_t>(kind->least))) continue;
            CameraOrder order{.frame = numbers[0], .what = kind->what};
            const std::array places{&order.value, &order.pace, &order.ahead,
                                    order.what == Shake ? &order.swings : &order.side};
            for (std::size_t i = 1; i < std::min(numbers.size(), places.size() + 1u); ++i) *places[i - 1u] = numbers[i];
            camera.shots.back().orders.push_back(order);
        } else if (word == "leg" && has(9)) {
            numbers.resize(13);
            wolf.legs.push_back({.motion = static_cast<std::uint32_t>(numbers[0]),
                                 .from = numbers[1],
                                 .at = {numbers[2], numbers[3], numbers[4]},
                                 .way = {numbers[5], numbers[6], numbers[7]},
                                 .facing = numbers[8],
                                 .pull = {numbers[9], numbers[10], numbers[11]},
                                 .turn = numbers[12]});
        } else if (word == "scale" && has(1)) {
            wolf.scale = numbers[0];
        } else if (word == "cut" && has(1)) {
            wolf.cut = numbers[0];
        } else if (word == "holds" && has(1)) {
            wolf.holds = static_cast<std::uint32_t>(numbers[0]);
        } else if (word == "cut_in" && has(2)) {
            wolf.cut_in_from = numbers[0], wolf.cut_in_to = numbers[1];
        } else if (word == "falls" && has(2)) {
            wolf.falls = numbers[0], wolf.low_falls = numbers[1];
        } else if (word == "low_holds" && has(2)) {
            wolf.low_holds_from = numbers[0], wolf.low_holds_to = numbers[1];
        } else if (word == "low_shot" && has(2)) {
            wolf.shot = numbers[0], wolf.explodes = numbers[1];
        } else if (word == "taps" && has(3)) {
            wolf.taps = {.open = static_cast<std::uint32_t>(numbers[0]),
                         .hammers = static_cast<std::uint32_t>(numbers[1]),
                         .even = static_cast<std::uint32_t>(numbers[2])};
        } else if (word == "parts" && has(6)) {
            wolf.parts = {.whole = numbers[0],
                          .low_whole = numbers[1],
                          .strike = numbers[2],
                          .tap = numbers[3],
                          .low_cut = numbers[4],
                          .low_shot = numbers[5]};
        }
    }
    for (MotionShots& shots : camera.shots) std::ranges::stable_sort(shots.orders, {}, &CameraOrder::frame);
    std::ranges::stable_sort(wolf.legs, {}, &WolfLeg::from);
    return camera;
}

// What the picture has to follow in this frame.
struct BurstMoment {
    std::shared_ptr<const MotionShots> shots;  // none: no player is in a motion with shots
    std::size_t player = 0;
    float frame = 0.0f;         // of the motion
    std::array<float, 3> at{};  // the feet of the player
    float ground = 0.0f;        // the height of the ground there
    float facing = 0.0f;        // the camera stands right behind the player at this yaw
};

class BurstCamera {
public:
    // Once per battle frame. `shown`: the view that the picture shows without this one. Gives the view to show instead,
    // if there is one.
    std::optional<CameraView> frame(const BurstMoment& moment, const CameraView& shown, float pictures) {
        if (moment.shots == nullptr || moment.frame >= moment.shots->ends) {
            stop();
            return std::nullopt;
        }
        if (shots_ == nullptr || player_ != moment.player) start(moment, shown);
        if (shots_ != moment.shots || moment.frame < frame_) next_ = 0;
        shots_ = moment.shots;
        frame_ = moment.frame;
        if (follows_turn_)
            behind_ = wrapTurn(behind_ + wrapTurn(moment.facing - behind_) * part(kTurnsWithHim, pictures));
        for (; next_ < shots_->orders.size() && shots_->orders[next_].frame <= frame_; ++next_)
            take(shots_->orders[next_], moment);
        for (Track* const track : {&side_, &up_, &ahead_, &tilt_, &turn_, &distance_}) track->move(pictures);

        const float ahead = stays_ ? *field_ : moment.facing;
        const float sine = sineOf(wrapTurn(ahead));
        const float cosine = cosineOf(wrapTurn(ahead));
        const float yaw = wrapTurn(behind_ + turn_.now);
        const auto [to_side, up] = shake(pictures);
        const std::array<float, 3> at = stays_ ? std::array{0.0f, moment.ground, 0.0f} : moment.at;
        shown_ = {.at = {at[0] - ahead_.now * sine + side_.now * cosine - to_side * cosineOf(yaw),
                         (follows_height_ ? at[1] : as_high_.value_or(moment.ground)) + up_.now + up,
                         at[2] - ahead_.now * cosine - side_.now * sine + to_side * sineOf(yaw)},
                  .yaw = yaw,
                  .pitch = tilt_.now,
                  .distance = distance_.now};
        return shown_;
    }

    // The duel's camera is back, or something else is shown.
    void stop() { *this = BurstCamera{}; }

private:
    static constexpr float kDegree = std::numbers::pi_v<float> / 180.0f;
    // He turns to the opponent by up to 12 degrees a frame, and the opponent is right above him at times. The camera
    // goes round with him as calmly as it does everything else.
    static constexpr float kTurnsWithHim = 0.1f;

    static float part(float share, float pictures) { return std::min(share * pictures, 1.0f); }

    struct Track {
        float now = 0.0f;
        float goal = 0.0f;
        float pace = 0.0f;
        void go(float to, float how) {
            goal = to;
            pace = how;
            if (how == 1.0f) now = to;  // the next order may come in the same picture
        }
        void move(float pictures) {
            if (pace < 1.0f) {
                now += (goal - now) * part(pace, pictures);
                return;
            }
            now += (goal - now) * std::min(pictures / pace, 1.0f);
            pace -= pictures;
            if (pace < 1.0f) go(now = goal, 0.0f);
        }
    };

    // From where the picture is. The shots are mirrored so that the first one is on the side on which the camera
    // stands already: his game has one player to look at, here he can be on either side of the picture.
    void start(const BurstMoment& moment, const CameraView& shown) {
        stop();
        player_ = moment.player;
        shown_ = shown;
        keepsPicture(shown, moment.at, moment.facing);
        tilt_.now = shown.pitch;
        distance_.now = shown.distance;
        const auto first = std::ranges::find(moment.shots->orders, CameraOrder::What::Turn, &CameraOrder::what);
        const bool other_side = first != moment.shots->orders.end() && (first->value < 0.0f) != (turn_.now < 0.0f);
        mirror_ = other_side ? -1.0f : 1.0f;
        for (Track* const track : {&side_, &up_, &ahead_, &tilt_, &turn_, &distance_}) track->go(track->now, 0.0f);
    }

    // From now on the picture goes by the place `at` and the yaw `behind`, but shows the same as in `shown`.
    void keepsPicture(const CameraView& shown, const std::array<float, 3>& at, float behind) {
        behind_ = behind;
        const float sine = sineOf(wrapTurn(behind)), cosine = cosineOf(wrapTurn(behind));
        const float x = shown.at[0] - at[0], z = shown.at[2] - at[2];
        ahead_.now = -x * sine - z * cosine;
        side_.now = x * cosine - z * sine;
        up_.now = shown.at[1] - at[1];
        turn_.now = wrapTurn(shown.yaw - behind);
    }

    // Swings that get smaller, as an idea: what the third number of his game's call means is not known for sure.
    std::array<float, 2> shake(float pictures) {
        if (shaken_ >= shake_.pace) return {};
        const float rest = 1.0f - shaken_ / shake_.pace;
        const float swing = rest * sineOf(wrapTurn(2.0f * std::numbers::pi_v<float> * shake_.swings * (1.0f - rest)));
        shaken_ += pictures;
        return {shake_.value * swing, shake_.ahead * swing};
    }

    void take(const CameraOrder& order, const BurstMoment& moment) {
        switch (order.what) {
            case CameraOrder::What::LookAt:
                up_.go(order.value, order.pace);
                ahead_.go(order.ahead, order.pace);
                side_.go(order.side, order.pace);
                break;
            case CameraOrder::What::Tilt: tilt_.go(-order.value * kDegree, order.pace); break;
            case CameraOrder::What::Turn: {
                const float goal = mirror_ * order.value * kDegree;
                // The first turn after a change of what it goes by takes the short way round.
                if (std::exchange(short_way_, false)) turn_.now = goal + wrapTurn(turn_.now - goal);
                turn_.go(goal, order.pace);
                break;
            }
            case CameraOrder::What::Distance: distance_.go(order.value, order.pace); break;
            case CameraOrder::What::FollowsTurn: follows_turn_ = order.value != 0.0f; break;
            case CameraOrder::What::WhereHeLands:
                if (follows_height_) up_.now += moment.at[1] - moment.ground;
                follows_height_ = false;
                up_.go(order.value, order.pace);
                ahead_.go(order.ahead * (moment.at[1] - moment.ground), order.pace);
                side_.go(0.0f, order.pace);
                break;
            case CameraOrder::What::Stays:
                if (!field_) field_ = moment.facing;
                keepsPicture(shown_, {0.0f, moment.ground, 0.0f}, *field_);
                stays_ = follows_height_ = short_way_ = true;
                follows_turn_ = false;
                mirror_ = 1.0f;
                break;
            case CameraOrder::What::Follows:
                keepsPicture(shown_, moment.at, moment.facing);
                stays_ = false;
                follows_turn_ = follows_height_ = short_way_ = true;
                break;
            case CameraOrder::What::StaysAsHigh:
                follows_height_ = false;
                as_high_ = moment.at[1];
                break;
            case CameraOrder::What::Shake:
                shake_ = order;
                shaken_ = 0.0f;
                break;
        }
    }

    std::shared_ptr<const MotionShots> shots_;  // none: it shows nothing
    std::size_t player_ = 0;
    float frame_ = 0.0f;
    std::size_t next_ = 0;  // the next order of the shots
    float mirror_ = 1.0f;
    bool follows_turn_ = true;
    bool follows_height_ = true;
    bool stays_ = false;
    CameraOrder shake_{.pace = 0.0f};
    float shaken_ = 0.0f;           // for so many frames
    float behind_ = 0.0f;           // the yaw from which the turn counts
    std::optional<float> field_;    // the same for a camera that doesn't follow him, from the first time on
    std::optional<float> as_high_;  // the height that it stays at instead of his
    bool short_way_ = false;        // for the next turn
    CameraView shown_;              // in the last picture
    // What it looks at, from his feet: to his side, up and ahead of him. The angles are those of a CameraView.
    Track side_, up_, ahead_, tilt_, turn_, distance_;
};

// Whose burst has shots now (core/versus_combo.cpp). `frame`: the time of that player's motion.
BurstMoment burstMoment(const std::uint8_t* base, float frame);

}  // namespace tox2
