#include "core/training_displays.h"

#include <algorithm>
#include <cstdlib>

namespace tox2 {

void ComboCounter::frame(int hits, int lost, int full) {
    if (lost > 0) data_.last = lost;
    const bool new_combo = hits > 0 && (hits_ == 0 || hits < hits_);
    if (new_combo) data_.damage = 0;
    hits_ = hits;
    // A blocked hit costs a little and belongs to no combo.
    if (hits == 0) return;
    data_.hits = hits;
    data_.damage += lost;
    data_.percent = full > 0 ? (data_.damage * 100 + full / 2) / full : 0;
    data_.best_damage = std::max(data_.best_damage, data_.damage);
}

namespace {

// One of eight directions, each an eighth of the circle, once the stick is clearly off its middle.
std::uint8_t direction(std::uint8_t x, std::uint8_t y) {
    constexpr int kCentre = 0x80, kOff = 0x38;
    const int right = x - kCentre, down = y - kCentre;
    const int wide = std::abs(right), high = std::abs(down);
    if (std::max(wide, high) < kOff) return 5;
    // The tangent of 22.5 degrees is about 5/12: a stick closer to an axis than that counts as straight.
    const bool side = 12 * wide > 5 * high, upright = 12 * high > 5 * wide;
    const int column = !side ? 1 : right > 0 ? 2 : 0;
    const int row = !upright ? 1 : down > 0 ? 0 : 2;
    return static_cast<std::uint8_t>(3 * row + column + 1);
}

}  // namespace

void InputHistory::frame(const net::NetPad& pad) {
    const InputEntry now{.buttons = pad.buttons,
                         .left = direction(pad.left_x, pad.left_y),
                         .right = direction(pad.right_x, pad.right_y),
                         .frames = 1};
    InputEntry& held = entries_[newest_];
    if (size_ > 0 && held.buttons == now.buttons && held.left == now.left && held.right == now.right) {
        constexpr int kMost = 999;
        held.frames = std::min(held.frames + 1, kMost);
        return;
    }
    newest_ = (newest_ + 1) % kEntries;
    entries_[newest_] = now;
    size_ = std::min(size_ + 1, kEntries);
}

}  // namespace tox2
