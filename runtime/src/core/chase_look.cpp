#include "core/chase_look.h"

#include <mutex>

namespace tox2 {

namespace {

// The game is a few pictures ahead of the screen. They are shown in the order in which it asks for them, so a picture
// is known by its number.
struct Kept {
    std::uint64_t picture = 0;
    std::optional<ChaseView> view;
};
std::mutex g_mutex;
std::array<Kept, 8> g_kept;
std::uint64_t g_asked = 0;
std::optional<ChaseView> g_noted;

}  // namespace

void noteChaseView(const ChaseView& view) {
    const std::lock_guard lock(g_mutex);
    g_noted = view;
}

void forgetChaseView() {
    const std::lock_guard lock(g_mutex);
    g_noted.reset();
}

void chaseViewIsShown() {
    const std::lock_guard lock(g_mutex);
    ++g_asked;
    g_kept[g_asked % g_kept.size()] = {.picture = g_asked, .view = g_noted};
}

std::optional<ChaseView> chaseViewOf(std::uint64_t picture) {
    const std::lock_guard lock(g_mutex);
    const Kept& kept = g_kept[picture % g_kept.size()];
    return kept.picture == picture ? kept.view : std::nullopt;
}

}  // namespace tox2
