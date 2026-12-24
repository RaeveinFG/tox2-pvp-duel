#include "core/directory_swap.h"

#include <thread>

namespace tox2 {
namespace {
namespace stdfs = std::filesystem;

// Calls `act`, which returns whether it worked, until it does or `patience` is over.
template <class Act>
bool retry(std::chrono::milliseconds patience, Act act) {
    const auto give_up = std::chrono::steady_clock::now() + patience;
    while (!act()) {
        if (std::chrono::steady_clock::now() >= give_up) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return true;
}
}  // namespace

bool moveDirectory(const stdfs::path& from, const stdfs::path& to, std::error_code& ec,
                   std::chrono::milliseconds patience) {
    return retry(patience, [&] {
        stdfs::rename(from, to, ec);
        return !ec;
    });
}

bool replaceDirectory(const stdfs::path& dir, const stdfs::path& fresh, const stdfs::path& backup, std::error_code& ec,
                      std::chrono::milliseconds patience) {
    // Left over when the program ended in the middle of a swap.
    retry(patience, [&] {
        stdfs::remove_all(backup, ec);
        std::error_code ignored;
        return !stdfs::exists(backup, ignored);
    });
    std::error_code ignored;
    const bool replaces = stdfs::exists(dir, ignored);
    if (replaces && !moveDirectory(dir, backup, ec, patience)) return false;
    if (!moveDirectory(fresh, dir, ec, patience)) {
        if (replaces) moveDirectory(backup, dir, ignored, patience);
        return false;
    }
    stdfs::remove_all(backup, ignored);  // what stays goes with the next swap
    return true;
}

}  // namespace tox2
