// Tests of the random song for a duel (core/fight_music.h). Without the game.

#include <array>
#include <cstdint>
#include <cstdio>
#include <map>
#include <set>

#include "core/fight_music.h"

namespace {

int g_passed = 0;
int g_failed = 0;

void check(bool ok, const char* what, int line) {
    ++(ok ? g_passed : g_failed);
    if (!ok) std::printf("line %d failed: %s\n", line, what);
}
#define CHECK(condition) check((condition), #condition, __LINE__)

constexpr std::size_t kNone = 1000;
constexpr std::array kAllPacks{107u, 109u, 110u, 111u, 112u, 122u};

std::map<std::size_t, int> draw(std::span<const std::uint32_t> packs, std::size_t last) {
    std::map<std::size_t, int> count;
    for (std::uint64_t i = 0; i < 27000; ++i) ++count[tox2::drawFightSong(packs, 0x544f583200000001ull + i, last)];
    return count;
}

void testEverySongComesUp() {
    const std::map<std::size_t, int> count = draw(kAllPacks, kNone);
    CHECK(count.size() == tox2::fightSongs().size());
    for (const auto& [song, times] : count) CHECK(times > 800 && times < 1200);
}

void testOnlySongsThatAreInstalled() {
    for (const auto& [song, times] : draw({}, kNone)) CHECK(tox2::fightSongs()[song].pack == 0u);
    std::set<std::uint32_t> packs;
    for (const auto& [song, times] : draw(std::array{111u, 122u}, kNone)) packs.insert(tox2::fightSongs()[song].pack);
    CHECK(packs == (std::set<std::uint32_t>{0u, 111u}));
}

void testNotTheSameTwiceInARow() {
    for (std::size_t last = 0; last < tox2::fightSongs().size(); ++last) CHECK(!draw(kAllPacks, last).contains(last));
}

// Online both PCs work it out for themselves.
void testTheSameNumberGivesTheSameSong() {
    for (std::uint64_t number = 1; number < 100; ++number) {
        CHECK(tox2::drawFightSong(kAllPacks, number, kNone) ==
              tox2::drawFightSong(std::array{122u, 112u, 111u, 110u, 109u, 107u}, number, kNone));
    }
}

void testNamesFitTheGamesList() {
    for (const tox2::FightSong& song : tox2::fightSongs()) CHECK(!song.name.empty() && song.name.size() < 0x30u);
}

}  // namespace

int main() {
    testEverySongComesUp();
    testOnlySongsThatAreInstalled();
    testNotTheSameTwiceInARow();
    testTheSameNumberGivesTheSameSong();
    testNamesFitTheGamesList();
    std::printf("fight music tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed != 0 ? 1 : 0;
}
