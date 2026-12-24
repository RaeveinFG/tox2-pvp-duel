#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace tox2 {

inline constexpr std::size_t kArenaSlots = 16;

// Who stands in a slot of the actor table when two players fight each other.
enum class ArenaRole : std::uint8_t {
    Nobody,
    Player,  // one of the two fighters that were picked
    Enemy,   // the game needs an enemy for a battle; a Versus duel has one, out of sight, and it comes with the save
    Doll,    // fights for the player in a slot before it (Elize's Teepo)
};

// `classes` are the first words of the slots. The table holds player 1, player 2 and the enemies in this order, and a
// doll right after its owner, so player 2 is in slot 2 when player 1 brings one. Dolls have a class of their own.
constexpr std::array<ArenaRole, kArenaSlots> arenaRoles(const std::array<std::uint32_t, kArenaSlots>& classes) {
    std::array<ArenaRole, kArenaSlots> roles{};
    std::size_t fighters = 0;
    for (std::size_t slot = 0; slot < kArenaSlots; ++slot) {
        if (classes[slot] == 0) continue;
        if (classes[slot] != classes[0]) {
            roles[slot] = ArenaRole::Doll;
        } else {
            roles[slot] = ++fighters <= 2 ? ArenaRole::Player : ArenaRole::Enemy;
        }
    }
    return roles;
}

}  // namespace tox2
