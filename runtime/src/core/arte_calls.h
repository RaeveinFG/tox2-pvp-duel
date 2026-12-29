#pragma once

// The arte a player uses now, for its name next to their life bar (RaeveinFG, 2026-12-27). It belongs to the fight and
// not to the overlay, so both PCs of an online match show the same.

#include <algorithm>
#include <cstdint>

namespace tox2 {

struct ArteCall {
    static constexpr std::uint32_t kStays = 40;  // so many frames of the fight after the arte its name is still there,
    static constexpr std::uint32_t kFades = 20;  // and so many it takes to go

    std::uint32_t arte = 0;  // by Ludger's numbers for a guest (ludgerNumber()); 0: none
    std::uint32_t age = 0;   // frames since it began
    std::uint32_t over = 0;  // frames since it ended, 0 while it runs
    bool by_motion = false;  // done with its real motion and not with a shortcut

    // Once per frame of the fight. `runs`: the player is still in the attack that this arte began.
    constexpr void frame(bool runs) {
        if (arte == 0) return;
        ++age;
        if (!runs || over != 0) ++over;
        if (over >= kStays + kFades) *this = {};
    }
    // The next arte takes the place at once.
    constexpr void begins(std::uint32_t number, bool with_motion) {
        *this = {.arte = number, .by_motion = with_motion};
    }

    // How strongly the name shows, from 0 to 1. Each new one comes within a few frames, also when it follows another.
    [[nodiscard]] constexpr float strength() const {
        constexpr std::uint32_t kComes = 4;
        const auto part = [](std::uint32_t of, std::uint32_t all) {
            return static_cast<float>(of) / static_cast<float>(all);
        };
        if (arte == 0) return 0.0f;
        return over > kStays ? part(kStays + kFades - over, kFades) : part(std::min(age + 1u, kComes), kComes);
    }

    bool operator==(const ArteCall&) const = default;
};

// That of `player` in the running duel; none outside of one. Any thread.
ArteCall versusArteCall(std::uint32_t player);

}  // namespace tox2
