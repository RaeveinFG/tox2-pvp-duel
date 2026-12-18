#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "imgui.h"
#include "overlay/local_vs_model.h"

namespace tox2 {

// Large fonts for the screen; either may be null, then ImGui's default font is used.
struct LocalVsFonts {
    ImFont* regular = nullptr;
    ImFont* bold = nullptr;
};

// The Local VS character select, full screen: P1's half on the left, P2's on the right, each driven by its own
// pad. `rounds_to_win` sets the subtitle's "Best of N". `status` is a line under the halves (an error from applying the
// picks), empty for none. `enter` and `back` name the buttons that confirm and go back. Sized for the screen height
// (laid out at 1080p and scaled). Between ImGui::NewFrame and ImGui::Render.
// `rounds_to_win` 0 is training.
void drawLocalVsScreen(const LocalVsModel& model, std::uint32_t rounds_to_win, const std::string& status,
                       std::string_view enter, std::string_view back, const LocalVsFonts& fonts);

// The match rules page before the character select, drawn like the Local VS screen; either pad drives it.
// Between ImGui::NewFrame and ImGui::Render.
void drawLocalVsRules(const LocalVsRules& rules, std::string_view enter, std::string_view back,
                      const LocalVsFonts& fonts);

// The training setup page, drawn like the rules page; either pad drives it. Between ImGui::NewFrame and
// ImGui::Render.
void drawTrainingSetup(const TrainingSetup& setup, std::string_view enter, std::string_view back,
                       const LocalVsFonts& fonts);

// The Versus menu that replaces the Download Shop (Local VS, Online greyed out, Back), drawn like the Local VS
// screen. Between ImGui::NewFrame and ImGui::Render.
void drawVersusEntryMenu(const VersusEntryMenu& menu, std::string_view enter, std::string_view back,
                         const LocalVsFonts& fonts);

}  // namespace tox2
