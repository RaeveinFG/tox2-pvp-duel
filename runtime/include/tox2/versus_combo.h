#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
#include <cstdint>

extern "C" {
#endif

// Combo rules of a Local VS duel, asked by the guest function wrappers in runtime/src/ppu_overrides/versus_combo.c.
// `actor` is a battle actor. All of them answer false outside a duel and for anyone but the two players.

// Whether `actor` already landed this arte in the combo or blockstring now running on the other player.
bool tox2ArteUsedInCombo(const uint8_t* base, uint32_t actor, uint32_t arte);

// Whether `actor` lies in a hard knockdown, where no attack may hit.
bool tox2HardKnockdown(uint32_t actor);

// Whether `actor` gets no bonus AC for the critical hit they just landed, because this combo already gave one.
bool tox2CritBonusUsed(const uint8_t* base, uint32_t actor);

// Whether `actor` is using an attack that must not move them along the ground.
bool tox2StaysInPlace(const uint8_t* base, uint32_t actor);

// Whether `hit` was blocked by `actor`, so it must not fill their ailment meters.
bool tox2BlockedNoAilment(const uint8_t* base, uint32_t actor, uint32_t hit);

// Whether these two actors are the two players of a duel.
bool tox2DuelOpponents(uint32_t actor, uint32_t other);

// Whether `actor` may cancel the attack they are in with a step now, outside the attack's own cancel window.
bool tox2StepCancel(const uint8_t* base, uint32_t actor);

// Turns `hit` from one that the attack itself guards into an unguarded one, if that attack has armor: the armor takes
// the place of the guard.
void tox2ArmorTakesGuard(uint8_t* base, uint32_t hit);

// What the armor of the attack that `actor` prepares makes of `hit`: there is none and the game decides, it takes the
// hit without a flinch, or the hit gets through. Each call counts one hit, so ask once per hit. Marks the hit as one on
// Iron Stance, held or broken, for the game's own effect and sound.
typedef enum { kTox2ArmorNone, kTox2ArmorHolds, kTox2ArmorBroken } Tox2Armor;
Tox2Armor tox2ArmorAgainst(uint8_t* base, uint32_t actor, uint32_t hit);

// Whether `hit` staggers `actor` whatever reaction the game chose: one that catches them, with long hit stun where the
// game leaves them launched or lets them go too soon, or one that always staggers.
// Asked after the damage and before the game sets the reaction.
bool tox2HitKeepsStanding(const uint8_t* base, uint32_t actor, uint32_t hit);

// The length of that hit stun, once per hit; 0 when the hit under way keeps the game's own.
float tox2TakeStandingHitStun(uint32_t actor);

// What `actor` loses to `full` damage in the game: less by the duel's damage rules for a player and nothing between two
// rounds, else `full`. `hit` is 0 for damage that is no hit, such as poison.
uint32_t tox2VersusDamage(const uint8_t* base, uint32_t actor, uint32_t full, uint32_t hit);

// What `hit` by Yuri does to `actor` on top of the game's reaction: 0 nothing, 1 a light launch in hit stun, 2 a trip,
// 3 a stagger.
uint32_t tox2YuriHitReaction(const uint8_t* base, uint32_t actor, uint32_t hit);
// Whether `hit` by Yuri lands on `actor` in the air and has numbers of its own for that; writes its push and its lift
// (the bits of two floats) to `speeds`.
bool tox2YuriAirHit(const uint8_t* base, uint32_t actor, uint32_t hit, uint32_t speeds[2]);

// Whether `actor` is Yuri (a Versus pick on Ludger's slot) starting the taunt `motion`; then one of his two is drawn.
bool tox2YuriTaunts(const uint8_t* base, uint32_t actor, uint32_t motion);

// Whether the battle is a Versus duel, on one PC or online, or Training.
bool tox2VersusDuel(void);
// Whether `actor` is Yuri.
bool tox2IsYuri(const uint8_t* base, uint32_t actor);
// Whether the text key at `key` is one of Ludger's that Yuri has his own for; writes that one to `own` (`size` bytes).
bool tox2YuriTextKey(uint8_t* base, uint32_t key, uint32_t own, uint32_t size);

// Whether `hit` was landed by a player who is Yuri; its sound and its spark are his own.
bool tox2YuriHits(const uint8_t* base, uint32_t hit);

// The room the file of the battle sounds needs when Yuri's folder has one that does not fit in the `own` bytes the game
// sets aside for it, else 0.
uint32_t tox2BattleSoundsRoom(uint32_t own);

// Whether `attack`, held against an actor by the attack object `object`, is an altered arte of Yuri's that breaks the
// limits. Those hit a fighter in a hard knockdown too.
bool tox2BreaksKnockdown(const uint8_t* base, uint32_t object);

// The altered version of `arte` that `actor` may use now: Yuri with the TP for it, whose version has not hit in the
// running combo. 0 when there is none; then the arte itself comes out.
uint32_t tox2AlteredArte(const uint8_t* base, uint32_t actor, uint32_t arte);

// What `actor` holds as the game reads their arte buttons (`both`: L2 and R2), and after that whether an arte pressed
// with both waits for its start.
void tox2NoteTriggers(const uint8_t* base, uint32_t actor, bool both);
void tox2NoteQueuedArte(const uint8_t* base, uint32_t actor);

// Whether the attack `actor` starts is an altered arte of Yuri's that breaks the limits on ground hits, knockdowns and
// launches for one more AC: one pressed with L2 held as well, or what tox2::yuriLimitBreak() says instead.
bool tox2BreaksLimits(const uint8_t* base, uint32_t actor);

// Notes whether the attack `actor` starts was paid for as one that breaks the limits.
void tox2LimitBreakPaid(const uint8_t* base, uint32_t actor, bool paid);

// Whether `actor` is Yuri and `attack` has no element, not even that of the weapon he wears.
bool tox2NoWeaponElement(const uint8_t* base, uint32_t actor, uint32_t attack);

#ifdef __cplusplus
}

namespace tox2 {

// A hit the game applies (guest addresses of the actor hit and of the hit), before the actor reacts to it.
void versusComboHit(std::uint8_t* base, std::uint32_t actor, std::uint32_t hit);

// Once per battle frame, with the two players' actors (0 when there is no duel).
void versusComboFrame(std::uint8_t* base, std::uint32_t player1, std::uint32_t player2);

// AC owed to player `index` (0 or 1) since the last call: a hard knockdown, or a critical hit while a bonus is held.
std::uint32_t takeVersusBonusAc(std::uint32_t index);

// Whether player `index` landed a critical hit that gave its bonus since the last call; the other player gets +1 AC
// too.
bool takeVersusCrit(std::uint32_t index);

// The most TP the fighter with this status record can hold, by the rules of the duel (see fullTp).
std::uint32_t fullTpOf(std::uint8_t* base, std::uint32_t status);

// Gives `actor` a share of their max TP, in thousandths, up to the max.
void giveVersusTp(std::uint8_t* base, std::uint32_t actor, std::uint32_t permille);

}  // namespace tox2
#endif
