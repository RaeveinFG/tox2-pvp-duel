#pragma once

// Yuri's burst artes, the Divine Wolf in its five elements, and what they go by (RaeveinFG's spec v3, 2026-12-27),
// without any access to the game, so the unit tests can run it.
//
// A burst comes only out of an arte that has hit, with a new press of R2 while that arte still runs: the altered and
// arcane ones that have a burst in kYuriLadder, and Destruction Field. All of them end on the ground, where a burst
// begins. It costs 1 AC like every arte and kBurstTp, and comes once in a combo. It is never an arte to pick. Each has
// three levels, which go by his own HP.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

namespace tox2 {

// The numbers are those of "burst=" in kYuriArtes.
enum class BurstElement : std::uint8_t { Plain = 1, Blaze, Crush, Storm, Flood };
inline constexpr std::uint32_t kBurstElements = 5;

// The order that artes come out of each other in. It only goes forward.
enum class ArteTier : std::uint8_t { Base, Altered, Arcane, Burst };

// An arte of his above the base ones (Azure Blast and Draconian Slash are base ones), by Ludger's number for it, and
// the burst that comes out of it. Destruction Field is in here as well, the one base arte with a burst.
struct ArteOnLadder {
    std::uint16_t arte = 0;
    ArteTier tier = ArteTier::Base;
    std::optional<BurstElement> burst{};
};
// Which artes have one is RaeveinFG's list of 2026-12-27. The ones without leave him in the air, or are meant to have
// none; both stand next to their names. Storm and Flood are the other way round than in his own game, by the same list.
inline constexpr std::array kYuriLadder{
        ArteOnLadder{0x4d2, ArteTier::Base, BurstElement::Blaze},     // Destruction Field
        ArteOnLadder{0x4f8, ArteTier::Altered, std::nullopt},         // Azure Storm, no burst (RaeveinFG, 2026-12-27)
        ArteOnLadder{0x506, ArteTier::Altered, BurstElement::Plain},  // Cerberus Blast
        ArteOnLadder{0x4f9, ArteTier::Altered, BurstElement::Crush},  // Shining Fang Drop
        ArteOnLadder{0x4ff, ArteTier::Altered, BurstElement::Plain},  // Demon Attack
        ArteOnLadder{0x67d, ArteTier::Altered, BurstElement::Blaze},  // Dhaos Blast
        ArteOnLadder{0x4fb, ArteTier::Altered, BurstElement::Storm},  // Shredding Palm
        ArteOnLadder{0x5e6, ArteTier::Altered, std::nullopt},         // Pyre Havoc, in the air
        ArteOnLadder{0x5e7, ArteTier::Altered, BurstElement::Flood},  // Lone Wolf Storm
        ArteOnLadder{0x5ed, ArteTier::Altered, BurstElement::Storm},  // Frigid Blast
        ArteOnLadder{0x504, ArteTier::Altered, BurstElement::Plain},  // Shining Dragon Swarm
        ArteOnLadder{0x5f0, ArteTier::Arcane, BurstElement::Plain},   // Dragon Swarm
        ArteOnLadder{0x502, ArteTier::Arcane, std::nullopt},          // Severing Fang, in the air
        ArteOnLadder{0x507, ArteTier::Arcane, BurstElement::Plain},   // Ghost Wolf
        ArteOnLadder{0x4d3, ArteTier::Arcane, BurstElement::Plain},   // Brutal Fang
        ArteOnLadder{0x5ea, ArteTier::Arcane, BurstElement::Plain},   // Concealed Wave
        // His page names no burst for these four, and that is by design (RaeveinFG, 2026-12-27).
        ArteOnLadder{0x508, ArteTier::Arcane, std::nullopt},         // Azure Wolf Strike
        ArteOnLadder{0x5e8, ArteTier::Arcane, std::nullopt},         // Rending Wolf Charge
        ArteOnLadder{0x5eb, ArteTier::Arcane, std::nullopt},         // Shining Eagle
        ArteOnLadder{0x67c, ArteTier::Arcane, std::nullopt},         // Wailing Blast
        ArteOnLadder{0x509, ArteTier::Arcane, std::nullopt},         // Wailing Havoc, in the air
        ArteOnLadder{0x50b, ArteTier::Arcane, BurstElement::Flood},  // Lone Wolf Charge
        ArteOnLadder{0x5ef, ArteTier::Arcane, BurstElement::Storm},  // Final Gale
};

constexpr const ArteOnLadder* onLadder(std::uint32_t arte) {
    const auto line = std::ranges::find(kYuriLadder, arte, &ArteOnLadder::arte);
    return line == kYuriLadder.end() ? nullptr : &*line;
}
constexpr ArteTier tierOf(std::uint32_t arte) {
    const ArteOnLadder* const line = onLadder(arte);
    return line != nullptr ? line->tier : ArteTier::Base;
}
// The burst out of `arte`; none for another burst.
constexpr std::optional<BurstElement> burstOutOf(std::uint32_t arte) {
    const ArteOnLadder* const line = onLadder(arte);
    return line != nullptr ? line->burst : std::nullopt;
}

// Whether the hits of a burst fill the ailment meters of its element. Crush has so many of the earth that every third
// one turned the opponent to stone: a statue on its feet instead of the knockdown (RaeveinFG, 2026-12-28).
constexpr bool fillsAilments(BurstElement element) { return element != BurstElement::Crush; }

// What a burst costs in TP, and under Tension.
inline constexpr std::uint32_t kBurstTp = 50;
inline constexpr std::uint32_t kTenseBurstTp = 25;

// The level of a burst, by his HP when it starts. In his own game it goes by a gauge that Versus does not have
// (RaeveinFG, 2026-12-27). `full`: the HP of the start of a round; in Training all of his own, so that a bar set to
// less brings the level.
inline constexpr std::uint32_t kLevel2Percent = 50;  // of the full HP, and below
inline constexpr std::uint32_t kLevel3Percent = 30;
constexpr std::uint32_t burstLevel(std::uint32_t hp, std::uint32_t full) {
    const std::uint64_t share = std::uint64_t{hp} * 100u;
    if (share <= std::uint64_t{full} * kLevel3Percent) return 3u;
    return share <= std::uint64_t{full} * kLevel2Percent ? 2u : 1u;
}

// Whether his mystic arte ends the other way that his game has: he shoots up, turns round in the air and fires down at
// the opponent. There it comes when the opponent has few HP; here it goes by his own, which count as they do for the
// levels (RaeveinFG, 2026-12-27).
inline constexpr std::uint32_t kLowEndingPercent = 25;  // of the full HP, and below
constexpr bool wolfEndsLow(std::uint32_t hp, std::uint32_t full) {
    return std::uint64_t{hp} * 100u <= std::uint64_t{full} * kLowEndingPercent;
}

// Whether the rest of a burst reaches an opponent whom the same burst has put into a hard knockdown (RaeveinFG,
// 2026-12-27). In his own game its cuts reach somebody who lies; without this the last ones of the levels 2 and 3 would
// miss after every arte that has had the opponent on the ground before.
inline constexpr bool kBurstReachesItsKnockdown = true;

// Every burst begins with a pose, during which everybody but Yuri stands still, as in his own game.
inline constexpr std::uint32_t kPoseFrames = 40;

// Flood and Crush strike the ground first, and most of a second passes before the water breaks out or he comes down
// from his leap. Whoever stands there meanwhile sways as if they were stunned, so that one sees why they wait for it
// (RaeveinFG, 2026-12-28). It is only the look: the hits hold them for as long as before.
//
// They may start to sway until this many frames after the burst began, and until then no hit breaks in: the light ones
// at the ground are over by then, and the next heavy one has not come yet. 0 for the bursts that do not wait.
constexpr std::uint32_t swaysUntil(BurstElement element) {
    if (element == BurstElement::Flood) return kPoseFrames + 90u;
    return element == BurstElement::Crush ? kPoseFrames + 60u : 0u;
}
inline constexpr std::uint32_t kReelsFirst = 12;  // frames that the first hit shows
// `runs`: the frames since the burst began. `since_hit`: those since the opponent was hit last.
constexpr bool startsToSway(BurstElement element, std::uint32_t runs, std::uint32_t since_hit) {
    return runs < swaysUntil(element) && since_hit >= kReelsFirst && since_hit < runs;
}

// Meanwhile the opponent is drawn in, to where the first strike of all five bursts hits, and stays there until it comes
// (RaeveinFG, 2026-12-27). It is a short thrust at the ground, from 30 to 90 ahead of him.
class BurstPull {
public:
    static constexpr float kAhead = 75.0f;   // whoever is closer stays as close
    static constexpr float kHeight = 20.0f;  // for whoever is higher; still in the air, so that the strike lifts them
    // How long the way there takes. One as long as the pose was too slow (RaeveinFG, 2026-12-27).
    static constexpr std::uint32_t kPullFrames = 15;
    // His motions before the strike: the pose, and the one that he hangs in instead while he is not on the ground.
    static constexpr std::uint32_t kPose = 147, kHangs = 148;
    // From the end of those to the last frame before the strike.
    static constexpr std::uint32_t kThenStrikes = 25;
    static constexpr std::uint32_t kFrames = kPoseFrames + 15u;  // in all, when he is on the ground

    // The place on the ground seen from him, and the height above it.
    struct Place {
        std::array<float, 2> from_him{};
        float height = 0.0f;
    };

    constexpr BurstPull() = default;
    explicit BurstPull(Place from) : from_(from), distance_(std::hypot(from.from_him[0], from.from_him[1])) {}

    // Once per frame of the fight, until they are let go. `motion`: his. False: now.
    constexpr bool frame(std::uint32_t motion) {
        ++frames_;
        if (left_ != 0u) --left_;
        if (motion == kPose || motion == kHangs) left_ = std::max(left_, kThenStrikes);
        return left_ != 0u;
    }
    [[nodiscard]] constexpr Place now() const {
        const float way = std::min(static_cast<float>(frames_) / static_cast<float>(kPullFrames), 1.0f);
        const float share = way * way * (3.0f - 2.0f * way);  // begins and ends softly
        const auto drawn = [share](float at, float to) { return at > to ? at + (to - at) * share : at; };
        const float nearer = distance_ > 0.0f ? drawn(distance_, kAhead) / distance_ : 1.0f;
        return {.from_him = {from_.from_him[0] * nearer, from_.from_him[1] * nearer},
                .height = drawn(from_.height, kHeight)};
    }

private:
    Place from_{};
    float distance_ = 0.0f;
    std::uint32_t frames_ = 0;
    std::uint32_t left_ = kFrames;
};

// Tension: from the kHits-th unblocked hit of a combo on for kFrames, once in a combo.
class Tension {
public:
    static constexpr std::uint32_t kHits = 6;
    static constexpr std::uint32_t kFrames = 180;

    // Once per frame of the fight. `hits`: how many unblocked hits the combo on the opponent has.
    constexpr void frame(std::uint32_t hits) {
        if (hits >= kHits && hits_ < kHits)
            left_ = kFrames;
        else if (left_ != 0u)
            --left_;
        hits_ = hits;
    }
    [[nodiscard]] constexpr bool on() const { return left_ != 0u; }
    [[nodiscard]] constexpr std::uint32_t burstTp() const { return on() ? kTenseBurstTp : kBurstTp; }

private:
    std::uint32_t hits_ = 0;
    std::uint32_t left_ = 0;
};

// The jabs of Yuri's Brutal Fang that come on top of its own four. As in his own game each jab that lands, blocked or
// not, gives one chance: a fresh press of the attack button in the frame of the hit or the five after it adds one more
// jab. At most three in one arte (RaeveinFG, 2026-12-27).
class ExtraJabs {
public:
    static constexpr std::uint32_t kMost = 3;
    static constexpr std::uint32_t kPunches = 2;  // the hits before the first jab
    static constexpr std::uint32_t kTime = 6;     // frames, with the one of the hit

    static constexpr bool counts(std::uint32_t attack) { return attack == 0x4d3u; }  // Ludger's number
    // One of its hits has touched the opponent.
    constexpr void touch() {
        if (++hits_ > kPunches) left_ = kTime;
    }
    // Once per frame of the fight, after its hits. `begins`: any attack of his starts now; `held`: the attack button.
    constexpr void frame(bool begins, bool held) {
        if (begins) hits_ = count_ = left_ = 0u;
        if (held && !held_ && left_ != 0u && count_ < kMost) {
            ++count_;
            left_ = 0u;
        } else if (left_ != 0u) {
            --left_;
        }
        held_ = held;
    }
    [[nodiscard]] constexpr std::uint32_t count() const { return count_; }

private:
    std::uint32_t hits_ = 0;
    std::uint32_t count_ = 0;
    std::uint32_t left_ = 0;
    bool held_ = false;
};

// When a burst comes after its press: right away, or, as in his own game, once the arte lets the next attack out.
enum class BurstStart : std::uint8_t { AtThePress, WhenTheArteLetsGoOn };
inline constexpr BurstStart kBurstStart = BurstStart::WhenTheArteLetsGoOn;
// `lets_go_on`: the arte's window for the next attack is open.
constexpr bool burstMayCome(bool lets_go_on) { return kBurstStart == BurstStart::AtThePress || lets_go_on; }

// For how long a press of R2 brings the burst of an arte that has hit (RaeveinFG, 2026-12-27). It begins anew with
// every hit of that arte that is not blocked. Most artes are over sooner, so it goes on while he is free after them,
// but only as long as the opponent is still held by that combo: a burst never comes out of nothing. Part of the fight's
// state.
class BurstWindow {
public:
    static constexpr std::uint32_t kFrames = 90;  // 1.5 seconds

    // A hit of `arte` (Ludger's number) has landed.
    constexpr void hit(std::uint32_t arte) {
        if (!burstOutOf(arte)) return;
        arte_ = arte;
        left_ = kFrames;
    }
    // Once per frame of the fight, after its hits. `running`: Ludger's number of the attack that runs, 0 for none.
    // `free`: he does as he is told. `holds`: the combo on the opponent goes on.
    constexpr void frame(std::uint32_t running, bool free, bool holds) {
        after_ = running == 0u;
        if (left_ != 0u && (running != 0u ? running == arte_ : free && holds))
            --left_;
        else
            left_ = 0u;
    }
    [[nodiscard]] constexpr std::optional<BurstElement> element() const {
        return left_ != 0u ? burstOutOf(arte_) : std::nullopt;
    }
    // Whether the arte is over, so that the burst comes at once.
    [[nodiscard]] constexpr bool after() const { return left_ != 0u && after_; }

private:
    std::uint32_t arte_ = 0;
    std::uint32_t left_ = 0;
    bool after_ = false;
};

// The last burst that a player has used, and the time until the next one (RaeveinFG, 2026-12-27). Every round and every
// reset in Training begins without one. Part of the fight's state.
class BurstRest {
public:
    static constexpr std::uint32_t kFrames = 600;

    constexpr void begins(BurstElement element) {
        last_ = element;
        left_ = kFrames;
    }
    // Once per frame of the fight. `runs`: his burst itself is still on. The time counts from its end (RaeveinFG,
    // 2026-12-28), or a long burst would use up most of it.
    constexpr void frame(bool runs) {
        if (!runs) left_ -= std::min(left_, 1u);
    }
    [[nodiscard]] constexpr bool over() const { return left_ == 0u; }
    [[nodiscard]] constexpr std::uint32_t left() const { return left_; }
    [[nodiscard]] constexpr std::optional<BurstElement> last() const { return last_; }
    bool operator==(const BurstRest&) const = default;

private:
    std::optional<BurstElement> last_;
    std::uint32_t left_ = 0;
};

// The glyph on the opponent that says which burst a press of R2 brings now (RaeveinFG, 2026-12-27). It comes up and
// stands there for as long as that press counts. When the burst begins it opens, else it fades. Its pictures are in the
// guest's folder (core/cut_in.h), and its times are those of his own game. Part of the fight's state.
class BurstSign {
public:
    static constexpr std::uint32_t kStands = 20;  // it is whole in this frame and waits there
    static constexpr std::uint32_t kEnds = 40;
    static constexpr std::uint32_t kFades = 10;

    // Once per frame of the fight. `offers`: the burst that a press would bring, `begins`: one runs now.
    constexpr void frame(std::optional<BurstElement> offers, bool begins) {
        ++lit_;
        if (offers) {
            if (state_ != State::Up || element_ != *offers) *this = BurstSign{State::Up, *offers};
            age_ = std::min(age_ + 1u, kStands);
        } else if (state_ == State::Up) {
            state_ = begins ? State::Opens : State::Fades;
        } else if (state_ == State::Opens) {
            if (++age_ >= kEnds) *this = BurstSign{};
        } else if (state_ == State::Fades) {
            if (++faded_ >= kFades) *this = BurstSign{};
        }
    }
    [[nodiscard]] constexpr bool shown() const { return state_ != State::None; }
    [[nodiscard]] constexpr BurstElement element() const { return element_; }
    [[nodiscard]] constexpr std::uint32_t age() const { return age_; }  // the frame of the ring
    [[nodiscard]] constexpr std::uint32_t lit() const { return lit_; }  // how long it has been there, for the arrow
    [[nodiscard]] constexpr float strength() const {
        return 1.0f - static_cast<float>(faded_) / static_cast<float>(kFades);
    }
    constexpr BurstSign() = default;

private:
    enum class State : std::uint8_t { None, Up, Opens, Fades };
    constexpr BurstSign(State state, BurstElement element) : state_(state), element_(element) {}

    State state_ = State::None;
    BurstElement element_ = BurstElement::Plain;
    std::uint32_t age_ = 0;
    std::uint32_t lit_ = 0;
    std::uint32_t faded_ = 0;
};

// The press that asks for a burst.
class BurstPress {
public:
    // How long a press waits once the burst may come. The game looks for the next attack in no frame in which a hit
    // holds both still.
    static constexpr std::uint32_t kWaits = 12;

    // R2 with an arte is an altered arte, and Pyre Havoc is meant to follow Destruction Field as well as the burst
    // does. So a press is for a burst once R2 is let go, or has been down for this long without the arte button.
    static constexpr std::uint32_t kDecides = 15;

    // Once per frame of the fight. `held`: R2 is down, `arte`: the arte button is. `open`: BurstWindow is open. The
    // press that made it an altered arte came before that, so it never counts. `may_come`: the time for a burst has
    // come; until then a press stays.
    constexpr void frame(bool held, bool arte, bool open, bool may_come) {
        const bool pressed = held && !held_, arte_pressed = arte && !arte_;
        held_ = held;
        arte_ = arte;
        if (!open || (held && arte_pressed)) {
            left_ = undecided_ = 0;
        } else if (pressed) {
            left_ = 0;
            undecided_ = kDecides;
        } else if (undecided_ != 0u) {
            if (--undecided_ == 0u || !held) {
                undecided_ = 0;
                left_ = kWaits;
            }
        } else if (left_ != 0u && may_come) {
            --left_;
        }
    }
    [[nodiscard]] constexpr bool asks() const { return left_ != 0u; }
    constexpr void taken() { left_ = 0; }

private:
    std::uint32_t left_ = 0;
    std::uint32_t undecided_ = 0;
    bool held_ = false;
    bool arte_ = false;
};

}  // namespace tox2
