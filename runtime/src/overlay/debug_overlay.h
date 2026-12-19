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

#include "core/game_faces.h"
#include "core/game_mode.h"
#include "overlay/overlay_model.h"
#include "render/present_overlay.h"
#include "overlay/local_vs_model.h"
#include "overlay/local_vs_screen.h"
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
// F8: during a training duel, opens the battle menu's artes page for player 1 (Versus only).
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
    // Either window or the start screen is up, so the overlay draws and takes input.
    bool anyVisible() const {
        return visible() || pvpVisible() || gameModeOpen() || localVsOpen() || versusEntryOpen();
    }
    // The game waits on the Versus menu (the title's Download Shop in Versus).
    static bool versusEntryOpen();
    bool localVsOpen() const { return local_vs_open_.load(std::memory_order_relaxed); }
    // The F5 PvP HUD. It only shows text, so it draws without taking input and the battle keeps the controls.
    bool hudVisible() const { return hud_visible_.load(std::memory_order_relaxed); }
    // Initialisation failed; the overlay stays off for the rest of the run.
    bool failed() const { return failed_.load(std::memory_order_relaxed); }
    // The overlay's context; null before the first record() and again after fail() or shutdown(). Renderer's
    // thread; use it under ImGuiContextScope.
    ImGuiContext* imguiContext() const { return imgui_; }

    PresentOverlayRequests onFlip(const PresentFrameInfo& info) override;
    bool wantsDraw() const override { return (anyVisible() || hudVisible()) && !failed(); }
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
    void updateLocalVs();
    // The rules page before the character select: either pad changes the rows; Continue writes them to the match
    // settings, Back leaves Local VS. Returns true while the page is up.
    bool updateLocalVsRules();
    // The training setup page in place of the rules; true while it is open.
    bool updateTrainingSetup();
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
    void updateRematch();
    void updateFlee();
    void updateTransformBlock();
    void updateRoundFlow();
    void startRoundIntro();
    void endRoundFlow();
    bool playersStanding() const;
    const char* roundBanner();
    // The Versus menu, once per frame like updateLocalVs.
    void updateVersusEntry();
    // Reads both pads into the select inputs' samples.
    std::array<SelectSample, 2> sampleSelectPads() const;

    VkContext& context_;
    OverlaySources sources_;
    OverlayState state_;  // renderer's thread only

    std::atomic<bool> visible_{false};
    std::atomic<bool> pvp_visible_{false};
    std::atomic<bool> hud_visible_{false};
    std::atomic<bool> match_toggle_{false};
    // Start screen keys from the window thread: -1/+1 move the highlight, and Enter picks.
    std::atomic<int> start_move_{0};
    std::atomic<bool> start_confirm_{false};
    int start_highlight_ = 0;  // renderer's thread
    // Local VS: F6 from the window thread asks to open or close; the renderer's thread owns the rest.
    std::atomic<bool> local_vs_toggle_{false};
    std::atomic<bool> training_reset_{false};  // F7 pressed; the renderer resets the positions
    // F8 or the F2 window asked for the artes page: when the button presses started (renderer's thread).
    std::optional<std::chrono::steady_clock::time_point> training_artes_started_;
    // When the F2 window last switched the behaviour: the on-screen line is lit for a moment.
    std::optional<std::chrono::steady_clock::time_point> training_switched_at_;
    std::atomic<bool> local_vs_open_{false};
    std::optional<LocalVsModel> local_vs_;
    std::optional<LocalVsRules> local_vs_rules_;  // the rules page, shown before the character select
    // Training: this Local VS session is one (picked in the Versus menu), its setup page while open, and the
    // behaviour picked there (kept for the next session).
    bool training_ = false;
    std::optional<TrainingSetup> training_setup_;
    TrainingValues training_values_;  // the setup page's values, kept for the next session
    TrainingBehaviour training_behaviour_ = TrainingBehaviour::Stand;  // what the opponent does now
    // The duel running now is a training one: player 2's port is scripted while it lasts.
    bool training_duel_ = false;
    std::uint32_t local_vs_rounds_to_win_ = 3;  // the rules page's Rounds, set when the match starts
    // Local VS asked for a battle: the 1v1 match starts once the battle has run for a moment (renderer's thread).
    bool auto_match_pending_ = false;
    std::optional<std::chrono::steady_clock::time_point> auto_match_battle_since_;
    // Local VS emptied party positions 3 and 4: put back once its battle has been seen and is over.
    bool party_restore_pending_ = false;
    bool party_battle_seen_ = false;
    // A Local VS duel was asked for: its battle shows the fighting-game bar instead of the HUD, until it ends.
    bool versus_duel_ = false;
    bool versus_duel_seen_ = false;
    std::optional<std::chrono::steady_clock::time_point> versus_duel_gone_since_;
    // Rematch / reset prompt after a decided set: each player picks Yes (0) or No (1) and confirms. Both Yes start
    // the next set from the starts; any No leaves the set decided (renderer's thread).
    bool rematch_open_ = false;
    bool rematch_declined_ = false;
    std::array<int, 2> rematch_choice_{};
    std::array<bool, 2> rematch_locked_{};
    std::array<SelectInput, 2> rematch_inputs_{};
    std::optional<std::chrono::steady_clock::time_point> set_decided_since_;
    // No rematch: the battle is left through its own menu (triangle, d-pad left, circle on P1's pad), tried twice.
    std::optional<std::chrono::steady_clock::time_point> flee_started_;
    // Local VS from the Versus menu: the title's Continue is pressed for the players from this time on.
    std::optional<std::chrono::steady_clock::time_point> title_load_started_;
    int flee_tries_ = 0;
    int flee_snaps_ = 3;  // research snapshots taken in this flee
    // Local VS rounds as in a fighting game: K.O., both back at their starts, ROUND n, FIGHT!; the pads are held
    // from the K.O. until FIGHT! is over (renderer's thread).
    // Ko: the K.O. banner, pads held. StandUp: both back at their starts, the loser standing up. Round: "ROUND n", both
    // fighters taunt. Fight: "FIGHT!", then the pads are released.
    enum class RoundPhase : std::uint8_t { None, Ko, StandUp, Round, Fight };
    RoundPhase round_phase_ = RoundPhase::None;
    bool round_taunt_logged_ = false;
    std::chrono::steady_clock::time_point round_phase_since_{};
    int round_score_seen_ = -1;
    bool round_holds_pad_ = false;
    std::string round_banner_;
    std::array<SelectInput, 2> local_vs_inputs_{};
    std::string local_vs_status_;
    std::optional<VersusEntryMenu> versus_entry_;
    std::array<SelectInput, 2> versus_entry_inputs_{};
    // Save count when Local VS was picked in the Versus menu: the next load opens the Local VS screen.
    std::optional<std::uint32_t> local_vs_after_load_;  // renderer thread only
    // Segoe UI from the system, rasterised large for the Local VS screen; null when not found (default font then).
    LocalVsFonts local_vs_fonts_;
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
    std::future<std::optional<FaceAtlas>> faces_loading_;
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
