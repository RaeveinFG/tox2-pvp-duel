#pragma once

// The lines that a guest speaks with a voice of their own, at the moments of their own game, without any access to the
// game, so the unit tests can run it. The table is "voice.txt" in the guest's folder, the sounds are among the battle
// sounds there.

#include <array>
#include <cstdint>
#include <istream>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <vector>

namespace tox2 {

struct VoiceLine {
    std::uint16_t attack = 0;  // by Ludger's numbers; 0: in every attack with that motion
    std::uint16_t motion = 0;
    std::uint16_t frame = 0;  // of the motion, 60 a second
    // One of several that the game chooses between: the `pick`th of `of`. A motion chooses once, so lines that belong
    // together have the same place.
    std::uint8_t pick = 1;
    std::uint8_t of = 1;
    std::array<char, 16> name{};  // "VB01_1225", the end of the label of its sound
};

// One line each: the attack (hex, 0 for every one), the motion, the frame, the name, and "1/3" for the first of three.
// Everything else is left out.
inline std::vector<VoiceLine> readVoiceLines(std::istream& file) {
    std::vector<VoiceLine> lines;
    for (std::string text; std::getline(file, text);) {
        std::istringstream words(text);
        VoiceLine line;
        std::string name;
        if (!(words >> std::hex >> line.attack >> std::dec >> line.motion >> line.frame >> name)) continue;
        if (name.size() >= line.name.size()) continue;
        std::uint32_t pick = 1, of = 1;
        char slash = 0;
        if (words >> pick && (!(words >> slash >> of) || slash != '/')) continue;
        if (pick == 0u || pick > of || of > 0xffu) continue;
        line.pick = static_cast<std::uint8_t>(pick);
        line.of = static_cast<std::uint8_t>(of);
        name.copy(line.name.data(), name.size());
        lines.push_back(line);
    }
    return lines;
}

// How far a fighter is in their lines. Part of the fight's state.
class Speech {
public:
    // The line that comes in this battle frame. `time` is that of the motion, in 60ths of a second. `draw` is any
    // number that is the same on both PCs; the one in the first frame of a motion chooses.
    std::optional<VoiceLine> frame(std::span<const VoiceLine> lines, std::uint32_t attack, std::uint32_t motion,
                                   float time, std::uint32_t draw) {
        if (motion != motion_ || time < time_) {
            motion_ = motion;
            draw_ = draw;
            time_ = kBefore;
        }
        std::optional<VoiceLine> due;
        for (const VoiceLine& line : lines) {
            if (line.motion != motion || (line.attack != 0u && line.attack != attack)) continue;
            if (line.frame <= time_ || line.frame > time || draw_ % line.of != line.pick - 1u) continue;
            due = line;
        }
        time_ = time;
        return due;
    }

private:
    static constexpr float kBefore = -1.0f;
    std::uint32_t motion_ = 0;
    std::uint32_t draw_ = 0;
    float time_ = kBefore;
};

// A number for Speech::frame() out of the battle frame and the player. Neighbouring frames give unrelated numbers.
constexpr std::uint32_t voiceDraw(std::uint32_t battle_frame, std::uint32_t player) {
    std::uint32_t mixed = battle_frame * 2u + player;
    mixed = (mixed ^ (mixed >> 16)) * 0x45d9f3bu;
    mixed = (mixed ^ (mixed >> 16)) * 0x45d9f3bu;
    return mixed ^ (mixed >> 16);
}

}  // namespace tox2
