#include "tox2/field_hold.h"

#include <atomic>

#include "core/game_mode.h"

namespace {
std::atomic<bool> g_field_held{false};
}  // namespace

bool tox2FieldHeld(void) { return g_field_held.load(std::memory_order_relaxed); }

void tox2HoldField(bool held) { g_field_held.store(held, std::memory_order_relaxed); }

bool tox2FieldHasEnemies(void) { return !tox2::versusMode(); }
