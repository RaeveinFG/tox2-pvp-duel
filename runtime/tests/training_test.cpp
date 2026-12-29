// Tests of the training settings (core/training_options.h) and their page (overlay/training_page.h).

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "core/threads.h"
#include "core/training_options.h"
#include "core/versus_choices.h"
#include "overlay/training_page.h"

using namespace tox2;
using namespace std::chrono_literals;
using Command = TrainingCommand::Kind;
using Request = TrainingPageRequest::Kind;
using Row = TrainingPageRow::Kind;

namespace {

int g_passed = 0;
int g_failed = 0;

void check(bool ok, const char* what, int line) {
    if (ok) {
        ++g_passed;
    } else {
        ++g_failed;
        std::printf("FAILED line %d: %s\n", line, what);
    }
}
#define CHECK(condition) check((condition), #condition, __LINE__)

TrainingOption optionAt(std::size_t i) { return static_cast<TrainingOption>(i); }

void testChoices() {
    for (std::size_t i = 0; i < kTrainingOptionCount; ++i) {
        const TrainingOption option = optionAt(i);
        const std::size_t count = trainingChoiceCount(option);
        CHECK(count > 1);
        CHECK(!std::string_view(trainingOptionName(option)).empty());
        CHECK(!std::string_view(trainingOptionNote(option)).empty());
        std::vector<std::string> texts;
        for (std::size_t choice = 0; choice < count; ++choice) {
            setTrainingChoice(option, choice);
            CHECK(trainingChoice(option) == choice);
            texts.push_back(trainingChoiceText(option));
        }
        // Two choices that read the same would be one too many.
        for (std::size_t a = 0; a < count; ++a) {
            CHECK(!texts[a].empty());
            CHECK(std::ranges::count(texts, texts[a]) == 1);
        }
        setTrainingChoice(option, count);  // no choice at all
        CHECK(trainingChoice(option) == count - 1);
        stepTrainingChoice(option, true);
        CHECK(trainingChoice(option) == 0);
        stepTrainingChoice(option, false);
        CHECK(trainingChoice(option) == count - 1);
        stepTrainingChoice(option, false);
        CHECK(trainingChoice(option) == (count > 2 ? count - 2 : 0));
        setTrainingChoice(option, 0);
    }
}

void testDamageByLevel() {
    setPvpDamageAuto(false);
    setPvpDamagePercent(150);
    setPvpLevelDamagePercent(damageForLevel(100));
    CHECK(pvpDamagePercent() == 150);  // the player's own share stays
    setTrainingChoice(TrainingOption::Damage, 0);
    CHECK(pvpDamageAuto() && pvpDamagePercent() == 50);
    setPvpLevelDamagePercent(damageForLevel(50));
    CHECK(pvpDamagePercent() == 25);
    CHECK(trainingChoiceText(TrainingOption::Damage) == "Auto (25%)");
}

void testDisplay() {
    CHECK(!isDisplay(TrainingOption::MaxAc) && !isDisplay(TrainingOption::AirTech));
    for (const TrainingOption option : {TrainingOption::FrameMeter, TrainingOption::AttackData,
                                        TrainingOption::InputHistory, TrainingOption::ArteNames}) {
        CHECK(isDisplay(option) && !isShared(option));
        setTrainingChoice(option, 0);
        CHECK(!trainingShows(option) && trainingChoiceText(option) == "Off");
        stepTrainingChoice(option, true);
        CHECK(trainingShows(option) && trainingChoiceText(option) == "On");
        stepTrainingChoice(option, true);
    }
    CHECK(!trainingShows(TrainingOption::SuperMeter));
}

void testDummyRules() {
    CHECK(trainingDummyRules() == DummyRules{});
    setTrainingChoice(TrainingOption::Stance, 1);
    setTrainingChoice(TrainingOption::Guard, 3);
    setTrainingChoice(TrainingOption::Dodge, 2);
    setTrainingChoice(TrainingOption::DodgeCount, 2);
    setTrainingChoice(TrainingOption::AirTech, 1);
    setTrainingChoice(TrainingOption::Playback, 4);
    setTrainingChoice(TrainingOption::Slot, 1);
    const DummyRules rules{.jumps = true,
                           .guard = DummyRules::Guard::Random,
                           .dodge = DummyRules::Dodge::AfterGuard,
                           .dodge_count = 3,
                           .air_tech = true,
                           .playback = DummyRules::Playback::GettingUp,
                           .slot = 1};
    CHECK(trainingDummyRules() == rules);
    CHECK(trainingChoiceText(TrainingOption::Guard) == "Random");
    CHECK(trainingChoiceText(TrainingOption::Playback) == "On getting up");
    setTrainingChoice(TrainingOption::InputDelay, 4);
    CHECK(trainingInputDelay() == 4 && trainingChoiceText(TrainingOption::InputDelay) == "4 frames");

    // A recording goes to the chosen slot, or to one that is still empty.
    CHECK(trainingRecordSlot() == 1 && trainingChoiceText(TrainingOption::Slot) == "2 (empty)");
    setTrainingChoice(TrainingOption::Slot, kDummySlots);
    CHECK(trainingDummyRules().slot == kDummySlots && trainingRecordSlot() == 0);
    recordDummy(0);
    const auto show = [](std::uint16_t buttons) { trainingPads({.buttons = buttons}, true, {}, {}, 0); };
    show(0);
    for (int i = 0; i < 90; ++i) show(0x4000);
    stopDummyRecording();
    CHECK(trainingRecordSlot() == 1);
    setTrainingChoice(TrainingOption::Slot, 0);
    CHECK(trainingChoiceText(TrainingOption::Slot) == "1 (1.5 s)");
    for (std::size_t i = kSharedTrainingOptions; i < static_cast<std::size_t>(TrainingOption::FrameMeter); ++i) {
        setTrainingChoice(optionAt(i), 0);
    }
    CHECK(trainingDummyRules() == DummyRules{} && trainingInputDelay() == 0);
}

void testRules() {
    const TrainingRules together = togetherTrainingRules();
    CHECK(trainingRulesFit(together));
    setTrainingRules(together);
    CHECK(trainingRules() == together);
    CHECK(pvpTrainingRecover() == kRecoverBoth && !pvpEvenStats() && !pvpInfiniteTp() && pvpDamageAuto());
    CHECK(trainingHpPercent(0) == 100 && trainingHpPercent(1) == 100);
    CHECK(trainingMaxTp() == kTrainingTpByLevel && trainingMaxAc() == kLocalVsStartAc && pvpAcLimit());
    CHECK(!trainingInstantAc() && !trainingStartsFull());  // the super meter is empty at first
    setTrainingChoice(TrainingOption::SuperMeter, 0);
    CHECK(trainingStartsFull() && !pvpInfiniteTp() && trainingChoice(TrainingOption::SuperMeter) == 0);
    CHECK(trainingChoiceText(TrainingOption::SuperMeter) == "Full after a reset");
    stepTrainingChoice(TrainingOption::SuperMeter, true);
    CHECK(pvpInfiniteTp() && trainingChoiceText(TrainingOption::SuperMeter) == "Always full");
    stepTrainingChoice(TrainingOption::SuperMeter, true);
    CHECK(!pvpInfiniteTp() && trainingChoiceText(TrainingOption::SuperMeter) == "As in a match");
    CHECK(trainingRules() == together);

    TrainingRules other = together;
    for (std::size_t i = 0; i < other.size(); ++i) {
        other[i] = static_cast<std::uint8_t>((other[i] + 1) % trainingChoiceCount(optionAt(i)));
    }
    setTrainingRules(other);
    CHECK(trainingRules() == other);
    for (std::size_t i = 0; i < other.size(); ++i) {
        TrainingRules wrong = together;
        wrong[i] = static_cast<std::uint8_t>(trainingChoiceCount(optionAt(i)));
        CHECK(!trainingRulesFit(wrong));
        wrong[i] = 255;
        CHECK(!trainingRulesFit(wrong));
    }
}

void testCommands() {
    // Every number that is a command says what it says and nothing else, and 0 is none.
    int commands = 0;
    bool same = true;
    for (unsigned number = 0; number < 0x10000; ++number) {
        const auto command = unpackTrainingCommand(static_cast<std::uint16_t>(number));
        if (!command) continue;
        ++commands;
        same = same && packTrainingCommand(*command) == number;
        same = same && (command->kind != Command::Step || isShared(command->option));
    }
    CHECK(same);
    CHECK(commands == 2 * static_cast<int>(kSharedTrainingOptions) + 2);
    CHECK(!unpackTrainingCommand(0));
    const TrainingCommand step{.kind = Command::Step, .option = TrainingOption::MaxAc, .up = false};
    CHECK(unpackTrainingCommand(packTrainingCommand(step)) == step);
    const TrainingCommand dummy{.kind = Command::Step, .option = TrainingOption::Stance, .up = true};
    CHECK(!unpackTrainingCommand(packTrainingCommand(dummy)));  // no business of the other player
}

// A controller at the page: a press and its release.
struct Pad {
    TrainingPage& page;
    std::size_t number = 0;
    SelectInput::Clock::time_point now{100s};

    std::vector<TrainingPageRequest> press(bool SelectSample::* button) {
        SelectSample sample;
        sample.*button = true;
        const auto requests = page.update(number, sample, now += 20ms);
        const auto nothing = page.update(number, {}, now += 20ms);
        CHECK(nothing.empty());
        return requests;
    }
    void down(std::size_t times) {
        for (std::size_t i = 0; i < times; ++i) press(&SelectSample::down);
    }
};

std::size_t rowOf(const TrainingPage& page, Row kind) {
    const auto rows = page.rows();
    return static_cast<std::size_t>(std::ranges::find(rows, kind, &TrainingPageRow::kind) - rows.begin());
}

bool only(const std::vector<TrainingPageRequest>& requests, Request kind) {
    return requests.size() == 1 && requests[0].kind == kind;
}

void testPageAlone() {
    TrainingPage page(TrainingCompany::Alone, kTrainingCpu);
    CHECK(page.tabs().size() == 3 && page.tab() == TrainingTab::Opponent && !page.together());
    // What is held while the page opens does nothing.
    CHECK(page.update(0, {.back = true, .l1 = true}, SelectInput::Clock::time_point{99s}).empty());
    CHECK(page.tab() == TrainingTab::Opponent);
    CHECK(page.update(0, {}, SelectInput::Clock::time_point{99s}).empty());
    CHECK(page.update(1, {}, SelectInput::Clock::time_point{99s}).empty());

    Pad pad{page};
    CHECK(page.rows()[page.row()].kind == Row::Control && page.control() == kTrainingCpu && !page.dummyFights());
    // Who plays the opponent is only remembered.
    CHECK(pad.press(&SelectSample::left).empty() && page.control() == kTrainingStand && page.dummyFights());
    CHECK(pad.press(&SelectSample::left).empty() && page.control() == kTrainingHuman);
    CHECK(pad.press(&SelectSample::right).empty() && page.control() == kTrainingStand);
    CHECK(pad.press(&SelectSample::accept).empty());
    pad.press(&SelectSample::down);
    const auto step = pad.press(&SelectSample::right);
    CHECK(only(step, Request::Step) && step[0].option == TrainingOption::Stance && step[0].up);
    const auto back = pad.press(&SelectSample::left);
    CHECK(only(back, Request::Step) && back[0].option == TrainingOption::Stance && !back[0].up);
    // Moves are recorded for the dummy only.
    pad.down(rowOf(page, Row::Record) - page.row());
    CHECK(only(pad.press(&SelectSample::accept), Request::Record));
    while (page.row() > 0) pad.press(&SelectSample::up);
    pad.press(&SelectSample::left);
    pad.down(rowOf(page, Row::Record));
    CHECK(!page.dummyFights() && pad.press(&SelectSample::accept).empty());
    while (page.row() > 0) pad.press(&SelectSample::up);
    pad.press(&SelectSample::right);
    CHECK(page.dummyFights());
    pad.press(&SelectSample::down);
    pad.press(&SelectSample::up);
    pad.press(&SelectSample::up);
    CHECK(page.rows()[page.row()].kind == Row::Close);  // around the end
    CHECK(only(pad.press(&SelectSample::accept), Request::Close));
    CHECK(only(pad.press(&SelectSample::back), Request::Close));

    // The second controller works too.
    Pad other{page, 1};
    other.press(&SelectSample::r1);
    CHECK(page.tab() == TrainingTab::Fight && page.row() == 0);
    pad.down(rowOf(page, Row::Artes));
    CHECK(only(pad.press(&SelectSample::accept), Request::Artes));
    CHECK(pad.press(&SelectSample::right).empty());
    pad.press(&SelectSample::r1);
    CHECK(page.tab() == TrainingTab::Display);
    pad.press(&SelectSample::r1);
    CHECK(page.tab() == TrainingTab::Opponent);
    pad.press(&SelectSample::l1);
    CHECK(page.tab() == TrainingTab::Display);

    // It opens again where it was left.
    pad.press(&SelectSample::l1);
    pad.down(3);
    const TrainingPage again(TrainingCompany::Alone, kTrainingStand, page.place());
    CHECK(again.tab() == TrainingTab::Fight && again.row() == 3);
}

// The dummy's page also ends the training: the row leads to where the player came from.
void testPageLeads() {
    constexpr std::array kLeads = {
            std::tuple(TrainingCompany::Alone, Row::ChangeFighters, Request::ChangeFighters, Row::Players),
            std::tuple(TrainingCompany::AloneOnline, Row::Players, Request::Players, Row::ChangeFighters),
    };
    for (const auto& [company, row, request, missing] : kLeads) {
        TrainingPage page(company, kTrainingStand);
        CHECK(!page.together() && page.tabs().size() == 3 && page.tab() == TrainingTab::Opponent);
        page.update(0, {}, SelectInput::Clock::time_point{99s});
        Pad pad{page};
        CHECK(rowOf(page, missing) == page.rows().size());
        pad.down(rowOf(page, row));
        CHECK(page.rows()[page.row()].kind == row && only(pad.press(&SelectSample::accept), request));
        CHECK(pad.press(&SelectSample::right).empty());
    }
}

void testPageTogether() {
    TrainingPage page(TrainingCompany::Together, kTrainingHuman, {.tab = TrainingTab::Opponent, .row = 5});
    CHECK(page.together() && page.tabs().size() == 2 && page.tab() == TrainingTab::Fight && page.row() == 0);
    CHECK(page.update(0, {}, SelectInput::Clock::time_point{99s}).empty());
    Pad pad{page};
    // Every setting is one that both players share or that changes only the own picture.
    for (const TrainingPageRow& row : page.rows()) CHECK(row.kind != Row::Option || isShared(row.option));
    pad.press(&SelectSample::r1);
    CHECK(page.tab() == TrainingTab::Display && page.rows().size() > 1);
    for (const TrainingPageRow& row : page.rows()) CHECK(row.kind != Row::Option || isDisplay(row.option));
    pad.press(&SelectSample::r1);
    CHECK(page.tab() == TrainingTab::Fight);
    CHECK(rowOf(page, Row::Artes) == page.rows().size() && rowOf(page, Row::Control) == page.rows().size());
    pad.down(rowOf(page, Row::Reset));
    CHECK(only(pad.press(&SelectSample::accept), Request::Reset));
    pad.press(&SelectSample::down);
    CHECK(only(pad.press(&SelectSample::accept), Request::ChangeFighters));
    const TrainingPage beyond(TrainingCompany::Together, 0, {.tab = TrainingTab::Fight, .row = 99});
    CHECK(beyond.row() == page.rows().size() - 1);
}

void testEveryRowHasItsWords() {
    for (const auto company : {TrainingCompany::Alone, TrainingCompany::AloneOnline, TrainingCompany::Together}) {
        TrainingPage page(company, kTrainingStand);
        page.update(0, {}, SelectInput::Clock::time_point{99s});
        Pad pad{page};
        std::vector<TrainingOption> seen;
        for (std::size_t tab = 0; tab < page.tabs().size(); ++tab) {
            CHECK(!std::string_view(trainingTabName(page.tab())).empty());
            CHECK(!page.rows().empty() && page.rows().size() <= page.mostRows());
            CHECK(page.rows().back().kind == Row::Close);
            for (const TrainingPageRow& row : page.rows()) {
                CHECK(!std::string_view(trainingRowName(row)).empty());
                CHECK(!std::string_view(trainingRowNote(row, page.together())).empty());
                if (row.kind == Row::Option) seen.push_back(row.option);
            }
            pad.press(&SelectSample::r1);
        }
        // Whoever trains alone finds every option, each in one place.
        std::ranges::sort(seen);
        CHECK(std::ranges::adjacent_find(seen) == seen.end());
        CHECK(page.together() || seen.size() == kTrainingOptionCount);
    }
    for (std::uint32_t control = 0; control < 4; ++control) {
        CHECK(!std::string_view(trainingControlName(control)).empty());
    }
}

}  // namespace

int main() {
    testChoices();
    testDamageByLevel();
    testDisplay();
    testDummyRules();
    testRules();
    testCommands();
    testPageAlone();
    testPageLeads();
    testPageTogether();
    testEveryRowHasItsWords();
    std::printf("training tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
