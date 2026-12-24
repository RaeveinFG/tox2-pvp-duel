#include "tox2/duel_answers.h"

#include <array>

#include "core/threads.h"

namespace {

struct Code {
    std::uint32_t first;
    std::uint32_t end;
};
// The battle with its displays and its results, and the code around the characters' records.
constexpr std::array<Code, 2> kBattleCode = {{{0x00010000, 0x001b0000}, {0x00230000, 0x00258000}}};

struct StoryFlag {
    std::uint32_t number;
    bool set;
};
constexpr std::array<StoryFlag, 7> kStoryFlags = {{
        {0x17b, true},   // the second page of artes, with L1 held
        {0x1a3, true},   // links
        {0x1c5, true},   // the last level of the link gauge
        {0x1c8, false},  // bonus on the attack from record +0x4918
        {0x2bf, false},  // no skills
        {0x2dd, false},  // all skills learned at once
        {0x5b4, false},  // a mark (hit +0xa4) on every hit of the party on an enemy
}};

}  // namespace

bool tox2DuelAsks(const Tox2PpuContext* ctx) {
    if (!tox2::pvpLocalVsDuel()) return false;
    const auto place = static_cast<std::uint32_t>(ctx->lr);
    for (const Code& code : kBattleCode) {
        if (place >= code.first && place < code.end) return true;
    }
    return false;
}

uint32_t tox2DuelDifficulty(void) { return 0; }

bool tox2DuelStoryFlag(uint32_t flag, bool* set) {
    for (const StoryFlag& known : kStoryFlags) {
        if (known.number != flag) continue;
        *set = known.set;
        return true;
    }
    return false;
}
