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

// Whether `hit` must not fill the ailment meters of `actor`: they blocked it, or it belongs to a burst that brings no
// ailment.
bool tox2KeepsAilmentOff(const uint8_t* base, uint32_t actor, uint32_t hit);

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
// Whether the stick of `actor` is in the middle only because of a strong attack that they press now, so that no step
// may come of it (strongTakesStick() in core/arte_commands.h).
bool tox2StrongTakesStick(uint32_t actor);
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
// Whether `actor` is in a basic attack and has no AC or TC left for the step out of it, which costs one (RaeveinFG,
// 2026-12-27). The step is only noted then.
bool tox2CannotPayStep(const uint8_t* base, uint32_t actor);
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
// Whether every arte of `actor` has its price. In the game an arte that follows another one is free now and then, and
// for a fighter with a gauge in the place of AC it is not (RaeveinFG, 2026-12-27).
bool tox2PaysEveryArte(const uint8_t* base, uint32_t actor);
bool tox2IsChaseMove(const uint8_t* base, uint32_t actor, bool* warps);
// Whether `actor` is put to another place in this frame, by the warp or the Finisher: x, y, z. Turns them to the
// opponent.
bool tox2ChasePlace(uint8_t* base, uint32_t actor, float place[3]);
// In how many frames `actor` goes over into `motion`, where the game takes `frames`. Only a guest fighter with strings
// of their own has another number.
double tox2OwnBlend(const uint8_t* base, uint32_t actor, uint32_t motion, double frames);
// Whether `actor` is in a basic attack of Yuri's on the ground that has hit. He is free from the time on at which the
// attack's script lets him guard. After a miss or a block it runs to its end.
bool tox2FreeAfterHit(const uint8_t* base, uint32_t actor);
// `actor` is sent back to standing out of such an attack, whose motion goes on (core/motion_plays_out.h).
void tox2PlaysMotionOut(const uint8_t* base, uint32_t actor);
// The game starts `motion` of `actor` and goes over into it in `frames`. True when it has to wait for that.
bool tox2MotionWaits(uint32_t actor, uint32_t motion, double frames);
// Whether the motion of such an attack still runs while `actor` stands. When it is over, with `frames_left` of it, the
// stance starts and `frames` is what the game takes to go over into it.
bool tox2MotionPlaysOut(uint32_t actor);
bool tox2MotionIsOver(const uint8_t* base, uint32_t actor, uint32_t frames_left, double* frames);
// How fast the attack that `actor` is in plays, 1 for everybody but Yuri (yuriSpeed() in core/versus_rules.h).
float tox2AttackSpeed(const uint8_t* base, uint32_t actor);
// Whether `actor` goes after the opponent in this frame of a strong attack (strongStep() in core/versus_rules.h), and
// how fast: x and z in units a second.
bool tox2StrongStep(const uint8_t* base, uint32_t actor, float speed[2]);
// Whether `actor` is in the air in the first frames of an arte of Yuri's that does not rise yet, and stays at that
// height (holdsHeight() in core/versus_rules.h).
bool tox2HoldsHeight(const uint8_t* base, uint32_t actor);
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
// What the unblocked `hit` adds to the game's own hit stun of `actor`, mostly nothing (moreHitStun()).
float tox2MoreHitStun(const uint8_t* base, uint32_t actor, uint32_t hit);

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
// In a duel: asks for the arte select of Versus, which opens over the battle menu. False outside of one.
bool tox2AskForArteSelect(void);
// Whether `actor` is Yuri or another guest.
bool tox2IsYuri(const uint8_t* base, uint32_t actor);
// The guest who `actor` is, and the one who landed `hit`: 1 + their place among those of this run, 0 for nobody.
uint32_t tox2GuestOf(const uint8_t* base, uint32_t actor);
uint32_t tox2GuestOfHit(const uint8_t* base, uint32_t hit);
// How the labels of the battle sounds of such a guest start ("SEL_YU_BTL_").
const char* tox2GuestSounds(uint32_t guest);
// The guest who `actor` is, if they speak with a voice of their own, else 0. Yuri speaks with Ludger's as long as his
// folder has no lines ("voice.txt").
uint32_t tox2GuestVoice(const uint8_t* base, uint32_t actor);
// Writes the label of `guest`'s sound for a line of the game ("Attack_01") into `label`, `room` bytes. False when their
// battle sounds have none for it. With several for that line ("Damage_01_2") one of them is chosen.
bool tox2GuestLine(uint32_t guest, const char* line, char* label, size_t room);
// Whether `actor` is a guest who has lines of their own for the moments of their attacks
// (runtime/src/core/guest_voice.h).
bool tox2HasOwnLines(const uint8_t* base, uint32_t actor);
// The same for a guest, by 1 + their place. Their lines follow each other by the game's own rule.
bool tox2GuestHasOwnLines(uint32_t guest);
// Once per battle frame for such a fighter: writes the name of the line that comes now to `line`, `room` bytes. False
// when there is none. `time` is that of their motion, in 60ths of a second.
bool tox2OwnLineNow(const uint8_t* base, uint32_t actor, float time, char* line, size_t room);
// Whether the text key at `key` is one of Ludger's that Yuri has his own for; writes that one to `own` (`size` bytes).
bool tox2YuriTextKey(uint8_t* base, uint32_t key, uint32_t own, uint32_t size);

// The room the file of the battle sounds needs when Yuri's folder has one that does not fit in the `own` bytes the game
// sets aside for it, else 0.
uint32_t tox2BattleSoundsRoom(uint32_t own);

// Whether the attack object `object` hits a fighter in a hard knockdown too. Those with Yuri's extra pickup
// (tox2::ExtraPickup) do, and the rest of a burst that has brought it. A mystic arte always does: it is paid for when
// it starts, and the arte before it may have put the opponent down only in the frame before.
bool tox2BreaksKnockdown(const uint8_t* base, uint32_t object);

// Whether the attack `object` of a guest fighter passes over `actor`: one that is high in the air over whoever touches
// the ground (RaeveinFG, 2026-12-26), and one of Yuri's artes over whoever lies there, if it misses them in Vesperia as
// well.
bool tox2PassesOver(const uint8_t* base, uint32_t actor, uint32_t object);

// The super meter (core/super_meter.h). What `attack` costs `actor` in TP; false for everybody but the two players of a
// duel, who pay what the game says.
bool tox2MeterPrice(const uint8_t* base, uint32_t actor, uint32_t attack, uint32_t* tp);
// Whether the TP of `actor` stay as they are although the game wants to change them by `change`. `from`: the place in
// the game that asks for it, by the return address. What the players pay for their attacks is noted here. `hit`: the
// hit it comes from, or 0.
bool tox2MeterRefuses(const uint8_t* base, uint32_t actor, int32_t change, uint32_t from, uint32_t hit);

// The mystic arte that `actor` can go over to in this frame, by its attack number, else 0: the arcane arte that runs
// has hit and has come to where the game lets one follow, the TP are there (with those the arcane arte has cost), the
// running combo has had none, and no other one runs. Always 0 outside of a duel. (core/mystic_arte.h)
uint32_t tox2MysticArteDue(const uint8_t* base, uint32_t actor, double time);
// Whether the button for it has been held long enough, although the game may not see it: it has given the command for
// the arte before, and is still down.
bool tox2MysticButtonKept(const uint8_t* base, uint32_t actor);
// Pays for it: the bar is empty then. The caller starts the attack.
void tox2PayMysticArte(uint8_t* base, uint32_t actor);
// A hit of a mystic arte takes `damage` HP from `actor` now. Whoever cannot take it falls when the scene is over; the
// game would go by its own damage there, and only for player 2.
void tox2MysticHitLands(uint8_t* base, uint32_t actor, uint32_t damage, uint32_t hit);
// The script of a mystic arte is through with `actor`, who was hit by it: they lose what the hits that did not reach
// have left of its share. The game knocks them out right after this if they are marked for it (tox2MysticHitLands()).
void tox2MysticSceneEnds(uint8_t* base, uint32_t actor);
// The motion that `actor` shows in the scene of a mystic arte aimed at them, wherever the game has them stand in their
// stance. 0 for everybody else and outside of a scene.
uint32_t tox2SceneMotion(const uint8_t* base, uint32_t actor);
// The motion that `actor`, who stands in the hit stun of one of Yuri's bursts, shows until its next heavy hit, once
// they have reeled from the first one. 0 for everybody else.
uint32_t tox2BurstMotion(const uint8_t* base, uint32_t actor);
// Whether that motion goes on although the game asks for `motion`: the stance, which it wants when the time of the
// reeling is over, or the reeling from a light hit.
bool tox2KeepsBurstMotion(const uint8_t* base, uint32_t actor, uint32_t motion);
// Keeps `actor`, who shows it, from racing through it. The game lets the motion of a hit run out together with the hit
// stun and speeds it up for that in every frame near the end. This one lasts longer than any of those, and went by at
// up to fifty times its speed. Between the step of the action and the update of the motion.
void tox2KeepsBurstSpeed(uint8_t* base, uint32_t actor);
// Lifts `actor`, who falls in such a scene, off its ground.
void tox2HangInScene(uint8_t* base, uint32_t actor);
// Whether `actor` can't recover from a fall now, neither in the air nor on the ground: from the start of a mystic arte
// that is for them on, up to the end of the hard knockdown that every one of them ends in; while a burst of Yuri's runs
// or could come now, and after its last hit; and after the hit of an arte that knocks them down or throws them straight
// up (RaeveinFG, 2026-12-29).
bool tox2FallsForGood(const uint8_t* base, uint32_t actor);
// Takes back that `actor`, who lies on the ground, gets up now, while the mystic arte that has put them there still
// runs. The game sees to that in its own scenes, but it does not know that the arte of a guest is one: they were
// halfway up when it ended, and then lay down again.
void tox2StaysDownInScene(uint8_t* base, uint32_t actor);
// Whether the game is just now looking at somebody for whom tox2FallsForGood() is true (ppu_overrides/versus_combo.c).
bool tox2RecoveryIsShut(void);
// Whether the picture of a duel has to jump to the players, since a scene has just put them down somewhere.
bool tox2AfterMysticScene(void);
// The burst arte that `actor` has asked for with R2 and can go over to now, by its attack number, else 0: only Yuri,
// out of an arte of his that has one and has hit, once in a combo. (core/burst_arte.h) `time`: that of the motion,
// which the windows for the next attack go by.
uint32_t tox2BurstDue(const uint8_t* base, uint32_t actor, double time);
// The same for an `actor` whose arte is over and who stands, walks or runs: the press still counts for a while.
uint32_t tox2BurstAfterArte(const uint8_t* base, uint32_t actor);
// The caller starts it now: its level is settled. And it has started: the press is used up.
void tox2BurstStarts(const uint8_t* base, uint32_t actor);
void tox2BurstStarted(uint32_t actor);
// What Yuri's scripts can ask the program about a fighter, by numbers that the game does not have.
enum {
    kTox2AsksBurstLevel = 0x7f01u,  // the level, 1 to 3, of the burst that they have started last; 0 for none
    // 1 as long as their running attack has hit nobody, or only somebody who blocked. Raging Blast and Shredding Palm
    // ask after their first strike and end there if so, as in Vesperia.
    kTox2AsksNoHit = 0x7f02u,
    kTox2AsksDistance = 0x7f03u,   // how far away the opponent is on the ground, in whole units
    kTox2AsksExtraJabs = 0x7f04u,  // how many jabs the presses have added to Brutal Fang so far, 0 to 3
    kTox2AsksWolfTaps = 0x7f10u,   // how many strikes the taps bring to Yuri's mystic arte (core/savage_wolf.h)
    kTox2AsksWolfLow = 0x7f11u,    // 1 if it has its ending for few HP
};
// The answer for `actor`. 0 for whoever is not one of the two players of a duel.
uint32_t tox2ScriptAnswer(const uint8_t* base, uint32_t actor, uint32_t what);
// Whether `attack` must not start because of Yuri's order of artes: base, altered, arcane, burst. An arte does not come
// out of a higher one, a burst only with its press, and the computer uses no altered arte.
bool tox2GoesBack(const uint8_t* base, uint32_t actor, uint32_t attack);
// Whether `attack` is a mystic arte and `actor` one of the two players of a duel. It costs them no AC; in the game
// those of Muzet and Gaius do.
bool tox2IsMysticArte(uint32_t actor, uint32_t attack);
// Whether the scene of a mystic arte is shown in a duel.
bool tox2MysticSceneRuns(const uint8_t* base);

// The mystic arte of a guest, Yuri's (core/savage_wolf.h) or one with a scene of its own (core/guest_scene.h), is no
// scene of the game's, only an arte that has the same rules. Whether one runs.
bool tox2GuestMysticRuns(const uint8_t* base);
// Whether a K.O. has to wait for the end of the scene that is shown. A guest's arte lets the loser fall near its end.
bool tox2SceneHoldsKo(const uint8_t* base);
// Once per frame of an attack of `actor`: during that arte, puts both to their places at this `time` of the motion.
// Gives the opponent in the one frame in which they fall, for the game's function that knocks out after a scene, else
// 0.
uint32_t tox2GuestMysticFrame(uint8_t* base, uint32_t actor, double time);

// The altered version of `arte` that `actor` may use now: Yuri with the TP for it, whose version has not hit in the
// running combo. 0 when there is none; then the arte itself comes out.
uint32_t tox2AlteredArte(const uint8_t* base, uint32_t actor, uint32_t arte);

// Notes how `actor` asks for an arte, by its motion or not, as the game reads their arte buttons.
void tox2NotePress(uint32_t actor);

// Whether `actor`, a guest with more artes than the game has places, presses one of the others now (extraArtes() in
// core/arte_commands.h). Writes the eight artes that lie on the arte button instead, as its record has them.
bool tox2ExtraArtes(uint32_t actor, uint32_t artes[8]);

// Notes that `actor`, the guest, starts an attack: an arte done with its motion hits harder until its next start.
void tox2GuestAttacks(const uint8_t* base, uint32_t actor);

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
struct PictureLook;
struct VersusGauge;
class BurstRest;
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
// The last burst of `actor` and the time until the next one; nothing before the first, and for everybody but Yuri.
std::optional<BurstRest> versusBurstRest(std::uint32_t actor);

// AC owed to player `index` (0 or 1) since the last call: a hard knockdown, or a critical hit while a bonus is held.
std::uint32_t takeVersusBonusAc(std::uint32_t index);

// For the overlay: whether the scene of a mystic arte is shown, which has the picture for itself.
bool mysticSceneShown();
// For how many frames the cut-in of a guest's mystic arte has been shown; below 0 when it is not.
float cutInFrame();
// Whose cut-in that is, as a place in loadedGuests().
std::size_t cutInGuest();
// Which of the scenes in the list of the cut-in (core/cut_in.h) that is.
std::uint32_t cutInScene();
// How the picture looks now, during that arte. Any thread.
PictureLook pictureLookNow();
// AC that player `index` has spent since the last call on something that is no attack: steps out of basic attacks and
// Yuri's extra pickup. The scaling counts the attacks by AC.
std::uint32_t takeOtherAcSpent(std::uint32_t index);
// The two players have been put at their starts: the marks, the chases and the combos on both are gone.
void resetChaseLinks();
// For the unit tests: the other setting of kMissHoldsGuard (core/commitment.h).
void setMissHoldsGuard(bool holds);
// The same for kBlockHoldsGuard.
void setBlockHoldsGuard(bool holds);

// Whether player `index` landed a critical hit that gave its bonus since the last call; the other player gets +1 AC
// too.
bool takeVersusCrit(std::uint32_t index);

// The most TP the fighter with this status record can hold, by the rules of the duel (see fullTp).
std::uint32_t fullTpOf(const std::uint8_t* base, std::uint32_t status);

// The super meter of player `index` (0 or 1): TP for something that does not come with a hit (core/meter_numbers.h).
enum class MeterSource : std::uint8_t;
void gainMeter(std::uint8_t* base, std::uint32_t index, MeterSource source);
// Whether that player, who has just changed sides with the opponent, has dodged an attack by it (isPerfectDodge()).
bool versusDodged(const std::uint8_t* base, std::uint32_t index);
// Once per frame of the duel, with the player's status record: puts the TP of the meter there and returns them.
// Whatever else the game has done to them is undone.
std::uint32_t holdMeter(std::uint8_t* base, std::uint32_t index, std::uint32_t status);
// Both start afresh: empty, or full in Training when it is set like that.
void startMeters();
// Writes a line for each player: where their TP came from since the last call.
void logMeters();

}  // namespace tox2
#endif
