// Wrappers for a duel between two of the same character: player 2's fighter gets a record of their own. Yuri, who is a
// second Ludger for the game, gets his own rows of the game's tables at the same places.
//
// fn_000936dc builds a fighter. A party member gets the one record of their character, anyone else a new one that is
// marked as the fighter's own, so that the game frees it together with them. Both ways then call fn_0023ba50, which
// writes the record's address into the record, and go on with the one at fighter + 0x4c. So this is where a second
// party member with the same character gets a new record, made the way the game makes one for an enemy.
//
// The party then has the same character twice, which the game itself never does (see fn_0020d7c0 below).

#include "tox2/second_record.h"

#include "tox2/ppu.h"
#include "tox2/versus_combo.h"

enum {
    kBuiltFighterReturn = 0x00093f64,  // the call in fn_000936dc
    // The calls in the two functions that build the party.
    kPartyRecordReturn = 0x000cec48,
    kPartyRecordReturn2 = 0x000d6ed4,
    // The calls for the files of the body and for the body itself, in fn_000936dc and in fn_00099dc4.
    kBuiltBodyFilesReturn = 0x00094c14,
    kBuiltBodyReturn = 0x00097d6c,
    kChangedBodyFilesReturn = 0x0009a5a0,
    kChangedBodyReturn = 0x0009a4b4,
    kChangedBodyReturn2 = 0x0009a544,
    kActorPosition = 0x30,
    kActorTableRow = 0x44,
    kActorValuesRow = 0x48,
    kActorRecord = 0x4c,
    kRecordSize = 0x6fe0,
    // The fighter's flag "the record is my own" and the record's flag "in battle".
    kOwnRecord = 1,
    kInBattle = 1,
    // The party manager's word with the address of the party block, and the character numbers in that block: one per
    // position, 0 where nobody is.
    kPartyBlock = 0x04,
    kPartyCharacters = 0x08,
    kPartyPositions = 9,
};

// The fighter whose body is asked for, or 0 when the call is not for a fighter's own body. The builder keeps the
// fighter in r21, fn_00099dc4 (a fighter who has changed gets their body again) in r31.
static uint32_t bodyOwner(const Tox2PpuContext* ctx) {
    switch ((uint32_t)ctx->lr) {
        case kBuiltBodyFilesReturn:
        case kBuiltBodyReturn: return (uint32_t)ctx->gpr[21];
        case kChangedBodyFilesReturn:
        case kChangedBodyReturn:
        case kChangedBodyReturn2: return (uint32_t)ctx->gpr[31];
        default: return 0u;
    }
}

// Asks for the files of a fighter's body: outfit, hair and attachments of the character with the number in r5.
TOX2_PPU_FUNC(fn_00478de8_generated);
TOX2_PPU_FUNC(fn_00478de8) {
    if (!tox2LendSecondLook(bodyOwner(ctx))) TOX2_TAIL(fn_00478de8_generated);
    fn_00478de8_generated(ctx, base);
    tox2TakeSecondLookBack();
}

// Puts the body together from those files, again by the character's number in r5.
TOX2_PPU_FUNC(fn_0023646c_generated);
TOX2_PPU_FUNC(fn_0023646c) {
    if (!tox2LendSecondLook(bodyOwner(ctx))) TOX2_TAIL(fn_0023646c_generated);
    fn_0023646c_generated(ctx, base);
    tox2TakeSecondLookBack();
}

TOX2_PPU_FUNC(fn_00c8e274);
TOX2_PPU_FUNC(fn_002435cc);
TOX2_PPU_FUNC(fn_00053eac);
TOX2_PPU_FUNC(fn_00239584);

// Clears what the last battle left in a record and works out its values. The game does this for each party position
// right before it builds the fighter there. For player 2's position that would be player 1's record, whose fighter is
// already in the battle. The values go by the fighter row (r4) and the attack list (r5).
TOX2_PPU_FUNC(fn_00255158_generated);
TOX2_PPU_FUNC(fn_00255158) {
    const uint32_t caller = (uint32_t)ctx->lr;
    // Both callers count the positions in r30.
    if (caller == kPartyRecordReturn || caller == kPartyRecordReturn2) {
        const uint32_t position = (uint32_t)ctx->gpr[30];
        if (position == kTox2SecondPosition && tox2SecondRecordOn()) return;
        const uint32_t row = tox2YuriFighterRow(position);
        if (row != 0u) {
            ctx->gpr[4] = row;
            ctx->gpr[5] = tox2YuriAttackList(position);
        }
    }
    TOX2_TAIL(fn_00255158_generated);
}

TOX2_PPU_FUNC(fn_0023ba50_generated);
TOX2_PPU_FUNC(fn_0023ba50) {
    // The builder keeps the fighter in r21.
    const uint32_t actor = (uint32_t)ctx->gpr[21];
    if ((uint32_t)ctx->lr != kBuiltFighterReturn) TOX2_TAIL(fn_0023ba50_generated);
    // The builder has looked these up by the character's number. It loads the fighter's files by them after this.
    if (tox2BuildsYuri(base, actor)) {
        const uint32_t position = tox2Read32(base, actor + kActorPosition);
        tox2Write32(base, actor + kActorTableRow, tox2YuriFighterRow(position));
        tox2Write32(base, actor + kActorValuesRow, tox2YuriAttackList(position));
    }
    if (!tox2IsSecondOne(base, actor)) TOX2_TAIL(fn_0023ba50_generated);

    const uint64_t lr = ctx->lr;
    const uint64_t toc = ctx->gpr[2];
    ctx->gpr[3] = kRecordSize;
    fn_00c8e274(ctx, base);  // operator new
    ctx->gpr[2] = toc;
    const uint32_t record = (uint32_t)ctx->gpr[3];
    fn_002435cc(ctx, base);
    ctx->gpr[2] = toc;
    tox2Write32(base, actor + kActorRecord, record);
    ctx->gpr[3] = actor;
    ctx->gpr[4] = kOwnRecord;
    ctx->gpr[5] = 1;
    fn_00053eac(ctx, base);

    tox2FillSecondRecord(actor, record);
    ctx->gpr[3] = record;
    ctx->gpr[4] = tox2Read32(base, actor + kActorTableRow);
    ctx->gpr[5] = tox2Read32(base, actor + kActorValuesRow);
    ctx->gpr[2] = toc;
    fn_00255158_generated(ctx, base);
    ctx->gpr[3] = record;
    ctx->gpr[4] = kInBattle;
    ctx->gpr[5] = 1;
    fn_00239584(ctx, base);

    ctx->gpr[3] = record;
    ctx->gpr[2] = toc;
    ctx->lr = lr;
    TOX2_TAIL(fn_0023ba50_generated);
}

// Makes the party the one the game noted at the start of the battle, when it closes the battle. While it does, it draws
// new places in the battle formation until no two members have the same one. The places are in the characters' records,
// so a character who is in the party twice is compared with their own record and it never ends. The party of a duel is
// still the noted one, so nothing is lost without this; restoreLocalVsParty() takes the second one out afterwards.
TOX2_PPU_FUNC(fn_0020d7c0_generated);
TOX2_PPU_FUNC(fn_0020d7c0) {
    const uint32_t party = tox2Read32(base, (uint32_t)ctx->gpr[3] + kPartyBlock);
    uint32_t seen = 0;
    for (uint32_t i = 0; i < kPartyPositions; ++i) {
        const uint32_t character = tox2Read32(base, party + kPartyCharacters + i * 4u);
        if (character == 0u || character > 31u) break;
        if ((seen & (1u << character)) != 0u) return;
        seen |= 1u << character;
    }
    TOX2_TAIL(fn_0020d7c0_generated);
}
