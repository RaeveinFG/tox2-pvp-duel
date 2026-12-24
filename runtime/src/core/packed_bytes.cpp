#include "core/packed_bytes.h"

#include <zlib.h>

namespace tox2 {

namespace {
constexpr std::size_t kSizeBytes = 4;  // the unpacked size in front, low byte first
}  // namespace

std::vector<std::uint8_t> packBytes(std::span<const std::uint8_t> bytes) {
    uLongf size = compressBound(static_cast<uLong>(bytes.size()));
    std::vector<std::uint8_t> packed(kSizeBytes + size);
    for (std::size_t i = 0; i < kSizeBytes; ++i) packed[i] = static_cast<std::uint8_t>(bytes.size() >> (8 * i));
    const int result = compress2(packed.data() + kSizeBytes, &size, bytes.data(), static_cast<uLong>(bytes.size()),
                                 Z_BEST_COMPRESSION);
    if (result != Z_OK) return {};
    packed.resize(kSizeBytes + size);
    return packed;
}

std::optional<std::vector<std::uint8_t>> unpackBytes(std::span<const std::uint8_t> packed, std::size_t most) {
    if (packed.size() < kSizeBytes) return std::nullopt;
    std::size_t expected = 0;
    for (std::size_t i = 0; i < kSizeBytes; ++i) expected |= std::size_t{packed[i]} << (8 * i);
    if (expected == 0 || expected > most) return std::nullopt;
    std::vector<std::uint8_t> bytes(expected);
    uLongf size = static_cast<uLongf>(expected);
    const std::span<const std::uint8_t> content = packed.subspan(kSizeBytes);
    if (uncompress(bytes.data(), &size, content.data(), static_cast<uLong>(content.size())) != Z_OK)
        return std::nullopt;
    if (size != expected) return std::nullopt;
    return bytes;
}

}  // namespace tox2
