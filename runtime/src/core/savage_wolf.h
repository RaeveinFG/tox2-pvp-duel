#pragma once

// Yuri's mystic arte, Savage Wolf Fury, as in his own game: the script there takes the fight to the middle of the
// field, where the opponent stays, and puts him at a new place around them for every strike. Without any access to the
// game, so the unit tests can run it.
//  It comes out of an arcane arte that has hit, with the arte button held for a while (MysticHold in
// core/mystic_arte.h), and not in a combo that has had a burst: that is for either of the two (RaeveinFG, 2026-12-27).
//
// Where he is when, when something happens and how much a strike takes are the numbers of his own game. They are not in
// here but in "camera.txt" in his folder, which the maker writes out of the player's copy of that game
// (readGuestCamera() in core/burst_camera.h). Without them the arte does not start.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <optional>
#include <vector>

#include "core/duel_camera.h"
#include "core/mystic_arte.h"

namespace tox2 {

// Its damage is that of every mystic arte (RaeveinFG's rule).
inline constexpr MysticArte kSavageWolf{.attack = 0x4fa, .percent = 38};

// After it both stand 500 apart as after the mystic artes of the others. false: as in his game, he behind the opponent,
// who has been thrown up. RaeveinFG decides.
inline constexpr bool kSavageWolfEndsApart = true;

// Its motions: the pose and 18 strikes; three more strikes, one for each tap; the last dash with the cut-in and the
// finish.
inline constexpr std::uint32_t kWolfStrikes = 170;
inline constexpr std::uint32_t kWolfTaps = 171;
inline constexpr std::uint32_t kWolfFinish = 174;
inline constexpr std::uint32_t kWolfLowFinish = 175;  // in its place when wolfEndsLow() (core/burst_arte.h)
inline constexpr std::uint32_t kMostWolfTaps = 3;     // RaeveinFG: at most three extras; his game has more

// Where he is from a frame of a motion on. The opponent is at 0, 0, and x is the way in which he looked at the start.
struct WolfLeg {
    std::uint32_t motion = 0;
    float from = 0.0f;
    std::array<float, 3> at{};
    std::array<float, 3> way{};   // in a frame
    float facing = 0.0f;          // in degrees, 90 along x and 0 along z
    std::array<float, 3> pull{};  // what `way` changes by in a frame
    float turn = 0.0f;            // in a frame
};

struct WolfPlace {
    std::array<float, 3> at{};  // from the middle of the field and its ground
    float facing = 0.0f;
};

// Which taps of the attack button bring one more strike each, in frames.
struct WolfTapRule {
    std::uint32_t open = 0;     // a strike that lands lets them count for so long, its own frame included
    std::uint32_t hammers = 0;  // a tap this soon after the last one, or sooner,
    std::uint32_t even = 0;     // counts for nothing if the one before it came as soon, give or take this much
};

// The parts of the damage. `whole` has them all together, `low_whole` with the ending for few HP.
struct WolfParts {
    float whole = 0.0f, low_whole = 0.0f;
    float strike = 0.0f, tap = 0.0f;
    float low_cut = 0.0f, low_shot = 0.0f;  // the last cut and the shot of that ending
};

struct WolfWay {
    std::vector<WolfLeg> legs;  // in the order of their frames
    float scale = 1.0f;         // of the places and ways
    float cut = 0.0f;           // the frame of kWolfStrikes in which the fight is in the middle at once
    // The frames of either finish in which everything stands still, for the cut-in.
    float cut_in_from = 0.0f, cut_in_to = 0.0f;
    // The frame of kWolfFinish, and that of kWolfLowFinish, in which whoever has no HP left falls, still on the ground
    // from the finish. The K.O. counts at once: the game has skills that bring a fighter back in the next frames.
    float falls = 0.0f, low_falls = 0.0f;
    // In between these frames of kWolfLowFinish the opponent stands still, staggered by the last cut. The shot comes
    // long after it, and the stagger is over sooner.
    float low_holds_from = 0.0f, low_holds_to = 0.0f;
    // The frames of kWolfLowFinish in which his shot leaves and from which on a hit is that of the explosion.
    float shot = 0.0f, explodes = 0.0f;
    std::uint32_t holds = 0;  // so many frames from the start, up to the first strike, the opponent stands still
    WolfTapRule taps;
    WolfParts parts;

    // Whether the arte can be played: it takes all of them.
    [[nodiscard]] bool there() const {
        const auto has = [this](std::uint32_t motion) { return std::ranges::contains(legs, motion, &WolfLeg::motion); };
        return has(kWolfStrikes) && has(kWolfFinish) && has(kWolfLowFinish) && cut > 0.0f && cut_in_from > 0.0f &&
               cut_in_to > cut_in_from && falls > cut_in_to && low_falls > cut_in_to && holds != 0u &&
               parts.whole > 0.0f && parts.low_whole > 0.0f;
    }

    // His place in a frame of a motion, or none as long as he is where the fight was. `facing`: how he stood when the
    // arte took the fight to the middle.
    [[nodiscard]] std::optional<WolfPlace> placeAt(std::uint32_t motion, float frame, float facing) const {
        constexpr float kDegree = std::numbers::pi_v<float> / 180.0f;
        const WolfLeg* leg = nullptr;
        for (const WolfLeg& next : legs)
            if (next.motion == motion && next.from <= frame) leg = &next;
        if (leg == nullptr) return std::nullopt;
        std::array<float, 3> way{};
        const float since = frame - leg->from;
        for (std::size_t i = 0; i < 3u; ++i)
            way[i] = (leg->at[i] + leg->way[i] * since + leg->pull[i] * since * (since + 1.0f) * 0.5f) * scale;
        const float sine = sineOf(wrapTurn(facing));
        const float cosine = cosineOf(wrapTurn(facing));
        return WolfPlace{.at = {-way[0] * sine + way[2] * cosine, way[1], -way[0] * cosine - way[2] * sine},
                         .facing = wrapTurn(facing + (leg->facing + leg->turn * since - 90.0f) * kDegree)};
    }

    // The part of the damage that a hit has, by the motion and the frame it comes in. The finish has everything that is
    // left, so that the taps don't raise the whole.
    [[nodiscard]] float share(std::uint32_t motion, float frame, bool low) const {
        const float all = low ? parts.low_whole : parts.whole;
        if (motion >= kWolfTaps && motion < kWolfFinish) return parts.tap / all;
        if (motion < kWolfFinish || frame < cut_in_from) return parts.strike / all;
        if (motion == kWolfFinish || frame >= explodes) return 1.0f;
        return (frame < shot ? parts.low_cut : parts.low_shot) / all;
    }
};

// The taps of the attack button that bring one more strike each: one tap for each strike that lands, and not long after
// it. Whoever just hammers on the button in an even, fast rhythm gets none, as in his game.
class WolfTaps {
public:
    // Once per frame of the arte. `lands`: a strike has landed since the last call.
    constexpr void frame(bool held, bool lands, const WolfTapRule& rule) {
        const bool pressed = held && !held_;
        held_ = held;
        if (lands) open_ = rule.open;
        ++since_press_;
        if (pressed) {
            const std::uint32_t off = since_press_ < before_ ? before_ - since_press_ : since_press_ - before_;
            hammers_ = since_press_ <= rule.hammers && off <= rule.even;
            before_ = since_press_;
            since_press_ = 0;
        }
        if (pressed && open_ != 0u && !hammers_ && taps_ < kMostWolfTaps) {
            ++taps_;
            open_ = 0;
        }
        if (open_ != 0u) --open_;
    }
    [[nodiscard]] constexpr std::uint32_t taps() const { return taps_; }

private:
    bool held_ = true;  // the button may be down already when the arte begins
    bool hammers_ = false;
    std::uint32_t open_ = 0;
    std::uint32_t since_press_ = 1000;
    std::uint32_t before_ = 0;  // from the press before that to the one before
    std::uint32_t taps_ = 0;
};

}  // namespace tox2
