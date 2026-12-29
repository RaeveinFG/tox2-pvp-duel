#pragma once

// TP as the super meter of a duel (RaeveinFG, 2026-12-27), without any access to the game, so the unit tests can run
// it.
//
// Both players start a match with kStartTp and keep what is left in the bar from round to round. Only what is in
// kMeterIncome fills it: the game gives TP for many more things, by skills, taunts and revives, and none of that counts
// in a duel. Only heavy artes and mystic artes cost TP. The numbers are in core/meter_numbers.h.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

#include "core/meter_numbers.h"
#include "core/versus_rules.h"

namespace tox2 {

// What an arte costs that has no line in kHeavyArtes, by its TP in the game it comes from.
constexpr std::uint32_t priceByOwnGame(std::uint32_t tp) {
    if (tp < 24u) return 0u;
    if (tp < 30u) return 25u;
    if (tp < 40u) return 30u;
    return tp < 50u ? 40u : 50u;
}

// What an arte costs in a duel. `own_tp`: its TP in the game it comes from, for a guest without lines in the list.
constexpr std::uint32_t priceOfArte(std::uint32_t arte, bool listed, std::uint32_t own_tp) {
    if (!listed) return priceByOwnGame(own_tp);
    const auto line = std::ranges::find(kHeavyArtes, arte, [](const ArtePrice& price) { return price.arte; });
    return line == kHeavyArtes.end() ? 0u : line->tp;
}

// Whether the TP that a hit of this attack takes and gives count in a duel.
constexpr bool stealsTp(std::uint32_t attack) {
    constexpr std::uint32_t kSoulAbsorption = 0x4cbu;
    return kSoulAbsorptionSteals && attack == kSoulAbsorption;
}

// Whether a fighter who has changed sides with the opponent has dodged an attack by it. That is so for Jude's Snap
// Pivot, which the game only starts when a hit meets him in his step back, and for whoever gets past on foot while the
// other one attacks. Many artes jump over the opponent too, and that is no dodge. `action` and `attack`: what the
// fighter does. `since_attack`: how many frames ago the opponent was last in an attack.
inline constexpr std::uint32_t kLongAgo = 600;
constexpr bool isPerfectDodge(std::uint32_t action, std::uint32_t attack, std::uint32_t since_attack) {
    constexpr std::uint32_t kSnapPivot = 0xbbu;
    constexpr std::uint32_t kJustNow = 18u;  // as long as it takes to change sides
    if (isAttacking(action)) return attack == kSnapPivot;
    return since_attack <= kJustNow;
}

enum class MeterSource : std::uint8_t {
    Hit,
    BlockedHit,
    Arte,
    BlockedArte,
    HardKnockdown,
    PerfectDodge,
    BeingHit,
    Stolen,  // from the opponent, by an arte that does that
};
inline constexpr std::size_t kMeterSources = 8;

// How a bar is filled for practice.
enum class MeterFill : std::uint8_t {
    Never,    // as in a match
    AtStart,  // full at the start and after every reset
    Always,
};

class SuperMeter {
public:
    // The game works out the most TP of a fighter a little after they have appeared. A bar that starts full follows
    // that number for so many frames.
    static constexpr std::uint32_t kSettles = 30;

    // What came in and went out since the last round, in quarters of a TP, and how often.
    struct Report {
        struct Line {
            std::uint32_t times = 0;
            std::uint32_t quarters = 0;
        };
        std::array<Line, kMeterSources> in{};
        Line heavy{};
        Line mystic{};
        Line robbed{};
        Line held_back{};            // what the game wanted to give on its own, in whole TP
        std::uint32_t started = 0;   // TP at the start
        std::uint32_t frames = 0;    // in which the players fought
        std::uint32_t ready_at = 0;  // the frame of those with enough for a mystic arte for the first time; 0: never
    };

    [[nodiscard]] constexpr std::uint32_t tp() const { return quarters_ / kQuarters; }
    [[nodiscard]] constexpr bool pays(std::uint32_t tp) const { return tp <= this->tp(); }
    // What the arte before it has cost does not count (RaeveinFG, 2026-12-27: 200 TP flat).
    [[nodiscard]] constexpr bool paysMystic() const { return tp() >= kMysticArteTp; }

    // Once per frame. `full`: the most TP of this fighter. `open`: the players fight.
    constexpr void frame(std::uint32_t full, MeterFill fill, bool open) {
        const bool fills = fill == MeterFill::Always || (fill == MeterFill::AtStart && settles_ > 0u);
        if (settles_ > 0u) --settles_;
        quarters_ = fills ? full * kQuarters : std::min(quarters_, full * kQuarters);
        if (!open) return;
        ++report_.frames;
        if (report_.ready_at == 0u && paysMystic()) report_.ready_at = report_.frames;
    }

    // `nth`: for BeingHit, which hit of the combo it is, from 1.
    constexpr void gain(MeterSource source, std::uint32_t full, std::uint32_t nth = 1) {
        add(source, income(source, nth), full);
    }
    // An arte of the opponent's that takes TP away, and what its user gets.
    constexpr void steal(std::uint32_t tp, std::uint32_t full) { add(MeterSource::Stolen, tp * kQuarters, full); }
    constexpr void robbed(std::uint32_t tp) { take(tp, report_.robbed); }
    constexpr void payHeavy(std::uint32_t tp) {
        if (tp != 0u) take(tp, report_.heavy);
    }
    constexpr void payMystic() { take(tp() + 1u, report_.mystic); }
    constexpr void holdBack(std::uint32_t tp) {
        ++report_.held_back.times;
        report_.held_back.quarters += tp * kQuarters;
    }

    constexpr void start() {
        *this = SuperMeter{};
        quarters_ = kStartTp * kQuarters;
        report_.started = kStartTp;
    }
    constexpr Report takeReport() {
        const Report report = report_;
        report_ = Report{.started = tp()};
        return report;
    }

    static constexpr double inTp(std::uint32_t quarters) { return static_cast<double>(quarters) / kQuarters; }

private:
    static constexpr std::uint32_t kQuarters = 4;

    static constexpr std::uint32_t income(MeterSource source, std::uint32_t nth) {
        const auto quarters = [](double tp) { return static_cast<std::uint32_t>(tp * kQuarters); };
        constexpr const MeterIncome& kIn = kMeterIncome;
        switch (source) {
            case MeterSource::Hit: return quarters(kIn.hit);
            case MeterSource::BlockedHit: return quarters(kIn.blocked_hit);
            case MeterSource::Arte: return quarters(kIn.arte);
            case MeterSource::BlockedArte: return quarters(kIn.blocked_arte);
            case MeterSource::HardKnockdown: return quarters(kIn.hard_knockdown);
            case MeterSource::PerfectDodge: return quarters(kIn.perfect_dodge);
            case MeterSource::BeingHit:
                return quarters(kIn.being_hit[std::min<std::size_t>(std::max(nth, 1u), kIn.being_hit.size()) - 1u]);
            case MeterSource::Stolen: return 0u;
        }
        return 0u;
    }

    constexpr void add(MeterSource source, std::uint32_t quarters, std::uint32_t full) {
        const std::uint32_t before = quarters_;
        quarters_ = std::max(before, std::min(before + quarters, full * kQuarters));
        Report::Line& line = report_.in[static_cast<std::size_t>(source)];
        ++line.times;
        line.quarters += quarters_ - before;
    }
    constexpr void take(std::uint32_t tp, Report::Line& line) {
        const std::uint32_t taken = std::min(tp * kQuarters, quarters_);
        quarters_ -= taken;
        ++line.times;
        line.quarters += taken;
    }

    std::uint32_t quarters_ = 0;
    std::uint32_t settles_ = kSettles;
    Report report_{};
};

}  // namespace tox2
