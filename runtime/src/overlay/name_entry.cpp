#include "overlay/name_entry.h"

#include "net/player_list.h"

namespace tox2 {

std::optional<NameEntry::Result> NameEntry::apply(SelectAction action) {
    constexpr int kRows = kKeyRow + 1;
    switch (action) {
        case SelectAction::Up: row_ = (row_ + kRows - 1) % kRows; break;
        case SelectAction::Down: row_ = (row_ + 1) % kRows; break;
        case SelectAction::Left:
        case SelectAction::Right: {
            const int step = action == SelectAction::Right ? 1 : -1;
            if (row_ == kKeyRow) {
                const int key = (column() + step + kKeyCount) % kKeyCount;
                column_ = (2 * key + 1) * kColumns / (2 * kKeyCount);  // the letters over the middle of the key
            } else {
                column_ = (column_ + step + kColumns) % kColumns;
            }
            break;
        }
        case SelectAction::Back: return Result::Cancelled;
        case SelectAction::Accept: {
            const bool full = name_.size() >= net::kMaxNameBytes;
            if (row_ != kKeyRow) {
                if (!full) name_.push_back(kLetters[row_][column_]);
                break;
            }
            switch (static_cast<Key>(column())) {
                case Key::Space:
                    if (!full && !name_.empty()) name_.push_back(' ');
                    break;
                case Key::Delete:
                    if (!name_.empty()) name_.pop_back();
                    break;
                case Key::Done:
                    if (name_.empty()) break;
                    name_ = net::cleanName(name_);
                    return Result::Done;
            }
            break;
        }
    }
    return std::nullopt;
}

}  // namespace tox2
