// Wrappers for the music of a duel.
//
// fn_0072bd38 starts the music of a battle. It takes the name from a list that fn_0070eb9c has filled by how far the
// story is, and asks fn_00728bcc before that whether somebody in the party wears a costume with a song of its own. That
// question comes once at the start, right before the names are read, so its answer is where a duel gets its song.

#include "tox2/fight_music.h"

#include "tox2/ppu.h"

TOX2_PPU_FUNC(fn_00728bcc_generated);
TOX2_PPU_FUNC(fn_00728bcc) {
    const int song = tox2AnswerFightSong(base, (uint32_t)ctx->gpr[3]);
    if (song == kTox2SongByGame) TOX2_TAIL(fn_00728bcc_generated);
    ctx->gpr[3] = (uint64_t)song;
}

// Writes the name of the song that the story asks for.
TOX2_PPU_FUNC(fn_0072b608_generated);
TOX2_PPU_FUNC(fn_0072b608) {
    fn_0072b608_generated(ctx, base);
    tox2NameFightSong(base);
}

// The game keeps a list of the costume packs' archives it has open, with 16 places. Every installed pack takes one for
// as long as the game runs, and a song out of a pack takes one more. With 16 packs there was none left: the game read
// from address 0 as soon as such a song was to begin.
enum { kOpenPacks = 0x01103bd8u, kOpenPacksRoom = 64u };

// Sets up a list (r3) of r5 places with r4 bytes each. The places are linked, nothing goes by their number.
TOX2_PPU_FUNC(fn_008139d0_generated);
TOX2_PPU_FUNC(fn_008139d0) {
    if ((uint32_t)ctx->gpr[3] == kOpenPacks) ctx->gpr[5] = kOpenPacksRoom;
    TOX2_TAIL(fn_008139d0_generated);
}
