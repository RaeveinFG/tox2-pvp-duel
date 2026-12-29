#pragma once

// Mystic artes in a duel (RaeveinFG's spec, 2026-12-27): 200 TP and nothing else, out of an arcane arte that has hit,
// once in a combo, for the same share of a full HP bar whoever is hit.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace tox2 {

// What the one it is for shows between the hits, where the game has them stand in their stance (RaeveinFG, 2026-12-27).
// The hits bring their own motions. The numbers are motions that every fighter has.
enum class SceneMotion : std::uint32_t {
    Falls = 0x12,    // for a scene without ground
    Stunned = 0x1a,  // sways
    Tired = 603,     // out of breath, as the loser between two rounds
};

struct MysticArte {
    std::uint32_t character = 0;
    std::uint32_t attack = 0;
    std::uint32_t percent = 0;  // what all of its hits together take of the opponent's full HP
    std::uint32_t out_of = 0;   // the only arte it follows; 0: every arcane arte that has no other one for itself
    SceneMotion opponent = SceneMotion::Tired;
};

// Whoever is not in here has none. Ludger never gets one: his needs the transformation, which stays out of Versus.
inline constexpr std::array kMysticArtes{
        MysticArte{.character = 1, .attack = 0x427, .percent = 38},                   // Jude, Final Fury
        MysticArte{.character = 1, .attack = 0x701, .percent = 38, .out_of = 0x6a8},  // Meteor Storm, out of Maxwell
        MysticArte{.character = 2, .attack = 0x47a, .percent = 38},                   // Milla
        MysticArte{.character = 3, .attack = 0x47c, .percent = 38},                   // Alvin
        MysticArte{.character = 4, .attack = 0x47e, .percent = 38},                   // Elize
        MysticArte{.character = 5, .attack = 0x480, .percent = 38},                   // Rowen
        MysticArte{.character = 6, .attack = 0x482, .percent = 38},                   // Leia
        MysticArte{.character = 7, .attack = 0x4c6, .percent = 38},                   // Gaius
        // Muzet, Event Horizon: a black hole
        MysticArte{.character = 8, .attack = 0x4c1, .percent = 38, .opponent = SceneMotion::Falls},
};

// How high somebody hangs in the air who falls in a scene, by how long they have: they rise and stay there.
constexpr float sceneHeight(std::uint32_t frames) {
    constexpr float kHeight = 95.0f;  // a body is 170 tall
    constexpr float kRise = 75.0f;    // frames
    const float left = 1.0f - std::min(static_cast<float>(frames) / kRise, 1.0f);
    return kHeight * (1.0f - left * left);
}

// The one that `character` has out of the arte `running`.
constexpr const MysticArte* mysticArteOf(std::uint32_t character, std::uint32_t running) {
    const MysticArte* found = nullptr;
    for (const MysticArte& arte : kMysticArtes) {
        if (arte.character != character) continue;
        if (arte.out_of == running) return &arte;
        if (arte.out_of == 0u) found = &arte;
    }
    return found;
}
constexpr const MysticArte* mysticArte(std::uint32_t attack) {
    for (const MysticArte& arte : kMysticArtes)
        if (arte.attack == attack) return &arte;
    return nullptr;
}

// For how long the arte button has been down while an arte runs that a mystic arte comes out of. A tap must not bring
// one, only holding it for 1 to 1.5 seconds, for every fighter (RaeveinFG, 2026-12-27). The press that brought the arte
// counts when it is kept down. Part of the fight's state.
class MysticHold {
public:
    // The shorter of the two times, because some of those artes hardly run for longer.
    static constexpr std::uint32_t kFrames = 60;

    // Once per frame of the fight.
    constexpr void frame(bool held, bool runs) { frames_ = held && runs ? std::min(frames_ + 1u, kFrames) : 0u; }
    [[nodiscard]] constexpr bool longEnough() const { return frames_ == kFrames; }
    [[nodiscard]] constexpr bool counts() const { return frames_ != 0u; }

private:
    std::uint32_t frames_ = 0;
};

// Whether the AC of both players wait while a mystic arte is shown.
inline constexpr bool kAcWaitsForMysticArte = true;

// The hits of one mystic arte, and what they have taken so far.
class MysticHits {
public:
    // What the next hit takes, with `share` of the arte's power, which 1 is all of. `full`: the full HP of whoever is
    // hit, `hp` what they have left. Nobody is knocked out before the last hit, since the scene goes on with both.
    constexpr std::uint32_t next(std::uint32_t percent, float share, std::uint32_t full, std::uint32_t hp) {
        // The shares add up to 1 only about, in floating point.
        constexpr float kNearlyAll = 0.999f;
        done_ = std::min(done_ + share, 1.0f);
        const bool last = done_ >= kNearlyAll;
        const std::uint32_t whole = full * percent / 100u;
        const std::uint32_t due = last ? whole : static_cast<std::uint32_t>(static_cast<float>(whole) * done_);
        const std::uint32_t damage = due - std::min(due, taken_);
        taken_ = std::max(due, taken_);
        return last ? damage : std::min(damage, hp - std::min(hp, 1u));
    }

    // What the hits that did not reach have left, once, when the scene is over. Nothing if none of them did.
    constexpr std::uint32_t rest(std::uint32_t percent, std::uint32_t full) {
        const std::uint32_t whole = full * percent / 100u;
        const std::uint32_t missing = done_ > 0.0f ? whole - std::min(whole, taken_) : 0u;
        *this = MysticHits{};
        return missing;
    }

private:
    float done_ = 0.0f;
    std::uint32_t taken_ = 0;
};

// Where the two stand when the scene is over, x and z. It leaves them where its own place had them, even far outside of
// the arena. So they stand as at the start of a round: around the spot where they fought, each on their side of it.
inline std::array<std::array<float, 2>, 2> placesAfterScene(const std::array<float, 2>& a,
                                                            const std::array<float, 2>& b) {
    constexpr float kHalfWay = 250.0f;     // half the distance at the start
    constexpr float kFromMiddle = 700.0f;  // the spot is no further from the middle; the arena ends at 1,000
    std::array<float, 2> spot{(a[0] + b[0]) / 2.0f, (a[1] + b[1]) / 2.0f}, way{b[0] - a[0], b[1] - a[1]};
    const float far = std::sqrt(spot[0] * spot[0] + spot[1] * spot[1]);
    const float gap = std::sqrt(way[0] * way[0] + way[1] * way[1]);
    if (far > kFromMiddle)
        for (float& axis : spot) axis *= kFromMiddle / far;
    way = gap > 1.0f ? std::array{way[0] / gap, way[1] / gap} : std::array{-1.0f, 0.0f};
    return {{{spot[0] - way[0] * kHalfWay, spot[1] - way[1] * kHalfWay},
             {spot[0] + way[0] * kHalfWay, spot[1] + way[1] * kHalfWay}}};
}

}  // namespace tox2
