#pragma once

// A party member's values at a level, worked out like the game's own level-up does: from the character's growth table,
// which the game has in memory. So Versus can put a fighter on any level at once.

#include <cstdint>
#include <optional>
#include <span>

namespace tox2 {

struct LevelStats {
    std::uint32_t exp = 0;  // the total at which the level is reached
    std::uint32_t hp = 0;
    std::uint32_t tp = 0;
    // The six stats in the order of the character record: strength, intelligence, vitality, dexterity, agility, psyche.
    std::uint32_t str = 0;
    std::uint32_t intel = 0;
    std::uint32_t vit = 0;
    std::uint32_t dex = 0;
    std::uint32_t agi = 0;
    std::uint32_t psy = 0;

    bool operator==(const LevelStats&) const = default;
};

// `table` is a growth table: one row for each level with what is gained there. Nullopt when it does not reach `level`.
std::optional<LevelStats> levelStats(std::span<const std::uint8_t> table, std::uint32_t level);

// The growth table of a character (1 Jude .. 9 Ludger) in the game's memory; empty before the game has loaded it.
std::span<const std::uint8_t> growthTable(std::uint32_t character);

}  // namespace tox2
