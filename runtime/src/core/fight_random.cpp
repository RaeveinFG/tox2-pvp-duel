#include "core/fight_random.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <random>
#include <utility>
#include <vector>

#include "core/state_hash.h"
#include "core/threads.h"
#include "tox2/fight_random.h"

namespace tox2 {

namespace {

// The thread that runs the game's main loop, and with it the fight.
constexpr std::uint32_t kMainThread = 0x01000000;
// The game's own code lies below this address, the engine it is built on above.
constexpr std::uint32_t kEngineCode = 0x00600000;

// The state of the fight's thread, which is the only one to touch it.
struct FightNumbers {
    std::uint32_t fight = 0;  // which one, see fixedFightCount()
    std::uint64_t key = 0;
    struct Place {
        std::uint32_t address;
        std::uint32_t drawn;
    };
    std::vector<Place> places;  // the ones that drew since beginFightNumbers()
    FightDraws draws;
};
FightNumbers g_fight_numbers;

const GuestThread* threadOf(const Tox2PpuContext* ctx) { return static_cast<const GuestThread*>(ctx->runtime); }

// SplitMix64: neighbouring values give numbers that have nothing to do with each other.
std::uint64_t mixed(std::uint64_t value) {
    value += 0x9e3779b97f4a7c15ull;
    value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ull;
    value = (value ^ (value >> 27)) * 0x94d049bb133111ebull;
    return value ^ (value >> 31);
}

std::uint32_t drawForFight(std::uint32_t place) {
    FightNumbers& numbers = g_fight_numbers;
    if (numbers.fight != fixedFightCount()) beginFightNumbers(kFightSeed);
    ++(place < kEngineCode ? numbers.draws.game : numbers.draws.engine);
    auto found = std::ranges::find(numbers.places, place, &FightNumbers::Place::address);
    if (found == numbers.places.end()) found = numbers.places.insert(found, {.address = place, .drawn = 0});
    return static_cast<std::uint32_t>(mixed(mixed(numbers.key ^ place) + found->drawn++) >> 32);
}

std::uint32_t drawForOtherThread(std::uint32_t thread) {
    struct Generator {
        std::uint32_t thread = 0;
        std::mt19937 numbers;
    };
    thread_local Generator own;
    if (own.thread != thread) {
        own.thread = thread;
        own.numbers.seed(thread);
    }
    return own.numbers();
}

}  // namespace

void beginFightNumbers(std::uint64_t key) {
    g_fight_numbers.fight = fixedFightCount();
    g_fight_numbers.key = key;
    g_fight_numbers.places.clear();
}

FightDraws takeFightDraws() { return std::exchange(g_fight_numbers.draws, {}); }

}  // namespace tox2

bool tox2FightDraws(const Tox2PpuContext* ctx) { return tox2::threadOf(ctx) != nullptr && tox2::fixedFight(); }

std::uint32_t tox2FightDraw(const Tox2PpuContext* ctx) {
    const std::uint32_t thread = tox2::threadOf(ctx)->id();
    if (thread != tox2::kMainThread) return tox2::drawForOtherThread(thread);
    return tox2::drawForFight(static_cast<std::uint32_t>(ctx->lr));
}

double tox2FightFraction(const Tox2PpuContext* ctx, double least, double most) {
    constexpr float kNumbers = 4294967296.0f;
    // As a float, the largest numbers round up to 1.
    constexpr float kBelowOne = 1.0f - std::numeric_limits<float>::epsilon() / 2;
    const float share = std::min(static_cast<float>(tox2FightDraw(ctx)) / kNumbers, kBelowOne);
    // Rounded to single precision where the game does it.
    return static_cast<float>(static_cast<double>(share) * static_cast<float>(most - least) + least);
}

std::int32_t tox2FightNumber(const Tox2PpuContext* ctx, std::int32_t least, std::int32_t most) {
    const std::int64_t count = std::int64_t{most} - least + 1;
    if (count <= 0) return least;
    return static_cast<std::int32_t>(least + static_cast<std::int64_t>(tox2FightDraw(ctx)) % count);
}
