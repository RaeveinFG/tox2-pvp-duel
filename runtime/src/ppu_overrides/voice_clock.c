// Wrappers around the sound player's voice slots and stream players, see tox2/voice_clock.h.

#include "tox2/ppu.h"
#include "tox2/voice_clock.h"

// fn_0096748c(r3 = slot table, r4 = slot, r5 = whether the device still plays it, r6 = whether the slot has a voice)
// moves a slot from "started" to "playing" and frees it when its voice is over.
TOX2_PPU_FUNC(fn_0096748c_generated);
TOX2_PPU_FUNC(fn_0096748c) {
    const int state = tox2VoiceState(base, (uint32_t)ctx->gpr[3], (uint32_t)ctx->gpr[4]);
    if (state != kTox2VoiceByDevice) {
        const uint64_t plays = state == kTox2VoicePlays;
        ctx->gpr[5] = plays;
        ctx->gpr[6] = plays;
    }
    TOX2_TAIL(fn_0096748c_generated);
}

TOX2_PPU_FUNC(fn_0096b144_generated);
TOX2_PPU_FUNC(fn_0096b144) {
    tox2VoiceStopped(base, (uint32_t)ctx->gpr[3]);
    TOX2_TAIL(fn_0096b144_generated);
}

// The stream player's stop without a fade: r3 = stream player.
TOX2_PPU_FUNC(fn_00981178_generated);

static int streamState(Tox2PpuContext* ctx, uint8_t* base, uint32_t stream, int state) {
    state = tox2StreamState(base, stream, state);
    if (state != kTox2StreamLate) return state;
    ctx->gpr[3] = stream;
    fn_00981178_generated(ctx, base);
    tox2StreamWait(base, stream);
    return 0;
}

// The stream player's state: r3 = stream player.
TOX2_PPU_FUNC(fn_00980b40_generated);
TOX2_PPU_FUNC(fn_00980b40) {
    const uint32_t stream = (uint32_t)ctx->gpr[3];
    fn_00980b40_generated(ctx, base);
    ctx->gpr[3] = (uint64_t)(int64_t)streamState(ctx, base, stream, (int)ctx->gpr[3]);
}

// Whether the stream player is in use: r3 = stream player, whose state is at +0x274.
TOX2_PPU_FUNC(fn_0097e758_generated);
TOX2_PPU_FUNC(fn_0097e758) {
    const uint32_t stream = (uint32_t)ctx->gpr[3];
    ctx->gpr[3] = streamState(ctx, base, stream, (int)tox2Read32(base, stream + 0x274u)) != 0;
}

// The ways to start a stream player: r3 = stream player. They return 0 when it starts.
#define TOX2_STREAM_START(entry)                              \
    TOX2_PPU_FUNC(fn_##entry##_generated);                    \
    TOX2_PPU_FUNC(fn_##entry) {                               \
        const uint32_t stream = (uint32_t)ctx->gpr[3];        \
        fn_##entry##_generated(ctx, base);                    \
        if ((int)ctx->gpr[3] == 0) tox2StreamStarted(stream); \
    }                                                         \
    TOX2_PPU_FUNC(fn_##entry)

TOX2_STREAM_START(009811c4);
TOX2_STREAM_START(009813dc);  // with a fade-in

TOX2_PPU_FUNC(fn_00981178) {
    tox2StreamStopped(base, (uint32_t)ctx->gpr[3], 0);
    TOX2_TAIL(fn_00981178_generated);
}

// The stop with a fade: r3 = stream player, r4 = milliseconds.
TOX2_PPU_FUNC(fn_00980f80_generated);
TOX2_PPU_FUNC(fn_00980f80) {
    tox2StreamStopped(base, (uint32_t)ctx->gpr[3], (int32_t)ctx->gpr[4]);
    TOX2_TAIL(fn_00980f80_generated);
}
