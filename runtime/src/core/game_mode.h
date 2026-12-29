#pragma once

// Which game runs: the story game with a small trainer (Vanilla) or the PvP mod (Versus). Set before guest code runs
// (--mode; every other start is Vanilla), then by the Versus row of the title screen and by leaving the Versus menu. It
// is only read everywhere else, so plain atomics are enough.

#include <atomic>
#include <optional>
#include <string_view>

namespace tox2 {

enum class GameMode { Versus, Vanilla };

namespace detail {
inline std::atomic<GameMode> g_game_mode{GameMode::Versus};
inline std::atomic<bool> g_game_mode_fixed{false};
inline std::atomic<bool> g_versus_run{false};
}  // namespace detail

inline GameMode gameMode() { return detail::g_game_mode.load(std::memory_order_relaxed); }
inline void setGameMode(GameMode mode) { detail::g_game_mode.store(mode, std::memory_order_relaxed); }
// Versus is the default, so tests and tools that never choose keep the PvP behaviour they were written for.
inline bool versusMode() { return gameMode() == GameMode::Versus; }

// --mode (or "mode" in config.json) names the mode, as our tests do. The game then stays in it, and F6 or Select opens
// the Versus menu on the field. Without it every start is the story game: the title's Versus row switches to Versus,
// and leaving the Versus menu switches back (RaeveinFG, 2026-12-26).
inline void fixGameMode(GameMode mode) {
    setGameMode(mode);
    detail::g_game_mode_fixed.store(true, std::memory_order_relaxed);
}
inline bool gameModeFixed() { return detail::g_game_mode_fixed.load(std::memory_order_relaxed); }

// Whether the save that is loaded came through Versus on the title. For as long as it is, Select held on the field
// brings the Versus menu, also after its Back. A save from the title's own Continue never has it (RaeveinFG,
// 2026-12-28).
inline void setVersusRun(bool on) { detail::g_versus_run.store(on, std::memory_order_relaxed); }
inline bool versusRun() { return detail::g_versus_run.load(std::memory_order_relaxed); }

// "vanilla" and "versus" as the --mode option and config.json spell them.
inline std::optional<GameMode> parseGameMode(std::string_view text) {
    if (text == "vanilla") return GameMode::Vanilla;
    if (text == "versus") return GameMode::Versus;
    return std::nullopt;
}

}  // namespace tox2
