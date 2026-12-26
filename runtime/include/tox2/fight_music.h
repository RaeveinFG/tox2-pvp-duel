#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The music of a duel, drawn anew for every match. Read by the guest function wrapper in
// runtime/src/ppu_overrides/fight_music.c.

enum {
    kTox2SongByGame = -1,    // no duel is on: the game chooses
    kTox2SongOfGame = 0,     // a song of the game's own, already written into its list of names
    kTox2SongOfCostume = 1,  // a song that came with a costume, written into the answer
};

// Answers for the game's question whether somebody's costume brings a song. `answer` is where the caller wants the name
// of the costume pack's sound bank and of the song in it.
int tox2AnswerFightSong(uint8_t* base, uint32_t answer);

// The game has just chosen a song by how far the story is and written its name. In a duel the duel's song takes its
// place, unless that one came with a costume.
void tox2NameFightSong(uint8_t* base);

#ifdef __cplusplus
}
#endif
