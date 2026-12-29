#pragma once

#include <atomic>
#include <cstdint>
#include <optional>

#include "overlay/local_vs_screen.h"

namespace tox2 {

// The hint over the game's first logos: where Versus is. Every start runs the story game, so nothing is asked, and the
// game goes on behind the hint. It goes by itself, or at the first press, which the game does not get.
class StartHint {
public:
    static constexpr double kSeconds = 10.0;  // RaeveinFG, 2026-12-26

    // Before the overlay draws for the first time.
    void ask() { state_.store(State::Asked, std::memory_order_relaxed); }
    // Not again in this run. Any thread.
    void drop() { state_.store(State::Gone, std::memory_order_relaxed); }

    // It is on screen, or will be as soon as the pictures are there. Any thread.
    bool up() const { return state_.load(std::memory_order_relaxed) != State::Gone; }
    // A press belongs to the hint and not to the game. Any thread.
    bool takesPresses() const {
        const State state = state_.load(std::memory_order_relaxed);
        return state == State::Asked || state == State::Shown;
    }
    void press() { pressed_.store(true, std::memory_order_relaxed); }

    struct Look {
        float left = 1.0f;      // of its time, from 1 to 0
        float strength = 1.0f;  // below 1 while it comes and goes
    };
    // Once a frame on the renderer's thread, `now` in seconds. `ready`: the pictures of the game's menus have been
    // read, or cannot be. Nullopt: this frame shows nothing of it.
    std::optional<Look> frame(double now, bool ready);

private:
    enum class State : std::uint8_t { Gone, Asked, Shown, Leaving };
    std::atomic<State> state_{State::Gone};
    std::atomic<bool> pressed_{false};
    // Renderer's thread only.
    std::optional<double> since_;  // when the state began
    float left_ = 1.0f;
};

// The one of this run.
StartHint& startHint();

// In the look of the game's menus, or on a panel when their pieces are missing. Between ImGui::NewFrame and
// ImGui::Render.
void drawStartHint(const StartHint::Look& look, const LocalVsFonts& fonts);

}  // namespace tox2
