// What the field may not start while a Versus page or an online match is open, that it has no enemies in Versus (see
// field_hold.h), and what becomes of its files when a duel begins.

#include "tox2/field_hold.h"
#include "tox2/ppu.h"
#include "tox2/versus_combo.h"

// fn_0031ef28(enemy, ..., r7 = event) handles what an enemy on the field reports about the party. The event's word at
// +8 is its kind: 5 is the touch that starts a battle, 1 and 2 set and clear a flag, any other is ignored. Every path
// that starts no battle returns 0.
enum { kEventKind = 8, kPartyTouched = 5 };

TOX2_PPU_FUNC(fn_0031ef28_generated);
TOX2_PPU_FUNC(fn_0031ef28) {
    if (tox2EnemiesMayTouch()) TOX2_TAIL(fn_0031ef28_generated);
    if (tox2Read32(base, (uint32_t)ctx->gpr[7] + kEventKind) != kPartyTouched) TOX2_TAIL(fn_0031ef28_generated);
    TOX2_ENTER(0x0031ef28u);
    ctx->gpr[3] = 0;
}

// fn_0038a918() starts a phone call: it registers the job that opens the phone (fn_0038aaf8), unless one runs already.
// The field's scripts call it and use no result.
TOX2_PPU_FUNC(fn_0038a918_generated);
TOX2_PPU_FUNC(fn_0038a918) {
    if (!tox2FieldHeld()) TOX2_TAIL(fn_0038a918_generated);
    TOX2_ENTER(0x0038a918u);
}

// The call about the debt does not come through that function. fn_0038c04c is a job that runs in every frame on the
// field, waits until the party has the money for the next payment, and then opens the phone and goes on until it is
// closed. While a page of Versus has the field it may not begin; one that has begun is not stopped.
TOX2_PPU_FUNC(fn_0038c04c_generated);
TOX2_PPU_FUNC(fn_0038c04c) {
    enum { kPhone = 0x010b79f4u, kCallRuns = 1u };  // the address of the phone's state, and a byte in it
    if (!tox2FieldHeld() || tox2Read8(base, tox2Read32(base, kPhone) + kCallRuns) != 0u)
        TOX2_TAIL(fn_0038c04c_generated);
    TOX2_ENTER(0x0038c04cu);
}

// fn_0028bca4(name of the map, back) picks who stands on the map that the party has just come to, or come back to from
// a battle, and makes them. Its caller uses no result. Everything else that deals with these enemies goes through the
// list of those who stand there, which stays empty without it.
TOX2_PPU_FUNC(fn_0028bca4_generated);
TOX2_PPU_FUNC(fn_0028bca4) {
    const char* map = (const char*)(base + (uint32_t)ctx->gpr[3]);
    if (tox2EnemiesMayCome(map, (uint32_t)ctx->gpr[4] != 0)) TOX2_TAIL(fn_0028bca4_generated);
    TOX2_ENTER(0x0028bca4u);
}

// The game keeps files that nobody uses any more. When another file needs the room it gives them up, but nothing else
// makes it do so: the objects of a fight take their memory page by page, and without a free page the game stops. In a
// duel 23 to 29 MB of its 86 were such files, most of them the field's (2026-12-25).
//
// fn_004e9fec() lets a battle begin, after every part of the field has been taken down for it. fn_007e65a4() throws out
// all files that nobody uses. It has another table of contents (r2), which its descriptor names.
enum { kThrowOutDescriptor = 0x0109d888 };
TOX2_PPU_FUNC(fn_007e65a4);
TOX2_PPU_FUNC(fn_004e9fec_generated);
TOX2_PPU_FUNC(fn_004e9fec) {
    if (tox2VersusDuel()) {
        const uint64_t lr = ctx->lr;
        const uint64_t toc = ctx->gpr[2];
        ctx->gpr[2] = tox2Read32(base, kThrowOutDescriptor + 4);
        fn_007e65a4(ctx, base);
        ctx->gpr[2] = toc;
        ctx->lr = lr;
    }
    TOX2_TAIL(fn_004e9fec_generated);
}
