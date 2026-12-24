#pragma once

// Entering a name with a pad: a field of letters to pick from, and under it the keys for a space, for taking the last
// letter away and for being done. Pure, so it can be tested on its own; the overlay draws it (local_vs_screen.h).

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "input/select_input.h"

namespace tox2 {

class NameEntry {
public:
    static constexpr std::array<std::string_view, 5> kLetters = {"ABCDEFGHIJKLM", "NOPQRSTUVWXYZ", "abcdefghijklm",
                                                                 "nopqrstuvwxyz", "0123456789.-_"};
    static constexpr int kColumns = 13;
    enum class Key : std::uint8_t { Space, Delete, Done };
    static constexpr int kKeyCount = 3;
    static constexpr int kKeyRow = static_cast<int>(kLetters.size());  // the keys are the row under the letters

    enum class Result : std::uint8_t { Done, Cancelled };

    explicit NameEntry(std::string name) : name_(std::move(name)) {}

    std::optional<Result> apply(SelectAction action);

    const std::string& name() const { return name_; }
    int row() const { return row_; }
    // Of the letters, or of the keys in their row.
    int column() const { return row_ == kKeyRow ? column_ * kKeyCount / kColumns : column_; }

private:
    std::string name_;
    int row_ = 0;
    int column_ = 0;  // always one of the letters' columns, so that the way back up from a key is the way down
};

}  // namespace tox2
