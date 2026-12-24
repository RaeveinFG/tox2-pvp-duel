#pragma once

// Numbers in packets, little-endian, one after the other.

#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace tox2::net {

class ByteWriter {
public:
    template <typename T>
    void number(T value) {
        using Unsigned = std::make_unsigned_t<T>;
        const auto bits = static_cast<Unsigned>(value);
        for (std::size_t i = 0; i < sizeof(T); ++i) {
            bytes_.push_back(static_cast<std::uint8_t>(static_cast<std::uint64_t>(bits) >> (8 * i)));
        }
    }
    void raw(std::span<const std::uint8_t> bytes) { bytes_.insert(bytes_.end(), bytes.begin(), bytes.end()); }
    std::vector<std::uint8_t> take() { return std::move(bytes_); }

private:
    std::vector<std::uint8_t> bytes_;
};

// Reads from the front. After a read past the end every further read gives 0 and complete() is false.
class ByteReader {
public:
    explicit ByteReader(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}

    template <typename T>
    T number() {
        if (bytes_.size() < sizeof(T)) {
            failed_ = true;
            bytes_ = {};
            return T{};
        }
        std::uint64_t value = 0;
        for (std::size_t i = 0; i < sizeof(T); ++i) value |= static_cast<std::uint64_t>(bytes_[i]) << (8 * i);
        bytes_ = bytes_.subspan(sizeof(T));
        return static_cast<T>(value);
    }
    std::vector<std::uint8_t> raw(std::size_t size) {
        if (bytes_.size() < size) {
            failed_ = true;
            bytes_ = {};
            return {};
        }
        const std::vector<std::uint8_t> out(bytes_.begin(), bytes_.begin() + static_cast<std::ptrdiff_t>(size));
        bytes_ = bytes_.subspan(size);
        return out;
    }
    bool failed() const { return failed_; }
    // Everything was read and nothing was missing.
    bool complete() const { return !failed_ && bytes_.empty(); }

private:
    std::span<const std::uint8_t> bytes_;
    bool failed_ = false;
};

}  // namespace tox2::net
