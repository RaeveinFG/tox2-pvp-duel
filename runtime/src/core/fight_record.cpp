#include "core/fight_record.h"

#include <format>
#include <iterator>
#include <sstream>
#include <utility>

namespace tox2 {

namespace {

using net::NetPad;

constexpr std::string_view kFirstLine = "tox2 fight report 1";

void addPad(std::string& text, const NetPad& pad) {
    std::format_to(std::back_inserter(text), " {:04x} {:02x} {:02x} {:02x} {:02x}", pad.buttons, pad.left_x, pad.left_y,
                   pad.right_x, pad.right_y);
}

bool readPad(std::istream& in, NetPad& pad) {
    std::uint32_t buttons = 0, left_x = 0, left_y = 0, right_x = 0, right_y = 0;
    if (!(in >> std::hex >> buttons >> left_x >> left_y >> right_x >> right_y >> std::dec)) return false;
    pad = {.buttons = static_cast<std::uint16_t>(buttons),
           .left_x = static_cast<std::uint8_t>(left_x),
           .left_y = static_cast<std::uint8_t>(left_y),
           .right_x = static_cast<std::uint8_t>(right_x),
           .right_y = static_cast<std::uint8_t>(right_y)};
    return true;
}

struct Command {
    std::size_t tick = 0;
    std::size_t player = 0;  // 1 or 2
    std::uint16_t command = 0;
};

const char* partName(FightValue::Part part) {
    switch (part) {
        case FightValue::Part::Fighter: return "fighter";
        case FightValue::Part::Status: return "status";
        case FightValue::Part::Matrix: return "matrix";
        case FightValue::Part::Place: return "place";
        case FightValue::Part::Body: return "body";
        case FightValue::Part::Random: return "random";
        case FightValue::Part::Globals: return "globals";
    }
    return "?";
}

}  // namespace

void FightRecord::begin(std::string about) {
    *this = {};
    about_ = std::move(about);
}

void FightRecord::notePads(const std::array<NetPad, 2>& pads) {
    std::array<NetPad, 2> held = pads;
    for (std::size_t player = 0; player < held.size(); ++player) {
        const std::uint16_t command = std::exchange(held[player].command, std::uint16_t{0});
        if (command != 0) commands_.push_back({.tick = ticks_, .player = player, .command = command});
    }
    if (pads_.empty() || pads_.back().pads != held) pads_.push_back({.tick = ticks_, .pads = held});
    ++ticks_;
}

void FightRecord::noteFrame(FightFrame frame, std::uint32_t tick) {
    frames_.push_back({.number = frame.number, .tick = tick, .hash = frame.hash, .draws = frame.draws});
    if (detailed_.size() == kDetailedFrames && !all_values_) detailed_.pop_front();
    detailed_.push_back(std::move(frame));
}

std::string FightRecord::text() const {
    std::string text = std::format("{}\n{}\nticks {}\n\n", kFirstLine, about_, ticks_);
    text += "pads: tick, then what player 1 and player 2 hold from there on: buttons, left stick, right stick\n";
    for (const PadChange& change : pads_) {
        std::format_to(std::back_inserter(text), "p {}", change.tick);
        for (const NetPad& pad : change.pads) addPad(text, pad);
        text += '\n';
    }
    if (!commands_.empty()) {
        text += "\ncommands of a training session: tick, player, command\n";
        for (const Command& each : commands_) {
            std::format_to(std::back_inserter(text), "c {} {} {:04x}\n", each.tick, each.player + 1, each.command);
        }
    }
    text += "\nframes: battle frame, tick, checksum, random numbers drawn in the frame before by the game and its engine\n";
    for (const Frame& frame : frames_) {
        std::format_to(std::back_inserter(text), "f {} {} {:016x} {} {}\n", frame.number, frame.tick, frame.hash,
                       frame.draws[0], frame.draws[1]);
    }
    text += "\nvalues: battle frame, then slot, part and place of each checked value\n";
    for (const FightFrame& frame : detailed_) {
        std::format_to(std::back_inserter(text), "v {}", frame.number);
        for (const FightValue& value : frame.values) {
            std::format_to(std::back_inserter(text), " {}:{}+{:x}={:x}", value.slot, partName(value.part), value.offset,
                           value.value);
        }
        text += '\n';
    }
    return text;
}

std::optional<RecordedPads> padsOfRecord(std::string_view text) {
    if (!text.starts_with(kFirstLine)) return std::nullopt;
    std::istringstream in{std::string(text)};
    RecordedPads pads;
    std::vector<Command> commands;
    std::size_t ticks = 0;
    std::array<NetPad, 2> held{};
    const auto holdUntil = [&pads, &held](std::size_t tick) {
        for (std::size_t player = 0; player < pads.size(); ++player) {
            if (tick > pads[player].size()) pads[player].resize(tick, held[player]);
        }
    };
    for (std::string line; std::getline(in, line);) {
        std::istringstream words(line);
        std::string kind;
        words >> kind;
        if (kind == "ticks") {
            words >> ticks;
        } else if (kind == "p") {
            std::size_t tick = 0;
            std::array<NetPad, 2> next{};
            if (!(words >> tick) || !readPad(words, next[0]) || !readPad(words, next[1]) || tick > ticks) {
                return std::nullopt;
            }
            holdUntil(tick);
            held = next;
        } else if (kind == "c") {
            Command next;
            if (!(words >> next.tick >> next.player >> std::hex >> next.command) || next.tick >= ticks ||
                next.player < 1 || next.player > pads.size()) {
                return std::nullopt;
            }
            commands.push_back(next);
        } else if (kind == "f") {
            break;
        }
    }
    holdUntil(ticks);
    for (const Command& each : commands) pads[each.player - 1][each.tick].command = each.command;
    return pads;
}

std::string lineOfRecord(std::string_view text, std::string_view name) {
    std::istringstream in{std::string(text)};
    // `about` ends where the number of ticks begins.
    for (std::string line; std::getline(in, line) && !line.starts_with("ticks ");) {
        if (line.starts_with(name) && line.size() > name.size() && line[name.size()] == ' ') {
            return line.substr(name.size() + 1);
        }
    }
    return {};
}

}  // namespace tox2
