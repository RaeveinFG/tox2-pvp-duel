#include "core/file_wait.h"

#include <algorithm>

namespace tox2 {

bool FileWait::another(std::size_t missing, Clock::time_point now, Clock::duration patience) {
    if (!in_update_) {
        in_update_ = true;
        gave_up_ = false;
        steps_ = 0;
        start_ = now;
        moved_ = now;
        most_missing_ = missing;
    } else if (missing != missing_) {
        moved_ = now;
    }
    missing_ = missing;
    most_missing_ = std::max(most_missing_, missing);
    ++steps_;
    // Once some of the files given up on have come, only the others are left to be ignored.
    const std::size_t ignored = std::min(given_up_, missing);
    if (missing > ignored && now - moved_ < patience) return true;
    gave_up_ = missing > ignored;
    given_up_ = missing;
    waited_ = now - start_;
    in_update_ = false;
    return false;
}

}  // namespace tox2
