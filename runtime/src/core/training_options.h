#pragma once

// The settings of a training fight, each a short list of choices, for the settings page and for training online.
//
// A player who trains alone changes them on the spot. Two players who train together over a connection share the rules
// of the fight, and a rule must change in the same frame on both PCs. So what a player changes there is a command of 16
// bits that travels with their pad (net::NetPad::command), and each side carries it out when that pad's turn comes.
//
// Any thread, unless it says otherwise.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "core/training_dummy.h"

namespace tox2 {

enum class TrainingOption : std::uint8_t {
    // The rules of the fight, which two players share.
    RecoverHp,
    EvenStats,
    Player1Hp,
    Player2Hp,
    Damage,
    MaxTp,
    SuperMeter,
    AcRefill,
    MaxAc,
    // The dummy of a player who trains alone.
    Stance,
    Guard,
    Dodge,
    DodgeCount,
    AirTech,
    Playback,
    Slot,
    // Also only alone: online the connection has its own.
    InputDelay,
    // What this player sees on the screen; two who train together each have their own.
    FrameMeter,
    AttackData,
    InputHistory,
    ArteNames,  // in a match too
};
inline constexpr std::size_t kSharedTrainingOptions = 9;
inline constexpr std::size_t kTrainingOptionCount = 21;

constexpr bool isShared(TrainingOption option) { return static_cast<std::size_t>(option) < kSharedTrainingOptions; }
constexpr bool isDisplay(TrainingOption option) { return option >= TrainingOption::FrameMeter; }

const char* trainingOptionName(TrainingOption option);
// What the option does, in one line.
const char* trainingOptionNote(TrainingOption option);
std::size_t trainingChoiceCount(TrainingOption option);
// The choice in force, and its text.
std::size_t trainingChoice(TrainingOption option);
std::string trainingChoiceText(TrainingOption option);
void setTrainingChoice(TrainingOption option, std::size_t choice);
// Whether a display option is on. Any thread.
bool trainingShows(TrainingOption option);
// The options for the dummy and for the player's own pad, as core/training_dummy.h takes them.
DummyRules trainingDummyRules();
int trainingInputDelay();
// The slot a new recording goes to: the chosen one, or the first empty one while the choice is left to chance.
int trainingRecordSlot();
// The next choice or the one before, around the ends of the list.
void stepTrainingChoice(TrainingOption option, bool up);

// The choices of all shared options, in the order of TrainingOption.
using TrainingRules = std::array<std::uint8_t, kSharedTrainingOptions>;
TrainingRules trainingRules();
void setTrainingRules(const TrainingRules& rules);
// Whether every number stands for a choice, for rules that came from the other PC.
bool trainingRulesFit(const TrainingRules& rules);
// What two players who train together start with: a match's rules, and whoever was hit gets the HP back.
TrainingRules togetherTrainingRules();

// Both fighters back at their starts, standing, with full HP, TP and AC.
void resetTraining();

struct TrainingCommand {
    enum class Kind : std::uint8_t {
        Step,  // `option` goes to its next choice, or back
        Reset,
        Leave,  // both players go back to picking their fighters
    };
    Kind kind = Kind::Reset;
    TrainingOption option = TrainingOption::RecoverHp;  // for Step
    bool up = true;
    bool operator==(const TrainingCommand&) const = default;
};
// Never 0, which stands for no command.
std::uint16_t packTrainingCommand(const TrainingCommand& command);
// Nothing for 0 and for a number that is no command.
std::optional<TrainingCommand> unpackTrainingCommand(std::uint16_t packed);

}  // namespace tox2
