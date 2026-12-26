#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace tox2 {

// The chase of a guest fighter in a Versus duel, or the link, for one whose folder has the moves for it (RaeveinFG and
// Raven, 2026-12-25). Different artes in one combo put a blue mark on the opponent. The strong attack that hits under
// it starts the link: the opponent is thrown far away and hangs there, the guard button takes the fighter to the other
// side of them, and holding the attack button after an attack that threw them brings the Finisher. Nothing in here
// touches the game. Time is counted in battle frames (60 a second), lengths are in the game's units.
class ChaseLink {
public:
    static constexpr std::uint32_t kMarkArtes = 3;  // different artes that hit in one combo and bring the mark
    // It stays that long, also when the opponent gets free (RaeveinFG, 2026-12-26: "1.5 seconds, just like stun").
    static constexpr std::uint32_t kMarkFrames = 90;
    // The next mark can come so long after a link, and after a mark that nobody used. A round starts without a wait.
    static constexpr std::uint32_t kWaitAfterLink = 1200;
    static constexpr std::uint32_t kWaitAfterMark = 600;
    // How often the guard button warps in one link. After that only hits and the Finisher are left (RaeveinFG,
    // 2026-12-26: "limit the follow-ups to 2, and decrease the damage"; it was three).
    static constexpr std::uint32_t kMostWarps = 2;
    // What hits do in percent, by the warps the link had before them: the longer it goes on, the less is left to gain.
    static constexpr std::array<std::uint32_t, kMostWarps + 1u> kWarpShares{100, 60, 40};
    static_assert(kWarpShares.back() != 0u, "every warp needs its share");
    static constexpr std::uint32_t kStandstill = 32;       // both stand still when the link starts
    static constexpr std::uint32_t kShortStandstill = 20;  // and at every attack in it that throws
    static constexpr std::uint32_t kLinkFrames = 240;      // after that
    // An attack that throws has to be followed up by a warp, the Finisher or another hit. So many frames after it began
    // the link is over if nothing was, and the opponent moves freely (RaeveinFG, 2026-12-26: "about 1 second after
    // pressing L1+X or L1+O").
    static constexpr std::uint32_t kConfirmFrames = 60;
    // What began or was pressed in that time still counts, but the opponent waits for it no longer than this, and for
    // an attack only within its reach: whoever swings at nothing far away has not followed up.
    static constexpr std::uint32_t kConfirmWaits = 45;
    static constexpr float kConfirmReach = 250.0f;  // from middle to middle, along the ground
    // Frames in which the mark is not complete yet, and in which it breaks up.
    static constexpr std::uint32_t kMarkGrows = 12;
    static constexpr std::uint32_t kMarkBreaksUp = 12;
    // The spikes hold the opponent for so many frames at most, and fly apart in so many (RaeveinFG, 2026-12-26: "it was
    // holding people too long", it was two seconds). The Finisher hits in its 43rd.
    static constexpr std::uint32_t kPinFrames = 60;
    static constexpr std::uint32_t kPinFliesApart = 8;

    // Once per battle frame. `hits`: the hits of the combo that is on the opponent now, 0 for none. `artes`: the
    // different artes among them, `newest`: the last one of these.
    void frame(std::uint32_t hits, std::uint32_t artes, std::uint32_t newest = 0) {
        ++now_;
        if (!running()) letGo();
        if (hits == 0u && !running()) {
            used_ = false;
            warps_ = 0;
            before_ = 0;
        }
        // Artes that hit while the next mark has to wait do not count for it either.
        before_ = ready() ? std::min(before_, artes) : artes;
        if (used_ || !ready() || artes < before_ + kMarkArtes) return;
        used_ = true;
        mark_from_ = now_;
        mark_until_ = now_ + kMarkFrames;
        mark_arte_ = newest;
    }

    // An arte hit the opponent. The time of the mark begins with the last hit of the arte that brought it.
    void arteHit(std::uint32_t arte) {
        if (marked() && !running() && arte == mark_arte_) mark_until_ = now_ + kMarkFrames;
    }

    // The attack that can start the link hit the opponent, unblocked. Says whether it did start it.
    bool strongAttackHit() {
        if (!marked() || running()) return false;
        link_from_ = now_ + kStandstill;
        link_until_ = link_from_ + kLinkFrames;
        mark_until_ = link_from_;  // it stays through the standstill and breaks up when they are thrown
        warps_ = 0;
        return true;
    }

    // An attack threw the opponent in the link: both stand still again, and the time of the link with them.
    void standAgain() {
        if (!running() || standsStill()) return;
        still_until_ = now_ + kShortStandstill;
        link_until_ += kShortStandstill;
    }

    // The Finisher hit, one of the two is knocked out, or nothing followed an attack that threw.
    void end() {
        if (running()) link_until_ = now_;
        if (marked()) mark_until_ = now_;
        confirm_until_ = 0;
        letGo();
    }

    // The attack that has just thrown the opponent began `since` frames ago: something has to follow it now. Nobody can
    // do anything while both stand still, so the time is never over before that.
    void waitForFollowUp(std::uint32_t since) {
        if (!running()) return;
        const std::uint32_t left = since < kConfirmFrames ? kConfirmFrames - since : 0u;
        confirm_until_ = std::max({now_ + left, link_from_, still_until_});
    }
    // It did, so the link has the rest of its time.
    void followedUp() { confirm_until_ = 0; }
    // Once per frame, after frame(). `begun`: a warp, the Finisher or an attack is on its way. Ends a link that nobody
    // followed up, and says so.
    bool endUnlessFollowed(bool begun) {
        if (!running() || confirm_until_ == 0u || now_ < confirm_until_ + (begun ? kConfirmWaits : 0u)) return false;
        end();
        return true;
    }

    void warp() {
        if (!hasWarps()) return;
        ++warps_;
        followedUp();
    }
    // Whether the link has a warp left.
    [[nodiscard]] bool hasWarps() const { return running() && warps_ < kMostWarps; }
    // The share of its damage that a hit on the opponent does now, in percent. It goes by the warps until the combo is
    // over, also after the link: otherwise it would pay to wait for its end.
    [[nodiscard]] std::uint32_t damagePercent() const {
        return kWarpShares[std::min<std::size_t>(warps_, kWarpShares.size() - 1u)];
    }

    // Three crossed spikes hold the opponent where they are, on the ground or in the air: at every warp and at the
    // Finisher, until the next hit. It has to come while they do, or the link is over with them.
    void pin() {
        if (!running()) return;
        if (!pinned()) {
            pin_from_ = now_;
            pin_until_ = now_ + kPinFrames;
        }
        confirm_until_ = pin_until_;
    }
    void letGo() {
        if (pinned()) pin_until_ = now_;
    }

    // The two have been put at their starts: no mark and no link, and none before the next combo.
    void reset() {
        *this = ChaseLink{};
        used_ = true;
    }

    [[nodiscard]] bool marked() const { return mark_from_ != 0u && now_ < mark_until_; }
    [[nodiscard]] bool running() const { return link_from_ != 0u && now_ < link_until_; }
    [[nodiscard]] bool standsStill() const { return running() && now_ < std::max(link_from_, still_until_); }
    // For how many frames both have stood still, the one of the hit included: at the start of the link, and at an
    // attack in it that threw. 0 when they don't.
    [[nodiscard]] std::uint32_t stood() const {
        return running() && now_ < link_from_ ? now_ + kStandstill - link_from_ + 1u : 0u;
    }
    [[nodiscard]] std::uint32_t stoodAgain() const {
        return standsStill() && now_ >= link_from_ ? now_ + kShortStandstill - still_until_ + 1u : 0u;
    }
    [[nodiscard]] bool pinned() const { return pin_from_ != 0u && now_ < pin_until_; }
    // Whether the next combo can bring the mark: there is neither mark nor link, and the wait after the last is over.
    [[nodiscard]] bool ready() const { return !marked() && !running() && now_ >= waitUntil(); }
    // The part of that wait that is over, from 0 to 1.
    [[nodiscard]] float waited() const {
        if (now_ >= waitUntil()) return 1.0f;
        const bool after_link = link_from_ != 0u && waitUntil() == link_until_ + kWaitAfterLink;
        const std::uint32_t wait = after_link ? kWaitAfterLink : kWaitAfterMark;
        const std::uint32_t left = std::min(waitUntil() - now_, wait);
        return 1.0f - static_cast<float>(left) / static_cast<float>(wait);
    }

    // For the pictures: how many frames the mark has been there, and for how many it has been breaking up. Nothing once
    // it is gone.
    struct Mark {
        std::uint32_t age = 0;
        std::uint32_t breaking = 0;
        bool operator==(const Mark&) const = default;
    };
    [[nodiscard]] std::optional<Mark> mark() const {
        if (mark_from_ == 0u || now_ >= mark_until_ + kMarkBreaksUp) return std::nullopt;
        return Mark{.age = std::min(now_, mark_until_) - mark_from_,
                    .breaking = now_ < mark_until_ ? 0u : now_ - mark_until_ + 1u};
    }
    // The same for the spikes: how many frames they have been there, and for how many they have been flying apart.
    struct Spikes {
        std::uint32_t age = 0;
        std::uint32_t going = 0;
        bool operator==(const Spikes&) const = default;
    };
    [[nodiscard]] std::optional<Spikes> spikes() const {
        if (pin_from_ == 0u || now_ >= pin_until_ + kPinFliesApart) return std::nullopt;
        return Spikes{.age = std::min(now_, pin_until_) - pin_from_, .going = pinned() ? 0u : now_ - pin_until_ + 1u};
    }
    // The part of the link that is over, from 0 to 1; nothing while there is none or both still stand.
    [[nodiscard]] std::optional<float> spent() const {
        if (!running() || now_ < link_from_) return std::nullopt;
        const std::uint32_t left = std::min(link_until_ - now_, kLinkFrames);
        return static_cast<float>(kLinkFrames - left) / static_cast<float>(kLinkFrames);
    }
    // Frames since the opponent was thrown for the first time.
    [[nodiscard]] std::uint32_t linkAge() const { return running() && now_ >= link_from_ ? now_ - link_from_ : 0u; }

private:
    // A link begins under a mark and ends after it, so of the two waits the one after the link is over later.
    [[nodiscard]] std::uint32_t waitUntil() const {
        return std::max(mark_from_ == 0u ? 0u : mark_until_ + kWaitAfterMark,
                        link_from_ == 0u ? 0u : link_until_ + kWaitAfterLink);
    }

    std::uint32_t now_ = 0;
    std::uint32_t mark_from_ = 0;  // 0: there was none yet
    std::uint32_t mark_until_ = 0;
    std::uint32_t link_from_ = 0;
    std::uint32_t link_until_ = 0;
    std::uint32_t still_until_ = 0;    // for an attack in the link
    std::uint32_t confirm_until_ = 0;  // 0: nothing has to follow
    std::uint32_t pin_from_ = 0;       // 0: there was none yet
    std::uint32_t pin_until_ = 0;
    std::uint32_t mark_arte_ = 0;  // the arte that brought the mark
    std::uint32_t warps_ = 0;      // since the link began
    std::uint32_t before_ = 0;     // artes of the running combo that do not count for the next mark
    bool used_ = false;            // the running combo had its mark
};

// How an attack that throws moves the opponent in a link. They fly away at an even speed for so many frames, and up
// slower and slower until the top. Whoever is thrown up falls again, unless a warp pins them (core/versus_combo.cpp).
// Whoever is thrown along the ground or down onto it slides on, slower and slower, and stands there until the next hit.
struct ChaseThrow {
    float away = 0.0f;
    float up = 0.0f;
    float frames = 0.0f;
    float slides = 0.0f;     // so much further
    bool to_ground = false;  // out of the air down to the ground while they fly
    float down = 0.0f;       // then: how high they were
    bool drops = false;      // faster and faster on the way down, else evenly
    // Whether the link holds them where the way ends. Whoever is thrown up falls again.
    [[nodiscard]] bool stays() const { return up <= 0.0f && !to_ground; }
    // The slide begins with the speed of the flight.
    [[nodiscard]] float slideFrames() const { return away > 0.0f ? 2.0f * slides * frames / away : 0.0f; }
};

// By Ludger's attack numbers: the strong attack and the four that end a string. Ways and times were measured in the
// game the moves come from (2026-12-25).
constexpr std::optional<ChaseThrow> chaseThrow(std::uint32_t attack) {
    switch (attack) {
        case 0x583u:                                                                        // the strong attack
        case 0x4d7u: return ChaseThrow{.away = 510.0f, .frames = 17.0f, .slides = 160.0f};  // the same cut, in a string
        case 0x4dbu: return ChaseThrow{.away = 225.0f, .up = 320.0f, .frames = 25.0f};
        // Out of the air: away and down in a long arc, or steeply down.
        case 0x4e0u:
            return ChaseThrow{.away = 560.0f, .frames = 28.0f, .slides = 110.0f, .to_ground = true, .drops = true};
        case 0x4dfu: return ChaseThrow{.away = 120.0f, .frames = 8.0f, .slides = 82.0f, .to_ground = true};
        default: return std::nullopt;
    }
}

// The two attacks of a string that go up and down. The launch is made of the same clips and throws like them: up from
// the ground, and down out of the air.
inline constexpr std::uint32_t kThrowsUp = 0x4dbu;
inline constexpr std::uint32_t kThrowsDown = 0x4dfu;

// Whether an attack starts a link when the opponent has the mark, besides the launch: the strong attack on the ground,
// and in the air the break attack that came from the button of the strong attacks. At the end of a string it does not
// (RaeveinFG, 2026-12-25), so that a link never starts by accident.
constexpr bool startsChase(std::uint32_t attack, bool strong) {
    return attack == 0x583u || (attack == 0x4e0u && strong);
}

// A throw under way.
struct ChaseFlight {
    ChaseThrow by;
    std::array<float, 2> direction{};  // along the ground, x and z, of length 1
    float done = 0.0f;                 // frames of it that are over
    bool on = false;                   // the link moves them, not the game
    bool stays = false;                // and holds them where the way ends

    // The speed in the coming frame, which is `frames` frames long (less than one in slow motion), in units a second:
    // x, y, z. It covers exactly the way of the throw.
    std::array<float, 3> step(float frames) {
        constexpr float kFramesPerSecond = 60.0f;
        if (frames <= 0.0f) return {};
        const float from = done, to = done + frames;
        done = to;
        const float end = by.frames + by.slideFrames();
        if (from >= end && !stays) on = false;
        // What part of the way is over at a time: evenly, slower and slower until it stands, or faster and faster.
        const auto even = [](float time, float whole) {
            return whole > 0.0f ? std::clamp(time / whole, 0.0f, 1.0f) : 1.0f;
        };
        const auto slowing = [&](float time, float whole) {
            const float left = 1.0f - even(time, whole);
            return 1.0f - left * left;
        };
        const auto dropping = [&](float time, float whole) { return even(time, whole) * even(time, whole); };
        const auto flies = [&](const auto& part) { return part(to, by.frames) - part(from, by.frames); };
        const float slid = slowing(to - by.frames, by.slideFrames()) - slowing(from - by.frames, by.slideFrames());
        const float along = by.away * flies(even) + (by.slides > 0.0f ? by.slides * slid : 0.0f);
        const float up = by.up * flies(slowing) - by.down * (by.drops ? flies(dropping) : flies(even));
        const float speed = kFramesPerSecond / frames;
        return {direction[0] * along * speed, up * speed, direction[1] * along * speed};
    }
};

// The warp and the Finisher can follow so many frames after such a hit: in the 26th frame of the clip whose hit is in
// the 14th.
inline constexpr float kOpenAfterThrow = 12.0f;

// The warp: where the fighter arrives, seen from the opponent, and where the Finisher begins.
inline constexpr float kWarpBehind = 70.0f;  // from middle to middle
inline constexpr float kWarpBelow = 50.0f;   // lower than an opponent in the air
inline constexpr float kFinisherAhead = 185.0f;
inline constexpr float kFinisherAbove = 5.0f;
// Frames after the start of the attack: the script starts four frames after it, and she cannot be seen from its tenth
// to its twentieth.
inline constexpr std::uint32_t kWarpArrives = 18u;
inline constexpr std::uint32_t kFinisherArrives = 1u;
// From then on the opponent is pinned: the tenth frame of the script, in which she is gone.
inline constexpr std::uint32_t kWarpPins = 14u;

// `from` leads from the fighter to the opponent, in x and z. The warp goes through them, the Finisher stays on the
// fighter's side. Whoever stands in the same spot goes along z.
inline std::array<float, 3> chasePlace(const std::array<float, 3>& opponent, const std::array<float, 2>& from,
                                       float ground, bool finisher) {
    const float distance = std::sqrt(from[0] * from[0] + from[1] * from[1]);
    const float x = distance > 1.0f ? from[0] / distance : 0.0f, z = distance > 1.0f ? from[1] / distance : 1.0f;
    const float away = finisher ? -kFinisherAhead : kWarpBehind;
    const float height = opponent[1] - ground;
    constexpr float kInTheAir = 20.0f;
    const float up = height < kInTheAir ? 0.0f : std::max(height + (finisher ? kFinisherAbove : -kWarpBelow), 0.0f);
    return {opponent[0] + x * away, ground + up, opponent[2] + z * away};
}

// Whether a press of the guard button can start the warp now: whenever she can do something, and out of an attack from
// the frame on in which the next one may follow; but not out of another warp.
constexpr bool canWarp(std::uint32_t action, bool window_open, bool warps) {
    constexpr std::uint32_t kStanding = 3u, kLanding = 9u, kAttack = 0x12u;
    return (action >= kStanding && action <= kLanding) || (action == kAttack && window_open && !warps);
}

}  // namespace tox2
