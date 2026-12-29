// Wrappers for the combo rules of a Local VS duel. Each one answers for the rule and otherwise runs the generated body.

#include <string.h>

#include "tox2/versus_combo.h"

#include "tox2/ppu.h"
#include "tox2/pvp_ai_skip.h"
#include "tox2/round_poses.h"
#include "tox2/training_frames.h"

// Whether an actor (r3) can use an attack (r4) now: AC, TP, mastery, weapon. Every way to start an attack asks it.
TOX2_PPU_FUNC(fn_000703f4_generated);
TOX2_PPU_FUNC(fn_000703f4) {
    bool warps = false;
    if (tox2IsChaseAttack(base, (uint32_t)ctx->gpr[3], (uint32_t)ctx->gpr[4], &warps)) {
        // Only the link decides about these two: they also start in the air and without AC.
        ctx->gpr[3] = tox2ChaseRuns((uint32_t)ctx->gpr[3]) ? 1u : 0u;
        return;
    }
    if (tox2NotOfGuest(base, (uint32_t)ctx->gpr[3], (uint32_t)ctx->gpr[4]) ||
        tox2ArteUsedInCombo(base, (uint32_t)ctx->gpr[3], (uint32_t)ctx->gpr[4]) ||
        tox2RunsAlready(base, (uint32_t)ctx->gpr[3], (uint32_t)ctx->gpr[4]) ||
        ((uint32_t)ctx->gpr[5] == 0u && tox2StepHoldsAttacks((uint32_t)ctx->gpr[3])) ||
        tox2FollowsBreak(base, (uint32_t)ctx->gpr[3], (uint32_t)ctx->gpr[4]) ||
        tox2NotTheNextNormal(base, (uint32_t)ctx->gpr[3], (uint32_t)ctx->gpr[4]) ||
        tox2TcRefuses(base, (uint32_t)ctx->gpr[3], (uint32_t)ctx->gpr[4]) ||
        ((uint32_t)ctx->gpr[5] == 0u && tox2GoesBack(base, (uint32_t)ctx->gpr[3], (uint32_t)ctx->gpr[4]))) {
        ctx->gpr[3] = 0;
        return;
    }
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    if (tox2IsMysticArte(actor, (uint32_t)ctx->gpr[4])) {
        enum { kFlags = 0x19cu, kNeedsNoAc = 0x100000u };
        const uint32_t flags = tox2Read32(base, actor + kFlags);
        tox2Write32(base, actor + kFlags, flags | kNeedsNoAc);
        fn_000703f4_generated(ctx, base);
        tox2Write32(base, actor + kFlags, flags);
        return;
    }
    TOX2_TAIL(fn_000703f4_generated);
}

// Sets the damage of a hit (r3). fn_00089060 calls it once the guard took its part off the damage and before it treats
// the hit as guarded or not. An attack with armor makes its user guard in the game; from here on the hit is one on the
// armor, so it keeps the lower damage and fn_0005947c is asked about it.
TOX2_PPU_FUNC(fn_000a8dc0_generated);
TOX2_PPU_FUNC(fn_000a8dc0) {
    tox2ArmorTakesGuard(base, (uint32_t)ctx->gpr[3]);
    TOX2_TAIL(fn_000a8dc0_generated);
}

// Whether an actor (r3) takes a hit (r4) without a flinch. fn_00089060 asks once for every hit that was not blocked.
// The generated body says yes to everything while the actor is in the part of an arte that nothing stops, and otherwise
// goes by the Iron Stance gauge. An attack with armor in Versus has its own count instead.
TOX2_PPU_FUNC(fn_00059f6c_generated);
TOX2_PPU_FUNC(fn_00059f6c) {
    const Tox2Armor armor = tox2ArmorAgainst(base, (uint32_t)ctx->gpr[3], (uint32_t)ctx->gpr[4]);
    if (armor != kTox2ArmorNone) {
        ctx->gpr[3] = armor == kTox2ArmorHolds ? 1u : 0u;
        return;
    }
    TOX2_TAIL(fn_00059f6c_generated);
}

// Registers an attack (r4) that touches an actor (r3) as a hit. The generated body returns at once for an actor that
// attacks pass through (bit 0 of +0x190); a hard knockdown does the same, except for an attack with Yuri's extra pickup.
TOX2_PPU_FUNC(fn_00082d98_generated);
TOX2_PPU_FUNC(fn_00082d98) {
    if (tox2HardKnockdown((uint32_t)ctx->gpr[3]) && !tox2BreaksKnockdown(base, (uint32_t)ctx->gpr[4])) return;
    if (tox2PassesOver(base, (uint32_t)ctx->gpr[3], (uint32_t)ctx->gpr[4])) return;
    TOX2_TAIL(fn_00082d98_generated);
}

// Looks for hits: every attack that is out against every actor, once per battle frame. r3 is the battle system.
TOX2_PPU_FUNC(fn_000e11fc_generated);
TOX2_PPU_FUNC(fn_000e11fc) {
    tox2NoteAttacksOut(base, (uint32_t)ctx->gpr[3]);
    TOX2_TAIL(fn_000e11fc_generated);
}

// Whether an actor (r3) can support another (r4) with a heal or a buff. Every choice of a target asks it: the game's
// own, the d-pad's while casting, and area heals. Both players are party members, so the opponent would pass.
TOX2_PPU_FUNC(fn_00068a84_generated);
TOX2_PPU_FUNC(fn_00068a84) {
    if (tox2DuelOpponents((uint32_t)ctx->gpr[3], (uint32_t)ctx->gpr[4])) {
        ctx->gpr[3] = 0;
        return;
    }
    TOX2_TAIL(fn_00068a84_generated);
}

// Moves an actor (r3) by one frame: adds the acceleration at +0x10c to the velocity at +0x100 (both x, y, z), then
// steps by the velocity turned by the angle at +0x150. An attack's script sets all three. The height stays the game's.
// What stops somebody on the ground is a friction from their own values.
TOX2_PPU_FUNC(fn_00097648_generated);
TOX2_PPU_FUNC(fn_000391e4);  // puts a model (r3) to a place (r4: x, y, z)
static bool startsChaseMove(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor);
static bool startsBurstAfterArte(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor);
TOX2_PPU_FUNC(fn_000465b0_generated);  // plays a sound (r4: its name) where an actor (r3) stands
// Plays a sound of the guest's folder where they stand, between two things the game does: nothing it holds changes.
// `name` is the end of its label.
static void playOwnSound(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor, const char* name) {
    enum { kStackFrame = 0xc0u, kNameAt = 0x80u, kMostLetters = 0x30u };
    const uint32_t guest = tox2GuestOf(base, actor);
    if (guest == 0u) return;
    const char* sounds = tox2GuestSounds(guest);
    const size_t start = strlen(sounds), end = strlen(name) + 1u;
    if (start + end > kMostLetters) return;
    const Tox2PpuContext before = *ctx;
    ctx->gpr[1] = before.gpr[1] - kStackFrame;
    tox2Write64(base, (uint32_t)ctx->gpr[1], before.gpr[1]);
    ctx->gpr[3] = actor;
    ctx->gpr[4] = ctx->gpr[1] + kNameAt;
    memcpy(base + (uint32_t)ctx->gpr[4], sounds, start);
    memcpy(base + (uint32_t)ctx->gpr[4] + start, name, end);
    fn_000465b0_generated(ctx, base);
    *ctx = before;
}
// Lets a guest with lines of their own speak the one that comes now, with the rank that the game gives the lines of an
// attack: such a line ends the one before it, but not a cry of pain.
TOX2_PPU_FUNC(fn_00045124);  // the time of the motion of an actor (r3), in 60ths of a second
TOX2_PPU_FUNC(fn_000535b0);
static void speaksInTime(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor) {
    enum { kStackFrame = 0xc0u, kNameAt = 0x80u, kLineOfAttack = 0x20000000u };
    if (!tox2HasOwnLines(base, actor)) return;
    const Tox2PpuContext before = *ctx;
    ctx->gpr[1] = before.gpr[1] - kStackFrame;
    tox2Write64(base, (uint32_t)ctx->gpr[1], before.gpr[1]);
    ctx->gpr[3] = actor;
    fn_00045124(ctx, base);
    char* const line = (char*)base + (uint32_t)ctx->gpr[1] + kNameAt;
    if (tox2OwnLineNow(base, actor, (float)ctx->fpr[1].f64, line, kStackFrame - kNameAt)) {
        ctx->gpr[2] = before.gpr[2];
        ctx->gpr[3] = actor;
        ctx->gpr[4] = ctx->gpr[1] + kNameAt;
        ctx->gpr[5] = kLineOfAttack;
        fn_000535b0(ctx, base);
    }
    *ctx = before;
}
enum { kFrameTime = 0x7620u };  // below r2: where the time of a frame is
static TOX2_PPU_FUNC(movesByOneFrame) {
    enum { kFriction = 0x12cu };
    enum { kModel = 0x50u, kSpeed = 0x100u, kPush = 0x10cu, kMoveFlags = 0x190u, kFrame = 0xc0u, kPlaceAt = 0x80u };
    const uint32_t kSlowedByGround = 4u, kSlowedAndPulled = 0xcu;  // and downwards
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    float vector[3];
    if (tox2TakeBell(actor)) playOwnSound(ctx, base, actor, "CHASE_MARK");
    if (tox2TakeChime(actor)) playOwnSound(ctx, base, actor, "TC_FULL");
    speaksInTime(ctx, base, actor);
    // An attack that nothing follows outside of a link never asks for the steps and attacks after it.
    startsChaseMove(ctx, base, actor);
    startsBurstAfterArte(ctx, base, actor);
    tox2ShowSceneMotion(ctx, base, actor);
    if (tox2ChasePlace(base, actor, vector)) {
        const uint64_t stack = ctx->gpr[1];
        const uint64_t lr = ctx->lr;
        ctx->gpr[1] = stack - kFrame;
        tox2Write64(base, (uint32_t)ctx->gpr[1], stack);
        for (uint32_t i = 0; i < 3u; ++i) tox2WriteF32(base, (uint32_t)ctx->gpr[1] + kPlaceAt + i * 4u, vector[i]);
        ctx->gpr[3] = tox2Read32(base, actor + kModel);
        ctx->gpr[4] = ctx->gpr[1] + kPlaceAt;
        fn_000391e4(ctx, base);
        ctx->gpr[1] = stack;
        ctx->gpr[3] = actor;
        ctx->lr = lr;
    }
    if (tox2LinkMoves(base, actor)) {
        tox2LinkSpeed(actor, tox2ReadF32(base, tox2Read32(base, (uint32_t)ctx->gpr[2] - kFrameTime)), vector);
        const uint32_t flags = tox2Read32(base, actor + kMoveFlags) & kSlowedAndPulled;
        for (uint32_t i = 0; i < 3u; ++i) {
            tox2WriteF32(base, actor + kSpeed + i * 4u, vector[i]);
            tox2Write32(base, actor + kPush + i * 4u, 0u);
        }
        tox2Write32(base, actor + kMoveFlags, tox2Read32(base, actor + kMoveFlags) & ~kSlowedAndPulled);
        fn_00097648_generated(ctx, base);
        tox2Write32(base, actor + kMoveFlags, tox2Read32(base, actor + kMoveFlags) | flags);
        return;
    }
    if (tox2HoldsHeight(base, actor)) {
        const uint32_t pulled = tox2Read32(base, actor + kMoveFlags) & kSlowedAndPulled & ~kSlowedByGround;
        tox2Write32(base, actor + kSpeed + 4u, 0u);
        tox2Write32(base, actor + kPush + 4u, 0u);
        tox2Write32(base, actor + kMoveFlags, tox2Read32(base, actor + kMoveFlags) & ~pulled);
        fn_00097648_generated(ctx, base);
        tox2Write32(base, actor + kMoveFlags, tox2Read32(base, actor + kMoveFlags) | pulled);
        return;
    }
    if (tox2StrongStep(base, actor, vector)) {
        const uint32_t slowed = tox2Read32(base, actor + kMoveFlags) & kSlowedByGround;
        for (uint32_t i = 0; i < 2u; ++i) {
            tox2WriteF32(base, actor + kSpeed + i * 8u, vector[i]);
            tox2Write32(base, actor + kPush + i * 8u, 0u);
        }
        tox2Write32(base, actor + kMoveFlags, tox2Read32(base, actor + kMoveFlags) & ~kSlowedByGround);
        fn_00097648_generated(ctx, base);
        tox2Write32(base, actor + kMoveFlags, tox2Read32(base, actor + kMoveFlags) | slowed);
        return;
    }
    if (tox2StaysInPlace(base, actor) || tox2StandsForAttack(base, actor)) {
        tox2Write32(base, actor + 0x100u, 0);
        tox2Write32(base, actor + 0x108u, 0);
        tox2Write32(base, actor + 0x10cu, 0);
        tox2Write32(base, actor + 0x114u, 0);
    }
    if (tox2StopsShort(base, actor)) {
        const double frame_time = tox2ReadF32(base, tox2Read32(base, (uint32_t)ctx->gpr[2] - kFrameTime));
        const uint32_t own = tox2Read32(base, actor + kFriction);
        tox2WriteF32(base, actor + kFriction, tox2StoppingFriction(base, actor, frame_time));
        fn_00097648_generated(ctx, base);
        tox2Write32(base, actor + kFriction, own);
        return;
    }
    TOX2_TAIL(fn_00097648_generated);
}
// An attack that plays faster or slower goes its way in that time as well: it moves by a longer or shorter frame, which
// leaves its distance and its height as they are.
TOX2_PPU_FUNC(fn_00097648) {
    const float speed = tox2AttackSpeed(base, (uint32_t)ctx->gpr[3]);
    if (speed == 1.0f) TOX2_TAIL(movesByOneFrame);
    const uint32_t time = tox2Read32(base, (uint32_t)ctx->gpr[2] - kFrameTime);
    const float frame = tox2ReadF32(base, time);
    tox2WriteF32(base, time, frame * speed);
    movesByOneFrame(ctx, base);
    tox2WriteF32(base, time, frame);
}

// Fills an actor's (r3) ailment meters by the elements of a hit (r4); a full meter gives the ailment. The generated
// body only slows this down for a blocked hit, so blocking an elemental arte long enough still petrified the blocker.
// The hits of Crush leave the meters alone as well.
TOX2_PPU_FUNC(fn_0008414c_generated);
TOX2_PPU_FUNC(fn_0008414c) {
    if (tox2KeepsAilmentOff(base, (uint32_t)ctx->gpr[3], (uint32_t)ctx->gpr[4])) return;
    TOX2_TAIL(fn_0008414c_generated);
}

enum { kCritBonus = 1 };

// Gives an actor (r3) bonus AC of a type (r4).
TOX2_PPU_FUNC(fn_0005dd8c_generated);
TOX2_PPU_FUNC(fn_0005dd8c) {
    if ((uint32_t)ctx->gpr[4] == kCritBonus && tox2CritBonusUsed(base, (uint32_t)ctx->gpr[3])) {
        ctx->gpr[3] = 0;
        return;
    }
    TOX2_TAIL(fn_0005dd8c_generated);
}

// Changes an actor's (r3) HP by an amount (r4, negative for damage) and knocks the actor out at 0. r9 is the hit, or 0.
// The duel's damage rules come first, so only the damage that is left can knock a player out.
TOX2_PPU_FUNC(fn_00062d48_generated);
TOX2_PPU_FUNC(fn_00062d48) {
    const int32_t amount = (int32_t)ctx->gpr[4];
    if (amount < 0) {
        const uint32_t full = (uint32_t)-(int64_t)amount;
        const uint32_t damage = tox2VersusDamage(base, (uint32_t)ctx->gpr[3], full, (uint32_t)ctx->gpr[9]);
        tox2MysticHitLands(base, (uint32_t)ctx->gpr[3], damage, (uint32_t)ctx->gpr[9]);
        ctx->gpr[4] = (uint64_t)-(int64_t)damage;
    }
    TOX2_TAIL(fn_00062d48_generated);
}

// Whether an actor's (r3) player holds (r4 = 0) a button (r5) or has pressed it in this frame (1). The buttons by their
// own numbers, whatever the button settings say.
enum { kHeld = 0u, kPressedNow = 1u, kR2 = 0x14u, kGuard = 0x21u };
TOX2_PPU_FUNC(fn_00066394);
static bool readsButton(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor, uint32_t how, uint32_t button) {
    const uint64_t second = ctx->gpr[4];
    const uint64_t lr = ctx->lr;
    ctx->gpr[3] = actor;
    ctx->gpr[4] = how;
    ctx->gpr[5] = button;
    fn_00066394(ctx, base);
    const bool yes = (ctx->gpr[3] & 0xffu) != 0u;
    ctx->gpr[3] = actor;
    ctx->gpr[4] = second;
    ctx->lr = lr;
    return yes;
}

// What an actor asks for in a frame: the next action, or nothing yet, and whether it is a step.
enum { kRequested = 0x1cu, kRequestKind = 0x28u, kStepFlags = 0x198u, kStep = 0xfu };
static const uint32_t kNothingRequested = 0xffffffffu;

// The writes are those of the game's own start of a step on the ground.
static void requestStep(uint8_t* base, uint32_t actor, uint32_t step) {
    tox2Write32(base, actor + kStepFlags, tox2Read32(base, actor + kStepFlags) & ~0x8000u);
    base[actor + kRequestKind] = 1;
    tox2Write32(base, actor + kRequested, step);
}

// Whether the actor starts a dash in free run now. The guard has been asked for by then; the dash takes its place.
static bool asksForDash(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor) {
    if (tox2ChaseRuns(actor)) return false;  // the button is the warp there, with or without a direction
    return tox2CanDash(base, actor) && readsButton(ctx, base, actor, kPressedNow, kGuard);
}

// Starts the warp or the Finisher of a chase when the actor goes over into one of them now. It takes the place of
// whatever was asked for in this frame. While the link runs, the guard button never guards.
TOX2_PPU_FUNC(fn_0007b198);  // starts the attack that an actor (r3) has asked for; r4 = 2: one of the game's own choice
enum { kPress = 0x350u, kPressedAttack = 0x358u, kArtePressed = 3u, kAtOnce = 2u, kOutOfAttack = 5u };
static void startArte(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor, uint32_t attack, uint32_t how) {
    tox2Write32(base, actor + kPressedAttack, attack);
    tox2Write32(base, actor + kPress, kArtePressed);
    ctx->gpr[3] = actor;
    ctx->gpr[4] = how;
    fn_0007b198(ctx, base);
}

static bool startsChaseMove(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor) {
    enum { kGuards = 0xau };
    if (!tox2ChaseRuns(actor)) return false;
    const uint32_t attack = tox2NextChaseMove(base, actor, readsButton(ctx, base, actor, kPressedNow, kGuard));
    if (tox2Read32(base, actor + kRequested) == kGuards || attack != 0u)
        tox2Write32(base, actor + kRequested, kNothingRequested);
    if (attack == 0u) return false;
    const uint64_t lr = ctx->lr;
    startArte(ctx, base, actor, attack, kAtOnce);
    ctx->lr = lr;
    return true;
}

// Runs an attack of an actor (r3), at a time (f1) of its motion. It notes presses, and it asks for a guard, a step and
// the next attack while a window for them is open. The windows are three lists of times in the actor: for the next
// attack, for a guard, and for a step and a jump. An attack that has touched nobody yet gets a time before all of them.
// For one that shuts only some of the windows those lists are empty while the game looks at them; it fills and clears
// them only at the start of an attack.
enum { kNextAttackTimes = 0x360u, kTimesSize = 0x10u, kTimesFirst = 4u, kTimesEnd = 8u, kJumpStart = 7u };
static uint32_t shutWindows(uint8_t* base, uint32_t times) {
    const uint32_t end = tox2Read32(base, times + kTimesEnd);
    tox2Write32(base, times + kTimesEnd, tox2Read32(base, times + kTimesFirst));
    return end;
}

// In how many frames the animation of an actor is over, which ends their attack. The game's own test for that is
// fn_0004fa78: the time of the animation, one frame further, against its length. 0 when there is none.
TOX2_PPU_FUNC(fn_002818f0);  // the length of a frame, for r3 = 0 and r4 = 1
TOX2_PPU_FUNC(fn_009c70a0);  // the length of an animation (r3)
TOX2_PPU_FUNC(fn_009c7110);  // how fast its time runs
static double askAnimation(Tox2PpuContext* ctx, uint8_t* base, Tox2PpuFunc* question, uint32_t about, uint32_t how) {
    const Tox2PpuContext before = *ctx;
    ctx->gpr[3] = about;
    ctx->gpr[4] = how;
    ctx->gpr[5] = 0;
    question(ctx, base);
    const double answer = ctx->fpr[1].f64;
    *ctx = before;
    return answer;
}

static uint32_t framesToEnd(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor) {
    enum { kModel = 0x50u, kScene = 0x34u, kAnimation = 0x9e0u, kPlays = 0x4f8u, kTime = 0x50cu, kSpeed = 0x9d8u };
    enum { kMost = 300 };
    const uint32_t model = tox2Read32(base, actor + kModel);
    const uint32_t scene = model != 0u ? tox2Read32(base, model + kScene) : 0u;
    const uint32_t animation = scene + kAnimation;
    if (scene == 0u || base[animation + kPlays] == 0u) return 0;
    const double frame = askAnimation(ctx, base, fn_002818f0, 0u, 1u) * tox2ReadF32(base, animation + kSpeed);
    const double rate = askAnimation(ctx, base, fn_009c7110, animation, 0u);
    if (!(frame > 0.0) || !(rate > 0.0)) return 0;
    const double length = askAnimation(ctx, base, fn_009c70a0, animation, 0u);
    const double time = tox2ReadF32(base, animation + kTime);
    uint32_t frames = 0;
    while (frames < kMost && (time + frame * frames) * rate < length) ++frames;
    return frames;
}

// Goes over from an arcane arte to the mystic arte while its player holds the arte button. The game starts it in the
// same way, but only with Over Limit and two skills, and for player 2 only when its computer wants to.
TOX2_PPU_FUNC(fn_00065bc4);  // whether an actor (r3) can still aim at another one (r4)

// The game's own check whether an actor can use an attack now.
static bool canUse(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor, uint32_t attack) {
    ctx->gpr[3] = actor;
    ctx->gpr[4] = attack;
    ctx->gpr[5] = ctx->gpr[6] = 0;
    fn_000703f4(ctx, base);
    return (ctx->gpr[3] & 0xffu) != 0u;
}

static bool startsMysticArte(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor, double time) {
    enum { kArte = 0x20u, kTarget = 0x260u };
    const uint32_t attack = tox2MysticArteDue(base, actor, time);
    if (attack == 0u) return false;
    const Tox2PpuContext before = *ctx;
    bool starts = tox2MysticButtonKept(base, actor) || readsButton(ctx, base, actor, kHeld, kArte);
    if (starts) {
        ctx->gpr[3] = actor;
        ctx->gpr[4] = tox2Read32(base, actor + kTarget);
        fn_00065bc4(ctx, base);
        starts = (ctx->gpr[3] & 0xffu) != 0u;
    }
    if (starts) starts = canUse(ctx, base, actor, attack);  // before anything is paid
    if (starts) {
        tox2PayMysticArte(base, actor);
        startArte(ctx, base, actor, attack, kOutOfAttack);
    }
    *ctx = before;
    return starts;
}

// Goes over from an altered or arcane arte of Yuri's to his burst arte. AC and TP go as for every other arte.
static bool startsThisBurst(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor, uint32_t attack, uint32_t how) {
    if (attack == 0u) return false;
    const Tox2PpuContext before = *ctx;
    const bool starts = canUse(ctx, base, actor, attack);
    if (starts) {
        tox2BurstStarts(base, actor);
        startArte(ctx, base, actor, attack, how);  // which asks the same once more, so the press has to be there still
        tox2BurstStarted(actor);
    }
    *ctx = before;
    return starts;
}
static bool startsBurst(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor) {
    return startsThisBurst(ctx, base, actor, tox2BurstDue(base, actor, ctx->fpr[1].f64), kOutOfAttack);
}
// The same for one who stands again after that arte.
static bool startsBurstAfterArte(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor) {
    const uint32_t attack = tox2BurstAfterArte(base, actor);
    if (attack == 0u) return false;
    tox2Write32(base, actor + kRequested, kNothingRequested);  // it takes the place of whatever was asked for
    return startsThisBurst(ctx, base, actor, attack, kAtOnce);
}

// The answer to a script that asks for a whole number about a fighter. The two arguments, whom and what, are where +0xc
// of r3 points to. Yuri's scripts ask for some that the game does not have.
TOX2_PPU_FUNC(fn_000bf700_generated);
TOX2_PPU_FUNC(fn_000c68c8);  // the actor for the first argument (r3)
TOX2_PPU_FUNC(fn_000bf700) {
    enum { kArguments = 0xcu, kWhat = 4u };
    const uint32_t arguments = tox2Read32(base, (uint32_t)ctx->gpr[3] + kArguments);
    const uint32_t what = tox2Read32(base, arguments + kWhat);
    if ((what < kTox2AsksBurstLevel || what > kTox2AsksExtraJabs) &&
        (what < kTox2AsksWolfTaps || what > kTox2AsksWolfLow))
        TOX2_TAIL(fn_000bf700_generated);
    ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)tox2Read32(base, arguments);
    fn_000c68c8(ctx, base);
    ctx->gpr[3] = tox2ScriptAnswer(base, (uint32_t)ctx->gpr[3], what);
}

TOX2_PPU_FUNC(fn_000631ac);  // see below
TOX2_PPU_FUNC(fn_0007f948_generated);
TOX2_PPU_FUNC(fn_0007f948) {
    enum { kStandsAgain = 3u };
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    const uint32_t falls = tox2GuestMysticFrame(base, actor, ctx->fpr[1].f64);
    if (falls != 0u) {
        const Tox2PpuContext before = *ctx;
        ctx->gpr[3] = falls;
        ctx->gpr[4] = ctx->gpr[5] = 0;
        fn_000631ac(ctx, base);
        *ctx = before;
    }
    if (startsMysticArte(ctx, base, actor, ctx->fpr[1].f64) || startsBurst(ctx, base, actor)) return;
    if (tox2MayCharge(base, actor)) tox2NoteAttackEnd(actor, framesToEnd(ctx, base, actor));
    const bool missed = tox2HasMissed(base, actor), lets_step_out = missed && tox2MissLetsStepOut(base, actor);
    if (missed && !lets_step_out && tox2MissHoldsGuard()) {
        ctx->fpr[1].f64 = -1.0;
        TOX2_TAIL(fn_0007f948_generated);
    }
    if (!missed && !tox2OnlyBlocked(base, actor)) {
        if (!tox2FreeAfterHit(base, actor)) TOX2_TAIL(fn_0007f948_generated);
        // Yuri's motions go on for 25 frames after the time at which he is free in his own game, and only their end
        // ends an attack here. So he is sent back to standing as soon as he may guard, if he does not ask for more.
        // What is left of the motion he shows while he stands.
        const double time = ctx->fpr[1].f64;
        fn_0007f948_generated(ctx, base);
        const uint32_t guard = actor + kNextAttackTimes + kTimesSize, first = tox2Read32(base, guard + kTimesFirst);
        if (first == tox2Read32(base, guard + kTimesEnd) || time < tox2ReadF32(base, first)) return;
        if (tox2Read32(base, actor + kRequested) != kNothingRequested) return;
        base[actor + kRequestKind] = 0;
        tox2Write32(base, actor + kRequested, kStandsAgain);
        tox2PlaysMotionOut(base, actor);
        return;
    }
    // After a miss the list for the next attack is empty, after a block the one for a step, and that for a guard goes
    // by the setting. A step out of a miss that lets none out is refused below, since the jump shares its list.
    const bool shut[3] = {missed, missed ? tox2MissHoldsGuard() : tox2BlockHoldsGuard(), !missed};
    uint32_t ends[3] = {0};
    for (uint32_t i = 0; i < 3u; i++)
        if (shut[i]) ends[i] = shutWindows(base, actor + kNextAttackTimes + i * kTimesSize);
    fn_0007f948_generated(ctx, base);
    for (uint32_t i = 0; i < 3u; i++)
        if (shut[i]) tox2Write32(base, actor + kNextAttackTimes + i * kTimesSize + kTimesEnd, ends[i]);
    if (lets_step_out && tox2MissHoldsGuard() && tox2Read32(base, actor + kRequested) == kJumpStart)
        tox2Write32(base, actor + kRequested, kNothingRequested);
}

// Knocks out whoever (r3) a hit has marked to fall at the end of the scene. The scripts of the mystic artes call it
// there for everyone they were aimed at.
TOX2_PPU_FUNC(fn_000631ac_generated);
TOX2_PPU_FUNC(fn_000631ac) {
    tox2MysticSceneEnds(base, (uint32_t)ctx->gpr[3]);
    TOX2_TAIL(fn_000631ac_generated);
}

// What an actor (r3) does in a frame of being launched, and in one of lying on the ground. Both let them recover at a
// press of the guard, unless they are out of the fight (fn_0005b834, in run_path.c), and ask for nothing else there.
static TOX2_TLS bool g_recovery_is_shut = false;
bool tox2RecoveryIsShut(void) { return g_recovery_is_shut; }
TOX2_PPU_FUNC(fn_000984f8_generated);
TOX2_PPU_FUNC(fn_000984f8) {
    g_recovery_is_shut = tox2FallsForGood(base, (uint32_t)ctx->gpr[3]);
    fn_000984f8_generated(ctx, base);
    g_recovery_is_shut = false;
}
TOX2_PPU_FUNC(fn_00067a78_generated);
TOX2_PPU_FUNC(fn_00067a78) {
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    g_recovery_is_shut = tox2FallsForGood(base, actor);
    fn_00067a78_generated(ctx, base);
    g_recovery_is_shut = false;
    tox2StaysDownInScene(base, actor);
}

// Asks once per frame of an arte with a casting time whether a mystic arte follows (r3). True when it has started.
TOX2_PPU_FUNC(fn_0007dfc4_generated);
TOX2_PPU_FUNC(fn_0007dfc4) {
    if (!startsMysticArte(ctx, base, (uint32_t)ctx->gpr[3], -1.0)) TOX2_TAIL(fn_0007dfc4_generated);
    ctx->gpr[3] = 1;
}

// Reads an actor's (r3) step input. r4 = 1 only stores the step, which attacks do outside their cancel window; 0 also
// starts the stored one, but in the air only with a skill. A standing fighter asks this in every frame, so the poses
// between two rounds start here too.
TOX2_PPU_FUNC(fn_00095da8);
static void endsPlayedOutMotion(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor) {
    enum { kStance = 0u };
    if (!tox2MotionPlaysOut(actor)) return;
    double frames = 0.0;
    if (!tox2MotionIsOver(base, actor, framesToEnd(ctx, base, actor), &frames)) return;
    const Tox2PpuContext before = *ctx;
    ctx->fpr[1].f64 = frames;
    ctx->gpr[3] = actor;
    ctx->gpr[4] = kStance;
    ctx->gpr[6] = 0;
    fn_00095da8(ctx, base);
    *ctx = before;
}

TOX2_PPU_FUNC(fn_0006818c_generated);
TOX2_PPU_FUNC(fn_0007d488_generated);
TOX2_PPU_FUNC(fn_0007d488) {
    enum { kGround = 0x194u, kStoredStep = 0x35cu, kStanding = 3u };
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    if (startsChaseMove(ctx, base, actor)) return;
    if ((uint32_t)ctx->gpr[4] == 0u) {
        tox2ShowRoundPose(ctx, base, actor);
        endsPlayedOutMotion(ctx, base, actor);
        if (asksForDash(ctx, base, actor)) {
            // The function that starts a run works out the stick's direction in the arena.
            fn_0006818c_generated(ctx, base);
            requestStep(base, actor, kStep);
            return;
        }
    }
    const bool recovers = tox2RecoversFromDash(actor) || tox2StrongTakesStick(actor);
    if (recovers || tox2RunsFromStep(base, actor)) {
        // The game still has to follow the stick, or it would miss the flick that is a step. Out of a dash no other
        // step starts for a while, and one that is asked for too early must not come later by itself.
        if (recovers) ctx->gpr[4] = 1;
        fn_0007d488_generated(ctx, base);
        if (recovers) tox2Write32(base, actor + kStoredStep, kNothingRequested);
        if (tox2Read32(base, actor + kRequested) != kNothingRequested || !tox2RunsFromStep(base, actor)) return;
        base[actor + kRequestKind] = 0;
        tox2Write32(base, actor + kRequested, kStanding);
        return;
    }
    const bool lets_none_out =
            tox2CannotPayStep(base, actor) ||
            (tox2HasMissed(base, actor) ? !tox2MissLetsStepOut(base, actor) : tox2OnlyBlocked(base, actor));
    if (lets_none_out && !tox2StepCancel(base, actor)) ctx->gpr[4] = 1;
    if (tox2RecoversFromStep(base, actor)) {
        const uint64_t only_noted = ctx->gpr[4];
        bool comes_later = false;
        ctx->gpr[4] = 1;
        fn_0007d488_generated(ctx, base);
        const uint32_t asked = tox2Read32(base, actor + kStoredStep);
        if (asked == kNothingRequested) return;
        if (tox2RefusesStep(base, actor, asked, &comes_later)) {
            if (!comes_later) tox2Write32(base, actor + kStoredStep, kNothingRequested);
            return;
        }
        if ((uint32_t)only_noted != 0u) return;
        ctx->gpr[3] = actor;
        ctx->gpr[4] = 0;
    }
    if ((uint32_t)ctx->gpr[4] != 1 || !tox2StepCancel(base, actor)) TOX2_TAIL(fn_0007d488_generated);
    if (tox2Read32(base, actor + kGround) & 0x40u) {
        ctx->gpr[4] = 0;
        TOX2_TAIL(fn_0007d488_generated);
    }
    fn_0007d488_generated(ctx, base);
    // 0xf and 0x10 are the two step actions.
    const uint32_t step = tox2Read32(base, actor + kStoredStep);
    if ((step != kStep && step != 0x10u) || tox2Read32(base, actor + kRequested) != kNothingRequested) return;
    requestStep(base, actor, step);
}

// Sets the speed a hit (r4) gives an actor (r3); the reaction is in the actor already. r5 = 1 leaves out the upward
// speed. A launched actor would be skipped, so for a catch the game sees one in hit stun for the call.
enum { kActorAction = 0x14u, kHitStunAction = 0x17u, kActorReaction = 0x3e4u, kStagger = 1u, kHitStunTime = 0x3e8u };
enum { kKnockedDown = 4u, kBlownAway = 3u, kUpwardSpeed = 0x104u };
enum { kYuriLightLaunch = 1u, kYuriTrip = 2u, kYuriStagger = 3u, kYuriBlowsAway = 4u };
// The light launch of Yuri's first up slash: higher for somebody on their feet, so that the next up slash still meets
// them in the air (RaeveinFG, 2026-12-27), lower for somebody it picks up from the ground.
#define kLightLaunchSpeed 0x43be0000u     // 380
#define kStandingLaunchSpeed 0x440c0000u  // 560
TOX2_PPU_FUNC(fn_00059a04_generated);
TOX2_PPU_FUNC(fn_004f6c44);  // slows the fight down to a share of its speed (f1) for some seconds (f2)
static TOX2_PPU_FUNC(setHitSpeed) {
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    const double still_frames = tox2TakeStandstill(actor);
    if (still_frames > 0.0) {
        // Not to nothing, by which some of the game's own sums would divide.
        const Tox2PpuContext before = *ctx;
        ctx->fpr[1].f64 = 0.02;
        ctx->fpr[2].f64 = still_frames / 60.0;
        fn_004f6c44(ctx, base);
        *ctx = before;
    }
    if (tox2HitInLink(base, actor, (uint32_t)ctx->gpr[4])) {
        // On the ground and in the air alike, with the hit's own push and lift.
        const uint32_t before = tox2Read32(base, actor + kActorAction);
        tox2Write32(base, actor + kActorReaction, kStagger);
        tox2Write32(base, actor + kActorAction, kHitStunAction);
        ctx->gpr[5] = 0;
        fn_00059a04_generated(ctx, base);
        tox2Write32(base, actor + kActorAction, before);
        return;
    }
    const uint32_t yuri = tox2YuriHitReaction(base, actor, (uint32_t)ctx->gpr[4]);
    if (!tox2HitKeepsStanding(base, actor, (uint32_t)ctx->gpr[4])) {
        if (yuri == kYuriTrip) tox2Write32(base, actor + kActorReaction, kKnockedDown);
        if (yuri == kYuriStagger) tox2Write32(base, actor + kActorReaction, kStagger);
        if (yuri == kYuriBlowsAway) tox2Write32(base, actor + kActorReaction, kBlownAway);
        if (yuri != kYuriLightLaunch) TOX2_TAIL(fn_00059a04_generated);
        fn_00059a04_generated(ctx, base);
        tox2Write32(base, actor + kActorReaction, kStagger);
        tox2Write32(base, actor + kUpwardSpeed, kStandingLaunchSpeed);
        return;
    }
    const uint32_t action = tox2Read32(base, actor + kActorAction);
    tox2Write32(base, actor + kActorReaction, kStagger);
    tox2Write32(base, actor + kActorAction, kHitStunAction);
    ctx->gpr[5] = 1;
    fn_00059a04_generated(ctx, base);
    if (yuri == kYuriLightLaunch) tox2Write32(base, actor + kUpwardSpeed, kLightLaunchSpeed);
    tox2Write32(base, actor + kActorAction, action);
}
enum { kHitRecordData = 0xacu, kRecordPush = 0x10u, kRecordLift = 0x14u };
TOX2_PPU_FUNC(fn_00059a04) {
    // The record has one push and one lift; the ones Yuri's hits have for the air stand in for them during the call.
    const uint32_t hit = (uint32_t)ctx->gpr[4];
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    uint32_t speeds[2];
    if (!tox2YuriAirHit(base, actor, hit, speeds)) TOX2_TAIL(setHitSpeed);
    // The light launch has one speed for everybody it finds on the ground. In the air the hit's own lift counts.
    const bool launches = tox2YuriHitReaction(base, actor, hit) == kYuriLightLaunch;
    const uint32_t record = tox2Read32(base, hit + kHitRecordData);
    const uint32_t push = tox2Read32(base, record + kRecordPush);
    const uint32_t lift = tox2Read32(base, record + kRecordLift);
    tox2Write32(base, record + kRecordPush, speeds[0]);
    tox2Write32(base, record + kRecordLift, speeds[1]);
    setHitSpeed(ctx, base);
    if (launches) tox2Write32(base, actor + kUpwardSpeed, speeds[1]);
    tox2Write32(base, record + kRecordPush, push);
    tox2Write32(base, record + kRecordLift, lift);
}

// Starts an actor's (r3) reaction to a hit (r4) and sets its length; the game calls it right after the one above.
TOX2_PPU_FUNC(fn_00060a34_generated);
TOX2_PPU_FUNC(fn_00060a34) {
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    const float hit_stun = tox2TakeStandingHitStun(actor);
    if (hit_stun == 0.0f) {
        const float more = tox2MoreHitStun(base, actor, (uint32_t)ctx->gpr[4]);
        if (more == 0.0f) TOX2_TAIL(fn_00060a34_generated);
        fn_00060a34_generated(ctx, base);
        tox2WriteF32(base, actor + kHitStunTime, tox2ReadF32(base, actor + kHitStunTime) + more);
        return;
    }
    const uint32_t action = tox2Read32(base, actor + kActorAction);
    tox2Write32(base, actor + kActorAction, kHitStunAction);
    fn_00060a34_generated(ctx, base);
    tox2Write32(base, actor + kActorAction, action);
    uint32_t bits;
    memcpy(&bits, &hit_stun, sizeof bits);
    tox2Write32(base, actor + kHitStunTime, bits);
}

// Turns the stick of an actor (r3) into walking. Fighters with the D-pad controls have no backward walk: they turn
// round and run, which is free run here (see MovePad in core/arte_commands.h). A stick that points back without it,
// because a button is down or the input is late online, leaves them where they are. In free run this is the last thing
// asked, and the step input is not asked at all, so their dash starts here.
TOX2_PPU_FUNC(fn_0006818c) {
    enum { kWalksBack = 0x16cu, kWalking = 5u };
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    const bool asked_before = tox2Read32(base, actor + kRequested) != kNothingRequested;
    fn_0006818c_generated(ctx, base);
    if (startsChaseMove(ctx, base, actor)) return;
    if (!asked_before && tox2Read32(base, actor + kRequested) == kWalking &&
        tox2Read32(base, actor + kWalksBack) == 1u && tox2NeverWalksBack(base, actor))
        tox2Write32(base, actor + kRequested, kNothingRequested);
    if (asksForDash(ctx, base, actor)) requestStep(base, actor, kStep);
}

// Starts a motion (r4) of an actor (r3). Yuri's folder has a second taunt on motion 72. The game's own random number
// picks one, so both sides of an online match pick the same.
enum { kActorMotion = 0x25cu, kSecondTaunt = 72u, kLandingMotion = 11u };
TOX2_PPU_FUNC(fn_009c6d40);
TOX2_PPU_FUNC(fn_00095da8_generated);
TOX2_PPU_FUNC(fn_00095da8) {
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    if (tox2KeepsBurstMotion(base, actor, (uint32_t)ctx->gpr[4])) return;
    if (tox2MotionWaits(actor, (uint32_t)ctx->gpr[4], ctx->fpr[1].f64)) {
        // The game empties the lists of the last attack's windows with every motion that it starts.
        for (uint32_t i = 0; i < 3u; i++) shutWindows(base, actor + kNextAttackTimes + i * kTimesSize);
        return;
    }
    const double frames = tox2OwnBlend(base, actor, (uint32_t)ctx->gpr[4], ctx->fpr[1].f64);
    ctx->fpr[1].f64 = tox2PoseBlend(base, actor, frames);
    if (tox2YuriTaunts(base, actor, (uint32_t)ctx->gpr[4])) {
        // The game can ask again while the taunt runs; a new draw would restart it.
        if (tox2Read32(base, actor + kActorMotion) == kSecondTaunt) {
            ctx->gpr[4] = kSecondTaunt;
        } else if (tox2Read32(base, actor + kActorMotion) != (uint32_t)ctx->gpr[4]) {
            // r2 too: the random number is in another module, whose stub sets its own table base there.
            uint64_t registers[9];
            memcpy(registers, &ctx->gpr[2], sizeof registers);
            const Tox2Fpr start = ctx->fpr[1];
            const uint64_t lr = ctx->lr;
            ctx->gpr[3] = 0;
            ctx->gpr[4] = 1;
            fn_009c6d40(ctx, base);
            const uint32_t draw = (uint32_t)ctx->gpr[3];
            memcpy(&ctx->gpr[2], registers, sizeof registers);
            ctx->fpr[1] = start;
            ctx->lr = lr;
            if (draw != 0u) ctx->gpr[4] = kSecondTaunt;
        }
    }
    const bool lands =
            (uint32_t)ctx->gpr[4] == kLandingMotion && tox2Read32(base, actor + kActorMotion) != kLandingMotion;
    const uint32_t landing = lands ? tox2StepLanding(base, actor) : 0u;
    if (landing != 0u) {
        ctx->gpr[4] = landing;
        fn_00095da8_generated(ctx, base);
        // The game waits for the end of the running motion, and asks by this number whether it has started it.
        if (tox2Read32(base, actor + kActorMotion) == landing) tox2Write32(base, actor + kActorMotion, kLandingMotion);
        return;
    }
    TOX2_TAIL(fn_00095da8_generated);
}

// Yuri's hits sound and flash in their own way: his folder has the contact sounds of his game, under labels that start
// with SEL_YU_BTL_ where the game's start with SEL_11_BTL_, and one more colour for the sparks of blades (version 8,
// behind the game's 0 to 7). The same goes for every other guest, with labels of their own. Both calls below serve
// other battle events too, so they only change while a hit of a guest's is shown: whose, as tox2GuestOfHit() says it.
static _Thread_local uint32_t t_guest_hit;

// Plays the sound and shows the spark of a hit (r4) that landed.
TOX2_PPU_FUNC(fn_00120308_generated);
TOX2_PPU_FUNC(fn_00120308) {
    const uint32_t guest = tox2GuestOfHit(base, (uint32_t)ctx->gpr[4]);
    if (guest == 0u) TOX2_TAIL(fn_00120308_generated);
    t_guest_hit = guest;
    fn_00120308_generated(ctx, base);
    t_guest_hit = 0u;
}

// Turns the label of a contact sound into the guest's. A label is the kind of hit and a number: SEL_11_BTL_SLASH_HIT01,
// or Hit_Slash01 where the weapon has a sound set of its own. The number is 01 for a normal attack, 02 for an arte and
// 03 for a critical hit. A critical hit gives both players AC, so they have to hear it. The sounds of Yuri's game only
// have a light and a heavy hit, so for a critical one the game's own sound stays. The game has none for kicks: a
// critical kick sounds like a critical blow. Everything else stays too: shots, magic, linked artes (04), and the sound
// of an element that comes on top (SEL_11_BTL_BASE_HIT_FIRE).
static void useGuestContactSound(char* label, const char* sounds) {
    static const char kCriticalKick[] = "SEL_11_BTL_KICK_HIT03";
    static const char kCriticalBlow[] = "SEL_11_BTL_BLOW_HIT03";
    static const struct {
        const char* game;
        const char* weapon;
        const char* own;
    } kKinds[] = {{"SEL_11_BTL_SLASH_HIT", "Hit_Slash", "SLASH_HIT"},
                  {"SEL_11_BTL_THRUST_HIT", "Hit_Thrust", "THRUST_HIT"},
                  {"SEL_11_BTL_BLOW_HIT", "Hit_Blow", "BLOW_HIT"},
                  {"SEL_11_BTL_KICK_HIT", "Hit_Kick", "KICK_HIT"}};
    if (strcmp(label, kCriticalKick) == 0) {
        memcpy(label, kCriticalBlow, sizeof kCriticalBlow);
        return;
    }
    for (size_t i = 0; i < sizeof kKinds / sizeof kKinds[0]; ++i) {
        const bool game = strncmp(label, kKinds[i].game, strlen(kKinds[i].game)) == 0;
        if (!game && strncmp(label, kKinds[i].weapon, strlen(kKinds[i].weapon)) != 0) continue;
        const char* number = label + strlen(game ? kKinds[i].game : kKinds[i].weapon);
        if (strcmp(number, "01") != 0 && strcmp(number, "02") != 0) return;
        const char digit = number[1];
        const size_t start = strlen(sounds), length = start + strlen(kKinds[i].own);
        memcpy(label, sounds, start);
        memcpy(label + start, kKinds[i].own, length - start);
        label[length] = '0';
        label[length + 1u] = digit;
        label[length + 2u] = '\0';
        return;
    }
}

// Plays the battle sound with a label (r4). The game puts the label of a contact sound together in 128 bytes on its
// stack, so it can be changed in place; every other label is a constant of the program.
TOX2_PPU_FUNC(fn_00243dac_generated);
TOX2_PPU_FUNC(fn_00243dac) {
    enum { kStackFrames = 0x1000u };
    const uint32_t label = (uint32_t)ctx->gpr[4];
    const uint32_t stack = (uint32_t)ctx->gpr[1];
    if (t_guest_hit != 0u && label >= stack && label - stack < kStackFrames)
        useGuestContactSound((char*)base + label, tox2GuestSounds(t_guest_hit));
    TOX2_TAIL(fn_00243dac_generated);
}

// Plays a battle sound of a guest's folder at the actor in r3. `name` is the end of its label.
TOX2_PPU_FUNC(fn_000465b0_generated);
static void playGuestSound(Tox2PpuContext* ctx, uint8_t* base, uint32_t guest, const char* name) {
    enum { kFrame = 0xc0u, kLabelAt = 0x80u };
    const char* sounds = tox2GuestSounds(guest);
    const size_t start = strlen(sounds), end = strlen(name) + 1u;
    if (start + end > kFrame - kLabelAt) return;
    const uint64_t stack = ctx->gpr[1];
    ctx->gpr[1] = stack - kFrame;
    tox2Write64(base, (uint32_t)ctx->gpr[1], stack);
    ctx->gpr[4] = ctx->gpr[1] + kLabelAt;
    memcpy(base + (uint32_t)ctx->gpr[4], sounds, start);
    memcpy(base + (uint32_t)ctx->gpr[4] + start, name, end);
    fn_000465b0_generated(ctx, base);
    ctx->gpr[1] = stack;
}

// Plays a sound (r4) of the weapon an actor (r3) holds, at a moment a script of Ludger's sets. Yuri holds one of
// Ludger's weapons under his own sword, and his attacks play the swings of his game at their own moments. That leaves
// his second taunt, in which he spins the sword: there it is the swing of his game.
TOX2_PPU_FUNC(fn_000465b0) {
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    const uint32_t guest = tox2GuestOf(base, actor);
    if (guest == 0u) TOX2_TAIL(fn_000465b0_generated);
    if (tox2Read32(base, actor + kActorMotion) != kSecondTaunt) return;
    playGuestSound(ctx, base, guest, "SLASH_ATTACK");
}

// The guest with a voice of their own who speaks right now, as tox2GuestVoice() says it.
static _Thread_local uint32_t t_guest_speaks;

// Runs a function of the game in which the actor (r3) speaks.
static void speakAsThemselves(Tox2PpuContext* ctx, uint8_t* base, void (*speak)(Tox2PpuContext*, uint8_t*)) {
    const uint32_t before = t_guest_speaks;
    t_guest_speaks = tox2GuestVoice(base, (uint32_t)ctx->gpr[3]);
    speak(ctx, base);
    t_guest_speaks = before;
}

// Plays a line (r4, its name) with a voice (r3) at a place (r5). A guest with a voice of their own has the lines among
// the battle sounds of their folder. One that is not there stays silent: with the game's voice it would be Ludger's.
// The game lets a fighter say one line at a time, and the rank of a line decides whether it ends the one before. It
// finds the sounds of the folder too, by their label, so a guest with lines of their own keeps to that rule.
TOX2_PPU_FUNC(fn_00243f8c_generated);
TOX2_PPU_FUNC(fn_00243f8c) {
    enum { kFrame = 0xc0u, kLabelAt = 0x80u };
    if (t_guest_speaks == 0u) TOX2_TAIL(fn_00243f8c_generated);
    char own[kFrame - kLabelAt];
    if (!tox2GuestLine(t_guest_speaks, (const char*)base + (uint32_t)ctx->gpr[4], own, sizeof own)) return;
    const uint64_t stack = ctx->gpr[1];
    ctx->gpr[1] = stack - kFrame;
    tox2Write64(base, (uint32_t)ctx->gpr[1], stack);
    ctx->gpr[4] = ctx->gpr[1] + kLabelAt;
    memcpy(base + (uint32_t)ctx->gpr[4], own, sizeof own);
    if (tox2GuestHasOwnLines(t_guest_speaks))
        fn_00243f8c_generated(ctx, base);
    else
        fn_00243dac_generated(ctx, base);
    ctx->gpr[1] = stack;
}

// Lets a fighter (r3) speak a line (r4, its name). Without lines of his own Yuri speaks with Ludger's voice, but at a
// K.O. he has the cry of his own game, which is among the battle sounds of his folder.
TOX2_PPU_FUNC(fn_000535b0_generated);
TOX2_PPU_FUNC(fn_000535b0) {
    static const char kKnockedOut[] = "Death_01";
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    if (tox2GuestVoice(base, actor) != 0u) {
        speakAsThemselves(ctx, base, fn_000535b0_generated);
        return;
    }
    const uint32_t guest = tox2GuestOf(base, actor);
    if (guest == 0u || strcmp((const char*)base + (uint32_t)ctx->gpr[4], kKnockedOut) != 0) {
        TOX2_TAIL(fn_000535b0_generated);
    }
    playGuestSound(ctx, base, guest, "DEATH");
}

// The other functions in which a fighter (r3) speaks: a line without a place, one that a script names, and the last one
// at a K.O.
TOX2_PPU_FUNC(fn_000533f4_generated);
TOX2_PPU_FUNC(fn_000533f4) { speakAsThemselves(ctx, base, fn_000533f4_generated); }
TOX2_PPU_FUNC(fn_0004a87c_generated);
TOX2_PPU_FUNC(fn_0004a87c) { speakAsThemselves(ctx, base, fn_0004a87c_generated); }
TOX2_PPU_FUNC(fn_000993f0_generated);
TOX2_PPU_FUNC(fn_000993f0) { speakAsThemselves(ctx, base, fn_000993f0_generated); }

// Sets aside memory for the game's four sound files and loads them, once at its start. The sizes are fixed, and a file
// that does not fit is skipped without a message, so all its sounds stay silent. The battle sounds with Yuri's added
// are larger than the game's own, so they are loaded here with the room they need; the game leaves a file alone that
// has its memory already.
// This is also where Yuri's rows in the game's tables get their room: early, once, and at the same point of every run.
TOX2_PPU_FUNC(fn_0095b68c);
TOX2_PPU_FUNC(fn_007211d8);
TOX2_PPU_FUNC(fn_007215fc_generated);
TOX2_PPU_FUNC(fn_007215fc) {
    enum { kSoundFiles = 0x010e2000u, kBattleName = 0x010e2048u, kBattleFile = 0x54u, kMemory = 4u, kOwn = 0x591000u };
    const uint32_t tables = tox2YuriTablesRoom();
    if (tables != 0u) {
        const uint64_t lr = ctx->lr;
        ctx->gpr[3] = tables;
        fn_0095b68c(ctx, base);
        tox2YuriTablesAt((uint32_t)ctx->gpr[3]);
        ctx->lr = lr;
    }
    const uint32_t room = tox2BattleSoundsRoom(kOwn);
    const uint32_t file = tox2Read32(base, kSoundFiles) + kBattleFile;
    if (room != 0u && tox2Read32(base, file + kMemory) == 0u) {
        const uint64_t lr = ctx->lr;
        ctx->gpr[3] = room;
        fn_0095b68c(ctx, base);
        const uint32_t memory = (uint32_t)ctx->gpr[3];
        tox2Write32(base, file + kMemory, memory);
        if (memory != 0u) {
            ctx->gpr[3] = file;
            ctx->gpr[4] = tox2Read32(base, kBattleName);
            ctx->gpr[5] = room;
            fn_007211d8(ctx, base);
        }
        ctx->lr = lr;
    }
    TOX2_TAIL(fn_007215fc_generated);
}

// Shows an effect (r4) on a character; r7 is its colour version, -1 for none.
TOX2_PPU_FUNC(fn_00118618_generated);
TOX2_PPU_FUNC(fn_00118618) {
    enum { kSlashSpark = 124u, kThrustSpark = 125u, kYuriBlue = 8u };
    const uint32_t effect = (uint32_t)ctx->gpr[4];
    if (t_guest_hit != 0u && (effect == kSlashSpark || effect == kThrustSpark)) ctx->gpr[7] = kYuriBlue;
    TOX2_TAIL(fn_00118618_generated);
}

// A weapon taken in hand and the start of an arte give the trails of the weapons the colour of the arte's element. All
// of Yuri's are blue: colour 8 of the game's own list, which no element uses.
enum { kYuriTrail = 8u };
TOX2_PPU_FUNC(fn_00046df4);
static void colourYuriTrail(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor) {
    if (!tox2IsYuri(base, actor)) return;
    ctx->gpr[3] = actor;
    ctx->gpr[4] = kYuriTrail;
    fn_00046df4(ctx, base);
}

TOX2_PPU_FUNC(fn_0005b7d0_generated);
// Ludger has three weapons. The game loads the model of one only when he first takes it in hand, and the picture stands
// still meanwhile, 50 ms for the pistols and 25 ms for the hammer. So he takes each of them in hand once at the start
// of a duel, before anybody sees him; the game keeps what it has loaded. Yuri has only his sword.
static void fetchOtherWeapons(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor) {
    enum { kStatus = 0x4cu, kWeapon = 0xf0u, kHasThree = 0x4954u, kFirstOfThree = 0x4960u, kApart = 0x68u };
    const uint32_t status = tox2Read32(base, actor + kStatus);
    if (tox2Read8(base, status + kHasThree) == 0u || !tox2VersusDuel() || tox2IsYuri(base, actor)) return;
    const uint32_t weapon = tox2Read32(base, status + kWeapon);
    for (uint32_t i = 0; i < 3u; ++i) {
        const uint32_t other = tox2Read32(base, status + kFirstOfThree + i * kApart);
        if (other == 0u || other == weapon) continue;
        tox2Write32(base, status + kWeapon, other);
        ctx->gpr[3] = actor;
        fn_0005b7d0_generated(ctx, base);
    }
    tox2Write32(base, status + kWeapon, weapon);
    ctx->gpr[3] = actor;
    fn_0005b7d0_generated(ctx, base);
}

TOX2_PPU_FUNC(fn_0005b7d0) {
    enum { kModelLoaded = 0x29u, kHeldWeapon = 0x488u, kNoWeapon = 0x1000084u };
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    const bool first_weapon = tox2Read32(base, actor + kHeldWeapon) == 0u;
    fn_0005b7d0_generated(ctx, base);
    // The game also calls this while a fight loads. There is nothing to colour then, and writing the colour stops the
    // game.
    const uint32_t weapon = tox2Read32(base, actor + kHeldWeapon);
    if (tox2Read8(base, actor + kModelLoaded) == 0u || weapon == 0u || weapon == kNoWeapon) return;
    if (first_weapon) fetchOtherWeapons(ctx, base, actor);
    colourYuriTrail(ctx, base, actor);
}

TOX2_PPU_FUNC(fn_0006e380_generated);
TOX2_PPU_FUNC(fn_0006e380) {
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    fn_0006e380_generated(ctx, base);
    colourYuriTrail(ctx, base, actor);
}

// The element of an attack (r4) of an actor (r3): the attack's own, else the one of the weapon in the fighter's
// equipment. Yuri fights with that weapon hidden behind his own sword, which has none.
TOX2_PPU_FUNC(fn_0004bdc0_generated);
TOX2_PPU_FUNC(fn_0004bdc0) {
    if (tox2NoWeaponElement(base, (uint32_t)ctx->gpr[3], (uint32_t)ctx->gpr[4])) {
        ctx->gpr[3] = 0;
        return;
    }
    TOX2_TAIL(fn_0004bdc0_generated);
}

// The text for a key (r3). Where the game asks for the name of Ludger, whose place Yuri has, it gets Yuri's: his key is
// put into a stack frame of its own for the call.
TOX2_PPU_FUNC(fn_00038414_generated);
TOX2_PPU_FUNC(fn_00038414) {
    enum { kFrame = 0xc0u, kKeyAt = 0x80u };
    const uint64_t stack = ctx->gpr[1];
    const uint32_t own = (uint32_t)stack - kFrame + kKeyAt;
    if (!tox2YuriTextKey(base, (uint32_t)ctx->gpr[3], own, kFrame - kKeyAt)) TOX2_TAIL(fn_00038414_generated);
    ctx->gpr[1] = stack - kFrame;
    tox2Write64(base, (uint32_t)ctx->gpr[1], stack);
    ctx->gpr[3] = own;
    fn_00038414_generated(ctx, base);
    ctx->gpr[1] = stack;
}

// Yuri's altered artes: while he holds R2, the artes on his buttons are their altered versions. The artes in his
// character record only change for as long as the game looks up one press there, so nothing shows or saves the change.
// The artes of a guest who has more than there are places come out in the same way.
enum { kStatusRecord = 0x4cu, kArteSlots = 8u, kButtonArtes = 0x4618u, kStickTypes = 0x4638u, kStickArtes = 0x4658u };

static void withAlteredArtes(Tox2PpuContext* ctx, uint8_t* base, Tox2PpuFunc* body) {
    enum { kLastCharacter = 9u };
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    const uint32_t record = tox2Read32(base, actor + kStatusRecord);
    uint32_t own[2u * kArteSlots];
    uint32_t extra[kArteSlots];
    const bool extras = tox2ExtraArtes(actor, extra);
    const bool altered = !extras && readsButton(ctx, base, actor, kHeld, kR2);
    tox2NotePress(actor);
    for (uint32_t i = 0; extras && i < kArteSlots; ++i) {
        own[i] = tox2Read32(base, record + kButtonArtes + i * 4u);
        tox2Write32(base, record + kButtonArtes + i * 4u, extra[i]);
    }
    for (uint32_t i = 0; altered && i < 2u * kArteSlots; ++i) {
        const uint32_t slot = record + (i < kArteSlots ? kButtonArtes + i * 4u : kStickArtes + (i - kArteSlots) * 4u);
        own[i] = tox2Read32(base, slot);
        // A place on the right stick holds an arte when its type is a character's number, else an item.
        if (i >= kArteSlots) {
            const uint32_t type = tox2Read32(base, record + kStickTypes + (i - kArteSlots) * 4u);
            if (type == 0u || type > kLastCharacter) continue;
        }
        const uint32_t version = tox2AlteredArte(base, actor, own[i]);
        if (version != 0u) tox2Write32(base, slot, version);
    }
    body(ctx, base);
    for (uint32_t i = 0; extras && i < kArteSlots; ++i) tox2Write32(base, record + kButtonArtes + i * 4u, own[i]);
    for (uint32_t i = 0; altered && i < 2u * kArteSlots; ++i)
        tox2Write32(base, record + (i < kArteSlots ? kButtonArtes + i * 4u : kStickArtes + (i - kArteSlots) * 4u),
                    own[i]);
}

// Reads an actor's (r3) attack and arte buttons and keeps the attack they ask for. L1 with R1 or R2 is Ludger's weapon
// switch there; Yuri has one weapon, and L1 with R2 held are his altered L1 artes.
TOX2_PPU_FUNC(fn_0007e284_generated);
TOX2_PPU_FUNC(fn_0007e284) {
    enum { kSwitchesWeapons = 0x4954u };
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    // At the beginning of a step out of a miss a press is only noted, as in an attack. It comes when the time is over.
    if (tox2StepHoldsAttacks(actor)) ctx->gpr[4] = 1;
    if (!tox2IsYuri(base, actor)) TOX2_TAIL(fn_0007e284_generated);
    const uint32_t record = tox2Read32(base, actor + kStatusRecord);
    const uint8_t switches_weapons = tox2Read8(base, record + kSwitchesWeapons);
    base[record + kSwitchesWeapons] = 0;
    withAlteredArtes(ctx, base, fn_0007e284_generated);
    base[record + kSwitchesWeapons] = switches_weapons;
}

// The same for the right stick.
TOX2_PPU_FUNC(fn_00078e68_generated);
TOX2_PPU_FUNC(fn_00078e68) {
    if (!tox2IsYuri(base, (uint32_t)ctx->gpr[3])) TOX2_TAIL(fn_00078e68_generated);
    withAlteredArtes(ctx, base, fn_00078e68_generated);
}

// Begins what a fighter (r3) has been asked for. One of these wishes is to change into Ludger's Chromatus form, and
// only this function grants it. So nobody gets the form in a duel, whoever asks for it: a player with the buttons for
// L3 and R3, which the game's button settings can put anywhere, or the script the computer plays a fighter by. For
// player 2 the game does not even look at the gauge. The gauge itself goes on as before.
TOX2_PPU_FUNC(fn_0008b49c_generated);
TOX2_PPU_FUNC(fn_0008b49c) {
    enum { kWishes = 0x1a0u, kChangesForm = 0x4u };
    const uint32_t wishes = (uint32_t)ctx->gpr[3] + kWishes;
    if ((tox2Read32(base, wishes) & kChangesForm) != 0u && tox2VersusDuel())
        tox2Write32(base, wishes, tox2Read32(base, wishes) & ~(uint32_t)kChangesForm);
    TOX2_TAIL(fn_0008b49c_generated);
}

// How well a fighter (r3: their record) knows an attack (r4), from 0 to 7 by its uses. The function that starts
// attacks, whose actor is in r24, asks for it when an arte follows another one: from 6 on the arte is free now and
// then. The next function is not called for a free one, so nothing would note that it has started either.
TOX2_PPU_FUNC(fn_002414d8_generated);
TOX2_PPU_FUNC(fn_002414d8) {
    enum { kAfterAnotherArte = 0x000a21d8u };
    if ((uint32_t)ctx->lr != kAfterAnotherArte || !tox2PaysEveryArte(base, (uint32_t)ctx->gpr[24]))
        TOX2_TAIL(fn_002414d8_generated);
    ctx->gpr[3] = 0;
}

// What an attack (r4) costs an actor (r3) in TP, after skills, gear and luck. The game asks before the attack can start
// and again when it is paid for. In a duel the super meter has prices of its own, for which none of that counts.
TOX2_PPU_FUNC(fn_00070008_generated);
TOX2_PPU_FUNC(fn_00070008) {
    uint32_t tp = 0;
    if (!tox2MeterPrice(base, (uint32_t)ctx->gpr[3], (uint32_t)ctx->gpr[4], &tp)) TOX2_TAIL(fn_00070008_generated);
    ctx->gpr[3] = tp;
}

// The battle menu (r3) asks whose artes to show, and opens the game's own arte page with the answer. In a duel it goes
// back to its wheel at once, and the arte select of Versus opens.
TOX2_PPU_FUNC(fn_0017178c_generated);
TOX2_PPU_FUNC(fn_0001635c);
TOX2_PPU_FUNC(fn_0017178c) {
    enum { kWheel = 2u };
    if (!tox2AskForArteSelect()) TOX2_TAIL(fn_0017178c_generated);
    ctx->gpr[4] = kWheel;
    ctx->gpr[5] = 0;
    ctx->gpr[6] = 0;
    TOX2_TAIL(fn_0001635c);
}

// Adds r4 to an actor's (r3) TP, or takes them. Attacks are paid for through it, and hits, skills, taunts and artes
// give TP through it. In a duel only the payment is left, and what an arte steals. r7 is the hit it comes from, or 0.
TOX2_PPU_FUNC(fn_0005c75c_generated);
TOX2_PPU_FUNC(fn_0005c75c) {
    // The two calls in fn_0005c01c, which makes TP out of a share of the max for others. Whoever asked for that has
    // their return address in its frame.
    enum { kShare = 0x0005cce8u, kWholeShare = 0x0005cd1cu, kAskedFrom = 0xc0u };
    uint32_t from = (uint32_t)ctx->lr;
    if (from == kShare || from == kWholeShare) from = (uint32_t)tox2Read64(base, (uint32_t)ctx->gpr[1] + kAskedFrom);
    if (tox2MeterRefuses(base, (uint32_t)ctx->gpr[3], (int32_t)ctx->gpr[4], from, (uint32_t)ctx->gpr[7])) return;
    TOX2_TAIL(fn_0005c75c_generated);
}

// Takes the AC for the attack an actor (r3) starts: one, unless a skill or a status makes it free.
TOX2_PPU_FUNC(fn_00072c6c_generated);
TOX2_PPU_FUNC(fn_00072c6c) {
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    // A hidden enemy must not act or draw random numbers (see pvp_enemy_ai.c).
    if (tox2PvpSkipEnemyAi(actor)) {
        ctx->gpr[3] = 0;
        return;
    }
    enum { kAttack = 0x330u };
    if (tox2IsMysticArte(actor, tox2Read32(base, actor + kAttack))) return;
    if (!tox2IsYuri(base, actor)) TOX2_TAIL(fn_00072c6c_generated);
    bool warps = false;
    if (tox2IsChaseMove(base, actor, &warps)) return;  // the warp and the Finisher are free
    fn_00072c6c_generated(ctx, base);
    tox2GuestAttacks(base, actor);
}
