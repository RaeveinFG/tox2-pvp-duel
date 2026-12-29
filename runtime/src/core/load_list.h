#pragma once

// The list of the files a fight loads ahead for Ludger's side, PRE_RUT_BTL_000.FPSDAT. An effect that is not in it is
// invisible the first time, because its pictures are still on their way, and the game stops at a file in the list that
// does not exist. So the list has to name the effects of exactly the guests who are there: each of them has one of
// their own, the game's with their effects added, and two who are together get both joined.

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace tox2 {

inline constexpr std::string_view kLoadList = "PRE_RUT_BTL_000.FPSDAT";

// Everything in `first`, then what only `second` has. Nothing when one of them is no such list.
std::optional<std::vector<std::uint8_t>> joinLoadLists(std::span<const std::uint8_t> first,
                                                       std::span<const std::uint8_t> second);

}  // namespace tox2
