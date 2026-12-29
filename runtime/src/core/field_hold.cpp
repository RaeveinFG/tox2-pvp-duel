#include "tox2/field_hold.h"

#include <atomic>
#include <chrono>
#include <string>

#include "core/game_mode.h"
#include "core/guest_dump.h"
#include "core/log.h"

namespace {
std::atomic<bool> g_field_held{false};

constexpr int kNothing = -1;
constexpr int kNewMap = 0;
constexpr int kFromBattle = 1;
// Only the game's thread uses these.
int g_left_out = kNothing;
std::string g_left_out_map;
constexpr std::chrono::seconds kProtection{3};
std::chrono::steady_clock::time_point g_protected_until{};
}  // namespace

bool tox2FieldHeld(void) { return g_field_held.load(std::memory_order_relaxed); }

void tox2HoldField(bool held) { g_field_held.store(held, std::memory_order_relaxed); }

bool tox2EnemiesMayTouch(void) { return !tox2FieldHeld() && std::chrono::steady_clock::now() >= g_protected_until; }

void tox2ProtectParty(void) { g_protected_until = std::chrono::steady_clock::now() + kProtection; }

bool tox2EnemiesMayCome(const char* map, bool back) {
    tox2::mapReached();
    const bool may = !tox2::versusMode();
    // The game picks who stands on a map when the party arrives and puts the same ones out again after a battle. After
    // a match on a map whose enemies were never picked, that still has to be done.
    const bool never_picked = g_left_out == kNewMap && g_left_out_map == map;
    g_left_out = may ? kNothing : back && !never_picked ? kFromBattle : kNewMap;
    g_left_out_map = map;
    if (!may) tox2::logInfo("VERSUS: the enemies of {} stay away until Versus is left", map);
    return may;
}

void tox2EnemiesTakenAway(const char* map) {
    // As when a battle begins, which takes them away as well.
    g_left_out = kFromBattle;
    g_left_out_map = map;
}

int tox2EnemiesLeftOut(const char* map) {
    return g_left_out != kNothing && !tox2::versusMode() && g_left_out_map == map ? g_left_out : kNothing;
}
