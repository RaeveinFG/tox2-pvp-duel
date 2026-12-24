#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "imgui.h"
#include "net/windows_firewall.h"
#include "overlay/local_vs_model.h"
#include "overlay/online_menu.h"
#include "overlay/training_page.h"

namespace tox2 {

// Large fonts for the screen; either may be null, then ImGui's default font is used.
struct LocalVsFonts {
    ImFont* regular = nullptr;
    ImFont* bold = nullptr;
    ImFont* title = nullptr;  // page titles (Cinzel); null: bold
    // For texts with letters the others do not have: a Japanese install's names. Null when no name needs it.
    ImFont* names = nullptr;
};

// The Local VS character select, full screen: P1's half on the left, P2's on the right, each driven by its own
// pad. `rounds_to_win` sets the subtitle's "Best of N". `status` is a line under the halves (an error from applying the
// picks), empty for none. `enter` and `back` name the buttons that confirm and go back. Sized for the screen height
// (laid out at 1080p and scaled). Between ImGui::NewFrame and ImGui::Render.
// `rounds_to_win` 0 is training.
// Online, each player picks on their own PC: who this one is, and a line about the connection.
struct OnlineSelectInfo {
    int player = 0;
    std::string line;
    std::array<std::string, 2> names;  // of both players
};
void drawLocalVsScreen(const LocalVsModel& model, std::uint32_t rounds_to_win, const std::string& status,
                       std::string_view enter, std::string_view back, const LocalVsFonts& fonts,
                       const OnlineSelectInfo* online = nullptr);

// The match rules page before the character select, drawn like the Local VS screen; either pad drives it.
// Between ImGui::NewFrame and ImGui::Render.
// One player's half of the arte select: the fighter, Ludger's weapon tabs (empty for everyone else), the arte on each
// arte button direction with its TP cost (0 TP and an empty name: no arte), the selected row (tabs first when shown,
// then the four directions) and whether the player is ready.
struct ArteSelectHalf {
    std::string fighter;
    std::vector<std::string> tabs;
    int tab = 0;
    std::array<std::string, 8> slots;  // four arte button directions, then four right stick shortcuts
    std::array<int, 8> tp{};
    std::array<std::string, 8> altered;  // what the arte turns into with R2; empty when it stays the same
    std::string note;                    // a line under the rows about how this fighter's artes work
    int row = 0;
    bool ready = false;
    bool away = false;  // online: the other player picks on their own PC, so only whether they are ready is known
};
// The arte select between the fighters and the match: each player sets the artes on their arte button.
void drawArteSelect(const std::array<ArteSelectHalf, 2>& halves, std::string_view enter, std::string_view back,
                    const LocalVsFonts& fonts);
// The Training settings page over a running duel.
void drawTrainingPage(const TrainingPage& training, std::string_view enter, std::string_view back,
                      const LocalVsFonts& fonts);
// The Local VS rounds prompt shown before the fighters: Best of 5 (row 0, the default) or Best of 3 (row 1).
void drawRoundsPrompt(int row, std::string_view enter, std::string_view back, const LocalVsFonts& fonts);
void drawLocalVsRules(const LocalVsRules& rules, std::string_view enter, std::string_view back,
                      const LocalVsFonts& fonts);

// The training setup page, drawn like the rules page; either pad drives it. Between ImGui::NewFrame and
// ImGui::Render.
void drawTrainingSetup(const TrainingSetup& setup, std::string_view enter, std::string_view back,
                       const LocalVsFonts& fonts);

// One of the pages in front of an online match; `network` is for the hint under an empty list.
void drawOnlineMenu(const OnlineMenu& menu, const OnlineNetworkView& network, OnlineMenu::TimePoint now,
                    std::string_view enter, std::string_view back, const LocalVsFonts& fonts);
// Between the pages of an online match, while one side has to wait for the other.
void drawOnlineWait(const std::string& text, std::string_view note, std::string_view back, const LocalVsFonts& fonts);
// One line on a plain page that hides the game. `appeared` from 0 to 1 while it fades in.
void drawCover(const std::string& text, float appeared, const LocalVsFonts& fonts);

// The words of the Versus menu, the same in both looks: each row with its explanation, and the steps to a first save
// (RaeveinFG, 2026-12-23) that a player without one is shown.
struct VersusEntryText {
    VersusEntryRow row;
    const char* label;
    const char* note;
};
std::array<VersusEntryText, kVersusEntryRowCount> versusEntryTexts(bool in_field);
inline constexpr std::array<const char*, 2> kVersusSaveWhy = {"Versus needs a save of the story to start from.",
                                                              "You only have to make it once, in about six minutes:"};
inline constexpr std::array<const char*, 6> kVersusSaveSteps = {
        "Pick New Game. On the settings page: Start, then yes.",
        "Run up to Julius, hit him a few times and let him beat you.",
        "Skip the scenes with Start. At a choice press L1 or R1.",
        "Say no to the tutorial and beat the two birds.",
        "Save at the glowing save point right next to you.",
        "Return to the title with Start and open Versus again."};
// Yuri's version line, as he has only the one.
inline constexpr std::array<const char*, 2> kYuriVersionNote = {"Versus rules. His own Vesperia artes,",
                                                                "8 plain and 8 with L1."};

// The Versus menu that replaces the Download Shop (Local VS, Training, Online, Back), drawn like the Local VS
// screen. Between ImGui::NewFrame and ImGui::Render. in_field: opened with F6 in the field, where Back closes it.
void drawVersusEntryMenu(const VersusEntryMenu& menu, std::string_view enter, std::string_view back,
                         const LocalVsFonts& fonts, bool in_field = false);

}  // namespace tox2
