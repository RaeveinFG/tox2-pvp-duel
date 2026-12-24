#pragma once

// What a training fight can show beside the frame meter: the damage of the attacks, and what the players pressed. Only
// the counting; core/training_frames.h feeds it and overlay/training_panels.h draws.

#include <array>
#include <cstddef>
#include <cstdint>

#include "net/net_packet.h"

namespace tox2 {

// What one player's attacks did to the other, in HP really lost. The game's own "DAMAGES!" on the left counts them
// before the Versus rules take their share.
struct AttackData {
    int last = 0;     // the last frame with a hit, blocked ones too
    int damage = 0;   // of the running combo, or of the last one
    int percent = 0;  // the same as a share of the full HP
    int hits = 0;
    int best_damage = 0;
    bool operator==(const AttackData&) const = default;
};

// Adds up the damage of a combo. The game counts the combo's hits on the fighter who is hit, and goes back to 0 when
// the combo is over.
class ComboCounter {
public:
    // `lost`: the HP the hits since the last frame took, from a fighter who has `full` at most.
    void frame(int hits, int lost, int full);
    const AttackData& data() const { return data_; }

private:
    AttackData data_;
    int hits_ = 0;
};

// Something a player held without a change.
struct InputEntry {
    std::uint16_t buttons = 0;  // PadButtons
    // The sticks as on a number pad: 8 is up, 6 right, 5 the middle.
    std::uint8_t left = 5;
    std::uint8_t right = 5;
    int frames = 0;
    bool operator==(const InputEntry&) const = default;
};

class InputHistory {
public:
    static constexpr std::size_t kEntries = 14;

    // One frame of the fight.
    void frame(const net::NetPad& pad);
    std::size_t size() const { return size_; }
    // 0 is what is held now.
    const InputEntry& entry(std::size_t back) const { return entries_[(newest_ + kEntries - back) % kEntries]; }

private:
    std::array<InputEntry, kEntries> entries_{};
    std::size_t newest_ = 0;
    std::size_t size_ = 0;
};

}  // namespace tox2
