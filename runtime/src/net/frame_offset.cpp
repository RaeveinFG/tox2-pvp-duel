#include "net/frame_offset.h"

#include <algorithm>

#include "net/match_session.h"

namespace tox2::net {

namespace {

using Milliseconds = std::chrono::duration<float, std::milli>;

// Smaller differences are within what the measurement can tell.
constexpr float kGoodEnoughMs = 1.5f;
// The fight never runs more than 5 % slower for this, which nobody notices.
constexpr float kMostPerFrameMs = kTickMs * 0.05f;
// Further apart than this, as after a hitch of the other PC, this side has to wait for pads in nearly every frame. A
// few longer frames are better than that.
constexpr float kFarMs = 5.0f;
constexpr float kMostWhenFarMs = kTickMs * 0.25f;

}  // namespace

void FrameOffset::noteOwnPad(std::uint32_t count, TimePoint now) {
    own_pads_[count % kOwnTimes] = {.at = now, .added_ms = added_ms_};
    own_count_ = count;
}

void FrameOffset::notePeerPad(std::uint32_t count, TimePoint now, float travel_ms) {
    if (own_count_ == 0) return;
    // How long ago this side read the pad with the same number. One that is still to come means this side is behind.
    const std::uint32_t known = std::min(count, own_count_);
    if (own_count_ - known >= kOwnTimes) return;
    const OwnPad& own = own_pads_[known % kOwnTimes];
    const float own_age = Milliseconds(now - own.at).count() - static_cast<float>(count - known) * kTickMs;
    // What this side added since then has already made the lead smaller, but this pad cannot show it.
    const float lead = own_age - travel_ms - (added_ms_ - own.added_ms);
    // Several pads within one frame were held up on the line together, the last one for the shortest time.
    if (sample_count_ != 0 && sampled_at_ == own_count_) {
        float& last = leads_[(sample_count_ - 1) % kSamples];
        last = std::min(last, lead);
        return;
    }
    sampled_at_ = own_count_;
    leads_[sample_count_ % kSamples] = lead;
    ++sample_count_;
}

float FrameOffset::certainLeadMs() const {
    if (sample_count_ < kCertain) return 0.0f;
    float least = leads_[(sample_count_ - 1) % kSamples];
    for (std::size_t i = 2; i <= kCertain; ++i) least = std::min(least, leads_[(sample_count_ - i) % kSamples]);
    return std::max(least, 0.0f);
}

std::optional<float> FrameOffset::leadMs() const {
    if (sample_count_ < kSamples) return std::nullopt;
    // The middle one: a pad that was held up on the line says nothing about the frames.
    std::array<float, kSamples> sorted = leads_;
    const auto middle = sorted.begin() + kSamples / 2;
    std::nth_element(sorted.begin(), middle, sorted.end());
    return *middle;
}

std::chrono::microseconds FrameOffset::nextFrameExtra() {
    float extra = 0.0f;
    if (const float certain = certainLeadMs(); certain > kFarMs) {
        extra = std::min(certain - kGoodEnoughMs, kMostWhenFarMs);
    } else if (const std::optional<float> lead = leadMs(); lead && *lead > kGoodEnoughMs) {
        extra = std::min(*lead - kGoodEnoughMs, kMostPerFrameMs);
    }
    if (extra <= 0.0f) return {};
    // The pads measured so far came before the change.
    for (float& sample : leads_) sample -= extra;
    added_ms_ += extra;
    return std::chrono::duration_cast<std::chrono::microseconds>(Milliseconds(extra));
}

}  // namespace tox2::net
