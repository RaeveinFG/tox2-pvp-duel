#pragma once

// Bytes made small for a trip to another PC (zlib).

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace tox2 {

std::vector<std::uint8_t> packBytes(std::span<const std::uint8_t> bytes);

// What packBytes() made small. Nothing when `packed` is damaged or stands for more than `most` bytes, so that another
// PC cannot fill this one's memory.
std::optional<std::vector<std::uint8_t>> unpackBytes(std::span<const std::uint8_t> packed, std::size_t most);

}  // namespace tox2
