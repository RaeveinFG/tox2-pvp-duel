// Wrappers around the battle's body push. The pair loop fn_000dcc28 asks fn_00081c84 (r3 = actor) for each actor of a
// pair, 0 leaving the pair out, and calls fn_000dc2b4 (r3, r4 = actors) for two bodies that overlap.
//
// Hiding an enemy lowers its position and its model, but its body-part spheres stay at the arena's centre at ground
// height, where they would push the fighters.
//
// fn_000dc2b4 adds the whole push to the +0xf4 vector (x, y, z) of one actor, chosen by a priority table that ranks the
// party's lead above an enemy, so in a duel player 1 pushes player 2 and never the other way round.

#include <string.h>

#include "tox2/body_push.h"
#include "tox2/ppu.h"
#include "tox2/pvp_ai_skip.h"

// Puts the body of an actor where its model stands now, as the game has done with the model turned for the picture.
TOX2_PPU_FUNC(fn_000a5be0);  // works out the corners of the box r3
TOX2_PPU_FUNC(fn_00041fb0);  // empties the space that all areas of the actor r3 take up
TOX2_PPU_FUNC(fn_00036054);  // places the area r3 at its bone and adds it to that space
static void placeBodyAgain(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor) {
    enum { kAreas = 0x27cu, kBox = 0x2a0u, kLinks = 4u, kFirst = 0x24u, kNext = 0x28u };
    enum { kPlace = 0x30u, kPlaceBefore = 0x40u };
    const Tox2PpuContext before = *ctx;
    ctx->gpr[3] = tox2Read32(base, actor + kBox);
    fn_000a5be0(ctx, base);
    *ctx = before;
    ctx->gpr[3] = actor;
    fn_00041fb0(ctx, base);
    uint32_t link = tox2Read32(base, tox2Read32(base, tox2Read32(base, actor + kAreas) + kLinks) + kFirst);
    while (link != 0u) {
        const uint32_t area = tox2Read32(base, link);
        if (area == 0u) break;
        // An area reaches from its last place to the new one, and takes the place it has for the last one.
        for (uint32_t axis = 0; axis < 3u; axis++) {
            tox2Write32(base, area + kPlace + axis * 4u, tox2Read32(base, area + kPlaceBefore + axis * 4u));
        }
        *ctx = before;
        ctx->gpr[3] = area;
        fn_00036054(ctx, base);
        link = tox2Read32(base, tox2Read32(base, area + kLinks) + kNext);
    }
    *ctx = before;
}

TOX2_PPU_FUNC(fn_00081c84_generated);
TOX2_PPU_FUNC(fn_00081c84) {
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    for (uint32_t i = 0; i < 2u; i++) {
        const uint32_t turned = tox2HideThrownTurn(base, i);
        if (turned != 0u) placeBodyAgain(ctx, base, turned);
    }
    if (tox2HiddenEnemyBody(actor) || tox2PvpSkipHiddenPush(actor)) {
        ctx->gpr[3] = 0;
        return;
    }
    TOX2_TAIL(fn_00081c84_generated);
}

enum {
    kAction = 0x14,
    kPosition = 0xe8,
    kPush = 0xf4,
    // Push classes from here on are states that others cannot push (fn_000dca08).
    kFirstFixedClass = 12,
};

static float readFloat(const uint8_t* base, uint32_t address) {
    const uint32_t bits = tox2Read32(base, address);
    float value;
    memcpy(&value, &bits, sizeof value);
    return value;
}

static void writeFloat(uint8_t* base, uint32_t address, float value) {
    uint32_t bits;
    memcpy(&bits, &value, sizeof bits);
    tox2Write32(base, address, bits);
}

// Whether `move` would take the actor out of the arena's circle, as fn_000dc2b4 checks for the actor it moves.
static bool leavesArena(const uint8_t* base, uint32_t actor, const float move[3]) {
    const uint32_t manager = tox2Read32(base, tox2Read32(base, 0x010afad4u));
    const float radius = readFloat(base, tox2Read32(base, manager + 0x64u) + 0x3cu);
    const float x = readFloat(base, actor + kPosition) + move[0];
    const float z = readFloat(base, actor + kPosition + 8u) + move[2];
    return x * x + z * z > radius * radius;
}

// Gives each player half of what the push moved, or all of it to a player being hit by the other one's attack, unless
// that takes one of them out of the arena: there the game's own result stands, which moves the player who has room.
static void sharePush(uint8_t* base, const uint32_t actors[2], float before[2][3]) {
    const uint32_t actions[2] = {tox2Read32(base, actors[0] + kAction), tox2Read32(base, actors[1] + kAction)};
    float first_share = 0.5f;
    if (tox2HoldsGround(actions[0], actions[1])) first_share = 0.0f;
    if (tox2HoldsGround(actions[1], actions[0])) first_share = 1.0f;
    float share[2][3];
    for (uint32_t axis = 0; axis < 3; axis++) {
        const float first = readFloat(base, actors[0] + kPush + axis * 4u) - before[0][axis];
        const float second = readFloat(base, actors[1] + kPush + axis * 4u) - before[1][axis];
        share[0][axis] = (first - second) * first_share;
        share[1][axis] = (second - first) * (1.0f - first_share);
    }
    if (leavesArena(base, actors[0], share[0]) || leavesArena(base, actors[1], share[1])) return;
    for (int i = 0; i < 2; i++) {
        for (uint32_t axis = 0; axis < 3; axis++) {
            writeFloat(base, actors[i] + kPush + axis * 4u, before[i][axis] + share[i][axis]);
        }
    }
}

TOX2_PPU_FUNC(fn_000dca08);
TOX2_PPU_FUNC(fn_000dc2b4_generated);
TOX2_PPU_FUNC(fn_000dc2b4) {
    const uint32_t actors[2] = {(uint32_t)ctx->gpr[3], (uint32_t)ctx->gpr[4]};
    if (!tox2DuelPlayers(actors[0], actors[1])) TOX2_TAIL(fn_000dc2b4_generated);

    const uint64_t lr = ctx->lr;
    bool fixed = false;
    for (int i = 0; i < 2; i++) {
        ctx->gpr[3] = actors[i];
        ctx->gpr[4] = 0;
        fn_000dca08(ctx, base);
        fixed = fixed || (int32_t)ctx->gpr[3] >= kFirstFixedClass;
    }
    ctx->gpr[3] = actors[0];
    ctx->gpr[4] = actors[1];
    ctx->lr = lr;

    float before[2][3];
    for (int i = 0; i < 2; i++) {
        for (uint32_t axis = 0; axis < 3; axis++) before[i][axis] = readFloat(base, actors[i] + kPush + axis * 4u);
    }
    fn_000dc2b4_generated(ctx, base);
    if (!fixed) sharePush(base, actors, before);
    for (int i = 0; i < 2; i++) {
        tox2AddPlayerPush(actors[i], readFloat(base, actors[i] + kPush) - before[i][0],
                          readFloat(base, actors[i] + kPush + 8u) - before[i][2]);
    }
}
