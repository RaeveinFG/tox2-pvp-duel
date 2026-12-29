#pragma once

// Select on the field of the story, in a game that was started through Versus: held it asks for the Versus menu, tapped
// it is the game's, which begins a conversation of the party with it. The game must not see a press before it is clear
// which one it is, or the conversation is there first and the menu cannot come.

#include <chrono>
#include <optional>

namespace tox2 {

class HeldSelect {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr std::chrono::milliseconds kHold{500};
    // How long the game gets a tap, after the button was let go.
    static constexpr std::chrono::milliseconds kTap{100};

    struct Step {
        bool for_game = false;  // whether the game has Select pressed now
        bool asks = false;      // once per hold
    };

    Step update(bool pressed, Clock::time_point now) {
        if (pressed) {
            if (!since_) since_ = now;
            const bool asks = !asked_ && now - *since_ >= kHold;
            asked_ = asked_ || asks;
            return {.asks = asks};
        }
        if (since_ && !asked_) tap_until_ = now + kTap;
        since_.reset();
        asked_ = false;
        return {.for_game = now < tap_until_};
    }

private:
    std::optional<Clock::time_point> since_;
    Clock::time_point tap_until_{};
    bool asked_ = false;
};

}  // namespace tox2
