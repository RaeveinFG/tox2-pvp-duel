#include "core/training_options.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <format>

#include "core/threads.h"
#include "core/versus_choices.h"

namespace tox2 {

namespace {

constexpr std::array<std::uint32_t, 4> kRecover = {kRecoverOpponent, kRecoverBoth, kRecoverPlayer1, kRecoverOff};
constexpr std::array<std::uint32_t, 3> kDodgeCounts = {1, 2, 3};
// The choices for the super meter, in their order.
enum : std::size_t { kFullAfterReset, kAlwaysFull, kAsInAMatch, kMeterChoices };
// The last choice of the max AC: no AC rule, each fighter keeps the AC of their save.
constexpr std::size_t kOwnAc = kTrainingMaxAcChoices.size();

template <std::size_t kCount>
std::size_t placeOf(const std::array<std::uint32_t, kCount>& values, std::uint32_t value) {
    const auto at = std::ranges::find(values, value);
    return at == values.end() ? 0 : static_cast<std::size_t>(at - values.begin());
}

const char* onOff(bool on) { return on ? "On" : "Off"; }

// The display options. The meter is on at first, so that players find it, and so are the names of the artes, which show
// in a match too; the other two are for those who look for them.
std::array<std::atomic<bool>, kTrainingOptionCount - static_cast<std::size_t>(TrainingOption::FrameMeter)> g_shown = {
        true, false, false, true};
// The rest of the dummy's options is older than this file and lives in core/threads.h.
std::atomic<std::uint8_t> g_playback{0};
std::atomic<std::uint8_t> g_slot{0};  // kDummySlots: by chance
std::atomic<std::uint8_t> g_input_delay{0};
constexpr std::size_t kPlaybacks = 5;
constexpr std::size_t kMostDelay = 8;

std::atomic<bool>& shown(TrainingOption option) {
    return g_shown[static_cast<std::size_t>(option) - static_cast<std::size_t>(TrainingOption::FrameMeter)];
}

}  // namespace

const char* trainingOptionName(TrainingOption option) {
    switch (option) {
        case TrainingOption::RecoverHp: return "Recover HP";
        case TrainingOption::EvenStats: return "Even Stats";
        case TrainingOption::Player1Hp: return "P1 HP";
        case TrainingOption::Player2Hp: return "P2 HP";
        case TrainingOption::Damage: return "Damage";
        case TrainingOption::MaxTp: return "Max TP";
        case TrainingOption::SuperMeter: return "Super Meter";
        case TrainingOption::AcRefill: return "AC Refill";
        case TrainingOption::MaxAc: return "Max AC";
        case TrainingOption::Stance: return "Stance";
        case TrainingOption::Guard: return "Guard";
        case TrainingOption::Dodge: return "Dodge";
        case TrainingOption::DodgeCount: return "Dodge Count";
        case TrainingOption::AirTech: return "Air Tech";
        case TrainingOption::Playback: return "Recorded Moves";
        case TrainingOption::Slot: return "Slot";
        case TrainingOption::InputDelay: return "Online Delay";
        case TrainingOption::FrameMeter: return "Frame Meter";
        case TrainingOption::AttackData: return "Attack Data";
        case TrainingOption::InputHistory: return "Input History";
        case TrainingOption::ArteNames: return "Arte Names";
    }
    return "";
}

const char* trainingOptionNote(TrainingOption option) {
    switch (option) {
        case TrainingOption::RecoverHp: return "Who gets the HP back, 2 seconds after the last hit.";
        case TrainingOption::EvenStats: return "Player 2 fights with player 1's stats.";
        case TrainingOption::Player1Hp: return "The HP player 1 has when full.";
        case TrainingOption::Player2Hp: return "The HP player 2 has when full.";
        case TrainingOption::Damage: return "Auto: the share for the fighters' level, as in a match.";
        case TrainingOption::MaxTp: return "As in a match: by the fighter's level.";
        case TrainingOption::SuperMeter: return "The TP bar. In a match it starts at 50 and the fight fills it.";
        case TrainingOption::AcRefill: return "Instant: all AC is back once the attacks stop.";
        case TrainingOption::MaxAc: return "A match starts with 6. Save's own: no AC rules at all.";
        case TrainingOption::Stance: return "Jump: the dummy jumps again and again.";
        case TrainingOption::Guard: return "After first hit: guards what follows a gap. Random: this string or not?";
        case TrainingOption::Dodge: return "The dummy steps back as soon as it can.";
        case TrainingOption::DodgeCount: return "How many steps back in a row.";
        case TrainingOption::AirTech: return "It recovers in the air whenever the game allows it.";
        case TrainingOption::Playback:
            return "When the dummy does what you recorded: again and again, or as an answer.";
        case TrainingOption::Slot: return "Which recording it plays. Random: one of them, by chance.";
        case TrainingOption::InputDelay: return "Your buttons arrive this much later, as over a connection.";
        case TrainingOption::FrameMeter:
            return "Green: start-up, red: can hit, blue: recovery, yellow: hit or blocking, grey: step.";
        case TrainingOption::AttackData: return "The damage of the last hit and of the combo.";
        case TrainingOption::InputHistory: return "What you pressed, the newest on top.";
        case TrainingOption::ArteNames: return "The arte each player uses, next to their life bar, in every match.";
    }
    return "";
}

std::size_t trainingChoiceCount(TrainingOption option) {
    switch (option) {
        case TrainingOption::RecoverHp: return kRecover.size();
        case TrainingOption::EvenStats: return 2;
        case TrainingOption::Player1Hp:
        case TrainingOption::Player2Hp: return kLocalVsHpPercents.size();
        case TrainingOption::Damage: return kLocalVsDamagePercents.size();
        case TrainingOption::MaxTp: return kTrainingMaxTpChoices.size();
        case TrainingOption::SuperMeter: return kMeterChoices;
        case TrainingOption::AcRefill: return 2;
        case TrainingOption::MaxAc: return kTrainingMaxAcChoices.size() + 1;
        case TrainingOption::Stance: return 2;
        case TrainingOption::Guard: return 4;
        case TrainingOption::Dodge: return 3;
        case TrainingOption::DodgeCount: return kDodgeCounts.size();
        case TrainingOption::Playback: return kPlaybacks;
        case TrainingOption::Slot: return kDummySlots + 1;
        case TrainingOption::InputDelay: return kMostDelay + 1;
        case TrainingOption::AirTech:
        case TrainingOption::FrameMeter:
        case TrainingOption::AttackData:
        case TrainingOption::InputHistory:
        case TrainingOption::ArteNames: return 2;
    }
    return 1;
}

std::size_t trainingChoice(TrainingOption option) {
    switch (option) {
        case TrainingOption::RecoverHp: return placeOf(kRecover, pvpTrainingRecover());
        case TrainingOption::EvenStats: return pvpEvenStats() ? 1 : 0;
        case TrainingOption::Player1Hp: return placeOf(kLocalVsHpPercents, trainingHpPercent(0));
        case TrainingOption::Player2Hp: return placeOf(kLocalVsHpPercents, trainingHpPercent(1));
        case TrainingOption::Damage: return pvpDamageAuto() ? 0 : placeOf(kLocalVsDamagePercents, pvpDamagePercent());
        case TrainingOption::MaxTp: return placeOf(kTrainingMaxTpChoices, trainingMaxTp());
        case TrainingOption::SuperMeter:
            if (pvpInfiniteTp()) return kAlwaysFull;
            return trainingStartsFull() ? kFullAfterReset : kAsInAMatch;
        case TrainingOption::AcRefill: return trainingInstantAc() ? 1 : 0;
        case TrainingOption::MaxAc: return pvpAcLimit() ? placeOf(kTrainingMaxAcChoices, trainingMaxAc()) : kOwnAc;
        case TrainingOption::Stance: return std::min<std::size_t>(trainingStance(), 1);
        case TrainingOption::Guard: return std::min<std::size_t>(trainingGuard(), 3);
        case TrainingOption::Dodge: return std::min<std::size_t>(trainingDodge(), 2);
        case TrainingOption::DodgeCount: return placeOf(kDodgeCounts, trainingDodgeCount());
        case TrainingOption::AirTech: return trainingAirTech() ? 1 : 0;
        case TrainingOption::Playback: return g_playback.load();
        case TrainingOption::Slot: return g_slot.load();
        case TrainingOption::InputDelay: return g_input_delay.load();
        case TrainingOption::FrameMeter:
        case TrainingOption::AttackData:
        case TrainingOption::InputHistory:
        case TrainingOption::ArteNames: return trainingShows(option) ? 1 : 0;
    }
    return 0;
}

std::string trainingChoiceText(TrainingOption option) {
    constexpr std::array<const char*, 2> kStances = {"Stand", "Jump"};
    constexpr std::array<const char*, 4> kGuards = {"Off", "Always", "After first hit", "Random"};
    constexpr std::array<const char*, 3> kDodges = {"Off", "After first hit", "After guard"};
    constexpr std::array<const char*, kPlaybacks> kPlaybackTexts = {"Off", "Loop", "After guard", "After hit",
                                                                    "On getting up"};
    const std::size_t choice = trainingChoice(option);
    switch (option) {
        case TrainingOption::RecoverHp: {
            // Alone, player 1 is the one who reads this.
            constexpr std::array<const char*, 4> kAlone = {"Opponent", "Both", "You", "Off"};
            constexpr std::array<const char*, 4> kTogether = {"P2", "Both", "P1", "Off"};
            return pvpTrainingTogether() ? kTogether[choice] : kAlone[choice];
        }
        case TrainingOption::SuperMeter: {
            constexpr std::array<const char*, kMeterChoices> kTexts = {"Full after a reset", "Always full",
                                                                       "As in a match"};
            return kTexts[choice];
        }
        case TrainingOption::EvenStats:
        case TrainingOption::AirTech:
        case TrainingOption::FrameMeter:
        case TrainingOption::AttackData:
        case TrainingOption::InputHistory:
        case TrainingOption::ArteNames: return onOff(choice != 0);
        case TrainingOption::Player1Hp:
        case TrainingOption::Player2Hp: return std::format("{}%", kLocalVsHpPercents[choice]);
        case TrainingOption::Damage:
            return kLocalVsDamagePercents[choice] == kDamageAuto ? std::format("Auto ({}%)", pvpDamagePercent())
                                                                 : std::format("{}%", kLocalVsDamagePercents[choice]);
        case TrainingOption::MaxTp:
            return kTrainingMaxTpChoices[choice] == kTrainingTpByLevel ? std::string("As in a match")
                                                                       : std::to_string(kTrainingMaxTpChoices[choice]);
        case TrainingOption::AcRefill: return choice != 0 ? "Instant" : "Standard";
        case TrainingOption::MaxAc:
            if (choice == kOwnAc) return "Save's own";
            return kTrainingMaxAcChoices[choice] == 0 ? std::string("Infinite")
                                                      : std::to_string(kTrainingMaxAcChoices[choice]);
        case TrainingOption::Stance: return kStances[choice];
        case TrainingOption::Guard: return kGuards[choice];
        case TrainingOption::Dodge: return kDodges[choice];
        case TrainingOption::DodgeCount: return std::to_string(kDodgeCounts[choice]);
        case TrainingOption::Playback: return kPlaybackTexts[choice];
        case TrainingOption::Slot: {
            if (choice >= kDummySlots) return "Random";
            const int frames = dummyRecorded(static_cast<int>(choice));
            if (frames == 0) return std::format("{} (empty)", choice + 1);
            return std::format("{} ({:.1f} s)", choice + 1, static_cast<double>(frames) / 60.0);
        }
        case TrainingOption::InputDelay:
            return choice == 0 ? std::string("Off") : std::format("{} frame{}", choice, choice == 1 ? "" : "s");
    }
    return {};
}

void setTrainingChoice(TrainingOption option, std::size_t choice) {
    if (choice >= trainingChoiceCount(option)) return;
    switch (option) {
        case TrainingOption::RecoverHp: setPvpTrainingRecover(kRecover[choice]); break;
        case TrainingOption::EvenStats: setPvpEvenStats(choice != 0); break;
        case TrainingOption::Player1Hp: setTrainingHpPercent(0, kLocalVsHpPercents[choice]); break;
        case TrainingOption::Player2Hp: setTrainingHpPercent(1, kLocalVsHpPercents[choice]); break;
        case TrainingOption::Damage: {
            const std::uint32_t percent = kLocalVsDamagePercents[choice];
            setPvpDamageAuto(percent == kDamageAuto);
            if (percent != kDamageAuto) setPvpDamagePercent(percent);
            break;
        }
        case TrainingOption::MaxTp: setTrainingMaxTp(kTrainingMaxTpChoices[choice]); break;
        case TrainingOption::SuperMeter:
            setPvpInfiniteTp(choice == kAlwaysFull);
            setTrainingStartsFull(choice != kAsInAMatch);
            break;
        case TrainingOption::AcRefill: setTrainingInstantAc(choice != 0); break;
        case TrainingOption::MaxAc:
            setPvpAcLimit(choice != kOwnAc);
            if (choice != kOwnAc) setTrainingMaxAc(kTrainingMaxAcChoices[choice]);
            break;
        case TrainingOption::Stance: setTrainingStance(static_cast<std::uint32_t>(choice)); break;
        case TrainingOption::Guard: setTrainingGuard(static_cast<std::uint32_t>(choice)); break;
        case TrainingOption::Dodge: setTrainingDodge(static_cast<std::uint32_t>(choice)); break;
        case TrainingOption::DodgeCount: setTrainingDodgeCount(kDodgeCounts[choice]); break;
        case TrainingOption::AirTech: setTrainingAirTech(choice != 0); break;
        case TrainingOption::Playback: g_playback.store(static_cast<std::uint8_t>(choice)); break;
        case TrainingOption::Slot: g_slot.store(static_cast<std::uint8_t>(choice)); break;
        case TrainingOption::InputDelay: g_input_delay.store(static_cast<std::uint8_t>(choice)); break;
        case TrainingOption::FrameMeter:
        case TrainingOption::AttackData:
        case TrainingOption::InputHistory:
        case TrainingOption::ArteNames: shown(option).store(choice != 0); break;
    }
}

bool trainingShows(TrainingOption option) { return isDisplay(option) && shown(option).load(); }

DummyRules trainingDummyRules() {
    return {.jumps = trainingStance() == kTrainingStanceJump,
            .guard = static_cast<DummyRules::Guard>(trainingChoice(TrainingOption::Guard)),
            .dodge = static_cast<DummyRules::Dodge>(trainingChoice(TrainingOption::Dodge)),
            .dodge_count = static_cast<int>(trainingDodgeCount()),
            .air_tech = trainingAirTech(),
            .playback = static_cast<DummyRules::Playback>(g_playback.load()),
            .slot = g_slot.load()};
}

int trainingInputDelay() { return g_input_delay.load(); }

int trainingRecordSlot() {
    if (const int chosen = g_slot.load(); chosen < kDummySlots) return chosen;
    for (int slot = 0; slot < kDummySlots; ++slot) {
        if (dummyRecorded(slot) == 0) return slot;
    }
    return 0;
}

void stepTrainingChoice(TrainingOption option, bool up) {
    const std::size_t count = trainingChoiceCount(option);
    setTrainingChoice(option, (trainingChoice(option) + (up ? 1 : count - 1)) % count);
}

TrainingRules trainingRules() {
    TrainingRules rules{};
    for (std::size_t i = 0; i < rules.size(); ++i) {
        rules[i] = static_cast<std::uint8_t>(trainingChoice(static_cast<TrainingOption>(i)));
    }
    return rules;
}

void setTrainingRules(const TrainingRules& rules) {
    for (std::size_t i = 0; i < rules.size(); ++i) setTrainingChoice(static_cast<TrainingOption>(i), rules[i]);
}

bool trainingRulesFit(const TrainingRules& rules) {
    for (std::size_t i = 0; i < rules.size(); ++i) {
        if (rules[i] >= trainingChoiceCount(static_cast<TrainingOption>(i))) return false;
    }
    return true;
}

TrainingRules togetherTrainingRules() {
    TrainingRules rules{};
    const auto choose = [&rules](TrainingOption option, std::size_t choice) {
        rules[static_cast<std::size_t>(option)] = static_cast<std::uint8_t>(choice);
    };
    choose(TrainingOption::RecoverHp, placeOf(kRecover, kRecoverBoth));
    choose(TrainingOption::Damage, placeOf(kLocalVsDamagePercents, kDamageAuto));
    choose(TrainingOption::MaxTp, placeOf(kTrainingMaxTpChoices, kTrainingTpByLevel));
    choose(TrainingOption::SuperMeter, kAsInAMatch);
    choose(TrainingOption::MaxAc, placeOf(kTrainingMaxAcChoices, kLocalVsStartAc));
    return rules;
}

void resetTraining() {
    // The rematch's move: player 2 at the arena enemy's start, player 1 at their own, facing each other. The round
    // reset stands both up and fills them.
    requestPvpPlaceBoth();
    requestTrainingManualReset();
    requestPvpRoundReset();
}

namespace {
// The upper byte names an option, counted from 1, or one of these.
constexpr std::uint16_t kResetCommand = 0xe000u;
constexpr std::uint16_t kLeaveCommand = 0xf000u;
}  // namespace

std::uint16_t packTrainingCommand(const TrainingCommand& command) {
    switch (command.kind) {
        case TrainingCommand::Kind::Step:
            return static_cast<std::uint16_t>(((static_cast<unsigned>(command.option) + 1u) << 8) |
                                              (command.up ? 1u : 0u));
        case TrainingCommand::Kind::Reset: return kResetCommand;
        case TrainingCommand::Kind::Leave: return kLeaveCommand;
    }
    return kResetCommand;
}

std::optional<TrainingCommand> unpackTrainingCommand(std::uint16_t packed) {
    using Kind = TrainingCommand::Kind;
    if (packed == kResetCommand) return TrainingCommand{.kind = Kind::Reset};
    if (packed == kLeaveCommand) return TrainingCommand{.kind = Kind::Leave};
    const unsigned option = packed >> 8;
    const unsigned up = packed & 0xffu;
    if (option == 0 || option > kSharedTrainingOptions || up > 1) return std::nullopt;
    return TrainingCommand{.kind = Kind::Step, .option = static_cast<TrainingOption>(option - 1), .up = up != 0};
}

}  // namespace tox2
