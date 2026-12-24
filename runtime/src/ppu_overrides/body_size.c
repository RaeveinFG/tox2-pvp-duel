// Wrapper around the measuring of a fighter's body.
//
// fn_0004fe68 (r3 = actor) puts the model into its standing motion, takes the centre of every body part in the world
// and turns it back into the fighter's own coordinates to get the body's box, radius and height. World coordinates
// cost digits, so the same fighter gets a slightly different size in another place. The game measures the enemies
// before the battle's first frame, where they stand at random places, and a fighter that runs around such a body
// thousands of frames later takes a slightly different way. Two PCs that run the same fight need the same size.

#include "tox2/body_size.h"

#include <string.h>

#include "tox2/ppu.h"

enum {
    kActorModel = 0x50,
    kActorBody = 0x2a0,
    kModelNode = 0x34,
    kNodeWorldMatrix = 0x260,
    kNodeTransform = 0x9c4,
    kMatrixSize = 0x40,
    // The transform's place and turn (three angles). The game builds the matrix at its end from them when kRebuild is
    // set, and multiplies that by another one with kHasParent.
    kTransformFlags = 0x14,
    kTransformPlace = 0x28,
    kTransformTurn = 0x34,
    kTransformSize = 0xd0,
    kRebuild = 0x08,
    kHasParent = 0x40,
    // The two corners of the body's box, and its radius and height.
    kBodyBox = 0x18,
    kBodyBoxSize = 0x18,
    kBodyRadius = 0x50,
    kBodyRadiusAndHeightSize = 0x08,
};

TOX2_PPU_FUNC(fn_0004fe68_generated);
TOX2_PPU_FUNC(fn_0004fe68) {
    const uint32_t actor = (uint32_t)ctx->gpr[3];
    const uint32_t body = tox2Read32(base, actor + kActorBody);
    const uint32_t model = tox2Read32(base, actor + kActorModel);
    const uint32_t node = model != 0 ? tox2Read32(base, model + kModelNode) : 0;
    const uint32_t transform = node != 0 ? tox2Read32(base, node + kNodeTransform) : 0;
    if (!tox2MeasureAtOrigin() || body == 0 || transform == 0) TOX2_TAIL(fn_0004fe68_generated);

    uint8_t world_matrix[kMatrixSize];
    uint8_t own_transform[kTransformSize];
    memcpy(world_matrix, base + node + kNodeWorldMatrix, sizeof world_matrix);
    memcpy(own_transform, base + transform, sizeof own_transform);
    for (uint32_t i = 0; i < 16; i++) {
        tox2Write32(base, node + kNodeWorldMatrix + i * 4u, i % 5u == 0 ? 0x3f800000u : 0u);
    }
    for (uint32_t axis = 0; axis < 3; axis++) {
        tox2Write32(base, transform + kTransformPlace + axis * 4u, 0);
        tox2Write32(base, transform + kTransformTurn + axis * 4u, 0);
    }
    const uint32_t flags = tox2Read32(base, transform + kTransformFlags);
    tox2Write32(base, transform + kTransformFlags, (flags | kRebuild) & ~(uint32_t)kHasParent);

    const uint64_t lr = ctx->lr;
    fn_0004fe68_generated(ctx, base);
    uint8_t box[kBodyBoxSize];
    uint8_t radius_and_height[kBodyRadiusAndHeightSize];
    memcpy(box, base + body + kBodyBox, sizeof box);
    memcpy(radius_and_height, base + body + kBodyRadius, sizeof radius_and_height);

    // The measuring leaves the model's parts where it took them, so it has to end where the fighter really stands.
    memcpy(base + node + kNodeWorldMatrix, world_matrix, sizeof world_matrix);
    memcpy(base + transform, own_transform, sizeof own_transform);
    ctx->gpr[3] = actor;
    ctx->lr = lr;
    fn_0004fe68_generated(ctx, base);
    memcpy(base + body + kBodyBox, box, sizeof box);
    memcpy(base + body + kBodyRadius, radius_and_height, sizeof radius_and_height);
}
