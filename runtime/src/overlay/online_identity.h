#pragma once

// What two PCs need in common to fight each other online: a program built from the same sources, and a game whose
// battle tables are the same. Only numbers that stand for them go to the other PC, and the host's Versus build when the
// other one has made a different one.

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "overlay/online_lobby.h"

namespace tox2 {

// A number that stands for the names and the contents of `paths`. A folder stands for all files in it, but for
// the list of what a fight loads ahead (core/load_list.h). One that does not exist counts too: the other PC may have
// it.
std::uint64_t hashPaths(const std::vector<std::filesystem::path>& paths);

struct OnlineIdentity {
    std::uint64_t program = 0;
    OnlineContent content;
};

// Reads all of it, which takes a tenth of a second or so; any thread. `costumes` are those this PC offers, `build` is
// the bytes of its Versus build.
OnlineIdentity readOnlineIdentity(const CostumeCatalog& costumes, std::vector<std::uint8_t> build);

}  // namespace tox2
