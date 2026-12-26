#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Two players with the same character. The game keeps one record per character (level, HP, gear, artes), and every
// party member who is that character uses it, so two of them would share their HP. Player 2 gets a record of their own
// then. Read by the guest function wrappers in runtime/src/ppu_overrides/second_record.c.

// The party position of player 2.
enum { kTox2SecondPosition = 1 };

// Whether both players have the same character in the duel that is on.
bool tox2SecondRecordOn(void);

// Whether `actor`, the fighter the game is building, is player 2 of such a duel.
bool tox2IsSecondOne(const uint8_t* base, uint32_t actor);

// Writes player 2's level, gear and artes into `record`, which the game has just made for `actor`.
void tox2FillSecondRecord(uint32_t actor, uint32_t record);

// The game looks up what a fighter wears by their character's number, so it finds player 1's outfit and hair for both.
// The first call puts what player 2 wears in that place when `actor` is player 2's fighter, and says whether it did.
// The second one puts player 1's back.
bool tox2LendSecondLook(uint32_t actor);
void tox2TakeSecondLookBack(void);

#ifdef __cplusplus
}
#endif
