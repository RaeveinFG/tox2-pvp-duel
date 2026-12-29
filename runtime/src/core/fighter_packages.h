#pragma once

// Fighters that come in one file each: mods/yuri.fighter. Such a file is a plain ZIP with
//
//   manifest.json         who it is, and a number that stands for all files in it
//   bin/<file>            their own files, the same as in a folder localvs-<id> (core/guest_fighter.h)
//   hdd/<number>/<file>   a costume pack of theirs, by its number
//
// Nothing of it is unpacked or copied. The file is mounted like a disc image (core/disc_image.h), so a path that goes
// on behind its name, "mods/yuri.fighter/bin/artes.txt", names a file in it for everything that uses core/host_file.h.
//
// The players make these files from their own games. They are never shipped, and no fighter is needed: without the
// folder the game has its own ones.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace tox2 {

inline constexpr const char* kFighterFolder = "mods";

struct FighterPackage {
    std::filesystem::path file;
    std::string id;
    std::string name;
    std::string version;
    std::string content;               // the SHA-256 over all files in it, 64 digits
    std::string own;                   // the same over their own files alone, which make the Roster Sync ID
    std::vector<std::uint32_t> packs;  // the numbers of the costume packs, ascending

    std::filesystem::path files() const { return file / "bin"; }
    std::filesystem::path pack(std::uint32_t number) const { return file / "hdd" / std::to_string(number); }
};
// One that is not taken, and why, for the player to read.
struct RefusedPackage {
    std::string file;
    std::string why;
};
struct FighterPackages {
    std::vector<FighterPackage> ready;  // by their ids
    std::vector<RefusedPackage> refused;
    std::string roster;  // rosterId() of those that are ready
};

// Takes every .fighter and .zip file in `folder` that is whole and made for this game: `game_id` is its title id, empty
// when it is not known. Reads all of each file once, to compare it with its manifest. Call it before guest code runs.
void loadFighterPackages(const std::filesystem::path& folder, std::string_view game_id);
const FighterPackages& fighterPackages();
// Whether they bring costume packs and `folder`, "BLJS10188", is where the game looks for those.
bool fighterPacksBelongTo(std::string_view folder);

// The Roster Sync ID: eight digits that stand for all of `fighters`, their order aside. Two players with the same ones
// see the same digits. Empty without any.
//
// Costume packs do not count, nor does the list of what a fight loads ahead: they change nothing in a fight, and an
// outfit that only one of the players has must not look like another fighter.
std::string rosterId(std::span<const FighterPackage> fighters);
// "Roster Sync ID: C7822603", and with the other player's "Roster Sync ID: C7822603, theirs: none". Everywhere it is
// shown it is called this, so that players can ask each other for it and find it in the log.
std::string rosterText(std::string_view roster, std::optional<std::string_view> theirs = {});

// What the start of the game says about them, a line for those that are there and one for each that was left out.
std::vector<std::string> fighterLines(const FighterPackages& packages);

}  // namespace tox2
