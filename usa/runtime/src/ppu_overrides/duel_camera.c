// Wrappers for the battle camera. The game works out in one step where the camera wants to be, by what the camera shows
// (its state), then keeps that inside the arena, and moves the camera there in another step. In a duel both steps are
// ours while the camera shows the fight; the arena's limits and everything else stay the game's: the start, mystic
// artes and the end of a round.

#include "tox2/duel_camera.h"

#include "tox2/ppu.h"

TOX2_PPU_FUNC(fn_009c6c80);  // atan2 of f1 and f2
TOX2_PPU_FUNC(fn_009c69d0);  // the sine of f1, or with r4 = 1 the cosine

static void aim(Tox2PpuContext* ctx, uint8_t* base, Tox2PpuFunc* body) {
    const uint32_t camera = (uint32_t)ctx->gpr[3];
    body(ctx, base);
    float way[2];
    if (!tox2DuelCameraWay(base, way)) return;
    // The game's own functions, because the results have to be the same on two PCs.
    const uint64_t toc = ctx->gpr[2];
    const uint64_t lr = ctx->lr;
    ctx->fpr[1].f64 = way[0];
    ctx->fpr[2].f64 = way[1];
    fn_009c6c80(ctx, base);
    const float line = (float)ctx->fpr[1].f64;
    float side[2];
    for (uint32_t i = 0; i < 2u; ++i) {
        ctx->fpr[1].f64 = tox2DuelCameraYaw(base, camera);
        ctx->gpr[4] = i;
        ctx->gpr[2] = toc;
        fn_009c69d0(ctx, base);
        side[i] = (float)ctx->fpr[1].f64;
    }
    ctx->gpr[2] = toc;
    ctx->lr = lr;
    tox2DuelCameraGoal(base, camera, line, side);
}

// Where the camera (r3) wants to be in a fight.
TOX2_PPU_FUNC(fn_000317a8_generated);
TOX2_PPU_FUNC(fn_000317a8) { aim(ctx, base, fn_000317a8_generated); }

// The same while the fighter it follows, player 1, is in free run.
TOX2_PPU_FUNC(fn_00031ed8_generated);
TOX2_PPU_FUNC(fn_00031ed8) { aim(ctx, base, fn_00031ed8_generated); }

// Moves the camera (r3) there.
TOX2_PPU_FUNC(fn_00030c04_generated);
TOX2_PPU_FUNC(fn_00030c04) {
    if (!tox2DuelCameraMove(base, (uint32_t)ctx->gpr[3])) TOX2_TAIL(fn_00030c04_generated);
}

// Moves the camera object (r3) by the two steps above, once per battle frame, and gives the scene its view. The picture
// shows the scene. The fight reads the object: the sticks, the steps to a side and the aimed artes go by its direction.
// So the view of a chase or a burst is for the scene alone, and at the end of this the object has its own values again.
TOX2_PPU_FUNC(fn_0002ab18);  // aims the scene's camera by the values of the object r3
TOX2_PPU_FUNC(fn_0002bfc8);  // keeps its eye above the ground and inside the arena's limits
TOX2_PPU_FUNC(fn_00049f50);  // lets the actor r3 fade to f2 while the eye is nearer than f1
TOX2_PPU_FUNC(fn_00045124);  // the time of the motion of the actor r3, in 60ths of a second
TOX2_PPU_FUNC(fn_0002ff74_generated);
TOX2_PPU_FUNC(fn_0002ff74) {
    enum { kFrame = 0x80u };
    const uint32_t camera = (uint32_t)ctx->gpr[3];
    fn_0002ff74_generated(ctx, base);
    tox2ShowThrownTurn(base);
    const uint64_t stack = ctx->gpr[1];
    const uint64_t toc = ctx->gpr[2];
    const uint64_t lr = ctx->lr;
    const uint32_t burst = tox2BurstCameraActor(base);
    float frame = 0.0f;
    if (burst != 0u) {
        ctx->gpr[1] = stack - kFrame;
        tox2Write64(base, (uint32_t)ctx->gpr[1], stack);
        ctx->gpr[3] = burst;
        fn_00045124(ctx, base);
        frame = (float)ctx->fpr[1].f64;
        ctx->gpr[1] = stack;
        ctx->gpr[2] = toc;
        ctx->lr = lr;
    }
    tox2BurstCamera(base, frame);
    uint8_t own[kTox2CameraKept];
    if (!tox2ShowChaseCamera(base, camera, own)) return;
    ctx->gpr[1] = stack - kFrame;
    tox2Write64(base, (uint32_t)ctx->gpr[1], stack);
    ctx->gpr[3] = camera;
    fn_0002ab18(ctx, base);
    if (!tox2SceneFarAway()) {
        ctx->gpr[2] = toc;
        ctx->gpr[3] = camera;
        fn_0002bfc8(ctx, base);
    }
    // Everybody but the camera's targets fades at less than 300 and their radius. The close view can be nearer.
    for (uint32_t player = 0; player < 2u; ++player) {
        ctx->gpr[2] = toc;
        ctx->gpr[3] = tox2DuelFighter(player);
        ctx->fpr[1].f64 = 0.0;
        ctx->fpr[2].f64 = 0.0;
        fn_00049f50(ctx, base);
    }
    tox2HideChaseCamera(base, camera, own);
    ctx->gpr[1] = stack;
    ctx->gpr[2] = toc;
    ctx->lr = lr;
}

// The colours of the place (r3), once per battle frame: the darkest that anything asks for, beginning with white. For
// the Finisher of a chase and Yuri's mystic arte it begins with a darker colour instead. Nothing remembers that, so the
// place is as always in the first frame in which nobody asks for it. The fighters have a light of their own, and so do
// all effects.
TOX2_PPU_FUNC(fn_00022ddc_generated);
TOX2_PPU_FUNC(fn_00022ddc) {
    enum { kWhiteAt = 0x7c80u, kFrame = 0x90u, kDarkAt = 0x70u };  // the first below r2: where the address of white is
    tox2ShowPlace(base, (uint32_t)ctx->gpr[3]);
    const float light = tox2ChasePlaceLight();
    float color[3] = {1.0f, 1.0f, 1.0f};
    if (!tox2DarkField(color) && light >= 1.0f) TOX2_TAIL(fn_00022ddc_generated);
    const uint64_t stack = ctx->gpr[1];
    const uint32_t white_at = (uint32_t)ctx->gpr[2] - kWhiteAt;
    const uint32_t white = tox2Read32(base, white_at);
    ctx->gpr[1] = stack - kFrame;
    tox2Write64(base, (uint32_t)ctx->gpr[1], stack);
    const uint32_t dark = (uint32_t)ctx->gpr[1] + kDarkAt;
    for (uint32_t i = 0; i < 3u; ++i) tox2WriteF32(base, dark + i * 4u, light * color[i]);
    tox2Write32(base, dark + 12u, tox2Read32(base, white + 12u));
    // White itself belongs to the whole game, its address in this place only to the code of the place.
    tox2Write32(base, white_at, dark);
    fn_00022ddc_generated(ctx, base);
    tox2Write32(base, white_at, white);
    ctx->gpr[1] = stack;
}
