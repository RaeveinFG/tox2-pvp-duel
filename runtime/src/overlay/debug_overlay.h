#pragma once

#include <string>

#include <optional>

#include <array>

// The in-window debug overlay: Dear ImGui drawn over the presented swapchain image. Its context is used only
// under ImGuiContextScope (imgui_context.h), which also serialises it with other overlays' contexts. The window
// thread feeds it input from the window procedure; the renderer's thread builds the frame and records its draw
// commands. At most one DebugOverlay may exist at a time.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <future>
#include <tuple>
#include <map>

#include "core/game_faces.h"
#include "core/menu_art.h"
#include "core/game_mode.h"
#include "core/guest_fighter.h"
#include "core/state_hash.h"
#include "core/threads.h"
#include "input/pad_buttons.h"
#include "overlay/overlay_model.h"
#include "render/present_overlay.h"
#include "overlay/local_vs_model.h"
#include "overlay/local_vs_screen.h"
#include "overlay/start_screen.h"
#include "overlay/training_page.h"
#include "overlay/ui_font.h"
#include "net/match_maker.h"
#include "net/player_finder.h"
#include "overlay/online_identity.h"
#include "overlay/online_lobby.h"
#include "overlay/online_menu.h"
#include "render/vk_context.h"
#include "render/vk_window.h"

struct ImGuiContext;

namespace tox2 {

inline constexpr std::uint32_t kOverlayToggleScanCode = 0x3B;  // F1; not in the keyboard pad map
inline constexpr std::uint32_t kPvpWindowToggleScanCode =
        0x3C;  // F2: the PvP window (Versus) or the trainer (Vanilla), apart from the F1 one
inline constexpr std::uint32_t kPvpMatchToggleScanCode = 0x3D;  // F3: starts or ends the 1v1 match, opens the HUD
inline constexpr std::uint32_t kPvpHudToggleScanCode = 0x3F;    // F5: the PvP HUD (FPS, who is hostile)
// F6: the Local VS character select (Versus only), until the title menu's Download Shop entry opens it.
inline constexpr std::uint32_t kLocalVsToggleScanCode = 0x40;
// F7: during a training duel, both fighters back at their start positions and refilled (Versus only).
inline constexpr std::uint32_t kTrainingCycleScanCode = 0x41;
// F8: during a training duel, opens the arte select over the fight for player 1 (Versus only).
inline constexpr std::uint32_t kTrainingArtesScanCode = 0x42;

class DebugOverlay final : public PresentOverlay {
public:
    // Touches no Vulkan or ImGui state: the backends start lazily in the first record(), when the
    // presenter's surface format is known.
    DebugOverlay(VkContext& context, OverlaySources sources);
    // Waits for the device to go idle, then shuts the backends down. The window thread must be gone.
    ~DebugOverlay() override;
    DebugOverlay(const DebugOverlay&) = delete;
    DebugOverlay& operator=(const DebugOverlay&) = delete;

    // Window thread, from PresenterOptions::on_message.
    MessageRoute onWindowMessage(const WindowMessage& message);
    // Renderer's thread, before the first record(). `native_window` is the HWND on Windows and the content
    // NSView on macOS (Presenter::nativeWindowHandle). Null means no window input (tests).
    void attachWindow(void* native_window);

    // The F1 window. Any thread.
    bool visible() const { return visible_.load(std::memory_order_relaxed); }
    void setVisible(bool visible);
    // The F2 PvP window. Any thread.
    bool pvpVisible() const { return pvp_visible_.load(std::memory_order_relaxed); }
    void setPvpVisible(bool visible);
    // Either window, a page or the hint at the start is up, so the overlay draws and takes input.
    bool anyVisible() const {
        return visible() || pvpVisible() || startHint().up() || localVsOpen() || versusEntryOpen();
    }
    // The game waits on the Versus menu (the title's Download Shop in Versus).
    static bool versusEntryOpen();
    // The title screen stands and there are fighter files, whose number it shows.
    static bool titleShowsRoster();
    bool localVsOpen() const { return local_vs_open_.load(std::memory_order_relaxed); }
    // The F5 PvP HUD. It only shows text, so it draws without taking input and the battle keeps the controls.
    bool hudVisible() const { return hud_visible_.load(std::memory_order_relaxed); }
    // Initialisation failed; the overlay stays off for the rest of the run.
    bool failed() const { return failed_.load(std::memory_order_relaxed); }
    // The overlay's context; null before the first record() and again after fail() or shutdown(). Renderer's
    // thread; use it under ImGuiContextScope.
    ImGuiContext* imguiContext() const { return imgui_; }

    PresentOverlayRequests onFlip(const PresentFrameInfo& info) override;
    bool wantsDraw() const override {
        // record() also puts the party back after a Local VS battle, when nothing is on screen any more.
        return (anyVisible() || titleShowsRoster() || hudVisible() || versusMenuRequested() ||
                trainingMenuRequested() || party_restore_pending_.load(std::memory_order_relaxed) ||
                covered_.load(std::memory_order_relaxed)) &&
               !failed();
    }
    bool wantsIdlePresent() const override;
    void record(VkCommandBuffer cmd, const Presenter::Target& target) override;

private:
    bool initialize(const Presenter::Target& target);
    void shutdown();
    void fail(const char* what);
    // Creates the context and the backends under the ImGui lock; returns what failed, or null.
    const char* setUpContext();
    // Sends ImGui the focus event for a change of anyVisible().
    void focusChanged(bool any_visible);
    // The Local VS screen, once per frame between NewFrame and Render: F6, both pads, drawing and applying.
    void updateFieldSelect();
    void updateFieldHold();
    void updateLocalVs();
    // The rules page before the character select: either pad changes the rows; Continue writes them to the match
    // settings, Back leaves Local VS. Returns true while the page is up.
    bool updateLocalVsRules();
    // The training setup page in place of the rules; true while it is open.
    bool updateTrainingSetup();
    // Training's starting rules (opponent and HP recovery from training_values_), set without the setup screen.
    void applyTrainingDefaults();
    // Local VS's fixed rules, set without the rules screen.
    void applyLocalVsDefaults();
    // The rounds prompt, once per frame while it is open; true while it is.
    bool updateRoundsPrompt();

    // Training (training_screens.cpp): the settings page over the duel, and the line about the session.
    std::optional<TrainingPage> training_page_;
    TrainingPagePlace training_page_place_;  // where the page opens next time
    void updateTrainingPage();
    // The same for another player's question, which a held Select opens in place of the settings; true while it is up.
    bool updateQuestionInFight(bool asked, bool can_open);
    void doTrainingRequest(const TrainingPageRequest& request);
    // The opponent picked on the page takes over now.
    void closeTrainingPage();
    void drawTrainingHud();
    // Who asks this player for a match, and how to answer.
    void drawQuestionPlate(bool in_menu) const;
    // Two players train together: sends this player's wish for a reset, and takes note of what either has changed.
    void updateTrainingTogether(bool reset);
    void endTrainingTogether();
    // Shows `text` in the line about the session for a moment.
    void noteTraining(std::string text);
    std::string training_notice_;
    void checkTrainingShortcuts();
    void applyTrainingStrategy(bool run_away);
    // Starts reading the arte catalog from the install (once), and takes it when it is ready.
    void pollArteCatalog();
    // Adds a font for the names of artes, weapons and costumes when they need letters the menu fonts do not have.
    void addNamesFont(float pixels);
    // Opens the arte select for the fighters picked on `model`; false when there is no catalog to pick from.
    bool openArteSelect(const LocalVsModel& model);
    // The arte select, once per frame while it is open; true while it is.
    bool updateArteSelect();
    // Saves the loadouts of the open arte select, to start on them the next time.
    void rememberLoadouts();
    // Writes the answered artes into the records of the first `players` fighters (after the picks are applied).
    void writeChosenArtes(std::size_t players = 2);
    // Training: the arte select over the fight, for player 1. The row Artes of the battle menu opens it as well: the
    // game's own page has only its own fighters and its own prices, and shows Ludger's artes for a guest in his place.
    void openArtesInFight();
    // Once per frame while that is open.
    void updateArtesInFight();
    // Opens the fighter select (Local VS, Training or Online, by training_ and online_), as F6 does in the field.
    void openLocalVsSelect();
    // Which player's half the pad on `port` drives: -1 for none. Online both sides use their first pad only, as the
    // fight does.
    int selectPlayer(std::uint32_t port) const;
    // Writes the match rules to the trainer's settings and the rounds to win.
    void applyLocalVsRules(const LocalVsRuleValues& rules);
    // Sends both fighters into the arena, as picked and written into their records.
    void startVersusDuel(std::uint64_t seed = kFightSeed);  // see startFixedFight()
    // The Versus battle is over: its settings end with it.
    void finishVersusDuel();

    // Online (online_screens.cpp): the pages in front of the connection, then the lobby, which shares the fighter and
    // arte select with Local VS. The connection belongs to core/online_fight.h.
    void openOnline();
    void enterOnlineLobby();
    // Once per frame while the select is open for an online match; true while it shows a page of its own.
    bool updateOnline();
    bool updateOnlineMenu();
    void doOnlineRequest(const OnlineRequest& request);
    // This PC's player appears in the others' lists, as soon as it is known what this PC has.
    void appearOnline();
    void updateOnlineList();
    // Goes on with a question and with what follows from it; true once the lobby is open.
    bool updateOnlineMaker();
    // Training alone while the others still see this player and can ask them.
    void trainWhileWaiting();
    void updateOnlineWaiting();
    void endWaiting();
    // Another player's question during that training, over the select or over the fight. `wanted`: it may show now.
    // True while it does.
    bool updateQuestionPage(bool wanted);
    // Leaves the lobby and shows why, or only goes back to the list of players.
    void leaveOnlineLobby(const std::optional<std::string>& why);
    void closeOnline();
    void startOnlineDuel(const OnlineFightSetup& setup);
    std::string onlineLineText() const;
    // A duel that leads back to a page is left through the game's own menu, and the field shows for some seconds after
    // it. A plain page covers both until the next page opens; true while it does.
    bool updateCover();
    std::string coverText() const;
    std::optional<std::chrono::steady_clock::time_point> cover_since_;
    std::atomic<bool> covered_{false};
    // Both players' names, player 1 first.
    std::array<std::string, 2> onlineNames() const;
    // Stand and Guard press player 2's port during a training duel; the script ends with the duel.
    void updateTrainingInput();
    // Presses the confirm button on the title (its cursor is back on Continue) once the Versus menu has closed, so
    // the save loads without the player going through the title menu.
    void updateTitleLoad();
    // Loads the portraits from the game install on a worker thread, then uploads them with `cmd` (outside any
    // rendering) and hands the texture to the panels. Renderer's thread only.
    void updateFaces(VkCommandBuffer cmd);
    void destroyFaces();
    void closeLocalVs();
    // Back to the story, with its own characters and its enemies. Does nothing while --mode names the mode.
    void leaveVersus(std::string_view why);
    // Whether nothing of Versus is on the field although the player is still in it.
    bool versusFieldIsBare() const;
    void openVersusMenuOnField();
    // Select held on the field of a save that came through Versus: back into Versus and its menu.
    void updateVersusReturn();
    // Without a save Versus runs on the title, and its own menu stands behind the pages and on the way into and out of
    // a match, with New Game picked: no press may get there.
    bool titleMenuIsBehind() const;
    void updateTitlePads();
    // Follows the running match (core/match_rounds.h): leaves the battle when it is over.
    void updateMatch();
    // The names of the artes both players use now, next to their life bars.
    void drawArteCalls() const;
    // The choice between showing them and not, kept from one run to the next.
    void readDisplayChoices();
    static void saveDisplayChoices();
    // The match's bar, its banners and the rematch prompt.
    void drawMatch() const;
    void updateFlee();
    void updateTransformBlock();
    // The hint at the start, once per frame while it is up.
    void updateStartHint();
    void drawRoster();
    // The Versus menu, once per frame like updateLocalVs.
    void updateVersusEntry();

    VkContext& context_;
    OverlaySources sources_;
    OverlayState state_;  // renderer's thread only

    std::atomic<bool> visible_{false};
    std::atomic<bool> pvp_visible_{false};
    std::atomic<bool> hud_visible_{false};
    std::atomic<bool> match_toggle_{false};
    PadButtons start_hint_held_ = 0;  // renderer's thread: what the pads held in the last frame
    // Local VS: F6 from the window thread asks to open or close; the renderer's thread owns the rest.
    std::atomic<bool> local_vs_toggle_{false};
    std::atomic<bool> training_reset_{false};  // F7 pressed; the renderer resets the positions
    // When something about the session changed: the on-screen line is lit for a moment.
    std::optional<std::chrono::steady_clock::time_point> training_switched_at_;
    std::atomic<bool> local_vs_open_{false};
    std::optional<LocalVsModel> local_vs_;
    std::optional<LocalVsRules> local_vs_rules_;  // the rules page, shown before the character select
    // Training: this Local VS session is one (picked in the Versus menu), its setup page while open, and the
    // behaviour picked there (kept for the next session).
    bool training_ = false;
    // F6 in the field: the Versus menu (Local VS / Training / Back) shows first; its pick opens the screen at once,
    // since a save is already loaded. field_entry_picked_ lets that open skip the menu.
    bool field_entry_ = false;
    // Versus was picked on the title and its save is loaded, until its menu is left. There is always a page or a match
    // on the field then (RaeveinFG, 2026-12-26: the title is the only way into Versus).
    bool versus_on_field_ = false;
    bool field_entry_picked_ = false;
    std::optional<TrainingSetup> training_setup_;
    TrainingValues training_values_;  // the setup page's values, kept for the next session
    TrainingBehaviour training_behaviour_ = TrainingBehaviour::Stand;  // what the opponent does now
    // The duel running now is a training one: player 2's port is scripted while it lasts.
    bool training_duel_ = false;
    // Training: player 1's character, and the first right stick shortcut (normal or L1) that holds something other
    // than an arte of their own (an ally's arte does nothing in a duel), empty when none; checked twice a second.
    std::uint32_t training_p1_character_ = 0;
    std::uint32_t training_p2_character_ = 0;
    // Run away: the opponent's own distance Strategy while "Be Careful" replaces it.
    std::optional<std::uint32_t> training_strategy_saved_;
    std::optional<std::string> training_shortcut_warning_;
    std::chrono::steady_clock::time_point training_shortcut_checked_{};
    std::array<std::uint32_t, 16> training_shortcut_words_{};
    std::uint32_t local_vs_rounds_to_win_ = 3;  // from the rounds prompt (3: best of 5, the default)
    // The rounds prompt before the fighters: 0 Best of 5, 1 Best of 3; empty once answered.
    std::optional<int> rounds_prompt_;
    // The arte select between the fighters and the match (Local VS only). Each player's artes per arte button
    // direction (neutral, up, side, down) and right stick shortcut (slots 4..7; 0 none), one set per weapon for
    // Ludger (dual swords, hammer, guns).
    struct ArtePick {
        std::uint32_t character = 0;
        bool yuri = false;      // a guest in Ludger's place: arte names and loadouts of their own
        std::size_t guest = 0;  // which one of loadedGuests()
        InputStyle inputs = InputStyle::Command;
        int tab = 0;
        int row = 0;
        bool ready = false;
        int loadout = 0;  // 0..2, L2/R2
        ArteSets slots{};
        std::uint16_t shoulders = 0;  // L1/R1/L2/R2 held last frame, for presses
    };
    // The saved loadouts (localvs-artes.txt): per player, character and loadout, and each player's last loadout.
    std::map<std::tuple<int, std::uint32_t, int>, ArteSets> arte_loadouts_;
    std::map<std::pair<int, std::uint32_t>, int> arte_last_loadout_;
    bool arte_loadouts_read_ = false;
    std::array<std::vector<YuriArte>, kMostGuests> yuri_artes_;
    std::array<bool, kMostGuests> yuri_chases_{};             // the guest has a chase
    std::array<std::uint16_t, kMostGuests> yuri_launches_{};  // the number of their launch, 0 for none
    void readArteLoadouts();
    void saveArteLoadouts() const;
    std::optional<std::array<ArtePick, 2>> arte_select_;
    std::optional<std::array<ArtePick, 2>> artes_chosen_;  // answered; written once the picks are applied
    // Training: the artes of the running duel, and whether the arte select is open over the fight.
    std::optional<std::array<ArtePick, 2>> training_artes_;
    bool artes_in_fight_ = false;
    void rememberLoadout(int player, const ArtePick& pick);
    // Who fights in the running duel, for the names of their artes.
    struct DuelFighter {
        std::uint32_t character = 0;
        bool yuri = false;
        std::size_t guest = 0;
    };
    std::array<DuelFighter, 2> duel_fighters_{};
    bool display_choices_read_ = false;
    std::optional<ArteCatalog> arte_catalog_;
    std::future<std::optional<ArteCatalog>> arte_loading_;
    bool arte_started_ = false;
    // Local VS emptied party positions 3 and 4: put back once its battle has been seen and is over.
    std::atomic<bool> party_restore_pending_{false};
    bool party_battle_seen_ = false;
    std::optional<std::chrono::steady_clock::time_point> party_battle_gone_since_;
    // A Local VS duel was asked for: its battle shows the fighting-game bar instead of the HUD, until it ends.
    bool versus_duel_ = false;
    bool versus_duel_seen_ = false;
    std::optional<std::chrono::steady_clock::time_point> versus_duel_gone_since_;
    // The match is over for good and the battle is being left (renderer's thread).
    bool match_leaving_ = false;
    bool player_1_idle_ = false;  // test runs, see updateMatch
    // A forfeit ended the set: the fighter select opens once the battle is left.
    bool forfeit_return_ = false;
    // The open select, or the one that opens next, is for an online match.
    bool online_ = false;
    bool online_duel_ = false;           // the running duel is an online one
    bool online_waiting_ = false;        // see trainWhileWaiting()
    bool online_question_open_ = false;  // see updateQuestionPage()
    // What opens once the running duel is over and the field is back.
    enum class After : std::uint8_t { Field, Online, Training };
    After after_duel_ = After::Field;
    std::array<PlayerPick, 2> training_picks_{};  // the fighters of the last training alone
    std::optional<OnlineMenu> online_menu_;
    std::optional<OnlineLobby> online_lobby_;
    std::optional<PlayerPick> online_pick_;  // this PC's fighter in the last online match
    std::future<OnlineIdentity> online_identity_loading_;
    OnlineIdentity online_identity_;
    // Both live from the first Online page to leaving Online, also during the fights: the others see that this player
    // is busy. The second one uses the first.
    std::unique_ptr<net::PlayerFinder> online_finder_;
    std::unique_ptr<net::MatchMaker> online_maker_;
    net::Wish online_wish_ = net::Wish::Match;
    // The two train together instead of playing matches: the settings the next session begins with, and this PC's own
    // ones, which come back when a session ends.
    bool online_training_ = false;
    TrainingRules online_training_rules_{};
    TrainingRules own_training_rules_{};
    std::chrono::steady_clock::time_point online_since_;
    std::chrono::steady_clock::time_point online_lobby_since_;
    bool fighters_compared_ = false;  // the player has seen which fighters are not the same, or all are
    OnlineNetworkView online_network_;
    std::chrono::steady_clock::time_point online_network_read_;
    std::vector<std::pair<std::uint64_t, std::string>> online_seen_;  // the players in the log
    // The Versus battle's flee filled its bar; the duel ends on the first frame without a battle.
    bool flee_finished_seen_ = false;
    // No rematch: the battle is left through its own menu (triangle, d-pad left, circle on P1's pad), tried twice.
    std::optional<std::chrono::steady_clock::time_point> flee_started_;
    // Local VS from the Versus menu: the title's Continue is pressed for the players from this time on.
    std::optional<std::chrono::steady_clock::time_point> title_load_started_;
    int flee_tries_ = 0;
    int flee_snaps_ = 3;  // research snapshots taken in this flee
    std::array<SelectInput, 2> local_vs_inputs_{};
    std::string local_vs_status_;
    std::optional<VersusEntryMenu> versus_entry_;
    std::array<SelectInput, 2> versus_entry_inputs_{};
    // Save count when Local VS was picked in the Versus menu: the next load opens the Local VS screen.
    std::optional<std::uint32_t> local_vs_after_load_;  // renderer thread only
    std::uint32_t versus_load_ = 0;                     // saveLoadCount() of the save Versus runs in
    bool versus_from_title_ = false;                    // Versus runs on the title, without a save
    bool title_took_pads_ = false;                      // for updateTitlePads(), renderer thread only
    // Select was held on the field of such a save after the menu's Back.
    std::optional<std::chrono::steady_clock::time_point> versus_return_asked_;
    std::chrono::steady_clock::time_point versus_entry_since_{};  // when the menu came up
    // Segoe UI from the system, rasterised large for the Local VS screen; null when not found (default font then).
    LocalVsFonts local_vs_fonts_;
    // The atlas owns neither the bytes of the font for the game's names nor the list of its letters.
    std::optional<UiFontFile> names_font_;
    ImVector<ImWchar> names_letters_;
    std::vector<char32_t> names_codes_;     // the same letters, for the game's own font (appendMenuArt)
    std::uint32_t lock_check_counter_ = 0;  // renderer thread only
    bool hud_focus_ = false;  // focus last given to ImGui from record(); renderer thread only  // F3 pressed; the
                              // renderer's thread toggles the 1v1
    std::atomic<bool> failed_{false};
    std::atomic<bool> initialized_{false};  // set and cleared under imguiMutex(); true once the backends are up
    std::atomic<void*> native_window_{nullptr};

    // Renderer's thread only (the backends hold pointers into these).
    ImGuiContext* imgui_ = nullptr;
    VkDescriptorPool descriptor_pool_ = VK_NULL_HANDLE;
    // The faces' texture. The staging buffer is released kFramesInFlight + 1 records after the upload.
    struct LoadedPictures {
        FaceAtlas atlas;
        std::optional<MenuArtSet> menu;  // the game's own menu pieces, when they could be read
    };
    std::future<std::optional<LoadedPictures>> faces_loading_;
    bool faces_started_ = false;
    VkImage faces_image_ = VK_NULL_HANDLE;
    VmaAllocation faces_allocation_ = nullptr;
    VkImageView faces_view_ = VK_NULL_HANDLE;
    VkSampler faces_sampler_ = VK_NULL_HANDLE;
    VkDescriptorSet faces_descriptor_ = VK_NULL_HANDLE;
    VkBuffer faces_staging_ = VK_NULL_HANDLE;
    VmaAllocation faces_staging_allocation_ = nullptr;
    std::uint32_t faces_staging_records_ = 0;
    VkFormat color_format_ = VK_FORMAT_UNDEFINED;
    float scale_ = 1.0f;  // window scale at initialisation; the layout-unit to pixel ratio on macOS
    bool platform_backend_ = false;
    bool vulkan_backend_ = false;
    std::chrono::steady_clock::time_point last_frame_time_{};
};

}  // namespace tox2
