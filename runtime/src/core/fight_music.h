#pragma once

// The host's side of tox2/fight_music.h: which song a duel gets.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace tox2 {

struct FightSong {
    std::string_view name;   // in the sound bank
    std::uint32_t pack = 0;  // the DLC pack it is in, 0 for the game's own songs
};

// All of them, the game's own ones first.
std::span<const FightSong> fightSongs();

// The song for the random `number`, out of the game's own ones and those of the installed `packs`. The one with the
// index `last` is left out, so that the same song does not come twice in a row.
std::size_t drawFightSong(std::span<const std::uint32_t> packs, std::uint64_t number, std::size_t last);

// The duel that is about to start gets a new song. Online both PCs call this with the same packs and the same `number`,
// the one the fight's random numbers follow from: a costume pack's song is loaded into the game's memory, and where the
// two fights lie in memory has to stay the same.
void chooseFightSong(std::span<const std::uint32_t> packs, std::uint64_t number);
// The same for a duel on one PC, with a number of its own.
void chooseFightSong(std::span<const std::uint32_t> packs);

}  // namespace tox2
