#pragma once

// Turns the state of a pad into the actions of a simple menu: the Local VS screens and the rematch prompt.

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace tox2 {

enum class SelectAction : std::uint8_t { Up, Down, Left, Right, Accept, Back };

struct SelectSample {
    bool up = false, down = false, left = false, right = false;
    bool accept = false, back = false;
    bool l1 = false, r1 = false;  // no actions of SelectInput: a page with tabs reads them itself
};

// Turns successive samples of one pad into actions: a press acts once, and a held direction repeats after a delay.
// Everything counts as held at construction, so a button still down when the screen opens acts only after it was
// released and pressed again.
class SelectInput {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr std::chrono::milliseconds kRepeatDelay{400};
    static constexpr std::chrono::milliseconds kRepeatInterval{120};

    std::vector<SelectAction> update(const SelectSample& sample, Clock::time_point now) {
        const std::array<bool, 6> pressed = {sample.up,    sample.down,   sample.left,
                                             sample.right, sample.accept, sample.back};
        std::vector<SelectAction> actions;
        for (std::size_t i = 0; i < keys_.size(); ++i) {
            Key& key = keys_[i];
            const auto action = static_cast<SelectAction>(i);
            const bool repeats = action != SelectAction::Accept && action != SelectAction::Back;
            if (!pressed[i]) {
                key.held = false;
                key.next_repeat = Clock::time_point::max();
                continue;
            }
            if (!key.held) {
                key.held = true;
                key.next_repeat = repeats ? now + kRepeatDelay : Clock::time_point::max();
                actions.push_back(action);
            } else if (now >= key.next_repeat) {
                key.next_repeat = now + kRepeatInterval;
                actions.push_back(action);
            }
        }
        return actions;
    }

private:
    struct Key {
        bool held = true;
        Clock::time_point next_repeat = Clock::time_point::max();
    };
    std::array<Key, 6> keys_{};  // in SelectAction order
};

}  // namespace tox2
