#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The camera of a duel (runtime/src/core/duel_camera.h), for the wrappers of the game's camera steps in
// runtime/src/ppu_overrides/duel_camera.c.

// Whether a duel is on. Writes the way from player 1 to player 2 along the ground (x, z) to `way`; it is never 0, 0.
bool tox2DuelCameraWay(const uint8_t* base, float way[2]);

// The direction in which the game's camera object at `camera` stands, seen from what it looks at.
float tox2DuelCameraYaw(const uint8_t* base, uint32_t camera);

// Sets where that camera wants to be. `line` is the angle of the way between the players, `side` the sine and the
// cosine of the camera's direction.
void tox2DuelCameraGoal(uint8_t* base, uint32_t camera, float line, const float side[2]);

// Moves the camera towards what it wants. False when the game's own movement has to do it: there is no duel, or the
// camera shows something else than the fight.
bool tox2DuelCameraMove(uint8_t* base, uint32_t camera);

// During a burst arte of Yuri's the picture has the shots of his own game (runtime/src/core/burst_camera.h). The actor
// whose motion's time they go by, 0 when there is none.
uint32_t tox2BurstCameraActor(const uint8_t* base);
// Once per battle frame, after the camera has moved. `frame`: the time of that actor's motion, in 60ths of a second.
void tox2BurstCamera(uint8_t* base, float frame);
// Turns the model of a player once around itself while the last hit of Yuri's Blaze throws them up, if their own motion
// for it does not (core/thrown_turn.h). The frame works out its picture next; tox2HideThrownTurn() ends the turn.
void tox2ShowThrownTurn(uint8_t* base);

// During a chase or a burst the picture shows a view of its own (runtime/src/core/chase_camera.h). Puts it into the
// camera object at `camera`, for the functions of the game that aim the scene's camera by it, and keeps the object's
// own values in `own`. False when the picture shows the duel's camera.
enum { kTox2CameraKept = 0x5c };  // bytes
bool tox2ShowChaseCamera(uint8_t* base, uint32_t camera, uint8_t* own);
// Puts the object's own values back: the sticks go by them.
void tox2HideChaseCamera(uint8_t* base, uint32_t camera, const uint8_t* own);

// The actor of player 0 or 1 in the duel that is on, else 0.
uint32_t tox2DuelFighter(uint32_t player);

// Whether the picture shows a scene far outside of the arena (runtime/src/core/guest_scene.h), so that its limits don't
// count for the camera.
bool tox2SceneFarAway(void);
// Takes the place (the object at `place`) out of the picture during such a scene, and puts it back after it. Once per
// battle frame.
void tox2ShowPlace(uint8_t* base, uint32_t place);

// How bright the place is, 1 as always. It gets dark for the Finisher of a chase.
float tox2ChasePlaceLight(void);
// The colour that the place has instead of white while Yuri's mystic arte runs, red, green and blue.
// False when it looks as always.
bool tox2DarkField(float color[3]);

#ifdef __cplusplus
}
#endif
