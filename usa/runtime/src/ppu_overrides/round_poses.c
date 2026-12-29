// The poses between the rounds of a Versus match: the winner shows one of their victory poses, and the loser is out of
// breath. To the game both just stand there, so nothing else comes with it (a taunt, for example, would give TP).

#include "tox2/round_poses.h"

#include <string.h>

#include "tox2/versus_combo.h"

enum { kActorAction = 0x14u, kRequested = 0x1cu, kRequestKind = 0x28u, kActorStatus = 0x4cu, kActorModel = 0x50u };
enum { kActorMotion = 0x25cu, kStanding = 3u };
// Every fighter has the first and the third victory pose; Gaius has no second one. The fourth motion of that set is the
// one for a battle won with hardly any HP left.
enum { kFirstPose = 600u, kPoses = 3u, kOutOfBreath = 603u };
static const double kPoseBlend = 12.0;

static bool isPose(uint32_t motion) { return motion >= kFirstPose && motion <= kOutOfBreath; }

double tox2PoseBlend(const uint8_t* base, uint32_t actor, double frames) {
    const bool back_to_stance = isPose(tox2Read32(base, actor + kActorMotion)) &&
                                tox2Read32(base, actor + kActorAction) == kStanding && tox2VersusDuel();
    return back_to_stance && frames < kPoseBlend ? kPoseBlend : frames;
}

// The game loads the victory poses only for the screen after a battle. For a duel they come with the fighter's own
// motions: r4 is what a new body (r3) is made of, with a list of its files at +0x14.
TOX2_PPU_FUNC(fn_0003d69c_generated);
TOX2_PPU_FUNC(fn_0003d69c) {
    enum { kFightersBody = 0x0008c990u, kCharacter = 0x40u, kLastCharacter = 9u, kNames = 0x44u, kPoseFile = 0x1cu };
    enum { kListEnd = 0x1cu, kListRoom = 0x20u, kMotionPackage = 0x010cf924u };
    if ((uint32_t)ctx->lr == kFightersBody && tox2VersusDuel()) {
        const uint32_t actor = (uint32_t)ctx->gpr[22];
        const uint32_t files = (uint32_t)ctx->gpr[4];
        const uint32_t name = tox2Read32(base, actor + kNames) + kPoseFile;
        const uint32_t offset = tox2Read32(base, name);
        const uint32_t end = tox2Read32(base, files + kListEnd);
        if (tox2Read32(base, actor + kCharacter) - 1u < kLastCharacter && offset != 0u &&
            end + 8u <= tox2Read32(base, files + kListRoom)) {
            tox2Write32(base, end, name + offset);
            tox2Write32(base, end + 4u, tox2Read32(base, tox2Read32(base, kMotionPackage)));
            tox2Write32(base, files + kListEnd, end + 8u);
        }
    }
    TOX2_TAIL(fn_0003d69c_generated);
}

TOX2_PPU_FUNC(fn_00095da8);
// Behind the number of Ludger's motions stands a letter for the weapon in his hand. The poses have none, so for the
// call he is somebody with one weapon.
// All his other motions keep it.
static bool startMotion(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor, uint32_t motion) {
    enum { kHasThreeWeapons = 0x4954u };
    const uint32_t weapons = tox2Read32(base, actor + kActorStatus) + kHasThreeWeapons;
    const uint8_t own = tox2Read8(base, weapons);
    if (isPose(motion)) tox2Write8(base, weapons, 0);
    ctx->fpr[1].f64 = kPoseBlend;
    ctx->gpr[3] = actor;
    ctx->gpr[4] = motion;
    ctx->gpr[6] = 0;
    fn_00095da8(ctx, base);
    tox2Write8(base, weapons, own);
    return tox2Read32(base, actor + kActorMotion) == motion;
}

// The face of the game's own stunned action, whose eyes and mouth are in the table of all actions.
TOX2_PPU_FUNC(fn_009c71f0);
TOX2_PPU_FUNC(fn_009c71e0);
static void putOnStunnedFace(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor) {
    enum { kActions = 0x01070d28u, kActionSize = 0x14u, kStunned = 0x1fu, kEyes = 0xcu, kMouth = 0x10u };
    enum { kModelHandle = 0x2cu };
    const uint32_t stunned = kActions + kStunned * kActionSize;
    const uint32_t handle = tox2Read32(base, actor + kActorModel) + kModelHandle;
    const uint64_t table = ctx->gpr[2];
    ctx->gpr[3] = handle;
    ctx->gpr[4] = tox2Read32(base, stunned + kEyes);
    fn_009c71f0(ctx, base);
    ctx->gpr[2] = table;
    ctx->gpr[3] = handle;
    ctx->gpr[4] = tox2Read32(base, stunned + kMouth);
    fn_009c71e0(ctx, base);
    ctx->gpr[2] = table;
}

TOX2_PPU_FUNC(fn_009c6d40);
void tox2ShowRoundPose(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor) {
    if (!tox2VersusDuel()) return;
    const uint32_t wanted = tox2RoundPose(actor);
    if ((wanted != kTox2NoPose) == isPose(tox2Read32(base, actor + kActorMotion))) return;
    if (tox2Read32(base, actor + kActorAction) != kStanding) return;
    if (tox2Read32(base, actor + kRequested) != UINT32_MAX) return;
    if (wanted == kTox2NoPose) {
        // Standing starts again: only the game knows which stance and which face are right now.
        tox2Write8(base, actor + kRequestKind, 1);
        tox2Write32(base, actor + kRequested, kStanding);
        return;
    }
    uint64_t registers[9];
    memcpy(registers, &ctx->gpr[2], sizeof registers);
    const Tox2Fpr number = ctx->fpr[1];
    const uint64_t lr = ctx->lr;
    if (wanted == kTox2TiredPose) {
        if (startMotion(ctx, base, actor, kOutOfBreath)) putOnStunnedFace(ctx, base, actor);
    } else {
        // The game's own random number picks the pose, so both sides of an online match see the same one.
        ctx->gpr[3] = 0;
        ctx->gpr[4] = kPoses - 1u;
        fn_009c6d40(ctx, base);
        const uint32_t drawn = kFirstPose + (uint32_t)ctx->gpr[3];
        ctx->gpr[2] = registers[0];
        if (!startMotion(ctx, base, actor, drawn)) startMotion(ctx, base, actor, kFirstPose);
    }
    memcpy(&ctx->gpr[2], registers, sizeof registers);
    ctx->fpr[1] = number;
    ctx->lr = lr;
}

void tox2ShowSceneMotion(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor) {
    enum { kHitStun = 0x17u, kStance = 0u, kFalls = 0x12u };
    if (tox2Read32(base, actor + kActorAction) != kHitStun) return;
    const uint32_t shown = tox2Read32(base, actor + kActorMotion);
    uint32_t motion = tox2BurstMotion(base, actor);
    if (motion != 0u) {
        // In a burst it takes the place of the reeling as well, which goes on for almost as long as the wait. From then
        // on nothing starts it anew: a second start was a flinch (tox2KeepsBurstMotion()).
        if (shown == motion) {
            tox2KeepsBurstSpeed(base, actor);
            return;
        }
    } else {
        if (shown != kStance && shown != kFalls) return;
        motion = tox2SceneMotion(base, actor);
        if (motion == 0u) return;
        if (motion == kFalls) tox2HangInScene(base, actor);
        // Once the motion of a hit is over, the game shows the stance until the hit stun ends, and in a scene it does
        // not.
        if (shown != kStance) return;
    }
    const Tox2PpuContext before = *ctx;
    const bool starts = startMotion(ctx, base, actor, motion);
    ctx->gpr[2] = before.gpr[2];
    if (starts) putOnStunnedFace(ctx, base, actor);
    *ctx = before;
}

// For every ailment the game asks in each frame whether its effect (r6) belongs on a fighter (r3) now (r5), and puts it
// up or takes it away. Whoever sways in a burst has the stars of somebody who is stunned, without being it.
TOX2_PPU_FUNC(fn_0005bf78_generated);
TOX2_PPU_FUNC(fn_0005bf78) {
    enum { kStars = 0x62u };
    if ((uint32_t)ctx->gpr[6] == kStars && tox2BurstMotion(base, (uint32_t)ctx->gpr[3]) != 0u) ctx->gpr[5] = 1u;
    TOX2_TAIL(fn_0005bf78_generated);
}
