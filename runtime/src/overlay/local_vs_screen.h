#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "imgui.h"
#include "net/windows_firewall.h"
#include "overlay/local_vs_model.h"
#include "overlay/online_lobby.h"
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
    std::uint32_t face = 0;                           // as versusFaceLoaded() counts
    int loadout = 0;                                  // 1 to 3; 0 when it is not known
    std::optional<std::uint32_t> weapon = {};         // the item number of the weapon to show next to the face
    std::optional<YuriSwordPicture> yuri_sword = {};  // or a guest's sword
    std::string player = {};                          // the player's own name, online
    std::vector<std::string> tabs;
    int tab = 0;
    std::array<std::string, 8> slots;  // four arte button directions, then four right stick shortcuts
    std::array<int, 8> tp{};
    std::array<std::string, 8> altered;   // what the arte turns into with R2, and its TP; empty when it stays the same
    std::array<std::string, 8> commands;  // the motion and button of each arte, as commandFromText() reads it, or empty
    // For a fighter whose artes come out with a motion and a button only: the rows are the shortcuts of the right
    // stick, four without L1 and four with it, and the second tab shows every arte with what starts it.
    bool stick_only = false;
    // What L1 does on the arte button and the attack button, when it is no arte to pick. These lines then stand where
    // the first four rows are otherwise, and only the right stick has rows.
    std::vector<std::array<std::string, 2>> taken = {};
    struct Command {
        std::string arte;
        std::string command;
        int tp = 0;
        bool in_air = false;
    };
    std::vector<Command> list;        // shown in place of the rows when it is not empty
    std::array<std::string, 2> note;  // lines under the rows about how this fighter's artes work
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
// Before the fighters are picked: who is not the same on both PCs. `rosters`: the Roster Sync ID of this PC and of the
// other one.
// A small line in the lower right corner, over whatever is there: the Roster Sync ID.
void drawCornerLine(const std::string& text, const LocalVsFonts& fonts);
void drawFighterDifferences(const std::vector<FighterDifference>& differences,
                            const std::array<std::string, 2>& rosters, const std::string& other, std::string_view enter,
                            std::string_view back, const LocalVsFonts& fonts);
// One line on a plain page that hides the game. `appeared` from 0 to 1 while it fades in.
void drawCover(const std::string& text, float appeared, const LocalVsFonts& fonts);

// The words of the Versus menu, the same in both looks: each row with its explanation.
struct VersusEntryText {
    VersusEntryRow row;
    const char* label;
    const char* note;
};
std::array<VersusEntryText, kVersusEntryRowCount> versusEntryTexts(bool in_field);
// The portrait of the fighter `player` picks, by its place among the faces; 0 for a guest who is not in this run.
std::uint32_t selectFace(const LocalVsModel& model, int player);
// Two lines about that pick: the version, the guest, or what it takes to have another guest.
std::array<std::string, 2> selectNote(const LocalVsModel& model, int player);

// The Versus menu that replaces the Download Shop (Local VS, Training, Online, Back), drawn like the Local VS
// screen. Between ImGui::NewFrame and ImGui::Render. in_field: opened with F6 in the field, where Back closes it.
void drawVersusEntryMenu(const VersusEntryMenu& menu, std::string_view enter, std::string_view back,
                         const LocalVsFonts& fonts, bool in_field = false);

}  // namespace tox2
