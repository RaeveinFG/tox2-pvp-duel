#pragma once

// The weapons and costumes the Versus character select offers looks of, read from the player's own game files while the
// runtime runs: which there are, who uses them, and their names in the language of that install.

#include <cstdint>
#include <filesystem>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace tox2 {

class GameArchive;

struct GameWeapon {
    std::uint32_t number = 0;  // the low bits of the item id 0x01xxxxxx
    // Who uses it: a character id (1 Jude .. 9 Ludger, his dual swords), 10 for Ludger's hammers, 11 for his guns.
    std::uint32_t list = 0;
    bool first = false;  // the one its user starts the game with
    std::string name;
    std::string picture;  // the file with its picture in the game's item menu, without the ending

    bool operator==(const GameWeapon&) const = default;
};

struct GameCostume {
    std::uint32_t item = 0;       // the full item id
    std::uint32_t hair = 0;       // the hair that comes with it, 0 when the character keeps their own
    std::uint32_t character = 0;  // the only one who can wear it
    std::uint32_t dlc = 0;        // the DLC pack it is from, 0 for the base game
    std::string name;
    bool left_out = false;  // Versus does not offer it, see isLeftOutOfVersus()

    bool operator==(const GameCostume&) const = default;
};

// The weapons in the game's item list `items` (an .ITMDB file), in its order, named from the string table `strings`.
std::vector<GameWeapon> readWeaponItems(std::span<const std::uint8_t> items, std::span<const std::uint8_t> strings);
// The costumes in an item list, those of one character only: the suits everybody can wear are left out. `dlc` is the
// pack the list is from. A character's own outfit comes first in the base game's.
std::vector<GameCostume> readCostumeItems(std::span<const std::uint8_t> items, std::span<const std::uint8_t> strings,
                                          std::uint32_t dlc = 0);

// Whether a text about an outfit, in any language of the game, means that Versus leaves the outfit out: there is no
// swimwear in Versus, for no character (RaeveinFG, 2026-12-25). Only the character select asks. The game itself, its
// story and the player's packs keep all of their costumes.
bool isLeftOutOfVersus(std::string_view text);

// The game's own names are written for a list of everybody's items: `Jude "Yuri" Costume`, "Pajamas (Ludger)". On a
// fighter's own page only "Yuri" and "Pajamas" are left.
std::string shortCostumeName(const std::string& name);

// All weapons and costumes of an install; empty when its files cannot be read.
std::vector<GameWeapon> loadGameWeapons(const std::filesystem::path& usrdir);
std::vector<GameWeapon> loadGameWeapons(GameArchive& archive);
// `dlc_dir` holds the installed DLC packs, each in a folder with its number as its name. A pack that cannot be read is
// left out: the game quits when a costume's model is missing.
//
// `more` are packs from other places, by their numbers. One of them takes the place of a pack with the same number.
using CostumePacks = std::map<std::uint32_t, std::filesystem::path>;
std::vector<GameCostume> loadGameCostumes(const std::filesystem::path& usrdir, const std::filesystem::path& dlc_dir,
                                          const CostumePacks& more = {});

}  // namespace tox2
