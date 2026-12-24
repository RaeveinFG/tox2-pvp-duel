#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>

namespace tox2 {

// Decides how often the game repeats the step of its file loader within one update (tox2/load_gate.h).
class FileWait {
public:
    using Clock = std::chrono::steady_clock;

    // Asked after each step, with the number of files that are still to come: whether another step has to follow at
    // once. The answer turns to no when the last file is there. When no file has come for `patience`, the remaining
    // ones wait for something the game itself has to do first; no later update waits for these again.
    bool another(std::size_t missing, Clock::time_point now, Clock::duration patience);

    // About the update that another() has just said no to: its steps, the files that came between them, how long all of
    // it took, and whether some files did not come.
    std::uint32_t steps() const { return steps_; }
    std::size_t files() const { return most_missing_ - missing_; }
    Clock::duration waited() const { return waited_; }
    bool gaveUp() const { return gave_up_; }

private:
    bool in_update_ = false;
    bool gave_up_ = false;
    std::uint32_t steps_ = 0;
    std::size_t missing_ = 0;
    std::size_t most_missing_ = 0;
    std::size_t given_up_ = 0;  // files that no update waits for any more
    Clock::time_point start_;
    Clock::time_point moved_;
    Clock::duration waited_{};
};

}  // namespace tox2
