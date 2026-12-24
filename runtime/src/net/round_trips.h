#pragma once

// How long packets take to the other PC and back.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace tox2::net {

class RoundTrips {
public:
    void add(float ms) {
        // The first answers make a plain average. After that one reaches back about a second in the lobby, which sends
        // as often as a fight does.
        constexpr float kSettled = 1.0f / 64.0f;
        ++count_;
        latest_ = ms;
        const float weight = std::max(1.0f / static_cast<float>(count_), kSettled);
        const float off = count_ == 1 ? ms * 0.25f : std::abs(ms - average_);
        average_ += (ms - average_) * weight;
        variation_ += (off - variation_) * weight;
        const auto whole = static_cast<std::size_t>(std::clamp(ms, 0.0f, static_cast<float>(kLongest)));
        ++by_ms_[whole];
        ++counted_;
    }

    bool measured() const { return count_ != 0; }
    float average() const { return average_; }
    float latest() const { return latest_; }
    // The usual distance from the average.
    float variation() const { return variation_; }

    // The whole milliseconds within which this share of the answers came since the last restart; kLongest stands for
    // itself and everything above.
    int within(float share) const {
        const auto wanted = static_cast<std::uint64_t>(std::ceil(static_cast<double>(share) * counted_));
        std::uint64_t sum = 0;
        for (int ms = 0; ms <= kLongest; ++ms) {
            sum += by_ms_[ms];
            if (sum != 0 && sum >= wanted) return ms;
        }
        return 0;
    }

    // Counts anew for within(), as for the next fight. The average stays.
    void restartCount() {
        by_ms_.fill(0);
        counted_ = 0;
    }

private:
    static constexpr int kLongest = 500;

    std::uint32_t count_ = 0;
    float average_ = 0.0f;
    float latest_ = 0.0f;
    float variation_ = 0.0f;
    std::array<std::uint32_t, kLongest + 1> by_ms_{};
    std::uint64_t counted_ = 0;
};

}  // namespace tox2::net
