#pragma once

// The values a player can pick for the rules of a Versus fight. The rules page, the training settings and the F2 window
// offer the same ones.

#include <array>
#include <cstdint>

namespace tox2 {

// Damage choices. kDamageAuto (shown "Auto") follows the fighters' level, see damageForLevel. The lower shares come
// from the Balanced damage pass: one Lv 50 combo took 86 % of the HP at 100 % and still most of it at 50 %.
inline constexpr std::uint32_t kDamageAuto = 0;
inline constexpr std::array<std::uint32_t, 9> kLocalVsDamagePercents = {kDamageAuto, 10, 25, 30, 40, 50, 100, 150, 200};
inline constexpr std::uint32_t kVersusDefaultDamagePercent = kDamageAuto;
// Auto damage by level (RaeveinFG, 2026-12-21): Lv 50 25 %, Lv 100 50 %, Lv 200 100 %. Levels between go to the next
// tier up; the higher of the two fighters' levels decides.
constexpr std::uint32_t damageForLevel(int level) { return level <= 50 ? 25u : level <= 100 ? 50u : 100u; }

// HP as a share of the fighter's own full HP.
inline constexpr std::array<std::uint32_t, 4> kLocalVsHpPercents = {100, 75, 50, 25};

}  // namespace tox2
