#pragma once

#include "overlay/overlay_model.h"

namespace tox2 {

// Draws the overlay's single "tox2" window with its four sections (stats, settings, capture, RSX
// unimplemented). Must be called between ImGui::NewFrame and ImGui::Render, on the thread that owns
// `state`. User actions go through the provider callbacks in `sources` (a missing provider disables the
// control) and `state.dump_requested`; the cached values in `state` are refreshed by OverlayState::refresh.
void drawOverlayWindow(OverlayState& state, const OverlaySources& sources);
// The PvP window (F2).
void drawPvpWindow();
// The Vanilla game's F2 window: All Items, All Gear and the party pickers.
void drawTrainerWindow();
// The PvP HUD (F5): FPS, the 1v1 state, both players' HP and the rules switched on, in a window that takes no input.
void drawPvpHud(const OverlayState& state);
// F3: starts the 1v1 match as the PvP window's button does (in battle only), or ends a running one.
void togglePvpMatch();
// True once after a 1v1 started, so the overlay can open the HUD with it.
bool takePvpHudWanted();

}  // namespace tox2
