#pragma once

// Determinism harness for netplay research: per-frame state hash and RNG call counts.
// Enabled by TOX2_STATE_HASH=<file> (or "1" for state_hash.log); TOX2_PVP_AUTOSTART=1 arms
// the PvP match rules at the first battle frame without the overlay (for --no-window runs).

#include <cstdint>

struct Tox2PpuContext;

namespace tox2 {

void stateHashActorHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor);
void stateHashProcHook(Tox2PpuContext* ctx, uint8_t* base, uint32_t addr);
void stateHashAutostartHook(uint8_t* base, uint32_t actor);
void stateHashFlipHook(std::uint64_t flip);
void stateHashTimeHook(Tox2PpuContext* ctx, std::uint32_t source, std::uint64_t value = 0);  // 0 mftb, 1 system_time, 2 rtc, 3 timer sleep
std::uint64_t stateHashMftbHook(Tox2PpuContext* ctx, std::uint64_t real);  // mftb + optional frame clock
std::uint64_t stateHashSystemTimeHook(std::uint64_t realUs);  // sys_time_get_system_time, frame-locked under TOX2_FRAME_TIME
std::uint64_t stateHashGuestSystemTimeHook(Tox2PpuContext* ctx, std::uint64_t hookedUs);  // systemTimeUs() value, overridden at wait sites under TOX2_FIXED_CLOCK
std::uint64_t stateHashBattleFrame();  // 0 before the battle start, then 1 per slot 0 update

// A fight that two PCs run side by side, or one that has to run twice the same way. From startFixedFight() on, called
// before the game loads the battle, the battle's clock counts its own frames, 60 to a second, and what depends on the
// PC's speed (the order in which files arrive, the work of the other threads, the random numbers) is put in order.
// endFixedFight() gives the clock back; call it once the battle is gone. Both do the same as TOX2_NETPLAY=1, which is
// always on.
// Every random number of the fight follows from `seed` and the frame it is drawn in.
inline constexpr std::uint64_t kFightSeed = 0x544f583200000001ull;
void startFixedFight(std::uint64_t seed = kFightSeed);
void endFixedFight();
bool fixedFight();
std::uint32_t fixedFightCount();  // how often startFixedFight() was called

// The files that were first needed while the fight ran, and how long its updates waited for them (tox2/load_gate.h).
struct FightFiles {
    std::uint32_t files = 0;
    std::uint32_t updates = 0;
    std::uint32_t given_up = 0;
    double total_ms = 0;
    double longest_ms = 0;
};
FightFiles fightFiles();

void stateHashThreadSwitchHook(std::uint32_t threadId, std::uint32_t r13, bool in);  // TOX2_TRACE_S45 guest lock switches

}  // namespace tox2
