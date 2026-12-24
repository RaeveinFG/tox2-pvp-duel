#pragma once

// The panels over a training fight (core/training_options.h's display options). Only the drawing: call them between
// ImGui::NewFrame and ImGui::Render.

#include <array>

#include "core/frame_meter.h"
#include "core/training_displays.h"

namespace tox2 {

// Two rows of cells at the bottom of the screen, player 1's above player 2's, with the numbers beside them.
void drawFrameMeter(const FrameMeter& meter);

// The damage of both players' attacks, on the right.
void drawAttackData(const std::array<AttackData, 2>& data);

// What a player pressed, the newest on top: player 1 on the left, player 2 on the right.
void drawInputHistory(const InputHistory& history, int player);

}  // namespace tox2
