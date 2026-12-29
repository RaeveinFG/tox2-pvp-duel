#pragma once

#include <stdint.h>

#include "tox2/ppu.h"

#ifdef __cplusplus
extern "C" {
#endif

// What a fighter of a Versus match shows between two rounds and after the last one, instead of standing ready.
enum { kTox2NoPose = 0, kTox2WinnerPose = 1, kTox2TiredPose = 2 };

// What the match wants `actor` to show in this battle frame.
uint32_t tox2RoundPose(uint32_t actor);

// Lets the fighter `actor` show that, or gives them their stance back. The update of the standing action calls it.
void tox2ShowRoundPose(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor);

// Gives the fighter `actor` a motion between the hits of a mystic arte that is for them (tox2SceneMotion()), or of one
// of Yuri's bursts (tox2BurstMotion()). The step of their movement calls it, once per battle frame.
void tox2ShowSceneMotion(Tox2PpuContext* ctx, uint8_t* base, uint32_t actor);

// The frames a fighter takes from a pose into the motion that follows (`frames` is what the game asks for).
double tox2PoseBlend(const uint8_t* base, uint32_t actor, double frames);

#ifdef __cplusplus
}
#endif
