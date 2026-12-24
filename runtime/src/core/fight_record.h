#pragma once

// The report about an online fight, for finding out why two PCs no longer showed the same one. Each side writes its
// own: what both players held from the first tick on, the checksum of every battle frame, and every checked value of
// the last frames. run/fightdiff.py compares two reports, and TOX2_TEST_PADS=@FILE plays the fight of one again.

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "net/net_packet.h"

namespace tox2 {

// A value that both sides have to share, and where it was read.
struct FightValue {
    enum class Part : std::uint8_t {
        Fighter,  // at `offset` in the entry of the fighter table
        Status,   // at `offset` in the fighter's status record
        Matrix,   // at `offset` in the first node of the model
        Place,    // x, y, z of the model
        Body,     // radius, height and scale of the body that others run around
        Random,   // the state of the random numbers
        Globals,  // of the battle itself
    };
    Part part = Part::Fighter;
    std::uint8_t slot = 0;
    std::uint16_t offset = 0;
    std::uint32_t value = 0;
};

struct FightFrame {
    std::uint64_t number = 0;  // battle frames count from 1
    std::uint64_t hash = 0;    // of `values`
    // How many random numbers the frame before drew: for the game's own code, which has to be the same on both sides,
    // and for the engine below it, where it may differ (see tox2/fight_random.h). Not part of the hash.
    std::array<std::uint16_t, 2> draws{};
    std::vector<FightValue> values;
};

class FightRecord {
public:
    // Of the last frames every value is kept, of the others only the checksum.
    static constexpr std::size_t kDetailedFrames = 90;

    // Forgets everything and begins a new fight. `about` can have several lines.
    void begin(std::string about);
    // For tests: keeps every value of all frames, which is some 30 MB a minute.
    void keepAllValues(bool all) { all_values_ = all; }
    // What both players hold in the next tick.
    void notePads(const std::array<net::NetPad, 2>& pads);
    void noteFrame(FightFrame frame, std::uint32_t tick);

    bool empty() const { return frames_.empty(); }
    std::string text() const;

private:
    struct PadChange {
        std::uint32_t tick = 0;
        std::array<net::NetPad, 2> pads;  // without their commands
    };
    struct Command {
        std::uint32_t tick = 0;
        std::size_t player = 0;
        std::uint16_t command = 0;
    };
    struct Frame {
        std::uint64_t number = 0;
        std::uint32_t tick = 0;
        std::uint64_t hash = 0;
        std::array<std::uint16_t, 2> draws{};
    };

    std::string about_;
    std::vector<PadChange> pads_;
    std::vector<Command> commands_;
    std::uint32_t ticks_ = 0;
    std::vector<Frame> frames_;
    std::deque<FightFrame> detailed_;
    bool all_values_ = false;
};

using RecordedPads = std::array<std::vector<net::NetPad>, 2>;

// What the two players held in each tick, from a report's text. Nothing when the text is not one.
std::optional<RecordedPads> padsOfRecord(std::string_view text);

// The rest of the line of begin()'s `about` that starts with `name`, from a report's text. Empty when there is none.
std::string lineOfRecord(std::string_view text, std::string_view name);

}  // namespace tox2
