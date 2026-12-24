#include "tox2/body_push.h"

#include <array>
#include <atomic>
#include <cstdlib>

#include "core/fight_state.h"
#include "core/log.h"
#include "core/state_hash.h"
#include "core/threads.h"
#include "core/versus_rules.h"

namespace {
constexpr std::uint32_t kActorStride = 0x800u;
constexpr std::uint32_t kActorSlots = 16u;

std::atomic<std::uint32_t> g_table{0};
std::atomic<std::uint32_t> g_slots{0};
std::array<std::array<std::atomic<float>, 2>, kActorSlots> g_player_push{};  // x and z per table slot
[[maybe_unused]] const bool g_player_push_tracked = tox2::trackFightValue(g_player_push, tox2::FightScope::Fight);

bool pushKept() {
    static const bool kept = [] {
        const char* value = std::getenv("TOX2_PVP_HIDDEN_PUSH");  // NOLINT(concurrency-mt-unsafe): read once
        return value != nullptr && value[0] == '1';
    }();
    return kept && !tox2::fixedFight();  // both sides of an online fight need the same
}

// The table slot of the actor at `actor`, or kActorSlots when it is not the start of a slot.
std::uint32_t slotOf(std::uint32_t actor) {
    const std::uint32_t offset = actor - g_table.load(std::memory_order_relaxed);
    if (offset % kActorStride != 0u || offset / kActorStride >= kActorSlots) return kActorSlots;
    return offset / kActorStride;
}
}  // namespace

bool tox2HiddenEnemyBody(std::uint32_t actor) {
    const std::uint32_t slots = g_slots.load(std::memory_order_relaxed);
    if (slots == 0u || !tox2::pvpLocalVsDuel() || pushKept()) return false;
    const std::uint32_t slot = slotOf(actor);
    return slot < kActorSlots && (slots >> slot & 1u) != 0u;
}

bool tox2DuelPlayers(std::uint32_t a, std::uint32_t b) {
    if (!tox2::pvpLocalVsDuel()) return false;
    const std::uint32_t table = g_table.load(std::memory_order_relaxed);
    if (table == 0u) return false;
    const std::uint32_t player1 = table + tox2::pvpPlayer1Slot() * kActorStride;
    const std::uint32_t player2 = table + tox2::pvpPlayer2Slot() * kActorStride;
    return (a == player1 && b == player2) || (a == player2 && b == player1);
}

bool tox2HoldsGround(std::uint32_t action, std::uint32_t other_action) {
    return tox2::holdsGround(action, other_action);
}

void tox2AddPlayerPush(std::uint32_t actor, float x, float z) {
    const std::uint32_t slot = slotOf(actor);
    if (slot >= kActorSlots) return;
    g_player_push[slot][0].fetch_add(x, std::memory_order_relaxed);
    g_player_push[slot][1].fetch_add(z, std::memory_order_relaxed);
}

void tox2TakePlayerPush(std::uint32_t actor, float push[2]) {
    const std::uint32_t slot = slotOf(actor);
    push[0] = slot < kActorSlots ? g_player_push[slot][0].exchange(0.0f, std::memory_order_relaxed) : 0.0f;
    push[1] = slot < kActorSlots ? g_player_push[slot][1].exchange(0.0f, std::memory_order_relaxed) : 0.0f;
}

void tox2SetHiddenEnemyBodies(std::uint32_t table, std::uint32_t slots) {
    g_table.store(table, std::memory_order_relaxed);
    if (g_slots.exchange(slots, std::memory_order_relaxed) == slots || slots == 0u) return;
    if (tox2::pvpLocalVsDuel()) {
        tox2::logInfo("PVP: Local VS, hidden enemies (slots 0x{:x}) {}", slots,
                      pushKept() ? "still push the fighters (TOX2_PVP_HIDDEN_PUSH=1)" : "do not push the fighters");
    }
}
