#include "core/training_frames.h"

#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <utility>

#include "core/arte_commands.h"
#include "core/fight_state.h"
#include "core/frame_meter.h"
#include "core/log.h"
#include "core/threads.h"
#include "core/versus_rules.h"
#include "tox2/ppu.h"
#include "tox2/training_frames.h"
#include "tox2/versus_combo.h"

namespace tox2 {

namespace {

// The last frame that ran up to the game's check of the attacks. The fighters are read there and not at the frame's
// start: the game updates one after the other, and in between one of them would still be as they were a frame before.
struct Reading {
    std::array<std::uint32_t, 2> actors{};
    std::array<FighterFrame, 2> fighters{};
    float speed = 1.0f;  // how much of a frame the game's own time went on
    bool fresh = false;  // the meter has not counted it yet
};

std::mutex g_mutex;  // the overlay's thread copies what it draws
FrameMeter g_meter;
std::array<ComboCounter, 2> g_combos;
// The HP each player lost since the last reading. Not behind the mutex, because the rules that write it hold their own.
std::array<std::atomic<std::uint32_t>, 2> g_lost{};
std::array<InputHistory, 2> g_inputs;
Reading g_reading;

constexpr std::uint32_t kAction = 0x14u, kActionFrame = 0x20u, kAttack = 0x330u;

// The seconds the game's own time goes on in a frame: 1/60, less for a few frames after a hit. The word holds the
// address of the number that every fighter's action adds up (fn_00016784).
float gameSpeed(const std::uint8_t* base) {
    constexpr std::uint32_t kFrameTime = 0x010ced48u;
    return std::bit_cast<float>(tox2Read32(base, tox2Read32(base, kFrameTime))) * 60.0f;
}

FighterFrame readFighter(const std::uint8_t* base, std::uint32_t actor) {
    // The game's own check skips a fighter with one of these bits.
    constexpr std::uint32_t kNoHits = 1u, kOutOfReach = 0x30000000u;
    return {.action = tox2Read32(base, actor + kAction),
            .action_frame = tox2Read32(base, actor + kActionFrame),
            .attack = tox2Read32(base, actor + kAttack),
            .untouchable = (tox2Read32(base, actor + 0x190u) & kNoHits) != 0u ||
                           (tox2Read32(base, actor + 0x194u) & kOutOfReach) != 0u || tox2HardKnockdown(actor)};
}

// One line per attack, for balancing: its numbers do not depend on somebody reading them off the screen in time.
void logAttack(int player, const FrameNumbers& numbers) {
    logInfo("METER: player {} attack {:#x}: first active {}, lands {}, active {}, total {}", player + 1, numbers.attack,
            numbers.first_active, numbers.lands, numbers.active, numbers.total);
}

}  // namespace

FrameMeter frameMeter() {
    const std::lock_guard lock(g_mutex);
    return g_meter;
}

std::array<AttackData, 2> attackData() {
    const std::lock_guard lock(g_mutex);
    return {g_combos[0].data(), g_combos[1].data()};
}

std::array<InputHistory, 2> inputHistory() {
    const std::lock_guard lock(g_mutex);
    return g_inputs;
}

void noteTrainingDamage(std::size_t player, std::uint32_t damage) { g_lost[player].fetch_add(damage); }

void noteTrainingInput(std::uint32_t player, const net::NetPad& pad) {
    const std::lock_guard lock(g_mutex);
    if (player < g_inputs.size()) g_inputs[player].frame(pad);
}

DummySight dummySight() {
    const std::lock_guard lock(g_mutex);
    return {.action = g_reading.fighters[1].action,
            .opponent = g_reading.fighters[0].action,
            .hit = trainingDummyHitMs(),
            .airborne = trainingDummyAirborne(),
            .away_left = trainingDummyAway() > 0,
            .own_r1 = picksUpWithR1(1)};
}

void clearFrameMeter() {
    const std::lock_guard lock(g_mutex);
    g_meter = {};
}

void trainingFrame(const std::uint8_t* base, std::uint32_t player1, std::uint32_t player2) {
    static auto& fight_known = fightValue<bool>(false);
    const bool wanted = pvpTraining() && player1 != 0u && player2 != 0u;
    const std::lock_guard lock(g_mutex);
    if (!fight_known || !wanted) {
        fight_known = wanted;
        g_meter = {};
        g_combos = {};
        g_inputs = {};
        g_reading = {};
        for (auto& lost : g_lost) lost.store(0);
        if (!wanted) return;
    }
    // The game counts the hits of a running combo on the fighter who is hit.
    constexpr std::uint32_t kComboHits = 0x404u, kStatus = 0x4cu, kFullHp = 0x6ef4u;
    for (std::size_t player = 0; player < 2; ++player) {
        const std::size_t other = 1 - player;
        const std::uint32_t victim = other == 0 ? player1 : player2;
        g_combos[player].frame(static_cast<int>(tox2Read32(base, victim + kComboHits)),
                               static_cast<int>(g_lost[other].exchange(0)),
                               static_cast<int>(tox2Read32(base, tox2Read32(base, victim + kStatus) + kFullHp)));
    }
    if (std::exchange(g_reading.fresh, false)) {
        const std::array<FrameNumbers, 2> before{g_meter.numbers(0), g_meter.numbers(1)};
        const std::optional<int> lead = g_meter.advantage(0);
        g_meter.frame(g_reading.fighters, g_reading.speed);
        for (int player = 0; player < 2; ++player) {
            const FrameNumbers& now = g_meter.numbers(player);
            const bool ended = now.over || now.total < before[player].total;
            if (ended && before[player].total > 0 && !before[player].over) logAttack(player, before[player]);
        }
        if (const std::optional<int> now = g_meter.advantage(0); now && now != lead) {
            logInfo("METER: player 1 can act {} frames {} player 2", std::abs(*now), *now < 0 ? "after" : "before");
        }
    }
    g_reading.actors = {player1, player2};
}

}  // namespace tox2

void tox2NoteAttacksOut(const std::uint8_t* base, std::uint32_t battle) {
    using namespace tox2;
    if (!pvpTraining()) return;
    const std::lock_guard lock(g_mutex);
    if (g_reading.actors[0] == 0u) return;
    g_reading.fighters = {readFighter(base, g_reading.actors[0]), readFighter(base, g_reading.actors[1])};
    g_reading.speed = gameSpeed(base);
    g_reading.fresh = true;
    // The battle's list of the attacks that can hit in this frame: pointers to objects that know their owner and the
    // number of the attack.
    const std::uint32_t begin = tox2Read32(base, battle + 0x74u);
    const std::uint32_t end = tox2Read32(base, battle + 0x78u);
    constexpr std::uint32_t kMost = 256u;
    for (std::uint32_t at = begin; at < end && at < begin + kMost * 4u; at += 4u) {
        const std::uint32_t object = tox2Read32(base, at);
        const std::uint32_t owner = tox2Read32(base, object + 0x14u);
        for (std::size_t player = 0; player < 2; ++player) {
            if (owner != g_reading.actors[player]) continue;
            FighterFrame& fighter = g_reading.fighters[player];
            const bool running = isAttacking(fighter.action) && tox2Read32(base, object + 0x80u) == fighter.attack;
            (running ? fighter.hits : fighter.shot) = true;
        }
    }
}
