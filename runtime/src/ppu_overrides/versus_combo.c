// Wrappers for the combo rules of a Local VS duel. Each one answers for the rule and otherwise runs the generated body.

#include <string.h>

#include "tox2/versus_combo.h"

#include "tox2/ppu.h"
#include "tox2/pvp_ai_skip.h"
#include "tox2/round_poses.h"
#include "tox2/training_frames.h"

// Whether an actor (r3) can use an attack (r4) now: AC, TP, mastery, weapon. Every way to start an attack asks it.
TOX2_PPU_FUNC(fn_00072ea4_generated);
TOX2_PPU_FUNC(fn_00072ea4) {
    if (tox2ArteUsedInCombo(base, (uint32_t)ctx->gpr[3], (uint32_t)ctx->gpr[4])) {
        ctx->gpr[3] = 0;
        return;
    }
    TOX2_TAIL(fn_00072ea4_generated);
}

// Sets the damage of a hit (r3). fn_00089060 calls it once the guard took its part off the damage and before it treats
// the hit as guarded or not. An attack with armor makes its user guard in the game; from here on the hit is one on the
// armor, so it keeps the lower damage and fn_0005947c is asked about it.
TOX2_PPU_FUNC(fn_000a88e8_generated);
TOX2_PPU_FUNC(fn_000a88e8) {
    tox2ArmorTakesGuard(base, (uint32_t)ctx->gpr[3]);
    TOX2_TAIL(fn_000a88e8_generated);
}

// Whether an actor (r3) takes a hit (r4) without a flinch. fn_00089060 asks once for every hit that was not blocked.
// The generated body says yes to everything while the actor is in the part of an arte that nothing stops, and otherwise
// goes by the Iron Stance gauge. An attack with armor in Versus has its own count instead.
TOX2_PPU_FUNC(fn_0005947c_generated);
TOX2_PPU_FUNC(fn_0005947c) {
    const Tox2Armor armor = tox2ArmorAgainst(base, (uint32_t)ctx->gpr[3], (uint32_t)ctx->gpr[4]);
    if (armor != kTox2ArmorNone) {
        ctx->gpr[3] = armor == kTox2ArmorHolds ? 1u : 0u;
        return;
    }
    TOX2_TAIL(fn_0005947c_generated);
}

// Registers an attack (r4) that touches an actor (r3) as a hit. The generated body returns at once for an actor that
// attacks pass through (bit 0 of +0x190); a hard knockdown does the same, except for Yuri's artes that break the
// limits.
TOX2_PPU_FUNC(fn_000718fc_generated);
TOX2_PPU_FUNC(fn_000718fc) {
    if (tox2HardKnockdown((uint32_t)ctx->gpr[3]) && !tox2BreaksKnockdown(base, (uint32_t)ctx->gpr[4])) return;
    TOX2_TAIL(fn_000718fc_generated);
}

// Looks for hits: every attack that is out against every actor, once per battle frame. r3 is the battle system.
TOX2_PPU_FUNC(fn_000e0d24_generated);
TOX2_PPU_FUNC(fn_000e0d24) {
    tox2NoteAttacksOut(base, (uint32_t)ctx->gpr[3]);
    TOX2_TAIL(fn_000e0d24_generated);
}

// Whether an actor (r3) can support another (r4) with a heal or a buff. Every choice of a target asks it: the game's
// own, the d-pad's while casting, and area heals. Both players are party members, so the opponent would pass.
TOX2_PPU_FUNC(fn_00066784_generated);
TOX2_PPU_FUNC(fn_00066784) {
    if (tox2DuelOpponents((uint32_t)ctx->gpr[3], (uint32_t)ctx->gpr[4])) {
        ctx->gpr[3] = 0;
        return;
    }
    TOX2_TAIL(fn_00066784_generated);
}

// Moves an actor (r3) by one frame: adds the acceleration at +0x10c to the velocity at +0x100 (both x, y, z), then
// steps by the velocity turned by the angle at +0x150. An attack's script sets all three. The height stays the game's.
TOX2_PPU_FUNC(fn_00080720_generated);
TOX2_PPU_FUNC(fn_00080720) {
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    if (tox2StaysInPlace(base, actor)) {
        tox2Write32(base, actor + 0x100u, 0);
        tox2Write32(base, actor + 0x108u, 0);
        tox2Write32(base, actor + 0x10cu, 0);
        tox2Write32(base, actor + 0x114u, 0);
    }
    TOX2_TAIL(fn_00080720_generated);
}

// Fills an actor's (r3) ailment meters by the elements of a hit (r4); a full meter gives the ailment. The generated
// body only slows this down for a blocked hit, so blocking an elemental arte long enough still petrified the blocker.
TOX2_PPU_FUNC(fn_00087418_generated);
TOX2_PPU_FUNC(fn_00087418) {
    if (tox2BlockedNoAilment(base, (uint32_t)ctx->gpr[3], (uint32_t)ctx->gpr[4])) return;
    TOX2_TAIL(fn_00087418_generated);
}

enum { kCritBonus = 1 };

// Gives an actor (r3) bonus AC of a type (r4).
TOX2_PPU_FUNC(fn_0005d1c4_generated);
TOX2_PPU_FUNC(fn_0005d1c4) {
    if ((uint32_t)ctx->gpr[4] == kCritBonus && tox2CritBonusUsed(base, (uint32_t)ctx->gpr[3])) {
        ctx->gpr[3] = 0;
        return;
    }
    TOX2_TAIL(fn_0005d1c4_generated);
}

// Changes an actor's (r3) HP by an amount (r4, negative for damage) and knocks the actor out at 0. r9 is the hit, or 0.
// The duel's damage rules come first, so only the damage that is left can knock a player out.
TOX2_PPU_FUNC(fn_00067230_generated);
TOX2_PPU_FUNC(fn_00067230) {
    const int32_t amount = (int32_t)ctx->gpr[4];
    if (amount < 0) {
        const uint32_t full = (uint32_t)-(int64_t)amount;
        const uint32_t damage = tox2VersusDamage(base, (uint32_t)ctx->gpr[3], full, (uint32_t)ctx->gpr[9]);
        ctx->gpr[4] = (uint64_t)-(int64_t)damage;
    }
    TOX2_TAIL(fn_00067230_generated);
}

// Reads an actor's (r3) step input. r4 = 1 only stores the step, which attacks do outside their cancel window; 0 also
// starts the stored one, but in the air only with a skill. A standing fighter asks this in every frame, so the poses
// between two rounds start here too.
TOX2_PPU_FUNC(fn_00085c48_generated);
TOX2_PPU_FUNC(fn_00085c48) {
    enum { kRequested = 0x1cu, kRequestKind = 0x28u, kGround = 0x194u, kStepFlags = 0x198u, kStoredStep = 0x35cu };
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    if ((uint32_t)ctx->gpr[4] == 0u) tox2ShowRoundPose(ctx, base, actor);
    if ((uint32_t)ctx->gpr[4] != 1 || !tox2StepCancel(base, actor)) TOX2_TAIL(fn_00085c48_generated);
    if (tox2Read32(base, actor + kGround) & 0x40u) {
        ctx->gpr[4] = 0;
        TOX2_TAIL(fn_00085c48_generated);
    }
    fn_00085c48_generated(ctx, base);
    // 0xf and 0x10 are the two step actions. The writes are those of the game's own start of a step on the ground.
    const uint32_t step = tox2Read32(base, actor + kStoredStep);
    if ((step != 0xfu && step != 0x10u) || tox2Read32(base, actor + kRequested) != 0xffffffffu) return;
    tox2Write32(base, actor + kStepFlags, tox2Read32(base, actor + kStepFlags) & ~0x8000u);
    base[actor + kRequestKind] = 1;
    tox2Write32(base, actor + kRequested, step);
}

// Sets the speed a hit (r4) gives an actor (r3); the reaction is in the actor already. r5 = 1 leaves out the upward
// speed. A launched actor would be skipped, so for a catch the game sees one in hit stun for the call.
enum { kActorAction = 0x14u, kHitStunAction = 0x17u, kActorReaction = 0x3e4u, kStagger = 1u, kHitStunTime = 0x3e8u };
enum { kKnockedDown = 4u, kUpwardSpeed = 0x104u, kYuriLightLaunch = 1u, kYuriTrip = 2u, kYuriStagger = 3u };
#define kLightLaunchSpeed 0x43be0000u  // 380
TOX2_PPU_FUNC(fn_00058f14_generated);
static TOX2_PPU_FUNC(setHitSpeed) {
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    const uint32_t yuri = tox2YuriHitReaction(base, actor, (uint32_t)ctx->gpr[4]);
    if (!tox2HitKeepsStanding(base, actor, (uint32_t)ctx->gpr[4])) {
        if (yuri == kYuriTrip) tox2Write32(base, actor + kActorReaction, kKnockedDown);
        if (yuri == kYuriStagger) tox2Write32(base, actor + kActorReaction, kStagger);
        if (yuri != kYuriLightLaunch) TOX2_TAIL(fn_00058f14_generated);
        fn_00058f14_generated(ctx, base);
        tox2Write32(base, actor + kActorReaction, kStagger);
        tox2Write32(base, actor + kUpwardSpeed, kLightLaunchSpeed);
        return;
    }
    const uint32_t action = tox2Read32(base, actor + kActorAction);
    tox2Write32(base, actor + kActorReaction, kStagger);
    tox2Write32(base, actor + kActorAction, kHitStunAction);
    ctx->gpr[5] = 1;
    fn_00058f14_generated(ctx, base);
    if (yuri == kYuriLightLaunch) tox2Write32(base, actor + kUpwardSpeed, kLightLaunchSpeed);
    tox2Write32(base, actor + kActorAction, action);
}
enum { kHitRecordData = 0xacu, kRecordPush = 0x10u, kRecordLift = 0x14u };
TOX2_PPU_FUNC(fn_00058f14) {
    // The record has one push and one lift; the ones Yuri's hits have for the air stand in for them during the call.
    const uint32_t hit = (uint32_t)ctx->gpr[4];
    uint32_t speeds[2];
    if (!tox2YuriAirHit(base, (uint32_t)ctx->gpr[3], hit, speeds)) TOX2_TAIL(setHitSpeed);
    const uint32_t record = tox2Read32(base, hit + kHitRecordData);
    const uint32_t push = tox2Read32(base, record + kRecordPush);
    const uint32_t lift = tox2Read32(base, record + kRecordLift);
    tox2Write32(base, record + kRecordPush, speeds[0]);
    tox2Write32(base, record + kRecordLift, speeds[1]);
    setHitSpeed(ctx, base);
    tox2Write32(base, record + kRecordPush, push);
    tox2Write32(base, record + kRecordLift, lift);
}

// Starts an actor's (r3) reaction to a hit (r4) and sets its length; the game calls it right after the one above.
TOX2_PPU_FUNC(fn_00062b88_generated);
TOX2_PPU_FUNC(fn_00062b88) {
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    const float hit_stun = tox2TakeStandingHitStun(actor);
    if (hit_stun == 0.0f) TOX2_TAIL(fn_00062b88_generated);
    const uint32_t action = tox2Read32(base, actor + kActorAction);
    tox2Write32(base, actor + kActorAction, kHitStunAction);
    fn_00062b88_generated(ctx, base);
    tox2Write32(base, actor + kActorAction, action);
    uint32_t bits;
    memcpy(&bits, &hit_stun, sizeof bits);
    tox2Write32(base, actor + kHitStunTime, bits);
}

// Starts a motion (r4) of an actor (r3). Yuri's folder has a second taunt on motion 72. The game's own random number
// picks one, so both sides of an online match pick the same.
enum { kActorMotion = 0x25cu, kSecondTaunt = 72u };
TOX2_PPU_FUNC(fn_009b47d8);
TOX2_PPU_FUNC(fn_0006ed34_generated);
TOX2_PPU_FUNC(fn_0006ed34) {
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    ctx->fpr[1].f64 = tox2PoseBlend(base, actor, ctx->fpr[1].f64);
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
            fn_009b47d8(ctx, base);
            const uint32_t draw = (uint32_t)ctx->gpr[3];
            memcpy(&ctx->gpr[2], registers, sizeof registers);
            ctx->fpr[1] = start;
            ctx->lr = lr;
            if (draw != 0u) ctx->gpr[4] = kSecondTaunt;
        }
    }
    TOX2_TAIL(fn_0006ed34_generated);
}

// Yuri's hits sound and flash in their own way: his folder has the contact sounds of his game, under labels that start
// with SEL_YU_ where the game's start with SEL_11_, and one more colour for the sparks of blades (version 8, behind the
// game's 0 to 7). Both calls below serve other battle events too, so they only change while a hit of his is shown.
static _Thread_local bool t_yuri_hit;

// Plays the sound and shows the spark of a hit (r4) that landed.
TOX2_PPU_FUNC(fn_0011fe48_generated);
TOX2_PPU_FUNC(fn_0011fe48) {
    if (!tox2YuriHits(base, (uint32_t)ctx->gpr[4])) TOX2_TAIL(fn_0011fe48_generated);
    t_yuri_hit = true;
    fn_0011fe48_generated(ctx, base);
    t_yuri_hit = false;
}

// Turns the label of a contact sound into Yuri's. A label is the kind of hit and a number: SEL_11_BTL_SLASH_HIT01, or
// Hit_Slash01 where the weapon has a sound set of its own. The number is 01 for a normal attack, 02 for an arte and 03
// for a critical hit. A critical hit gives both players AC, so they have to hear it. The sounds of Yuri's game only
// have a light and a heavy hit, so for a critical one the game's own sound stays. The game has none for kicks: a
// critical kick sounds like a critical blow. Everything else stays too: shots, magic, linked artes (04), and the sound
// of an element that comes on top (SEL_11_BTL_BASE_HIT_FIRE).
static void useYuriContactSound(char* label) {
    static const char kCriticalKick[] = "SEL_11_BTL_KICK_HIT03";
    static const char kCriticalBlow[] = "SEL_11_BTL_BLOW_HIT03";
    static const struct {
        const char* game;
        const char* weapon;
        const char* own;
    } kKinds[] = {{"SEL_11_BTL_SLASH_HIT", "Hit_Slash", "SEL_YU_BTL_SLASH_HIT"},
                  {"SEL_11_BTL_THRUST_HIT", "Hit_Thrust", "SEL_YU_BTL_THRUST_HIT"},
                  {"SEL_11_BTL_BLOW_HIT", "Hit_Blow", "SEL_YU_BTL_BLOW_HIT"},
                  {"SEL_11_BTL_KICK_HIT", "Hit_Kick", "SEL_YU_BTL_KICK_HIT"}};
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
        const size_t length = strlen(kKinds[i].own);
        memcpy(label, kKinds[i].own, length);
        label[length] = '0';
        label[length + 1u] = digit;
        label[length + 2u] = '\0';
        return;
    }
}

// Plays the battle sound with a label (r4). The game puts the label of a contact sound together in 128 bytes on its
// stack, so it can be changed in place; every other label is a constant of the program.
TOX2_PPU_FUNC(fn_0023b7b4_generated);
TOX2_PPU_FUNC(fn_0023b7b4) {
    enum { kStackFrames = 0x1000u };
    const uint32_t label = (uint32_t)ctx->gpr[4];
    const uint32_t stack = (uint32_t)ctx->gpr[1];
    if (t_yuri_hit && label >= stack && label - stack < kStackFrames) useYuriContactSound((char*)base + label);
    TOX2_TAIL(fn_0023b7b4_generated);
}

// Plays a sound (r4) of the weapon an actor (r3) holds, at a moment a script of Ludger's sets. Yuri holds one of
// Ludger's weapons under his own sword, and his attacks play the swings of his game at their own moments. That leaves
// his second taunt, in which he spins the sword: there it is the swing of his game.
TOX2_PPU_FUNC(fn_000465a8_generated);
TOX2_PPU_FUNC(fn_000465a8) {
    enum { kFrame = 0xc0u, kLabelAt = 0x80u };
    static const char kSwing[] = "SEL_YU_BTL_SLASH_ATTACK";
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    if (!tox2IsYuri(base, actor)) TOX2_TAIL(fn_000465a8_generated);
    if (tox2Read32(base, actor + kActorMotion) != kSecondTaunt) return;
    const uint64_t stack = ctx->gpr[1];
    ctx->gpr[1] = stack - kFrame;
    tox2Write64(base, (uint32_t)ctx->gpr[1], stack);
    ctx->gpr[4] = ctx->gpr[1] + kLabelAt;
    memcpy(base + (uint32_t)ctx->gpr[4], kSwing, sizeof kSwing);
    fn_000465a8_generated(ctx, base);
    ctx->gpr[1] = stack;
}

// Sets aside memory for the game's four sound files and loads them, once at its start. The sizes are fixed, and a file
// that does not fit is skipped without a message, so all its sounds stay silent. The battle sounds with Yuri's added
// are larger than the game's own, so they are loaded here with the room they need; the game leaves a file alone that
// has its memory already.
TOX2_PPU_FUNC(fn_00949124);
TOX2_PPU_FUNC(fn_00710250);
TOX2_PPU_FUNC(fn_00710674_generated);
TOX2_PPU_FUNC(fn_00710674) {
    enum { kSoundFiles = 0x010c1778u, kBattleName = 0x010c17c0u, kBattleFile = 0x54u, kMemory = 4u, kOwn = 0x591000u };
    const uint32_t room = tox2BattleSoundsRoom(kOwn);
    const uint32_t file = tox2Read32(base, kSoundFiles) + kBattleFile;
    if (room != 0u && tox2Read32(base, file + kMemory) == 0u) {
        const uint64_t lr = ctx->lr;
        ctx->gpr[3] = room;
        fn_00949124(ctx, base);
        const uint32_t memory = (uint32_t)ctx->gpr[3];
        tox2Write32(base, file + kMemory, memory);
        if (memory != 0u) {
            ctx->gpr[3] = file;
            ctx->gpr[4] = tox2Read32(base, kBattleName);
            ctx->gpr[5] = room;
            fn_00710250(ctx, base);
        }
        ctx->lr = lr;
    }
    TOX2_TAIL(fn_00710674_generated);
}

// Shows an effect (r4) on a character; r7 is its colour version, -1 for none.
TOX2_PPU_FUNC(fn_00118158_generated);
TOX2_PPU_FUNC(fn_00118158) {
    enum { kSlashSpark = 124u, kThrustSpark = 125u, kYuriBlue = 8u };
    const uint32_t effect = (uint32_t)ctx->gpr[4];
    if (t_yuri_hit && (effect == kSlashSpark || effect == kThrustSpark)) ctx->gpr[7] = kYuriBlue;
    TOX2_TAIL(fn_00118158_generated);
}

// A weapon taken in hand and the start of an arte give the trails of the weapons the colour of the arte's element. All
// of Yuri's are blue: colour 8 of the game's own list, which no element uses.
enum { kYuriTrail = 8u };
TOX2_PPU_FUNC(fn_00046dec);
static void colourYuriTrail(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor) {
    if (!tox2IsYuri(base, actor)) return;
    ctx->gpr[3] = actor;
    ctx->gpr[4] = kYuriTrail;
    fn_00046dec(ctx, base);
}

TOX2_PPU_FUNC(fn_0005b100_generated);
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
        fn_0005b100_generated(ctx, base);
    }
    tox2Write32(base, status + kWeapon, weapon);
    ctx->gpr[3] = actor;
    fn_0005b100_generated(ctx, base);
}

TOX2_PPU_FUNC(fn_0005b100) {
    enum { kModelLoaded = 0x29u, kHeldWeapon = 0x488u, kNoWeapon = 0x1000084u };
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    const bool first_weapon = tox2Read32(base, actor + kHeldWeapon) == 0u;
    fn_0005b100_generated(ctx, base);
    // The game also calls this while a fight loads. There is nothing to colour then, and writing the colour stops the
    // game.
    const uint32_t weapon = tox2Read32(base, actor + kHeldWeapon);
    if (tox2Read8(base, actor + kModelLoaded) == 0u || weapon == 0u || weapon == kNoWeapon) return;
    if (first_weapon) fetchOtherWeapons(ctx, base, actor);
    colourYuriTrail(ctx, base, actor);
}

TOX2_PPU_FUNC(fn_00070198_generated);
TOX2_PPU_FUNC(fn_00070198) {
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    fn_00070198_generated(ctx, base);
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
enum { kStatusRecord = 0x4cu, kArteSlots = 8u, kButtonArtes = 0x4618u, kStickTypes = 0x4638u, kStickArtes = 0x4658u };

// Whether an actor's (r3) player holds (r4 = 0) a button (r5): the triggers by their own numbers, whatever the button
// settings say.
enum { kL2 = 0x11u, kR2 = 0x14u };
TOX2_PPU_FUNC(fn_00060224);
static bool holdsTrigger(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor, uint32_t button) {
    enum { kHeld = 0u };
    const uint64_t second = ctx->gpr[4];
    const uint64_t lr = ctx->lr;
    ctx->gpr[3] = actor;
    ctx->gpr[4] = kHeld;
    ctx->gpr[5] = button;
    fn_00060224(ctx, base);
    const bool held = (ctx->gpr[3] & 0xffu) != 0u;
    ctx->gpr[3] = actor;
    ctx->gpr[4] = second;
    ctx->lr = lr;
    return held;
}

static void withAlteredArtes(Tox2PpuContext* ctx, uint8_t* base, Tox2PpuFunc* body) {
    enum { kLastCharacter = 9u };
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    const uint32_t record = tox2Read32(base, actor + kStatusRecord);
    uint32_t own[2u * kArteSlots];
    const bool altered = holdsTrigger(ctx, base, actor, kR2);
    tox2NoteTriggers(base, actor, altered && holdsTrigger(ctx, base, actor, kL2));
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
    for (uint32_t i = 0; altered && i < 2u * kArteSlots; ++i)
        tox2Write32(base, record + (i < kArteSlots ? kButtonArtes + i * 4u : kStickArtes + (i - kArteSlots) * 4u),
                    own[i]);
    tox2NoteQueuedArte(base, actor);
}

// Reads an actor's (r3) attack and arte buttons and keeps the attack they ask for. L1 with R1 or R2 is Ludger's weapon
// switch there; Yuri has one weapon, and L1 with R2 held are his altered L1 artes.
TOX2_PPU_FUNC(fn_0008d8c4_generated);
TOX2_PPU_FUNC(fn_0008d8c4) {
    enum { kSwitchesWeapons = 0x4954u };
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    if (!tox2IsYuri(base, actor)) TOX2_TAIL(fn_0008d8c4_generated);
    const uint32_t record = tox2Read32(base, actor + kStatusRecord);
    const uint8_t switches_weapons = tox2Read8(base, record + kSwitchesWeapons);
    base[record + kSwitchesWeapons] = 0;
    withAlteredArtes(ctx, base, fn_0008d8c4_generated);
    base[record + kSwitchesWeapons] = switches_weapons;
}

// The same for the right stick.
TOX2_PPU_FUNC(fn_0008d52c_generated);
TOX2_PPU_FUNC(fn_0008d52c) {
    if (!tox2IsYuri(base, (uint32_t)ctx->gpr[3])) TOX2_TAIL(fn_0008d52c_generated);
    withAlteredArtes(ctx, base, fn_0008d52c_generated);
}

// Takes the AC for the attack an actor (r3) starts: one, unless a skill or a status makes it free. An altered arte that
// breaks the limits costs one more; without an AC left for that, it keeps to them.
TOX2_PPU_FUNC(fn_00238708);
TOX2_PPU_FUNC(fn_00072830_generated);
TOX2_PPU_FUNC(fn_00072830) {
    enum { kAc = 0x18u };
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    // A hidden enemy must not act or draw random numbers (see pvp_enemy_ai.c).
    if (tox2PvpSkipEnemyAi(actor)) {
        ctx->gpr[3] = 0;
        return;
    }
    if (!tox2IsYuri(base, actor)) TOX2_TAIL(fn_00072830_generated);
    const uint32_t record = tox2Read32(base, actor + kStatusRecord);
    const bool breaks_limits = tox2BreaksLimits(base, actor);
    const uint32_t before = tox2Read32(base, record + kAc);
    fn_00072830_generated(ctx, base);
    const uint32_t left = tox2Read32(base, record + kAc);
    const bool costs_nothing = left >= before;
    tox2LimitBreakPaid(base, actor, breaks_limits && (costs_nothing || left != 0u));
    if (!breaks_limits || costs_nothing || left == 0u) return;
    // Sets a character's (r3) AC (r4).
    ctx->gpr[3] = record;
    ctx->gpr[4] = left - 1u;
    fn_00238708(ctx, base);
}
