#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The files of an online fight. With every update the game does one step of its file loader (fn_007e60c0): it takes the
// files that are ready and lets the loader's thread read a little more, so that the picture keeps moving. How far that
// gets depends on the disk and on what was loaded before. The same fight took 168 updates to load in one copy of the
// game and 175 in another, so the clocks and animations that already ran meanwhile were at different points when the
// fight began. Files that are first needed in the fight, such as the effect of an arte, came at different frames as
// well, and a cast does not go on without the file of its effect.
//
// Asked after each step: whether another one has to follow at once. In a fight with the fixed clock the answer is yes
// until every file the game has asked for is ready, so each update finds the same files on both sides. The game repeats
// the step in the same way when it cannot go on without a file.
bool tox2LoadMoreFiles(const uint8_t* base);

#ifdef __cplusplus
}
#endif
