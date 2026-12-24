#pragma once

// What a character is like in Versus, apart from level, gear and looks, which come with the pick. A save brings its own
// characters: those who have not joined yet know nothing at all. So that everyone fights with the same ones, also
// somebody who has just started the game, a character's record is taken back to how the game first makes it and then
// given what is listed in versus_fighters.cpp.

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace tox2 {

// The bytes of a character's record that Versus replaces: all but the container at its end.
inline constexpr std::size_t kFighterRecordBytes = 0x6fa0;

// The artes a character has on the arte button (neutral, up, side, down) until the player picks others. `weapon` counts
// only for Ludger: 0 dual swords, 1 hammer, 2 guns, 3 Chromatus.
std::array<std::uint16_t, 4> firstArtes(std::uint32_t character, std::size_t weapon);

// `record` holds kFighterRecordBytes of a character's record, whatever save it is from; afterwards it is the same for
// every save. `artes` are the attack numbers of all the character's artes. The level is left at 1 and the name and the
// addresses inside the record are not touched.
void makeVersusFighter(std::span<std::uint8_t> record, std::span<const std::uint16_t> artes);

}  // namespace tox2
