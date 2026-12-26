#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
#include <cstdint>
#include <optional>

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

// Whether `actor` ends the step, the landing or the slide after a run they are in now to run, because they hold free
// run or a direction. Only a guest fighter with the D-pad controls does.
bool tox2RunsFromStep(const uint8_t* base, uint32_t actor);
// Whether the guard button gives `actor` a dash in the direction of the left stick now, as in free run. Only a guest
// fighter with the D-pad controls has one.
bool tox2CanDash(const uint8_t* base, uint32_t actor);
// Whether a step that `actor` asks for now has to wait, because they recover from a dash that went another way
// (DashRecovery in core/arte_commands.h).
bool tox2RecoversFromDash(uint32_t actor);
// The same for every other fighter (RaeveinFG, 2026-12-26). After a step of theirs the next one starts at once only in
// the same direction, so the game has to note it first: tox2RefusesStep() says whether `step`, which the actor asks for
// now, has to wait, and *comes_later whether the game may keep it until the end of the recovery.
bool tox2RecoversFromStep(const uint8_t* base, uint32_t actor);
bool tox2RefusesStep(const uint8_t* base, uint32_t actor, uint32_t step, bool* comes_later);
// Whether the attack that runs has touched nobody so far, neither as a hit nor as a blocked one. Then nothing comes out
// of it before its end (RaeveinFG, 2026-12-26). Not for moves that never touch anybody.
bool tox2HasMissed(const uint8_t* base, uint32_t actor);
// Whether that goes for a guard and a jump as well (kMissHoldsGuard in core/commitment.h).
bool tox2MissHoldsGuard(void);
// Whether it is a basic attack that has touched nobody, and a step may come out of it now. Nothing else may (RaeveinFG,
// 2026-12-26).
bool tox2MissLetsStepOut(const uint8_t* base, uint32_t actor);
// Whether `actor` is at the beginning of such a step, so that no attack may start (StepOutOfMiss in core/commitment.h).
bool tox2StepHoldsAttacks(uint32_t actor);
// Whether the attack that runs has been blocked and has not hit. Then the next attack comes out of it, but no step and
// no jump (RaeveinFG, 2026-12-26), and whether that goes for a guard as well (kBlockHoldsGuard).
bool tox2OnlyBlocked(const uint8_t* base, uint32_t actor);
bool tox2BlockHoldsGuard(void);
// Whether `actor` is Alvin in an attack that lets no step out so far. His charge may come out of it, and the step out
// of the charge waits until that attack would have been over (ChargeHold in core/commitment.h): in `frames` frames.
bool tox2MayCharge(const uint8_t* base, uint32_t actor);
void tox2NoteAttackEnd(uint32_t actor, uint32_t frames);
// The chase of a guest fighter whose folder has the moves for it (core/chase_link.h). Whether `hit` lands on `actor`
// while the opponent's link runs: they reel from it whatever it does elsewhere.
bool tox2HitInLink(const uint8_t* base, uint32_t actor, uint32_t hit);
// Whether the mark of `actor` has just come, so that its sound is due. True once.
bool tox2TakeBell(uint32_t actor);
// Whether the opponent's link starts with the hit under way on `actor`, so that both stand still for so many frames.
// True once.
double tox2TakeStandstill(uint32_t actor);
// Whether a link moves `actor` in this frame instead of the game, and how fast: x, y, z in units a second.
// `frame_time`: the length of the frame in seconds. Ask for the speed once in every frame.
bool tox2LinkMoves(const uint8_t* base, uint32_t actor);
void tox2LinkSpeed(uint32_t actor, double frame_time, float speed[3]);
// Whether the link of `actor` runs. Their guard button is the warp then.
bool tox2ChaseRuns(uint32_t actor);
// The attack that `actor` goes over into now, the warp or the Finisher, else 0. `guard_pressed`: the guard button was
// pressed in this frame. Whoever gets a number has to start that attack.
uint32_t tox2NextChaseMove(const uint8_t* base, uint32_t actor, bool guard_pressed);
// Whether `attack` is one of the two, for `actor`; `warps`: the warp.
bool tox2IsChaseAttack(const uint8_t* base, uint32_t actor, uint32_t attack, bool* warps);
// The same for the attack `actor` is in.
bool tox2IsChaseMove(const uint8_t* base, uint32_t actor, bool* warps);
// Whether `actor` is put to another place in this frame, by the warp or the Finisher: x, y, z. Turns them to the
// opponent.
bool tox2ChasePlace(uint8_t* base, uint32_t actor, float place[3]);
// In how many frames `actor` goes over into `motion`, where the game takes `frames`. Only a guest fighter with strings
// of their own has another number.
double tox2OwnBlend(const uint8_t* base, uint32_t actor, uint32_t motion, double frames);
// Whether `actor` goes after the opponent in this frame of a strong attack (strongStep() in core/versus_rules.h), and
// how fast: x and z in units a second.
bool tox2StrongStep(const uint8_t* base, uint32_t actor, float speed[2]);
// Whether `actor` stands still now because an attack of theirs begins. Only a guest fighter with the D-pad controls
// does; everybody else slides on with the speed they come with.
bool tox2StandsForAttack(const uint8_t* base, uint32_t actor);
// Whether `actor` stops after a run now, as a guest fighter with the D-pad controls does it, and the friction for that
// in this frame. `frame_time`: what the game multiplies speeds by in every frame.
bool tox2StopsShort(const uint8_t* base, uint32_t actor);
double tox2StoppingFriction(const uint8_t* base, uint32_t actor, double frame_time);
// Whether `actor` is a player with the D-pad controls: such a fighter never walks backwards.
bool tox2NeverWalksBack(const uint8_t* base, uint32_t actor);
// Whether `actor` is a guest fighter and `attack` none of theirs (foreignToGuest() in core/guest_fighter.h).
bool tox2NotOfGuest(const uint8_t* base, uint32_t actor, uint32_t attack);
// Whether `attack` is a normal of a guest with strings of their own, other than the one the next press of `actor`
// brings. Such strings do not follow the game's own rules.
bool tox2NotTheNextNormal(const uint8_t* base, uint32_t actor, uint32_t attack);
// Whether the gauge that `actor` has in the place of AC holds back `attack` (core/tc_counter.h). Asked after
// tox2NotTheNextNormal(). Only a guest fighter can have one.
bool tox2TcRefuses(const uint8_t* base, uint32_t actor, uint32_t attack);
// Whether the last TC of `actor` has just come back, so that its sound is due. True once.
bool tox2TakeChime(uint32_t actor);
// Whether `actor` is a guest fighter in the middle of `attack`, an arte or the launch of a chase. It must not start out
// of itself: the game does not start the script of an attack that is running already, so the second one would never
// end. Normals follow each other in the game's own order, in which none comes twice.
bool tox2RunsAlready(const uint8_t* base, uint32_t actor, uint32_t attack);
// Whether `actor`, a guest fighter with strings of their own, is in a break attack and `attack` is another one or a
// basic attack. Only an arte, a step or the warp follows a break attack.
bool tox2FollowsBreak(const uint8_t* base, uint32_t actor, uint32_t attack);
// The motion with which `actor` comes down from a step or a backstep, for a guest who has one of their own, else 0.
uint32_t tox2StepLanding(const uint8_t* base, uint32_t actor);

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

// The game makes room for Yuri's rows in its tables, once at its start: how many bytes it still has to set aside for
// them (0 without his files), and where they are.
uint32_t tox2YuriTablesRoom(void);
void tox2YuriTablesAt(uint32_t address);
// Yuri's row in the game's fighter table and his attack list when the party member at `position` is Yuri, else 0.
uint32_t tox2YuriFighterRow(uint32_t position);
uint32_t tox2YuriAttackList(uint32_t position);
// Whether `actor`, the fighter the game is building, is Yuri.
bool tox2BuildsYuri(const uint8_t* base, uint32_t actor);

// Whether `actor` is Yuri (for the game a second Ludger) starting the taunt `motion`; then one of his two is drawn.
bool tox2YuriTaunts(const uint8_t* base, uint32_t actor, uint32_t motion);

// Whether the battle is a Versus duel, on one PC or online, or Training.
bool tox2VersusDuel(void);
// Whether `actor` is Yuri or another guest.
bool tox2IsYuri(const uint8_t* base, uint32_t actor);
// The guest who `actor` is, and the one who landed `hit`: 1 + their place among those of this run, 0 for nobody.
uint32_t tox2GuestOf(const uint8_t* base, uint32_t actor);
uint32_t tox2GuestOfHit(const uint8_t* base, uint32_t hit);
// How the labels of the battle sounds of such a guest start ("SEL_YU_BTL_").
const char* tox2GuestSounds(uint32_t guest);
// The guest who `actor` is, if they speak with a voice of their own, else 0. Yuri speaks with Ludger's.
uint32_t tox2GuestVoice(const uint8_t* base, uint32_t actor);
// Writes the label of `guest`'s sound for a line of the game ("Attack_01") into `label`, `room` bytes. False when their
// battle sounds have none for it.
bool tox2GuestLine(uint32_t guest, const char* line, char* label, size_t room);
// Whether the text key at `key` is one of Ludger's that Yuri has his own for; writes that one to `own` (`size` bytes).
bool tox2YuriTextKey(uint8_t* base, uint32_t key, uint32_t own, uint32_t size);

// The room the file of the battle sounds needs when Yuri's folder has one that does not fit in the `own` bytes the game
// sets aside for it, else 0.
uint32_t tox2BattleSoundsRoom(uint32_t own);

// Whether `attack`, held against an actor by the attack object `object`, is an altered arte of Yuri's that breaks the
// limits. Those hit a fighter in a hard knockdown too.
bool tox2BreaksKnockdown(const uint8_t* base, uint32_t object);

// Whether the attack `object`, one that a guest fighter does high in the air, passes over `actor`, who touches the
// ground (RaeveinFG, 2026-12-26: "it shouldnt be able to hit them because the blade is far above their head").
bool tox2PassesOver(const uint8_t* base, uint32_t actor, uint32_t object);

// The altered version of `arte` that `actor` may use now: Yuri with the TP for it, whose version has not hit in the
// running combo. 0 when there is none; then the arte itself comes out.
uint32_t tox2AlteredArte(const uint8_t* base, uint32_t actor, uint32_t arte);

// What `actor` holds as the game reads their arte buttons (`both`: L2 and R2), and after that whether an arte pressed
// with both waits for its start.
void tox2NoteTriggers(const uint8_t* base, uint32_t actor, bool both);
void tox2NoteQueuedArte(const uint8_t* base, uint32_t actor);

// Whether `actor`, a guest with more artes than the game has places, presses one of the others now (extraArtes() in
// core/arte_commands.h). Writes the eight artes that lie on the arte button instead, as its record has them.
bool tox2ExtraArtes(uint32_t actor, uint32_t artes[8]);

// Whether the attack `actor` starts is an altered arte of Yuri's that breaks the limits on ground hits, knockdowns and
// launches for one more AC: one pressed with L2 held as well, or what tox2::yuriLimitBreak() says instead.
bool tox2BreaksLimits(const uint8_t* base, uint32_t actor);

// Notes that `actor`, the guest, starts an attack: an arte done with its motion hits harder until its next start.
void tox2GuestAttacks(const uint8_t* base, uint32_t actor);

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

// The actor of player `index` (0 or 1) in the duel that is on, else 0.
std::uint32_t versusActor(std::uint32_t index);

struct FighterMoment;
struct VersusGauge;
namespace net {
struct NetPad;
}
// What the game gets of `pad` from player `index` (0 or 1), once per frame, online on both PCs: a fighter who recovers
// from a dash cannot do everything. Any other pad comes back as it is.
net::NetPad versusFightPad(std::uint32_t index, const net::NetPad& pad);
// What player `index` (0 or 1) did in the last frame of the duel. Any thread.
FighterMoment versusMoment(std::uint32_t index);

// Whether `actor` has a gauge in the place of AC. Their AC stays full then.
bool versusHasGauge(const std::uint8_t* base, std::uint32_t actor);
// What the display shows of it and of the mark of their chase; nothing for everybody else.
std::optional<VersusGauge> versusGauge(const std::uint8_t* base, std::uint32_t actor);

// AC owed to player `index` (0 or 1) since the last call: a hard knockdown, or a critical hit while a bonus is held.
std::uint32_t takeVersusBonusAc(std::uint32_t index);
// The two players have been put at their starts: the marks and chases are gone.
void resetChaseLinks();
// For the unit tests: the other setting of kMissHoldsGuard (core/commitment.h).
void setMissHoldsGuard(bool holds);
// The same for kBlockHoldsGuard.
void setBlockHoldsGuard(bool holds);

// Whether player `index` landed a critical hit that gave its bonus since the last call; the other player gets +1 AC
// too.
bool takeVersusCrit(std::uint32_t index);

// The most TP the fighter with this status record can hold, by the rules of the duel (see fullTp).
std::uint32_t fullTpOf(std::uint8_t* base, std::uint32_t status);

// Gives `actor` a share of their max TP, in thousandths, up to the max.
void giveVersusTp(std::uint8_t* base, std::uint32_t actor, std::uint32_t permille);

}  // namespace tox2
#endif
