#pragma once

// The settings page of a training fight, which opens on a held Select: its tabs, its rows and the cursor. No drawing
// (local_vs_screen.h does that) and no effects: what the player asks for is returned, and the overlay carries it out.

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "core/training_options.h"
#include "input/select_input.h"

namespace tox2 {

// Whom the player trains with.
enum class TrainingCompany : std::uint8_t {
    Alone,
    AloneOnline,  // alone, while others online see this player and can ask them for a match
    Together,     // with another player, on two PCs
};

enum class TrainingTab : std::uint8_t {
    Opponent,  // the dummy; only for a player who trains alone
    Fight,     // the rules
    Display,
};

struct TrainingPageRow {
    enum class Kind : std::uint8_t {
        Option,   // left and right change `option`
        Control,  // who plays the opponent
        Record,   // moves for the dummy
        Reset,
        Artes,
        ChangeFighters,
        Players,  // back to the list of the players online
        Close,
    };
    Kind kind = Kind::Close;
    TrainingOption option = TrainingOption::RecoverHp;  // for Option
    bool operator==(const TrainingPageRow&) const = default;
};

struct TrainingPageRequest {
    enum class Kind : std::uint8_t { Step, Record, Reset, Artes, ChangeFighters, Players, Close };
    Kind kind = Kind::Close;
    TrainingOption option = TrainingOption::RecoverHp;  // for Step
    bool up = true;                                     // for Step
    bool operator==(const TrainingPageRequest&) const = default;
};

// Where the cursor of a page is, to open the next one there again.
struct TrainingPagePlace {
    std::optional<TrainingTab> tab;
    std::size_t row = 0;
};

class TrainingPage {
public:
    // `control` is who plays the opponent now (kTrainingStand and so on), without a meaning when two train together.
    TrainingPage(TrainingCompany company, std::uint32_t control, const TrainingPagePlace& place = {});

    // One controller's state, once per picture. Up and down move between the rows, left and right change a setting,
    // L1 and R1 change the tab.
    std::vector<TrainingPageRequest> update(std::size_t pad, const SelectSample& sample,
                                            SelectInput::Clock::time_point now);

    bool together() const { return company_ == TrainingCompany::Together; }
    std::span<const TrainingTab> tabs() const;
    TrainingTab tab() const { return tabs()[tab_]; }
    std::span<const TrainingPageRow> rows() const { return rowsOf(tab()); }
    std::size_t row() const { return row_; }
    // The rows of the tab with the most, for a page that keeps its size.
    std::size_t mostRows() const;
    // Who shall play the opponent from now on. The page only remembers it: the CPU would attack a player who is still
    // reading here.
    std::uint32_t control() const { return control_; }
    // The dummy's settings do nothing while somebody else plays the opponent.
    bool dummyFights() const;
    TrainingPagePlace place() const { return {.tab = tab(), .row = row_}; }

private:
    struct Shoulders {
        bool l1 = true, r1 = true;  // counted as held at first, like every button of SelectInput
    };

    std::span<const TrainingPageRow> rowsOf(TrainingTab tab) const;
    void turnTab(int step);
    std::optional<TrainingPageRequest> apply(SelectAction action);

    TrainingCompany company_;
    std::uint32_t control_;
    std::size_t tab_ = 0;
    std::size_t row_ = 0;
    std::array<SelectInput, 2> inputs_{};
    std::array<Shoulders, 2> shoulders_{};
};

const char* trainingTabName(TrainingTab tab);
const char* trainingRowName(const TrainingPageRow& row);
// What the selected row does, in one line.
const char* trainingRowNote(const TrainingPageRow& row, bool together);
const char* trainingControlName(std::uint32_t control);

}  // namespace tox2
