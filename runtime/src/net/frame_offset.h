#pragma once

// How far apart in time the two sides of an online fight run the same frame, and what to do about it.
//
// A pad needs the line's time to travel. On the side whose frames come first, the other one's pads therefore arrive at
// the last moment, and every delay on the line makes that side wait, while the other one has time to spare. So the side
// in front makes its frames a little longer until both run them at the same moment. The other side cannot make up for
// it: its PC may have nothing left to be faster with.
//
// Both sides count the pads they have read since the fight began. The times are the caller's.

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace tox2::net {

class FrameOffset {
public:
    using TimePoint = std::chrono::steady_clock::time_point;

    // A new fight.
    void reset() { *this = FrameOffset(); }

    // This side has read its pad number `count`.
    void noteOwnPad(std::uint32_t count, TimePoint now);
    // The other side's pad number `count` arrived, the newest one so far, after `travel_ms` on the line.
    void notePeerPad(std::uint32_t count, TimePoint now, float travel_ms);

    // How much earlier than the other side this one runs its frames; negative when it is behind. Nothing until enough
    // pads arrived to tell.
    std::optional<float> leadMs() const;
    // A lead that none of the last few pads speaks against, so it is there even though most of leadMs()'s are missing
    // or older. 0 when there is none.
    float certainLeadMs() const;

    // By how much this side's next frame has to be longer. To be called once per frame after its pad was noted; the
    // next frame has to follow it.
    std::chrono::microseconds nextFrameExtra();
    // All of it together.
    float addedMs() const { return added_ms_; }

private:
    static constexpr std::size_t kOwnTimes = 64;
    static constexpr std::size_t kSamples = 31;  // half a second
    static constexpr std::size_t kCertain = 5;

    struct OwnPad {
        TimePoint at;
        float added_ms = 0.0f;  // all of it until then
    };
    std::array<OwnPad, kOwnTimes> own_pads_{};  // by pad number
    std::uint32_t own_count_ = 0;
    std::array<float, kSamples> leads_{};
    std::size_t sample_count_ = 0;
    std::uint32_t sampled_at_ = 0;  // this side's pad count at the last sample
    float added_ms_ = 0.0f;
};

}  // namespace tox2::net
