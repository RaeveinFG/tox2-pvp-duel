// What the field may not start while a Versus page or an online match is open (see field_hold.h).

#include "tox2/field_hold.h"
#include "tox2/ppu.h"

// fn_0031ef28(enemy, ..., r7 = event) handles what an enemy on the field reports about the party. The event's word at
// +8 is its kind: 5 is the touch that starts a battle, 1 and 2 set and clear a flag, any other is ignored. Every path
// that starts no battle returns 0.
enum { kEventKind = 8, kPartyTouched = 5 };

TOX2_PPU_FUNC(fn_0031ef28_generated);
TOX2_PPU_FUNC(fn_0031ef28) {
    if (!tox2FieldHeld()) TOX2_TAIL(fn_0031ef28_generated);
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
