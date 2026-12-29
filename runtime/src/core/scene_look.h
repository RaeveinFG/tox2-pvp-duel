#pragma once

// How the picture looks while a guest's mystic arte is shown, without any access to the game, so the unit tests can run
// it. The list is "scene-look.txt" in the guest's folder; the numbers in it are those of their own game.
//
// It is only for the eyes: nothing in here belongs to the state of the fight.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <istream>
#include <sstream>
#include <string>
#include <vector>

#include "render/picture_look.h"

namespace tox2 {

// From a frame of a motion on, something goes to a value and is there after so many frames.
struct SceneLookOrder {
    enum class What : std::uint8_t { Glow, Again, Size };
    std::uint32_t motion = 0;
    float frame = 0.0f;
    What what = What::Glow;
    float value = 0.0f;
    float frames = 0.0f;
};
struct SceneLookList {
    std::array<PictureGlow, PictureLook::kGlows> glows{};
    std::vector<SceneLookOrder> orders;  // those of a motion in the order of their frames
};

// "glow WIDTH RED GREEN BLUE STRENGTH", as often as there are glows, and "at MOTION FRAME glow|again|size VALUE
// FRAMES". Everything else is left out.
inline SceneLookList readSceneLook(std::istream& file) {
    SceneLookList list;
    std::size_t glows = 0;
    for (std::string text; std::getline(file, text);) {
        std::istringstream words(text);
        std::string kind;
        if (!(words >> kind)) continue;
        if (kind == "glow" && glows < list.glows.size()) {
            PictureGlow glow;
            if (words >> glow.width >> glow.color[0] >> glow.color[1] >> glow.color[2] >> glow.strength)
                list.glows[glows++] = glow;
        } else if (kind == "at") {
            SceneLookOrder order;
            std::string what;
            if (!(words >> order.motion >> order.frame >> what >> order.value >> order.frames)) continue;
            if (what != "glow" && what != "again" && what != "size") continue;
            order.what = what == "glow"    ? SceneLookOrder::What::Glow
                         : what == "again" ? SceneLookOrder::What::Again
                                           : SceneLookOrder::What::Size;
            list.orders.push_back(order);
        }
    }
    std::ranges::stable_sort(list.orders, {}, &SceneLookOrder::frame);
    return list;
}

class SceneLook {
public:
    // Once per frame of the arte, with the time of the motion that it is in.
    PictureLook frame(const SceneLookList& list, std::uint32_t motion, float frame) {
        const bool goes_on = motion == motion_ && frame >= frame_;
        const float since = goes_on ? frame - frame_ : std::max(frame, 1.0f);
        for (Value* const value : {&glow_, &again_, &size_}) value->move(since);
        for (const SceneLookOrder& order : list.orders) {
            if (order.motion != motion || order.frame > frame || (goes_on && order.frame <= frame_)) continue;
            Value& value = order.what == SceneLookOrder::What::Glow    ? glow_
                           : order.what == SceneLookOrder::What::Again ? again_
                                                                       : size_;
            value.go(order.value, order.frames);
        }
        motion_ = motion;
        frame_ = frame;
        PictureLook look{.glows = list.glows, .again = again_.now, .size = size_.now};
        for (PictureGlow& glow : look.glows) glow.strength *= glow_.now;
        return look;
    }

private:
    struct Value {
        float now = 0.0f;
        float goal = 0.0f;
        float left = 0.0f;  // frames
        void go(float to, float frames) {
            goal = to;
            left = frames;
            if (frames <= 0.0f) now = to;
        }
        void move(float frames) {
            if (left <= 0.0f) return;
            now += (goal - now) * std::min(frames / left, 1.0f);
            left -= frames;
        }
    };
    std::uint32_t motion_ = 0;  // none: no arte has begun
    float frame_ = 0.0f;
    Value glow_, again_, size_{.now = 1.0f, .goal = 1.0f};
};

// How dark the whole map gets while Yuri's mystic arte runs, so that its light stands out (RaeveinFG, 2026-12-27). The
// fighters and the effects keep their light.
class DarkField {
public:
    // Whether his bursts do the same. RaeveinFG looks first how it is in his own game.
    static constexpr bool kForBursts = false;

    // Once per frame of the fight. `shown`: it runs.
    constexpr void frame(bool shown) {
        constexpr float kComes = 1.0f / 10.0f, kGoes = 1.0f / 20.0f;  // per frame
        strength_ = std::clamp(strength_ + (shown ? kComes : -kGoes), 0.0f, 1.0f);
    }
    [[nodiscard]] constexpr bool shown() const { return strength_ > 0.0f; }
    // What the colours of the place are multiplied with: a dark blue at night.
    [[nodiscard]] constexpr std::array<float, 3> color() const {
        constexpr std::array kNight{0.15f, 0.19f, 0.34f};
        std::array<float, 3> color{};
        for (std::size_t i = 0; i < color.size(); ++i) color[i] = 1.0f - strength_ * (1.0f - kNight[i]);
        return color;
    }

private:
    float strength_ = 0.0f;
};

// The same soft light for the mystic artes of the cast, which have no list (RaeveinFG, 2026-12-27). No trails: their
// scenes cut from one camera to the next, and the picture before a cut would shine through the one after it.
class CastLook {
public:
    // Once per frame of the fight. `shown`: such a scene runs.
    constexpr PictureLook frame(bool shown) {
        constexpr float kComes = 1.0f / 20.0f, kGoes = 1.0f / 40.0f;  // per frame
        strength_ = std::clamp(strength_ + (shown ? kComes : -kGoes), 0.0f, 1.0f);
        PictureLook look{.glows = {PictureGlow{.width = 1.5f, .color = {1.0f, 1.0f, 1.0f}, .strength = 0.35f},
                                   PictureGlow{.width = 7.0f, .color = {0.3f, 0.6f, 1.0f}, .strength = 0.9f}}};
        for (PictureGlow& glow : look.glows) glow.strength *= strength_;
        return look;
    }

private:
    float strength_ = 0.0f;
};

}  // namespace tox2
