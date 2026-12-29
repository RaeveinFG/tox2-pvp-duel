#include "overlay/training_page.h"

#include <algorithm>
#include <array>
#include <utility>

#include "core/threads.h"

namespace tox2 {

namespace {

using Kind = TrainingPageRow::Kind;
using Option = TrainingOption;

constexpr std::array kTabsAlone = {TrainingTab::Opponent, TrainingTab::Fight, TrainingTab::Display};
constexpr std::array kTabsTogether = {TrainingTab::Fight, TrainingTab::Display};
constexpr std::uint32_t kControls = 4;

constexpr TrainingPageRow setting(Option option) { return {.kind = Kind::Option, .option = option}; }
constexpr TrainingPageRow action(Kind kind) { return {.kind = kind}; }

// The dummy's page, with the row that ends the training.
constexpr std::array<TrainingPageRow, 12> opponentRows(Kind end) {
    return {
            action(Kind::Control),
            setting(Option::Stance),
            setting(Option::Guard),
            setting(Option::Dodge),
            setting(Option::DodgeCount),
            setting(Option::AirTech),
            setting(Option::Playback),
            setting(Option::Slot),
            action(Kind::Record),
            action(Kind::Reset),
            action(end),
            action(Kind::Close),
    };
}
constexpr std::array kOpponentRows = opponentRows(Kind::ChangeFighters);
constexpr std::array kOpponentRowsOnline = opponentRows(Kind::Players);
constexpr std::array kFightRowsAlone = {
        setting(Option::RecoverHp),  setting(Option::EvenStats), setting(Option::Player1Hp),
        setting(Option::Player2Hp),  setting(Option::Damage),    setting(Option::MaxTp),
        setting(Option::SuperMeter), setting(Option::AcRefill),  setting(Option::MaxAc),
        setting(Option::InputDelay), action(Kind::Artes),        action(Kind::Close),
};
constexpr std::array kFightRowsTogether = {
        setting(Option::RecoverHp),  setting(Option::EvenStats),   setting(Option::Player1Hp),
        setting(Option::Player2Hp),  setting(Option::Damage),      setting(Option::MaxTp),
        setting(Option::SuperMeter), setting(Option::AcRefill),    setting(Option::MaxAc),
        action(Kind::Reset),         action(Kind::ChangeFighters), action(Kind::Close),
};
constexpr std::array kDisplayRows = {
        setting(Option::FrameMeter), setting(Option::AttackData), setting(Option::InputHistory),
        setting(Option::ArteNames),  action(Kind::Close),
};

}  // namespace

TrainingPage::TrainingPage(TrainingCompany company, std::uint32_t control, const TrainingPagePlace& place)
    : company_(company), control_(std::min(control, kControls - 1)) {
    const auto at = place.tab ? std::ranges::find(tabs(), *place.tab) : tabs().end();
    if (at == tabs().end()) return;
    tab_ = static_cast<std::size_t>(at - tabs().begin());
    row_ = std::min(place.row, rows().size() - 1);
}

std::span<const TrainingTab> TrainingPage::tabs() const {
    if (together()) return kTabsTogether;
    return kTabsAlone;
}

std::span<const TrainingPageRow> TrainingPage::rowsOf(TrainingTab tab) const {
    switch (tab) {
        case TrainingTab::Opponent:
            if (company_ == TrainingCompany::AloneOnline) return kOpponentRowsOnline;
            return kOpponentRows;
        case TrainingTab::Fight:
            if (together()) return kFightRowsTogether;
            return kFightRowsAlone;
        case TrainingTab::Display: return kDisplayRows;
    }
    return kDisplayRows;
}

std::size_t TrainingPage::mostRows() const {
    std::size_t most = 0;
    for (const TrainingTab tab : tabs()) most = std::max(most, rowsOf(tab).size());
    return most;
}

bool TrainingPage::dummyFights() const { return control_ == kTrainingStand; }

void TrainingPage::turnTab(int step) {
    const int count = static_cast<int>(tabs().size());
    tab_ = static_cast<std::size_t>((static_cast<int>(tab_) + step + count) % count);
    row_ = 0;
}

std::vector<TrainingPageRequest> TrainingPage::update(std::size_t pad, const SelectSample& sample,
                                                      SelectInput::Clock::time_point now) {
    std::vector<TrainingPageRequest> requests;
    const Shoulders before = std::exchange(shoulders_[pad], {.l1 = sample.l1, .r1 = sample.r1});
    if (sample.l1 && !before.l1) turnTab(-1);
    if (sample.r1 && !before.r1) turnTab(1);
    for (const SelectAction action : inputs_[pad].update(sample, now)) {
        if (const auto request = apply(action)) requests.push_back(*request);
    }
    return requests;
}

std::optional<TrainingPageRequest> TrainingPage::apply(SelectAction action) {
    using Request = TrainingPageRequest::Kind;
    const TrainingPageRow& row = rows()[row_];
    const std::size_t count = rows().size();
    switch (action) {
        case SelectAction::Up: row_ = (row_ + count - 1) % count; return std::nullopt;
        case SelectAction::Down: row_ = (row_ + 1) % count; return std::nullopt;
        case SelectAction::Left:
        case SelectAction::Right: {
            const bool up = action == SelectAction::Right;
            if (row.kind == Kind::Control) control_ = (control_ + (up ? 1 : kControls - 1)) % kControls;
            if (row.kind != Kind::Option) return std::nullopt;
            return TrainingPageRequest{.kind = Request::Step, .option = row.option, .up = up};
        }
        case SelectAction::Accept:
            switch (row.kind) {
                case Kind::Record:
                    if (!dummyFights()) return std::nullopt;
                    return TrainingPageRequest{.kind = Request::Record};
                case Kind::Reset: return TrainingPageRequest{.kind = Request::Reset};
                case Kind::Artes: return TrainingPageRequest{.kind = Request::Artes};
                case Kind::ChangeFighters: return TrainingPageRequest{.kind = Request::ChangeFighters};
                case Kind::Players: return TrainingPageRequest{.kind = Request::Players};
                case Kind::Close: return TrainingPageRequest{.kind = Request::Close};
                case Kind::Option:
                case Kind::Control: return std::nullopt;
            }
            return std::nullopt;
        case SelectAction::Back: return TrainingPageRequest{.kind = Request::Close};
    }
    return std::nullopt;
}

const char* trainingTabName(TrainingTab tab) {
    switch (tab) {
        case TrainingTab::Opponent: return "Opponent";
        case TrainingTab::Fight: return "Fight";
        case TrainingTab::Display: return "Display";
    }
    return "";
}

const char* trainingRowName(const TrainingPageRow& row) {
    switch (row.kind) {
        case Kind::Option: return trainingOptionName(row.option);
        case Kind::Control: return "Control";
        case Kind::Record: return "Record moves";
        case Kind::Reset: return "Reset positions";
        case Kind::Artes: return "Artes";
        case Kind::ChangeFighters: return "Change fighters";
        case Kind::Players: return "Back to the players";
        case Kind::Close: return "Close";
    }
    return "";
}

const char* trainingRowNote(const TrainingPageRow& row, bool together) {
    switch (row.kind) {
        case Kind::Option: return trainingOptionNote(row.option);
        case Kind::Control: return "Who plays the opponent once this page is closed.";
        case Kind::Record: return "You move the dummy for up to 10 seconds; Select ends it. It goes to the slot above.";
        case Kind::Reset: return "Both back at their starts and full again. Also L3 + R3 or the touchpad.";
        case Kind::Artes: return "Opens player 1's artes page. The artes stay as you set them there.";
        case Kind::ChangeFighters:
            return together ? "Both of you go back to picking a fighter." : "Back to picking the fighters.";
        case Kind::Players: return "Ends the training and shows who is online.";
        case Kind::Close: return "Holding Select again closes the page too.";
    }
    return "";
}

const char* trainingControlName(std::uint32_t control) {
    constexpr std::array<const char*, kControls> kNames = {"Dummy", "CPU", "Run away (WIP)", "Player 2"};
    return kNames[std::min(control, kControls - 1)];
}

}  // namespace tox2
