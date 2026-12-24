#pragma once

#include <chrono>
#include <filesystem>
#include <system_error>

// Moving directories the game has just written. Virus scanners and the search index open new files for a moment, and
// Windows neither renames nor removes a directory while a file in it is open. So both functions try again for a while
// before they give up; the last error is in `ec` then.

namespace tox2 {

inline constexpr std::chrono::milliseconds kDirectoryPatience{2000};

bool moveDirectory(const std::filesystem::path& from, const std::filesystem::path& to, std::error_code& ec,
                   std::chrono::milliseconds patience = kDirectoryPatience);

// Puts `fresh` in the place of `dir`, which need not exist. What `dir` held is in `backup` meanwhile, and comes back
// when `fresh` cannot be moved.
bool replaceDirectory(const std::filesystem::path& dir, const std::filesystem::path& fresh,
                      const std::filesystem::path& backup, std::error_code& ec,
                      std::chrono::milliseconds patience = kDirectoryPatience);

}  // namespace tox2
