#include "overlay/debug_overlay.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <span>
#include <sstream>
#include <system_error>
#include <optional>

#include "core/arte_calls.h"
#include "core/chase_link.h"
#include "core/cut_in.h"
#include "core/fight_music.h"
#include "core/fighter_packages.h"
#include "core/game_faces.h"
#include "core/game_mode.h"
#include "core/guest_dump.h"
#include "core/guest_fighter.h"
#include "core/match_rounds.h"
#include "core/online_fight.h"
#include "core/restart.h"
#include "core/state_hash.h"
#include "core/super_meter.h"
#include "core/threads.h"
#include "core/versus_fighters.h"
#include "core/versus_title.h"
#include "core/log.h"
#include "imgui.h"
#include "imgui_impl_vulkan.h"
#include "overlay/arte_names.h"
#include "overlay/game_look.h"
#include "overlay/imgui_context.h"
#include "overlay/overlay_panels.h"
#include "pvp_menu/pvp_menu.h"
#include "overlay/local_vs_screen.h"
#include "overlay/start_screen.h"
#include "overlay/tc_counter.h"
#include "hle/hle.h"
#include "hle/save_dialog_model.h"
#include "hle/select_pads.h"
#include "overlay/overlay_platform.h"
#include "render/vk_renderer.h"
#include "tox2/field_hold.h"
#include "tox2/versus_combo.h"

namespace tox2 {

namespace {

constexpr float kBaseFontSize = 13.0f;
// The Local VS screen draws text from 23 to 58 px at 1080p; one large raster keeps it sharp when scaled down.
constexpr float kLocalVsFontPixels = 64.0f;
// Names of the game are rows of 29 px at most, and a Japanese install has some 500 different letters in them.
constexpr float kNamesFontPixels = 48.0f;

#include "overlay/versus_fonts.inc"

// One of the embedded menu fonts (Raven's pick, SIL Open Font License), at `pixels`. The atlas does not own the bytes.
ImFont* addEmbeddedFont(std::span<const unsigned char> bytes, float pixels) {
    ImFontConfig config;
    config.OversampleH = 1;
    config.OversampleV = 1;
    config.FontDataOwnedByAtlas = false;
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): ImGui takes a mutable pointer and does not write it
    void* data = const_cast<unsigned char*>(bytes.data());
    return ImGui::GetIO().Fonts->AddFontFromMemoryTTF(data, static_cast<int>(bytes.size()), pixels, &config);
}

constexpr float kMinDeltaTime = 1e-4f;
constexpr float kMaxDeltaTime = 0.1f;
constexpr float kFirstDeltaTime = 1.0f / 60.0f;
// The font atlas and the portraits need a descriptor each; the rest is room for later textures.
constexpr std::uint32_t kDescriptorCount = 8;

// The backend reports failures through a plain function pointer without user data. One overlay exists
// at a time, so a global is enough.
std::atomic<VkResult> g_first_vk_error{VK_SUCCESS};

void recordVkResult(VkResult result) {
    if (result >= VK_SUCCESS) return;
    VkResult expected = VK_SUCCESS;
    g_first_vk_error.compare_exchange_strong(expected, result);
}

// The save Local VS loads by itself (its directory name, "BLJS10188_SAVE1_003"), kept next to the executable.
constexpr const char* kLocalVsSaveFile = "localvs-save.txt";

// The share of the damage that counts in the story: all of it.
constexpr std::uint32_t kStoryDamagePercent = 100;

std::string readLocalVsSave() {
    std::ifstream file(kLocalVsSaveFile);
    std::string name;
    std::getline(file, name);
    while (!name.empty() && (name.back() == '\r' || name.back() == ' ')) name.pop_back();
    return name;
}

void writeLocalVsSave(const std::string& name) {
    if (name.empty() || name == readLocalVsSave()) return;
    std::ofstream file(kLocalVsSaveFile, std::ios::trunc);
    file << name << '\n';
    logInfo("VERSUS: Local VS will load '{}' from now on ({})", name, kLocalVsSaveFile);
}

// Shorter waits are part of every online fight; a notice for them would only flicker.
bool waitIsWorthANotice() { return waitingForOpponent() >= std::chrono::milliseconds(700); }

}  // namespace

DebugOverlay::DebugOverlay(VkContext& context, OverlaySources sources)
    : context_(context), sources_(std::move(sources)) {
    setMatchStarter(&startPvpMatch);
}

DebugOverlay::~DebugOverlay() {
    if (imgui_ != nullptr || descriptor_pool_ != VK_NULL_HANDLE) vkDeviceWaitIdle(context_.device());
    shutdown();
}

void DebugOverlay::attachWindow(void* native_window) { native_window_.store(native_window, std::memory_order_release); }

void DebugOverlay::setVisible(bool visible) {
    const bool before = anyVisible();
    if (visible_.exchange(visible) == visible) return;
    if (anyVisible() != before) focusChanged(anyVisible());
}

void DebugOverlay::setPvpVisible(bool visible) {
    const bool before = anyVisible();
    if (pvp_visible_.exchange(visible) == visible) return;
    if (anyVisible() != before) focusChanged(anyVisible());
}

void DebugOverlay::focusChanged(bool any_visible) {
    if (!initialized_.load(std::memory_order_acquire)) return;
    // ImGui keeps the focus state of the last focus event. Hiding drops held keys and mouse buttons;
    // showing has to restore the focus, or ImGui would clear its input every frame.
    // initialized_ is re-checked under the lock: shutdown() may have destroyed the context since the test above.
    std::lock_guard lock(imguiMutex());
    if (!initialized_.load(std::memory_order_relaxed)) return;
    ImGuiContextScope scope(imgui_);
    ImGui::GetIO().AddFocusEvent(any_visible);
}

namespace {

// Every key but those that belong to a shortcut or to the system: Ctrl, Shift, Alt, Caps Lock, the F keys, the volume.
bool closesStartHint(std::uint32_t scan_code) {
    constexpr std::uint32_t kLast = 0x39;  // Space; Esc is the first
    constexpr std::array<std::uint32_t, 4> kHeld = {0x1D, 0x2A, 0x36, 0x38};
    constexpr std::uint32_t kPadEnter = 0xE01C, kHome = 0xE047, kDelete = 0xE053;  // the arrows are between the two
    return (scan_code <= kLast && std::ranges::find(kHeld, scan_code) == kHeld.end()) || scan_code == kPadEnter ||
           (scan_code >= kHome && scan_code <= kDelete);
}

}  // namespace

MessageRoute DebugOverlay::onWindowMessage(const WindowMessage& message) {
    MessageRoute route;
    const std::optional<KeyMessage> key = overlay_platform::keyOf(message);
    if (key && key->scan_code == kOverlayToggleScanCode) {
        if (key->down && !key->repeat) setVisible(!visible());
        route.withhold_key = true;
        return route;
    }
    if (key && key->scan_code == kPvpWindowToggleScanCode) {
        if (key->down && !key->repeat) {
            // In a Training duel F2 opens the Training page, as holding Select does (RaeveinFG, 2026-12-20). The
            // window's rules would hold on this PC only, so an online match has neither.
            if (versusMode() && pvpLocalVsDuel() && pvpTraining()) {
                requestTrainingMenu();
            } else if (!onlineDuelRuns()) {
                setPvpVisible(!pvpVisible());
            }
        }
        route.withhold_key = true;
        return route;
    }
    // The hint at the start keeps every key it closes at from the game.
    if (key && key->down && startHint().takesPresses() && closesStartHint(key->scan_code)) {
        if (!key->repeat) startHint().press();
        route.withhold_key = true;
        return route;
    }
    // F3 and F5 belong to the PvP mod; in Vanilla they reach the game like any other key.
    if (key && key->scan_code == kPvpMatchToggleScanCode && versusMode()) {
        if (key->down && !key->repeat && !onlineDuelRuns()) {
            match_toggle_.store(true, std::memory_order_relaxed);
            hud_visible_.store(true, std::memory_order_relaxed);
        }
        route.withhold_key = true;
        return route;
    }
    if (key && key->scan_code == kTrainingCycleScanCode && versusMode()) {
        if (key->down && !key->repeat) training_reset_.store(true, std::memory_order_relaxed);
        route.withhold_key = true;
        return route;
    }
    if (key && key->scan_code == kTrainingArtesScanCode && versusMode()) {
        if (key->down && !key->repeat) requestPvpTrainingArtesMenu();
        route.withhold_key = true;
        return route;
    }
    if (key && key->scan_code == kLocalVsToggleScanCode && versusMode()) {
        // Opening has to mark the screen open here: the renderer draws (and so reads the toggle) only while
        // something is visible.
        if (key->down && !key->repeat) {
            local_vs_open_.store(true, std::memory_order_relaxed);
            local_vs_toggle_.store(true, std::memory_order_relaxed);
        }
        route.withhold_key = true;
        return route;
    }
    if (key && key->scan_code == kPvpHudToggleScanCode && versusMode()) {
        if (key->down && !key->repeat) hud_visible_.store(!hudVisible(), std::memory_order_relaxed);
        route.withhold_key = true;
        return route;
    }

    if (!(anyVisible() || hudVisible()) || !initialized_.load(std::memory_order_acquire) ||
        native_window_.load(std::memory_order_acquire) == nullptr) {
        return route;
    }

    // The platform backend may need the thread that owns the window (the Win32 one calls SetCapture,
    // TrackMouseEvent and GetKeyState), so the input is fed from here and not queued to the renderer's thread.
    std::lock_guard lock(imguiMutex());
    if (!initialized_.load(std::memory_order_relaxed)) return route;
    ImGuiContextScope scope(imgui_);
    overlay_platform::forwardMessage(message, route);
    // Key-ups always reach the pad, so a key that went down before the overlay took the focus is released.
    // With only the HUD up the keyboard stays with the game: the HUD has buttons, no text fields.
    if (overlay_platform::isKeyDown(message)) route.withhold_key = anyVisible() && ImGui::GetIO().WantCaptureKeyboard;
    return route;
}

PresentOverlayRequests DebugOverlay::onFlip(const PresentFrameInfo& info) {
    // About four times a second at 60 fps: a shortcut assigned in the menu is gone before a battle can use it.
    if (++lock_check_counter_ % 15u == 0u) enforceLocalVsLocks();
    // Here and not in record(): the overlay draws nothing at the title, so record() does not run there.
    updateTitleLoad();
    // Local VS picked in the Versus menu: open the screen once a save has loaded.
    if (local_vs_after_load_ && saveLoadCount() != *local_vs_after_load_) {
        local_vs_after_load_.reset();
        versus_on_field_ = true;
        versus_from_title_ = false;
        versus_load_ = saveLoadCount();
        writeLocalVsSave(lastListLoadPick());
        if (!localVsOpen() && versusMode()) {
            field_entry_picked_ = true;  // picked in the title's Versus menu: no field menu
            local_vs_open_.store(true, std::memory_order_relaxed);
            local_vs_toggle_.store(true, std::memory_order_relaxed);
        }
    } else if (local_vs_after_load_ && !gameModeFixed() && takeLoadListLeft()) {
        local_vs_after_load_.reset();
        leaveVersus("no save picked");
    } else if (versus_on_field_ && saveLoadCount() != versus_load_) {
        leaveVersus("another save loaded");
    }
    updateVersusReturn();
    updateTitlePads();
    if (versusFieldIsBare()) openVersusMenuOnField();
    if (info.stats != nullptr) state_.frames.onFlip(*info.stats, FrameStatsHistory::Clock::now());
    state_.dumps = info.dumps;
    state_.last_dump = info.last_requested_dump;
    state_.resolution_scale = info.resolution_scale;
    state_.aa_mode = info.aa_mode;
    state_.msaa_available = info.msaa_available;
    state_.dlaa_available = info.dlaa_available;
    state_.anisotropy = info.anisotropy;
    state_.max_anisotropy = info.max_anisotropy;
    state_.window = info.window;
    state_.setFrameGen(info.frame_gen_supported, info.frame_gen_target, info.frame_gen);
    state_.object_motion_supported = info.object_motion_supported;
    state_.object_motion = info.object_motion;
    return takePresentRequests(state_);
}

void DebugOverlay::fail(const char* what) {
    failed_.store(true, std::memory_order_relaxed);
    logWarn("tox2: overlay: {} failed, overlay disabled", what);
    tox2HoldField(false);  // record() no longer runs, so nothing else would let the field go on
    if (startHint().up()) {
        startHint().drop();
        setPadHeldByOverlay(false);
    }
    shutdown();
}

void DebugOverlay::shutdown() {
    bool platform_backend = false;
    {
        std::lock_guard lock(imguiMutex());
        initialized_.store(false, std::memory_order_release);
        platform_backend = platform_backend_;
        platform_backend_ = false;
    }
    // Not under imguiMutex(): the macOS backend stops on the main thread, which may be inside onWindowMessage
    // waiting for the lock. It cannot touch the context from there any more, as initialized_ is clear.
    if (platform_backend) overlay_platform::shutdownBackend(imgui_);

    std::lock_guard lock(imguiMutex());
    if (imgui_ != nullptr) {
        {
            // The backends' shutdown acts on the current context.
            ImGuiContextScope scope(imgui_);
            if (vulkan_backend_) {
                destroyFaces();
                ImGui_ImplVulkan_Shutdown();
            }
        }
        vulkan_backend_ = false;
        // Outside the scope: DestroyContext clears the current context itself when it is the destroyed one, and
        // a scope would restore that freed pointer afterwards.
        ImGui::DestroyContext(imgui_);
        imgui_ = nullptr;
    }
    if (descriptor_pool_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(context_.device(), descriptor_pool_, nullptr);
        descriptor_pool_ = VK_NULL_HANDLE;
    }
}

bool DebugOverlay::initialize(const Presenter::Target& target) {
    color_format_ = target.format;
    g_first_vk_error.store(VK_SUCCESS);
    if (const char* failed_step = setUpContext()) {
        // Outside the scope of setUpContext, so shutdown() does not restore a context it has just destroyed.
        fail(failed_step);
        return false;
    }
    return true;
}

const char* DebugOverlay::setUpContext() {
    void* native_window = native_window_.load(std::memory_order_acquire);
    // Before the lock: on macOS this waits for the main thread, which may be about to take the lock itself.
    const float scale = overlay_platform::windowScale(native_window);

    // Nothing here is shared with the window thread yet: it forwards messages only once initialized_ is set.
    // CreateContext makes the new context current, which would switch another overlay's context under it, so
    // the previous one is put back before the scope takes over.
    std::lock_guard lock(imguiMutex());
    IMGUI_CHECKVERSION();
    ImGuiContext* previous = ImGui::GetCurrentContext();
    imgui_ = ImGui::CreateContext();
    ImGui::SetCurrentContext(previous);
    ImGuiContextScope scope(imgui_);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    // The window class keeps the arrow cursor; the backend must not change it.
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    ImGui::StyleColorsDark();

    scale_ = scale;
    ImFontConfig font_config;
    font_config.SizePixels = std::round(kBaseFontSize * scale);
    io.Fonts->AddFontDefault(&font_config);
    // The default font stays the overlay's own (added first); the Local VS screen draws with these large ones.
    // Raven's menu fonts: Inter for text, Cinzel Bold for page titles.
    local_vs_fonts_.regular = addEmbeddedFont(kFontInterRegular, std::round(kLocalVsFontPixels * scale));
    local_vs_fonts_.bold = addEmbeddedFont(kFontInterSemiBold, std::round(kLocalVsFontPixels * scale));
    local_vs_fonts_.title = addEmbeddedFont(kFontCinzelBold, std::round(kLocalVsFontPixels * scale));
    addNamesFont(std::round(kNamesFontPixels * scale));
    setVersusTitleFont(local_vs_fonts_.title);
    pvp::g_background_hook = &drawDuelWindowFrame;
    if (overlay_platform::usesPointCoordinates()) {
        // Layout stays in points; the atlas is rasterised at the framebuffer's pixel density.
        io.FontGlobalScale = 1.0f / scale;
    } else {
        ImGui::GetStyle().ScaleAllSizes(scale);
    }

    if (native_window != nullptr) {
        if (!overlay_platform::initBackend(native_window)) return "window backend";
        platform_backend_ = true;
    }

    VkDescriptorPoolSize pool_size{};
    pool_size.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    pool_size.descriptorCount = kDescriptorCount;
    VkDescriptorPoolCreateInfo pool_info{};
    pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool_info.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    pool_info.maxSets = kDescriptorCount;
    pool_info.poolSizeCount = 1;
    pool_info.pPoolSizes = &pool_size;
    if (vkCreateDescriptorPool(context_.device(), &pool_info, nullptr, &descriptor_pool_) != VK_SUCCESS) {
        descriptor_pool_ = VK_NULL_HANDLE;
        return "descriptor pool";
    }

    ImGui_ImplVulkan_InitInfo init{};
    init.ApiVersion = VK_API_VERSION_1_3;
    init.Instance = context_.instance();
    init.PhysicalDevice = context_.physicalDevice();
    init.Device = context_.device();
    init.QueueFamily = context_.graphicsQueueFamily();
    init.Queue = context_.graphicsQueue();
    init.DescriptorPool = descriptor_pool_;
    init.MinImageCount = 2;
    // The backend reuses a vertex buffer every ImageCount draws. The renderer has waited a slot's fence
    // after kFramesInFlight frames, so one more is margin.
    init.ImageCount = static_cast<std::uint32_t>(RsxRenderer::kFramesInFlight + 1);
    init.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    init.UseDynamicRendering = true;
    init.PipelineRenderingCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    init.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
    init.PipelineRenderingCreateInfo.pColorAttachmentFormats = &color_format_;
    init.CheckVkResultFn = &recordVkResult;
    if (!ImGui_ImplVulkan_Init(&init)) return "Vulkan backend";
    vulkan_backend_ = true;

    // One queue submit and a wait: the one-time hitch when the overlay first shows.
    if (!ImGui_ImplVulkan_CreateFontsTexture() || g_first_vk_error.load() != VK_SUCCESS) return "font upload";

    initialized_.store(true, std::memory_order_release);
    logInfo("tox2: overlay: ready (imgui {}, scale {})", IMGUI_VERSION, scale);
    return nullptr;
}

void DebugOverlay::updateTransformBlock() {
    // Ludger's transformation (L3 + R3) takes the other party members out of the fight, the opponent included, so a
    // Local VS duel blocks it on the pad of whoever plays Ludger. Port n is player n + 1.
    constexpr std::uint32_t kLudger = 9;
    std::uint32_t ports = 0;
    if (versus_duel_ && pvpInBattle()) {
        const std::vector<PvpActorInfo> actors = pvpSnapshot();
        for (std::uint32_t player = 0; player < 2; ++player) {
            const std::uint32_t slot = player == 0 ? pvpPlayer1Slot() : pvpPlayer2Slot();
            const auto found = std::find_if(actors.begin(), actors.end(), [slot](const PvpActorInfo& info) {
                return !info.enemy && info.slot == slot;
            });
            if (found != actors.end() && found->character == kLudger) ports |= 1u << player;
        }
    }
    setPadTransformBlock(ports);
}

void DebugOverlay::updateMatch() {
    const MatchView match = matchView();
    const bool leaving = match.phase == MatchPhase::Leaving;
    if (leaving && !match_leaving_) {
        // Nobody wants a rematch, or a player gave up: the battle is left through its own menu. After a forfeit the
        // fighter select opens again.
        flee_started_ = std::chrono::steady_clock::now();
        flee_tries_ = 1;
        flee_snaps_ = 0;
        forfeit_return_ = match.forfeited && !online_duel_;
        logInfo("LOCALVS: {}, leaving the battle", match.forfeited ? "forfeit" : "no rematch");
    }
    match_leaving_ = leaving;
    // Test runs in which one pad plays player 2 alone: player 1 stands still while they fight.
    const bool player_1_idle = onePadMode() == 2 && match.phase == MatchPhase::Open && !flee_started_;
    if (player_1_idle) {
        setPadScriptHeld(0, 0, 0);
    } else if (player_1_idle_) {
        setPadScriptOn(0, 0, 0);
    }
    player_1_idle_ = player_1_idle;
}

void DebugOverlay::drawMatch() const {
    const MatchView match = matchView();
    const bool named = online_duel_ && online_lobby_;
    if (const std::optional<ChaseView> links = chaseViewOf(state_.frames.flip())) drawChaseLinksOver(*links);
    drawVersusTopBar(match.phase == MatchPhase::Leaving, named ? onlineNames() : std::array<std::string, 2>{});
    if (const std::optional<ConnectionView> connection = connectionView()) drawConnectionPlate(*connection);
    if (match.phase == MatchPhase::Ko) {
        drawRoundBanner("K.O.");
    } else if (match.phase == MatchPhase::Round) {
        drawRoundBanner(std::format("ROUND {}", match.round).c_str());
    } else if (match.phase == MatchPhase::Fight) {
        drawRoundBanner("FIGHT!");
    }
    if (match.intro_line) {
        drawSpeechLine(kYuriFace, "Yuri", "Careful. The invisible chicken always strikes first.");
    }
    if (match.ko_line) drawKnockOutLine(static_cast<int>(*match.ko_line));
    if (match.phase == MatchPhase::Prompt) drawRematchPrompt(match.choice, match.locked, local_vs_fonts_);
    if (waitIsWorthANotice()) drawNotice("Waiting for the other player...");
}

// The game draws nothing while an online fight waits for the other PC, so the notice needs pictures of its own.
bool DebugOverlay::wantsIdlePresent() const { return waitIsWorthANotice(); }

void DebugOverlay::updateTitleLoad() {
    if (!title_load_started_) return;
    using std::chrono::milliseconds;
    const auto at = std::chrono::steady_clock::now() - *title_load_started_;
    // Back from the Versus menu the title's cursor is on Continue again (seen 2026-12-18), so only the confirm button
    // is pressed, held 150 ms, once the title takes input again. Player 1's pad is ignored until then: a press of
    // their own during the wait moved the cursor to New Game.
    constexpr std::uint16_t kConfirm = 0x20;  // digital2: Circle, which the game itself takes
    if (at >= milliseconds(2500) && at < milliseconds(2650)) {
        setPadScriptHeld(0, 0, kConfirm);
    } else {
        setPadScriptHeld(0, 0, 0);
    }
    if (at >= milliseconds(2800)) {
        setPadScriptOn(0, 0, 0);
        title_load_started_.reset();
        logInfo("VERSUS: title Continue pressed for Local VS");
    }
}

// Gives both players' pads back after a flee.
static void releaseFleePads() {
    setPadScriptOn(0, 0, 0);
    setPadScriptOn(1, 0, 0);
}

void DebugOverlay::updateFlee() {
    if (!flee_started_) return;
    if (!versus_duel_) {
        releaseFleePads();
        flee_started_.reset();
        return;
    }
    using std::chrono::milliseconds;
    const auto at = std::chrono::steady_clock::now() - *flee_started_;
    // Each press is held for 150 ms, with time for the menu to open and move between them.
    constexpr std::uint16_t kLeft = 0x80;      // digital1
    constexpr std::uint16_t kTriangle = 0x10;  // digital2
    constexpr std::uint16_t kCircle = 0x20;    // digital2
    std::uint16_t digital1 = 0;
    std::uint16_t digital2 = 0;
    if (at < milliseconds(150)) {
        digital2 = kTriangle;
    } else if (at >= milliseconds(600) && at < milliseconds(750)) {
        digital1 = kLeft;
    } else if (at >= milliseconds(1100) && at < milliseconds(1250)) {
        digital2 = kCircle;
    }
    // The players' own presses would close the menu again or break off the escape, and the match would not end: both
    // pads are ignored until the battle is gone.
    setPadScriptHeld(0, digital1, digital2);
    setPadScriptHeld(1, 0, 0);
    // Research (TOX2_FLEE_SNAPS=1): three snapshots while the escape bar fills, to find its counter.
    if (std::getenv("TOX2_FLEE_SNAPS") != nullptr) {  // NOLINT(concurrency-mt-unsafe): only read, never set
        for (int i = 0; i < 3; ++i) {
            const auto when = milliseconds(2000 + 700 * i);
            if (flee_snaps_ == i && at >= when) {
                requestGuestSnapshot();
                flee_snaps_++;
                logInfo("LOCALVS: flee snapshot {}", i + 1);
            }
        }
    }
    // The flee bar fills by itself; still in battle after 12 s, the menu is tried once more. After the last try
    // the 10 s check above decides when the battle is over.
    constexpr auto kRetry = std::chrono::seconds(12);
    if (at >= kRetry) {
        // Fighters still there: the battle goes on, so the menu is tried again. Gone: the flee worked (or a menu
        // is open), and no more buttons are pressed, which in the field would work the field menu.
        if (flee_tries_ < 2 && pvpInBattle()) {
            flee_tries_++;
            flee_started_ = std::chrono::steady_clock::now();
            logInfo("LOCALVS: still in the battle, fleeing again");
        } else {
            flee_started_.reset();
            releaseFleePads();
            logInfo("LOCALVS: flee done ({} tries)", flee_tries_);
        }
    }
}

void DebugOverlay::closeLocalVs() {
    local_vs_.reset();
    local_vs_rules_.reset();
    rounds_prompt_.reset();
    arte_select_.reset();
    artes_chosen_.reset();
    training_setup_.reset();
    local_vs_open_.store(false, std::memory_order_relaxed);
    setPadHeldByOverlay(titleMenuIsBehind());
}

bool DebugOverlay::titleMenuIsBehind() const {
    return versus_on_field_ && versus_from_title_ && !(versus_duel_ && versus_duel_seen_);
}

void DebugOverlay::updateTitlePads() {
    const bool behind = titleMenuIsBehind();
    if (behind) {
        setPadHeldByOverlay(true);
    } else if (title_took_pads_) {
        setPadHeldByOverlay(false);
    }
    title_took_pads_ = behind;
}

void DebugOverlay::leaveVersus(std::string_view why) {
    if (gameModeFixed()) return;
    versus_on_field_ = false;
    field_entry_picked_ = false;
    training_ = false;
    online_ = false;
    hud_visible_.store(false, std::memory_order_relaxed);
    putStoryBack();
    setPvpLevelDamagePercent(kStoryDamagePercent);
    setGameMode(GameMode::Vanilla);
    tox2HoldField(false);  // record() may not run again for a while
    logInfo("VERSUS: left ({}), the story goes on", why);
}

bool DebugOverlay::versusFieldIsBare() const {
    return versus_on_field_ && versusMode() && !gameModeFixed() && !localVsOpen() && !field_entry_ && !versus_duel_ &&
           after_duel_ == After::Field && !forfeit_return_ && !party_restore_pending_ && !online_waiting_ &&
           !pvpInBattle();
}

void DebugOverlay::updateVersusReturn() {
    // After Versus on the title there is no save it belongs to: a new game started from there is the story alone.
    const bool versus_run =
            !gameModeFixed() && !versus_from_title_ && versus_load_ != 0u && saveLoadCount() == versus_load_;
    setVersusRun(versus_run);
    if (!versus_run || versus_on_field_) {
        versus_return_asked_.reset();
        if (!gameModeFixed()) takeVersusMenuRequest();  // there is a page or a match already
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (takeVersusMenuRequest()) {
        versus_return_asked_ = now;
        awaitField();
    }
    if (!versus_return_asked_) return;
    // Not in the middle of an event, a menu or a battle of the story.
    constexpr auto kWaits = std::chrono::seconds(1);
    if (fieldIsThere() && !pvpInBattle()) {
        versus_return_asked_.reset();
        versus_on_field_ = true;
        setGameMode(GameMode::Versus);
        logInfo("VERSUS: Select held on the field, back in Versus");
    } else if (now - *versus_return_asked_ >= kWaits) {
        versus_return_asked_.reset();
        logInfo("VERSUS: Select held, but the party can't leave what it does now");
    }
}

void DebugOverlay::openVersusMenuOnField() {
    field_entry_ = true;
    field_entry_picked_ = false;
    local_vs_open_.store(true, std::memory_order_relaxed);
}

void DebugOverlay::updateStartHint() {
    StartHint& hint = startHint();
    if (!hint.up()) return;
    // Either controller closes it. The pad provider is set before the guest runs and this draws only once the game
    // flips, so the provider is not replaced under this poll; its poll reads a snapshot and does not block.
    PadButtons held = 0;
    for (std::uint32_t port = 0; port < 2; ++port) {
        const PadPortState pad = pollHostPad(port);
        if (!pad.connected) continue;
        held |= static_cast<PadButtons>(pad.button[kPadButtonDigital1] | (pad.button[kPadButtonDigital2] << 8));
    }
    if ((held & ~start_hint_held_) != 0 || ImGui::IsMouseClicked(ImGuiMouseButton_Left)) hint.press();
    start_hint_held_ = held;
    const bool pictures_done = faces_started_ && !faces_loading_.valid();
    const std::optional<StartHint::Look> look = hint.frame(ImGui::GetTime(), pictures_done);
    setPadHeldByOverlay(hint.takesPresses());
    if (look) drawStartHint(*look, local_vs_fonts_);
}

bool DebugOverlay::versusEntryOpen() { return versusEntryRequested(); }

bool DebugOverlay::titleShowsRoster() {
    if (fighterPackages().roster.empty() || !titleOnScreen()) return false;
    // The title is there already while the opening and the digest movie play over it. The game's movie player has a
    // thread of its own for as long as it has a movie.
    return !guestThreadLives("Bink IO");
}

// The Roster Sync ID: on the title screen for as long as it stands with nothing over it, and on every page of Online,
// from the lobby on with the other player's next to it.
void DebugOverlay::drawRoster() {
    const std::string& own = fighterPackages().roster;
    if (online_ && localVsOpen() && !versus_duel_) {
        const bool both = online_lobby_ && online_lobby_->compared();
        if (both && (!own.empty() || !online_lobby_->otherRoster().empty()))
            drawCornerLine(rosterText(own, online_lobby_->otherRoster()), local_vs_fonts_);
        else if (!own.empty())
            drawCornerLine(rosterText(own), local_vs_fonts_);
    } else if (!anyVisible() && titleShowsRoster()) {
        drawCornerLine(rosterText(own), local_vs_fonts_);
    }
}

void DebugOverlay::updateVersusEntry() {
    const bool field = field_entry_ && !versusEntryRequested();
    if (!versusEntryRequested() && !field) {
        if (versus_entry_) {
            versus_entry_.reset();
            setPadHeldByOverlay(false);
        }
        return;
    }
    if (!versus_entry_) {
        versus_entry_.emplace();
        versus_entry_inputs_ = {};  // the button that picked Download Shop acts only after a new press
        versus_entry_since_ = std::chrono::steady_clock::now();
        setPadHeldByOverlay(true);
    }
    // Either pad drives the menu.
    const std::array<SelectSample, 2> samples = sampleSelectPads();
    std::optional<VersusEntryChoice> choice;
    for (std::uint32_t port = 0; port < 2 && !choice; ++port) {
        for (const SelectAction action : versus_entry_inputs_[port].update(samples[port], SelectInput::Clock::now())) {
            // It comes up by itself after a match, when a button may still be pressed from there. Such a press must not
            // close it before anybody has seen it.
            constexpr auto kNoticed = std::chrono::milliseconds(700);
            constexpr auto kNoticedForBack = std::chrono::milliseconds(1500);
            const auto shown = std::chrono::steady_clock::now() - versus_entry_since_;
            if (field && shown < (action == SelectAction::Back ? kNoticedForBack : kNoticed)) continue;
            choice = versus_entry_->apply(action);
            if (choice) break;
        }
    }
    if (choice && field) {
        // From the field: open the picked screen now (the save is loaded), or close on Back.
        field_entry_ = false;
        versus_entry_.reset();
        setPadHeldByOverlay(titleMenuIsBehind());
        if (*choice == VersusEntryChoice::Back) {
            local_vs_open_.store(false, std::memory_order_relaxed);
            logInfo("VERSUS: field menu -> back");
            leaveVersus("Back in its menu");
            return;
        }
        training_ = *choice == VersusEntryChoice::Training;
        online_ = *choice == VersusEntryChoice::Online;
        field_entry_picked_ = true;
        local_vs_toggle_.store(true, std::memory_order_relaxed);
        logInfo("VERSUS: field menu -> {}", training_ ? "Training" : online_ ? "Online" : "Local VS");
        return;
    }
    if (choice) {
        const bool local_vs = *choice != VersusEntryChoice::Back;
        training_ = *choice == VersusEntryChoice::Training;
        online_ = *choice == VersusEntryChoice::Online;
        const bool save_there = gameSaveExists();
        if (local_vs && !save_there) {
            // A match needs the characters, the bag and the party in memory, not a save, and the title has them: it is
            // a map like any other, reached with the party of a new game. So a player without a save plays from here.
            versus_on_field_ = true;
            versus_from_title_ = true;
            versus_load_ = saveLoadCount();
            field_entry_picked_ = true;
            local_vs_open_.store(true, std::memory_order_relaxed);
            local_vs_toggle_.store(true, std::memory_order_relaxed);
        } else if (local_vs) {
            local_vs_after_load_ = saveLoadCount();
            takeLoadListLeft();
            // The save Local VS last loaded loads again without the list; the first time the list shows as usual.
            const std::string remembered = readLocalVsSave();
            setNextLoadPick(remembered);
            title_load_started_ = std::chrono::steady_clock::now();
            logInfo("VERSUS: loading {} for Local VS",
                    remembered.empty() ? std::string("a save picked in the list") : std::format("'{}'", remembered));
        }
        const std::string_view when = save_there ? " (opens after the next save load)" : " (on the title, no save yet)";
        logInfo("VERSUS: menu -> {}{}",
                !local_vs   ? "back"
                : training_ ? "Training"
                : online_   ? "Online"
                            : "Local VS",
                local_vs ? when : "");
        answerVersusEntry();
        versus_entry_.reset();
        setPadHeldByOverlay(titleMenuIsBehind());
        if (!local_vs) leaveVersus("Back in its menu on the title");
        return;
    }
    const DialogButtons buttons = dialogButtons();
    drawVersusEntryMenu(*versus_entry_, padButtonName(buttons.enter), padButtonName(buttons.back), local_vs_fonts_,
                        field && !versus_from_title_);
}

namespace {

// What an arte costs in a duel. `arte`: by Ludger's number for a guest. `own_tp`: its TP in the game it comes from.
// `guest`: who it is, null for one of the game's own fighters.
std::uint32_t duelPrice(const GuestFighter* guest, std::uint16_t arte, std::uint32_t own_tp) {
    if (guest == nullptr) return priceOfArte(arte, true, 0u);
    return priceOfArte(yuriNumber(arte, guest->numbers), guest->isYuri(), own_tp);
}

// The artes `character` can put on the arte button; Ludger's for weapon tab `tab` (0 dual swords, 1 hammer, 2 guns).
std::vector<const ArteInfo*> artesFor(const ArteCatalog& catalog, std::uint32_t character, int tab) {
    std::vector<const ArteInfo*> out;
    if (character == 0 || character >= catalog.artes.size()) return out;
    for (const ArteInfo& arte : catalog.artes[character]) {
        if (character != kLudger || arte.weapon == tab + 1) out.push_back(&arte);
    }
    return out;
}

const ArteInfo* findArte(const ArteCatalog& catalog, std::uint32_t character, std::uint32_t attack) {
    if (attack == 0 || character == 0 || character >= catalog.artes.size()) return nullptr;
    for (const ArteInfo& arte : catalog.artes[character]) {
        if (arte.attack == attack) return &arte;
    }
    return nullptr;
}

const YuriArte* findYuriArte(const std::vector<YuriArte>& artes, std::uint32_t attack) {
    const auto at = std::ranges::find(artes, attack, &YuriArte::attack);
    return at == artes.end() ? nullptr : &*at;
}

// The attack numbers a fighter can choose from on the open tab. Yuri's go by Ludger's numbers here, and only those
// count that have an arte of his own to pick: R2 brings the altered ones and the bursts.
std::vector<std::uint16_t> choicesFor(const ArteCatalog& catalog, const std::vector<YuriArte>& yuri_artes, bool yuri,
                                      std::uint32_t character, int tab) {
    std::vector<std::uint16_t> out;
    if (yuri) {
        for (const YuriArte& arte : yuri_artes) {
            if (isRegularArte(arte)) out.push_back(arte.attack);
        }
        return out;
    }
    for (const ArteInfo* arte : artesFor(catalog, character, tab)) out.push_back(arte->attack);
    return out;
}

// The guest that a pick stands for, or null for the game's own fighters.
template <typename Pick>
const GuestFighter* guestOf(const Pick& pick) {
    return pick.yuri ? &guestFighter(pick.guest) : nullptr;
}

// The number a fighter's arte loadouts are saved under: Yuri has his own, apart from Ludger's, and any other guest a
// third one.
template <typename Pick>
std::uint32_t loadoutOwner(const Pick& pick) {
    const GuestFighter* const guest = guestOf(pick);
    if (guest == nullptr) return pick.character;
    // The loadouts from before 2026-12-25 have artes on the arte button, which such a fighter no longer has.
    if (guest->dpad_controls) return kYuriFace + (pick.inputs == InputStyle::Tales ? 3 : 2);
    return guest->isYuri() ? kYuriFace : kYuriFace + 1;
}

// Whether the artes of a pick come out with their own motion and button only (see core/arte_commands.h). The places of
// the arte button are then no choice of the player (see fillHiddenPlaces()).
template <typename Pick>
bool forcedInputs(const Pick& pick) {
    const GuestFighter* const guest = guestOf(pick);
    return guest != nullptr && guest->dpad_controls && pick.inputs == InputStyle::Command;
}

// Whether they lie on buttons instead, as everybody's do.
template <typename Pick>
bool everybodysInputs(const Pick& pick) {
    const GuestFighter* const guest = guestOf(pick);
    return guest != nullptr && guest->dpad_controls && pick.inputs == InputStyle::Tales;
}

// The tabs such a fighter has on the artes page: the first has the shortcuts, and from this one on they show what
// starts each arte. With many artes the list takes two tabs, or its lines would be too small to read.
constexpr int kCommandsTab = 1;
constexpr std::size_t kCommandsOnATab = 12;

std::size_t commandCount(const std::vector<YuriArte>& artes) {
    return static_cast<std::size_t>(
            std::ranges::count_if(artes, [](const YuriArte& arte) { return arte.command.has_value(); }));
}
int commandTabs(const std::vector<YuriArte>& artes) {
    return std::max(1, static_cast<int>((commandCount(artes) + kCommandsOnATab - 1) / kCommandsOnATab));
}

// The place that a row of the artes page shows, counted from the first below the tabs.
template <typename Pick>
auto& slotOfRow(Pick& pick, int row) {
    const auto index = static_cast<std::size_t>(row);
    if (forcedInputs(pick)) return pick.slots[index / kStickPlace][kStickPlace + index % kStickPlace];
    return pick.slots[static_cast<std::size_t>(pick.tab)][index];
}

std::vector<std::uint16_t> artesToPick(const std::vector<YuriArte>& artes) {
    std::vector<std::uint16_t> attacks;
    for (const YuriArte& arte : artes) {
        if (isRegularArte(arte)) attacks.push_back(arte.attack);
    }
    return attacks;
}

// Puts artes of the guest's list into the slots that hold something else, or an altered arte.
template <typename Sets>
void keepYuriArtes(const std::vector<YuriArte>& artes, Sets& sets) {
    replaceGoneArtes(artesToPick(artes), sets);
}

std::vector<std::uint16_t> hideOtherArtes(const std::vector<YuriArte>& artes, ArteSets& sets) {
    return fillHiddenPlaces(artesToPick(artes), sets);
}

// Whose loadouts `player` uses. Online, this PC's player has those of player 1 on either side.
int loadoutPlayer(int player, bool online) { return online ? 0 : player; }

// Empties the slots that hold another character's arte. Until 2026-12-22 the select offered Rowen's artes to Leia and
// the other way round, and saved them; a fighter using one gets stuck in the air. Unknown numbers are kept.
template <typename Sets>
void dropForeignArtes(const ArteCatalog& catalog, std::uint32_t character, Sets& sets) {
    for (auto& set : sets) {
        for (std::uint16_t& slot : set) {
            if (slot == 0 || findArte(catalog, character, slot) != nullptr) continue;
            for (std::uint32_t other = 1; other < catalog.artes.size(); ++other) {
                if (other == character || findArte(catalog, other, slot) == nullptr) continue;
                logInfo("LOCALVS: arte {:#x} belongs to character {}, removed from character {}", slot, other,
                        character);
                slot = 0;
                break;
            }
        }
    }
}

}  // namespace

void DebugOverlay::addNamesFont(float pixels) {
    std::set<ImWchar> letters;
    pollArteCatalog();
    if (arte_loading_.valid()) arte_loading_.wait();
    pollArteCatalog();
    if (arte_catalog_) {
        for (const auto& artes : arte_catalog_->artes) {
            for (const ArteInfo& arte : artes) addCodePoints(letters, arte.name);
        }
    }
    for (const WeaponChoices& weapons : loadLocalVsWeapons()) {
        for (const WeaponOption& weapon : weapons.options) addCodePoints(letters, weapon.name);
    }
    for (const auto& costumes : loadLocalVsCostumes()) {
        for (const CostumeOption& costume : costumes) addCodePoints(letters, costume.name);
    }
    constexpr ImWchar kLastLatin1 = 0xff;
    if (letters.empty() || *letters.rbegin() <= kLastLatin1) return;
    names_codes_.assign(letters.begin(), letters.end());
    names_font_ = loadUiFont(sources_.font_candidates);
    if (!names_font_) return;
    const std::size_t count = letters.size();
    for (ImWchar c = 0x20; c <= kLastLatin1; ++c) letters.insert(c);
    names_letters_ = glyphRanges(letters);
    ImFontConfig config;
    config.OversampleH = 1;
    config.OversampleV = 1;
    config.FontDataOwnedByAtlas = false;
    local_vs_fonts_.names = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(names_font_->bytes.data(),
                                                                       static_cast<int>(names_font_->bytes.size()),
                                                                       pixels, &config, names_letters_.Data);
    logInfo("LOCALVS: the game's names need {} letters of their own font", count);
}

void DebugOverlay::pollArteCatalog() {
    if (!arte_started_) {
        arte_started_ = true;
        if (const auto usrdir = gameUsrdir()) {
            arte_loading_ = std::async(std::launch::async, [dir = *usrdir] { return loadArteCatalog(dir); });
        } else {
            logInfo("LOCALVS: no game install found, no arte select");
        }
    }
    if (!arte_catalog_ && arte_loading_.valid() &&
        arte_loading_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        arte_catalog_ = arte_loading_.get();
        if (arte_catalog_) {
            std::size_t total = 0;
            for (const auto& list : arte_catalog_->artes) total += list.size();
            logInfo("LOCALVS: {} artes read for the arte select", total);
        } else {
            logInfo("LOCALVS: the arte database could not be read, no arte select");
        }
    }
}

namespace {
constexpr const char* kArteLoadoutFile = "localvs-artes.txt";
}  // namespace

void DebugOverlay::readArteLoadouts() {
    if (arte_loadouts_read_) return;
    arte_loadouts_read_ = true;
    // Lines: "loadout8 <player> <character> <loadout> <24 hex attack numbers: 3 sets of 8, the arte button then the
    // right stick>", the older "loadout ..." with 3 sets of 4 (arte button only), and
    // "last <player> <character> <loadout>".
    std::ifstream file(kArteLoadoutFile);
    std::string line_text;
    while (std::getline(file, line_text)) {
        // One entry per line; a bad line (or the "#" comment at the top) is skipped, not the rest of the file.
        std::istringstream line(line_text);
        std::string kind;
        int player = 0;
        std::uint32_t character = 0;
        int loadout = 0;
        if (!(line >> kind >> player >> character >> loadout) || player < 0 || player > 1) continue;
        if (kind == "last") {
            arte_last_loadout_[{player, character}] = std::clamp(loadout, 0, 2);
            continue;
        }
        if (kind != "loadout" && kind != "loadout8") continue;
        const std::size_t per_set = kind == "loadout8" ? kArteSlots : 4u;
        ArteSets sets{};
        for (auto& set : sets) {
            for (std::size_t i = 0; i < per_set; ++i) {
                unsigned value = 0;
                line >> std::hex >> value;
                set[i] = static_cast<std::uint16_t>(value);
            }
        }
        if (!line) continue;
        arte_loadouts_[{player, character, std::clamp(loadout, 0, 2)}] = sets;
    }
}

void DebugOverlay::saveArteLoadouts() const {
    std::ofstream file(kArteLoadoutFile, std::ios::trunc);
    file << "# Local VS arte loadouts, written by the game.\n";
    for (const auto& [key, sets] : arte_loadouts_) {
        file << std::format("loadout8 {} {} {}", std::get<0>(key), std::get<1>(key), std::get<2>(key));
        for (const auto& set : sets) {
            for (const std::uint16_t slot : set) file << std::format(" {:x}", slot);
        }
        file << '\n';
    }
    for (const auto& [key, loadout] : arte_last_loadout_) {
        file << std::format("last {} {} {}\n", key.first, key.second, loadout);
    }
}

// A set's right stick shortcuts, relative to its neutral slot: the type words, then the arte ids (Up first).
constexpr std::uint32_t kStickTypes = 0x20;
constexpr std::uint32_t kStickIds = 0x40;
// The L1 artes (L1 + arte button, L1 + right stick) follow each group of four: the same layout 0x10 further on.
// L1 + arte button confirmed in game (RaeveinFG, 2026-12-20); L1 + right stick not checked yet.
constexpr std::uint32_t kL1Offset = 0x10;

namespace {

// The artes that a fighter's record holds: Ludger's set for each weapon, for everyone else the active set and its L1
// half. A shortcut that holds something else (an item, an ally's arte) counts as empty, and so does an arte of a guest,
// which stays in Ludger's record after a fight in his place. Empty when the record cannot be read.
std::optional<ArteSets> artesInRecord(std::uint32_t record, std::uint32_t character) {
    ArteSets sets{};
    const auto own = [](std::uint32_t arte) {
        return isYuriNumber(arte) ? std::uint16_t{0} : static_cast<std::uint16_t>(arte);
    };
    for (std::size_t set = 0; set < (character == kLudger ? kLudgerWeaponCount : 2u); ++set) {
        const std::uint32_t offset = character == kLudger
                                             ? ludgerArteSet(static_cast<LudgerWeapon>(set)) + 4
                                             : kActiveArteSet + 4 + static_cast<std::uint32_t>(set) * kL1Offset;
        const auto artes = readCharacterWords(record, offset, kStickPlace);
        const auto types = readCharacterWords(record, offset + kStickTypes, kStickPlace);
        const auto ids = readCharacterWords(record, offset + kStickIds, kStickPlace);
        if (!artes || !types || !ids) return std::nullopt;
        for (std::size_t i = 0; i < kStickPlace; ++i) {
            sets[set][i] = own((*artes)[i]);
            sets[set][kStickPlace + i] = (*types)[i] == character ? own((*ids)[i]) : std::uint16_t{0};
        }
    }
    return sets;
}

// Which of Ludger's weapons he holds: each of his sets starts with its weapon.
std::size_t weaponInHand(std::uint32_t record) {
    const auto held = readCharacterWords(record, kWeaponSlotOffset, 1);
    for (std::size_t set = 1; held && set < kLudgerWeaponCount; ++set) {
        if (readCharacterWords(record, ludgerArteSet(static_cast<LudgerWeapon>(set)), 1) == held) return set;
    }
    return 0;
}

}  // namespace

bool DebugOverlay::openArteSelect(const LocalVsModel& model) {
    pollArteCatalog();
    if (!arte_catalog_) return false;
    std::array<ArtePick, 2> picks{};
    for (int player = 0; player < 2; ++player) {
        ArtePick& pick = picks[static_cast<std::size_t>(player)];
        pick.character = model.pick(player).character;
        pick.yuri = model.pick(player).yuri;
        pick.guest = model.pick(player).guest;
        pick.inputs = model.pick(player).inputs;
        // The sets start from what the record holds now.
        pick.slots = artesInRecord(pick.character, pick.character).value_or(ArteSets{});
        for (std::size_t set = 0; set < pick.slots.size(); ++set) {
            // Somebody who has not joined yet in the player's story has nothing on the buttons.
            std::array<std::uint16_t, kArteSlots>& slots = pick.slots[set];
            const bool without_l1 = pick.character == kLudger || set == 0;
            if (without_l1 && std::ranges::all_of(std::span(slots).first(4), [](std::uint16_t a) { return a == 0; })) {
                std::ranges::copy(firstArtes(pick.character, set), slots.begin());
            }
        }
    }
    // Each player starts on their last loadout for the character, when one was saved.
    readArteLoadouts();
    readDisplayChoices();
    // The moves of a chase are no artes to pick.
    const auto of_a_chase = [](const YuriArte& arte) { return arte.chase != ChaseMove::None; };
    for (std::size_t guest = 0; guest < loadedGuests().size(); ++guest) {
        yuri_artes_[guest] = readYuriArtes(guest);
        const auto launch = std::ranges::find(yuri_artes_[guest], ChaseMove::Launch, &YuriArte::chase);
        yuri_launches_[guest] = launch == yuri_artes_[guest].end() ? std::uint16_t{0} : launch->attack;
        yuri_chases_[guest] = std::erase_if(yuri_artes_[guest], of_a_chase) != 0;
    }
    for (int player = 0; player < 2; ++player) {
        ArtePick& pick = picks[static_cast<std::size_t>(player)];
        const std::vector<YuriArte>& guest_artes = yuri_artes_[pick.guest];
        const std::uint32_t owner = loadoutOwner(pick);
        const int saved_by = loadoutPlayer(player, online_);
        const auto start_slot = [&pick](const YuriArte& arte) -> std::uint16_t* {
            if (arte.slot >= kYuriArteOnNoButton || !isRegularArte(arte)) return nullptr;
            return &pick.slots[arte.slot / kArteSlots][arte.slot % kArteSlots];
        };
        if (pick.yuri) {
            pick.slots = {};
            for (const YuriArte& arte : guest_artes) {
                if (std::uint16_t* slot = start_slot(arte)) *slot = arte.attack;
            }
        }
        if (const auto last = arte_last_loadout_.find({saved_by, owner}); last != arte_last_loadout_.end()) {
            pick.loadout = last->second;
        }
        // L1 and the arte button starts their chase, so no arte lies there.
        const bool l1_taken = everybodysInputs(pick) && yuri_launches_[pick.guest] != 0;
        const auto saved = arte_loadouts_.find({saved_by, owner, pick.loadout});
        if (saved == arte_loadouts_.end()) {
            if (everybodysInputs(pick)) fillFreePlaces(artesToPick(guest_artes), pick.slots, l1_taken);
        } else {
            pick.slots = saved->second;
            // An arte a guest got after this loadout was saved takes its starting slot, when that one is still empty.
            if (pick.yuri) {
                keepYuriArtes(guest_artes, pick.slots);
                const auto on_a_button = [&pick](std::uint16_t attack) {
                    return std::ranges::any_of(pick.slots, [attack](const auto& set) {
                        return std::ranges::find(set, attack) != set.end();
                    });
                };
                for (const YuriArte& arte : guest_artes) {
                    std::uint16_t* slot = start_slot(arte);
                    if (slot != nullptr && *slot == 0 && !on_a_button(arte.attack)) *slot = arte.attack;
                }
            }
        }
        if (!pick.yuri) dropForeignArtes(*arte_catalog_, pick.character, pick.slots);
        if (forcedInputs(pick)) hideOtherArtes(guest_artes, pick.slots);
        if (l1_taken) clearTakenPlaces(pick.slots);
        pick.shoulders = 0xffff;  // shoulder buttons already held act only after a new press
    }
    // Training: one player picks both fighters, so only P1 sets artes; the opponent keeps theirs.
    if (training_) picks[1].ready = true;
    arte_select_ = picks;
    local_vs_inputs_ = {};  // the button that readied the fighters acts here only after a new press
    logInfo("LOCALVS: arte select open");
    return true;
}

bool DebugOverlay::updateArteSelect() {
    if (!arte_select_ || !arte_catalog_) return false;
    const std::array<SelectSample, 2> samples = sampleSelectPads();
    for (std::uint32_t port = 0; port < 2; ++port) {
        if (training_ && port == 1) continue;  // the Training opponent's half is not picked
        const int player = selectPlayer(port);
        if (player < 0) continue;
        const int saved_by = loadoutPlayer(player, online_);
        ArtePick& pick = (*arte_select_)[static_cast<std::size_t>(player)];
        const std::vector<YuriArte>& guest_artes = yuri_artes_[pick.guest];
        const bool ludger = pick.character == kLudger;
        // Tabs: Ludger's three weapons; everyone else, the guests too, the plain artes and the L1 artes (16 in all).
        const bool forced = forcedInputs(pick);
        const int tabs = ludger && !pick.yuri ? 3 : forced ? kCommandsTab + commandTabs(guest_artes) : 2;
        const int first_slot = 1;
        const bool l1_taken = everybodysInputs(pick) && yuri_launches_[pick.guest] != 0;
        const auto without_first = [&] { return l1_taken && pick.tab == 1; };
        // L1/R1: Ludger's weapon tab. L2/R2: the loadout (the open one is kept, the next one opens as saved).
        {
            const PadPortState pad = pollHostPad(port);
            const PadButtons buttons = pad.connected ? padSampleFromState(pad).buttons : 0;
            const auto held = static_cast<std::uint16_t>(((buttons & padButtonBit(PadButton::L1)) != 0 ? 1 : 0) |
                                                         ((buttons & padButtonBit(PadButton::R1)) != 0 ? 2 : 0) |
                                                         ((buttons & padButtonBit(PadButton::L2)) != 0 ? 4 : 0) |
                                                         ((buttons & padButtonBit(PadButton::R2)) != 0 ? 8 : 0));
            const std::uint16_t pressed = pick.shoulders == 0xffff ? 0 : held & ~pick.shoulders;
            pick.shoulders = held;
            if (!pick.ready && (pressed & 3) != 0) {
                pick.tab = (pick.tab + ((pressed & 2) != 0 ? 1 : tabs - 1)) % tabs;
                if (forced && pick.tab >= kCommandsTab) pick.row = 0;
                if (without_first() && pick.row <= static_cast<int>(kStickPlace)) pick.row = 0;
            }
            if (!pick.ready && (pressed & 12) != 0) {
                const std::uint32_t owner = loadoutOwner(pick);
                arte_loadouts_[{saved_by, owner, pick.loadout}] = pick.slots;
                pick.loadout = (pick.loadout + ((pressed & 8) != 0 ? 1 : 2)) % 3;
                if (const auto saved = arte_loadouts_.find({saved_by, owner, pick.loadout});
                    saved != arte_loadouts_.end()) {
                    pick.slots = saved->second;
                    if (pick.yuri)
                        keepYuriArtes(guest_artes, pick.slots);
                    else
                        dropForeignArtes(*arte_catalog_, pick.character, pick.slots);
                    if (forced) hideOtherArtes(guest_artes, pick.slots);
                    if (l1_taken) clearTakenPlaces(pick.slots);
                }
            }
        }
        for (const SelectAction action : local_vs_inputs_[port].update(samples[port], SelectInput::Clock::now())) {
            if (pick.ready) {
                if (action == SelectAction::Back) pick.ready = false;
                continue;
            }
            if (action == SelectAction::Up) {
                pick.row = nextArteRow(pick.row, -1, without_first());
            } else if (action == SelectAction::Down) {
                // The list of commands is only there to read.
                const bool to_read = forced && pick.tab >= kCommandsTab;
                pick.row = to_read ? 0 : nextArteRow(pick.row, 1, without_first());
            } else if (action == SelectAction::Left || action == SelectAction::Right) {
                const int step = action == SelectAction::Right ? 1 : -1;
                if (pick.row == 0) {
                    pick.tab = (pick.tab + step + tabs) % tabs;
                    continue;
                }
                // The choices: none, then the character's artes (Ludger: the open tab's weapon).
                const std::vector<std::uint16_t> list =
                        choicesFor(*arte_catalog_, guest_artes, pick.yuri, pick.character, pick.tab);
                std::uint16_t& slot = slotOfRow(pick, pick.row - first_slot);
                const auto at = std::ranges::find(list, slot);
                const int count = static_cast<int>(list.size()) + 1;
                const int index = at == list.end() ? 0 : static_cast<int>(at - list.begin()) + 1;
                const int next = (index + step + count) % count;
                slot = next == 0 ? 0 : list[static_cast<std::size_t>(next - 1)];
                if (forced) hideOtherArtes(guest_artes, pick.slots);
            } else if (action == SelectAction::Accept || (action == SelectAction::Back && artes_in_fight_)) {
                // Over a fight there are no fighters to go back to. Whoever leaves the page there keeps what they have
                // set (RaeveinFG changed artes, left with circle, and the old ones were still on the buttons).
                pick.ready = true;
            } else if (action == SelectAction::Back) {
                // Back to the fighters for both players; their picks stay.
                arte_select_.reset();
                if (local_vs_ && online_lobby_) {
                    online_lobby_->backToFighters(*local_vs_);
                } else if (local_vs_) {
                    local_vs_->unready();
                }
                local_vs_inputs_ = {};
                logInfo("LOCALVS: back from the arte select to the fighters");
                return true;
            }
        }
    }
    if (online_lobby_) {
        // The other player's half shows only whether they are ready. The host starts the fight once both are.
        const ArtePick& own = (*arte_select_)[static_cast<std::size_t>(online_lobby_->self())];
        (*arte_select_)[static_cast<std::size_t>(online_lobby_->other())].ready =
                online_lobby_->otherArtes().has_value();
        online_lobby_->setArtes(own.ready ? std::optional(own.slots) : std::nullopt);
    } else if ((*arte_select_)[0].ready && (*arte_select_)[1].ready) {
        rememberLoadouts();
        artes_chosen_ = *arte_select_;
        arte_select_.reset();
        local_vs_inputs_ = {};
        logInfo("LOCALVS: artes picked");
        return false;
    }
    std::array<ArteSelectHalf, 2> halves;
    for (std::size_t player = 0; player < 2; ++player) {
        const ArtePick& pick = (*arte_select_)[player];
        ArteSelectHalf& half = halves[player];
        const std::vector<YuriArte>& guest_artes = yuri_artes_[pick.guest];
        const std::string fighter = pick.yuri ? guestFighter(pick.guest).name : characterName(pick.character);
        half.away = online_lobby_ && static_cast<int>(player) == online_lobby_->other();
        half.fighter = fighter;
        half.face = pick.yuri ? guestFace(pick.guest) : pick.character;
        if (!half.away) half.loadout = pick.loadout + 1;
        if (online_lobby_) half.player = onlineNames()[player];
        if (local_vs_) {
            half.weapon = local_vs_->seenWeapon(static_cast<int>(player));
            if (pick.yuri)
                half.yuri_sword = {.guest = pick.guest, .index = local_vs_->pick(static_cast<int>(player)).skin_index};
        }
        const bool forced = forcedInputs(pick);
        half.stick_only = forced;
        const GuestFighter* const guest = pick.yuri ? &guestFighter(pick.guest) : nullptr;
        half.tabs = pick.character == kLudger && !pick.yuri ? std::vector<std::string>{"Dual Swords", "Hammer", "Guns"}
                    : forced                                ? std::vector<std::string>{"Right stick"}
                                                            : std::vector<std::string>{"Artes", "L1 Artes"};
        const int command_tabs = forced ? commandTabs(guest_artes) : 0;
        for (int i = 0; i < command_tabs; ++i)
            half.tabs.push_back(command_tabs == 1 ? "Commands" : std::format("Commands {}", i + 1));
        half.tab = pick.tab;
        half.row = pick.row;
        half.ready = pick.ready;
        const bool altered =
                std::ranges::any_of(guest_artes, [](const YuriArte& arte) { return !arte.altered_from.empty(); });
        if (pick.yuri && altered) {
            half.note[0] = "R2 + arte: its altered version";
            if (guestFighter(pick.guest).isYuri()) half.note[1] = "Hold R1: 1 extra pickup per combo, +1 AC";
        } else if (pick.character == kLudger && !pick.yuri) {
            half.note[0] = "Swap the weapon in battle with L1 + R1.";
        }
        // How they chase, for the tab that has room for it.
        const auto chase_note = [&]() -> std::array<std::string, 2> {
            const bool launches = yuri_launches_[pick.guest] != 0;
            return {launches ? "Blue mark (3 artes): L1 + Circle up, L1 + Cross away."
                             : "Blue mark (3 artes): L1 + Circle to chase.",
                    std::format("Square: warp, {} times.  Hold {}: Finisher.", ChaseLink::kMostWarps,
                                launches ? "the button" : "Circle")};
        };
        if (everybodysInputs(pick) && yuri_chases_[pick.guest]) {
            half.note = chase_note();
            if (yuri_launches_[pick.guest] != 0 && pick.tab == 1)
                half.taken = {{"L1 + Circle", "launch, up"}, {"L1 + Cross", "knock away"}};
        }
        if (forced) {
            half.note = {pick.tab >= kCommandsTab ? "Every arte has its own motion and button."
                                                  : "Shortcuts for the motions. See the next tab.",
                         "Left or right twice: dash.  Left stick: run."};
            if (pick.tab >= kCommandsTab && yuri_chases_[pick.guest]) half.note = chase_note();
            if (pick.tab >= kCommandsTab) {
                // As many on each tab, so that the lines keep their height from one to the next.
                const std::size_t count = commandCount(guest_artes), of_tabs = static_cast<std::size_t>(command_tabs);
                const std::size_t on_a_tab = (count + of_tabs - 1) / of_tabs;
                const std::size_t first = static_cast<std::size_t>(pick.tab - kCommandsTab) * on_a_tab;
                std::size_t at = 0;
                for (const YuriArte& arte : guest_artes) {
                    if (!arte.command || at++ < first || half.list.size() == on_a_tab) continue;
                    half.list.push_back({.arte = arte.name,
                                         .command = commandText(*arte.command),
                                         .tp = static_cast<int>(duelPrice(guest, arte.attack, arte.tp.value_or(0u))),
                                         .in_air = arte.air.value_or(false)});
                }
            }
        }
        std::array<std::uint16_t, kArteSlots> set{};
        for (std::size_t i = 0; i < kArteSlots; ++i) set[i] = slotOfRow(pick, static_cast<int>(i));
        for (std::size_t i = 0; i < kArteSlots; ++i) {
            const YuriArte* const of_guest = pick.yuri ? findYuriArte(guest_artes, set[i]) : nullptr;
            if (forced && of_guest != nullptr && of_guest->command) half.commands[i] = commandText(*of_guest->command);
            const ArteInfo* arte = findArte(*arte_catalog_, pick.character, set[i]);
            if (arte != nullptr) {
                half.slots[i] = arte->name;
                half.tp[i] = static_cast<int>(duelPrice(guest, set[i], arte->tp));
            } else if (set[i] != 0) {
                half.slots[i] = std::format("Arte {:#x}", set[i]);
            }
            // The catalog holds what Ludger can learn; one of Yuri's artes sits on a number outside of it.
            if (const YuriArte* own = of_guest) {
                half.slots[i] = own->name;
                if (own->tp) half.tp[i] = static_cast<int>(duelPrice(guest, own->attack, *own->tp));
                if (const YuriArte* altered = alteredVersionOf(guest_artes, own->attack))
                    half.altered[i] = std::format("{}   {} TP", altered->name,
                                                  duelPrice(guest, altered->attack, altered->tp.value_or(0u)));
            }
        }
    }
    const DialogButtons buttons = dialogButtons();
    drawArteSelect(halves, padButtonName(buttons.enter), padButtonName(buttons.back), local_vs_fonts_);
    return true;
}

void DebugOverlay::rememberLoadouts() {
    if (!arte_select_) return;
    for (int player = 0; player < 2; ++player) {
        if (online_lobby_ && player == online_lobby_->other()) continue;
        rememberLoadout(player, (*arte_select_)[static_cast<std::size_t>(player)]);
    }
    saveArteLoadouts();
}

void DebugOverlay::rememberLoadout(int player, const ArtePick& pick) {
    const std::uint32_t owner = loadoutOwner(pick);
    const int saved_by = loadoutPlayer(player, online_);
    arte_loadouts_[{saved_by, owner, pick.loadout}] = pick.slots;
    arte_last_loadout_[{saved_by, owner}] = pick.loadout;
}

void DebugOverlay::writeChosenArtes(std::size_t players) {
    if (!artes_chosen_) return;
    training_artes_ = training_ ? artes_chosen_ : std::nullopt;
    for (std::size_t player = 0; player < players; ++player) {
        const ArtePick& pick = (*artes_chosen_)[player];
        duel_fighters_[player] = {.character = pick.character, .yuri = pick.yuri, .guest = pick.guest};
        const std::uint32_t record = recordOfPlayer(player, pick.character);
        const std::vector<YuriArte>& guest_artes = yuri_artes_[pick.guest];
        FightControls controls{.dpad = forcedInputs(pick),
                               .stick = everybodysInputs(pick),
                               .extra_pickup = pick.yuri && guestFighter(pick.guest).isYuri()};
        auto slots = pick.slots;
        std::vector<std::uint16_t> extra;
        if (controls.dpad) extra = hideOtherArtes(guest_artes, slots);
        const GuestFighter* const guest = pick.yuri ? &guestFighter(pick.guest) : nullptr;
        const auto put = [&](std::size_t place, std::uint16_t arte) {
            const auto own = std::ranges::find(guest_artes, arte, &YuriArte::attack);
            if (!pick.yuri || own == guest_artes.end()) return;
            if (controls.dpad) controls.commands[place] = own->command;
            controls.needs[place] = {.tp = duelPrice(guest, own->attack, own->tp.value_or(0u)),
                                     .on_ground = !own->air.value_or(true)};
        };
        for (std::size_t place = 0; place < kGamePlaces; ++place)
            put(place, slots[place / kArteSlots][place % kArteSlots]);
        for (std::size_t i = 0; i < std::min(extra.size(), kExtraPlaces); ++i) {
            put(kGamePlaces + i, extra[i]);
            controls.extra[i] = yuriNumber(extra[i], guestFighter(pick.guest).numbers);
        }
        if (extra.size() > kExtraPlaces) logWarn("LOCALVS: {} artes have no place", extra.size() - kExtraPlaces);
        // The launch has no place on the page: with these controls it lies on one that no arte can have.
        const std::uint16_t launch =
                pick.yuri && (controls.dpad || controls.stick) ? yuri_launches_[pick.guest] : std::uint16_t{0};
        controls.launches = launch != 0;
        if (controls.launches) slots[kLaunchPlace / kArteSlots][kLaunchPlace % kArteSlots] = launch;
        setFightControls(player, controls);
        std::vector<std::pair<std::uint32_t, std::uint32_t>> fields;
        const auto addSet = [&](std::uint32_t base, const std::array<std::uint16_t, kArteSlots>& set) {
            const auto number = [&pick](std::uint32_t arte) {
                return pick.yuri ? yuriNumber(arte, guestFighter(pick.guest).numbers) : arte;
            };
            for (std::uint32_t i = 0; i < 4; ++i) fields.emplace_back(base + 4 * i, number(set[i]));
            // A shortcut with an arte gets the fighter's id; an emptied one that held an arte is cleared, and one that
            // holds something else (an item) is left as it is.
            const auto types = readCharacterWords(record, base + kStickTypes, 4);
            for (std::uint32_t i = 0; i < 4; ++i) {
                const std::uint16_t arte = set[4 + i];
                const bool held_arte = types && i < types->size() && (*types)[i] >= 1u && (*types)[i] <= kLudger;
                if (arte != 0) {
                    fields.emplace_back(base + kStickTypes + 4 * i, pick.character);
                    fields.emplace_back(base + kStickIds + 4 * i, number(arte));
                } else if (held_arte) {
                    fields.emplace_back(base + kStickTypes + 4 * i, 0u);
                    fields.emplace_back(base + kStickIds + 4 * i, 0u);
                }
            }
        };
        if (pick.yuri) {
            // A guest's artes sit with Ludger's dual swords, the one weapon they have.
            const std::uint32_t swords = ludgerArteSet(LudgerWeapon::DualSwords) + 4;
            addSet(swords, slots[0]);
            addSet(swords + kL1Offset, slots[1]);
        } else if (pick.character == kLudger) {
            for (std::size_t set = 0; set < kLudgerWeaponCount; ++set) {
                addSet(ludgerArteSet(static_cast<LudgerWeapon>(set)) + 4, pick.slots[set]);
            }
        }
        // The active set: what the weapon in hand uses. Ludger starts with his dual swords, and may hold another one
        // when he picks during the fight. Everyone else also has the L1 set (Balanced Ludger fights without L1 artes).
        const bool another = artes_in_fight_ && pick.character == kLudger && !pick.yuri;
        addSet(kActiveArteSet + 4, slots[another ? weaponInHand(record) : 0]);
        if (pick.character != kLudger || pick.yuri) addSet(kActiveArteSet + 4 + kL1Offset, slots[1]);
        const bool ok = writeCharacterFields(record, fields, false);
        const char* const inputs = controls.dpad ? ", Command inputs" : controls.stick ? ", Tales inputs" : "";
        logInfo("LOCALVS: P{} artes {}: {:#x} {:#x} {:#x} {:#x}{}", player + 1, ok ? "set" : "NOT set",
                pick.slots[0][0], pick.slots[0][1], pick.slots[0][2], pick.slots[0][3], inputs);
    }
    artes_chosen_.reset();
}

void DebugOverlay::openArtesInFight() {
    if (arte_select_ || !training_artes_) return;
    arte_select_ = training_artes_;
    ArtePick& pick = (*arte_select_)[0];
    pick.ready = false;
    pick.shoulders = 0xffff;
    local_vs_inputs_ = {};
    artes_in_fight_ = true;
    setPadHeldByOverlay(true);  // the player's fighter stands still while the page is up
    logInfo("TRAINING: arte select open over the fight");
}

void DebugOverlay::updateArtesInFight() {
    const MatchPhase phase = matchView().phase;
    // Not pvpInBattle(): the fighters count as gone while the battle menu is open, and the page opens from there too.
    const bool in_fight = versus_duel_ && versus_duel_seen_ && pvpTraining() && phase != MatchPhase::Off &&
                          phase != MatchPhase::Leaving;
    if (in_fight && updateArteSelect() && arte_select_) return;
    // Left with Back, answered, or the fight is over.
    if (in_fight && artes_chosen_) writeChosenArtes(1);
    arte_select_.reset();
    artes_chosen_.reset();
    artes_in_fight_ = false;
    setPadHeldByOverlay(false);
}

void DebugOverlay::drawArteCalls() const {
    if (!trainingShows(TrainingOption::ArteNames)) return;
    std::array<ArteNameLine, 2> lines;
    for (std::uint32_t player = 0; player < lines.size(); ++player) {
        const DuelFighter& fighter = duel_fighters_[player];
        const ArteCall call = versusArteCall(player);
        ArteNameLine& line = lines[player];
        line.strength = call.strength();
        if (line.strength <= 0.0f) continue;
        if (fighter.yuri) {
            const YuriArte* const own = findYuriArte(yuri_artes_[fighter.guest], call.arte);
            if (own != nullptr) line.name = own->name;
            if (guestFighter(fighter.guest).tc_gauge) line.look = ArteNameLine::Look::Counter;
            line.by_motion = call.by_motion;
        } else if (arte_catalog_) {
            const ArteInfo* const arte =
                    findArte(*arte_catalog_, fighter.character, static_cast<std::uint16_t>(call.arte));
            if (arte != nullptr) line.name = arte->name;
        }
    }
    drawArteNames(ImGui::GetBackgroundDrawList(), ImGui::GetIO().DisplaySize, lines, local_vs_fonts_);
}

namespace {
constexpr const char* kDisplayFile = "localvs-display.txt";
constexpr std::string_view kArteNamesOff = "arte names off";
}  // namespace

void DebugOverlay::readDisplayChoices() {
    if (display_choices_read_) return;
    display_choices_read_ = true;
    std::ifstream file(kDisplayFile);
    for (std::string line; std::getline(file, line);) {
        if (line.starts_with(kArteNamesOff)) setTrainingChoice(TrainingOption::ArteNames, 0);
    }
}

void DebugOverlay::saveDisplayChoices() {
    std::ofstream file(kDisplayFile);
    file << "# What the Training settings show in every match\n";
    if (!trainingShows(TrainingOption::ArteNames)) file << kArteNamesOff << "\n";
}

bool DebugOverlay::updateRoundsPrompt() {
    if (!rounds_prompt_) return false;
    const std::array<SelectSample, 2> samples = sampleSelectPads();
    for (std::uint32_t port = 0; port < 2; ++port) {
        for (const SelectAction action : local_vs_inputs_[port].update(samples[port], SelectInput::Clock::now())) {
            if (action == SelectAction::Up || action == SelectAction::Down) {
                *rounds_prompt_ ^= 1;
            } else if (action == SelectAction::Back) {
                logInfo("LOCALVS: left from the rounds prompt");
                rounds_prompt_.reset();
                closeLocalVs();
                return true;
            } else if (action == SelectAction::Accept) {
                local_vs_rounds_to_win_ = *rounds_prompt_ == 1 ? 2u : 3u;
                logInfo("LOCALVS: best of {}", local_vs_rounds_to_win_ * 2 - 1);
                rounds_prompt_.reset();
                local_vs_inputs_ = {};  // the button that answered acts on the fighters only after a new press
                return false;
            }
        }
    }
    const DialogButtons buttons = dialogButtons();
    drawRoundsPrompt(*rounds_prompt_, padButtonName(buttons.enter), padButtonName(buttons.back), local_vs_fonts_);
    return true;
}

bool DebugOverlay::updateLocalVsRules() {
    if (!local_vs_rules_) return false;
    const std::array<SelectSample, 2> samples = sampleSelectPads();
    std::optional<RulesChoice> choice;
    for (std::uint32_t port = 0; port < 2 && !choice; ++port) {
        for (const SelectAction action : local_vs_inputs_[port].update(samples[port], SelectInput::Clock::now())) {
            choice = local_vs_rules_->apply(action);
            if (choice) break;
        }
    }
    if (choice == RulesChoice::Back) {
        logInfo("LOCALVS: left from the rules");
        closeLocalVs();
        return true;
    }
    if (choice == RulesChoice::Continue) {
        applyLocalVsRules(local_vs_rules_->values());
        local_vs_rules_.reset();
        local_vs_inputs_ = {};  // the button that pressed Continue acts on the character select only after a new press
        return false;
    }
    const DialogButtons buttons = dialogButtons();
    drawLocalVsRules(*local_vs_rules_, padButtonName(buttons.enter), padButtonName(buttons.back), local_vs_fonts_);
    return true;
}

void DebugOverlay::applyLocalVsRules(const LocalVsRuleValues& rules) {
    local_vs_rounds_to_win_ = rules.rounds_to_win;
    setPvpEvenStats(rules.even_stats);
    setPvpHpLimit(0);
    setPvpHpPercent(rules.hp_percent);
    setPvpDamageAuto(rules.damage_percent == kDamageAuto);
    if (rules.damage_percent != kDamageAuto) setPvpDamagePercent(rules.damage_percent);
    setPvpInfiniteTp(rules.infinite_tp);
    setPvpAcLimit(rules.ac_limit);
    logInfo("LOCALVS: rules: best of {}, even stats {}, HP {}%, damage {}%, TP {}, AC {}", rules.rounds_to_win * 2 - 1,
            rules.even_stats ? "on" : "off", rules.hp_percent, rules.damage_percent,
            rules.infinite_tp ? "infinite" : "normal", rules.ac_limit ? "balance" : "chaos");
}

void DebugOverlay::applyLocalVsDefaults() {
    // Full HP, 100% damage, normal TP, the AC limit on, no even stats (RaeveinFG, 2026-12-20). The rounds are asked
    // first: Best of 5 is the default (online is always Best of 5), Best of 3 the short match. The prompt starts on
    // the last answer.
    rounds_prompt_ = local_vs_rounds_to_win_ == 2 ? 1 : 0;
    setPvpEvenStats(false);
    setPvpHpLimit(0);
    setPvpHpPercent(100);
    setPvpDamageAuto(true);
    setPvpInfiniteTp(false);
    setPvpAcLimit(true);
    logInfo("LOCALVS: rules: even stats off, full HP, damage by level, TP normal, AC balance");
}

void DebugOverlay::applyTrainingDefaults() {
    // The opponent and HP recovery stay as the F2 window last left them.
    training_values_.behaviour = static_cast<TrainingBehaviour>(pvpTrainingBehaviour());
    training_values_.recover = static_cast<TrainingRecover>(pvpTrainingRecover());
    training_behaviour_ = training_values_.behaviour;
    // Plain rules to start from: full HP, the Versus damage share, normal TP, the AC limit on. The F2 window changes
    // them in the duel.
    setPvpEvenStats(false);
    setPvpHpLimit(0);
    setPvpHpPercent(100);
    setPvpDamageAuto(true);
    setPvpInfiniteTp(false);
    setPvpAcLimit(true);
    setPvpTrainingRecover(static_cast<std::uint32_t>(training_values_.recover));
    logInfo("TRAINING: opponent {}, recover HP {}", trainingBehaviourName(training_behaviour_),
            trainingRecoverName(training_values_.recover));
}

bool DebugOverlay::updateTrainingSetup() {
    if (!training_setup_) return false;
    const std::array<SelectSample, 2> samples = sampleSelectPads();
    std::optional<RulesChoice> choice;
    for (std::uint32_t port = 0; port < 2 && !choice; ++port) {
        for (const SelectAction action : local_vs_inputs_[port].update(samples[port], SelectInput::Clock::now())) {
            choice = training_setup_->apply(action);
            if (choice) break;
        }
    }
    if (choice == RulesChoice::Back) {
        logInfo("TRAINING: left from the setup");
        training_ = false;
        closeLocalVs();
        return true;
    }
    if (choice == RulesChoice::Continue) {
        training_values_ = training_setup_->values();
        applyTrainingDefaults();
        training_setup_.reset();
        local_vs_inputs_ = {};  // the button that pressed Continue acts on the character select only after a new press
        return false;
    }
    const DialogButtons buttons = dialogButtons();
    drawTrainingSetup(*training_setup_, padButtonName(buttons.enter), padButtonName(buttons.back), local_vs_fonts_);
    return true;
}

void DebugOverlay::checkTrainingShortcuts() {
    // The game's battle menu lets a shortcut make an ally use their arte (RaeveinFG, 2026-12-20). A duel has no
    // ally, so such a slot does nothing; tell the player. Ludger's sets are per weapon and written only by the arte
    // page, so only the active set is read. Type words other than 0 and the fighter's own id count as foreign;
    // every change is logged with its words so the ally encoding can be confirmed.
    const auto now = std::chrono::steady_clock::now();
    if (now - training_shortcut_checked_ < std::chrono::milliseconds(500)) return;
    training_shortcut_checked_ = now;
    constexpr std::array<const char*, 4> kStick = {"Up", "Left", "Right", "Down"};
    std::array<std::uint32_t, 16> words{};
    std::optional<std::string> warning;
    for (std::uint32_t half = 0; half < 2; ++half) {
        const std::uint32_t base = kActiveArteSet + 4 + half * kL1Offset;
        const auto types = readCharacterWords(training_p1_character_, base + kStickTypes, 4);
        const auto ids = readCharacterWords(training_p1_character_, base + kStickIds, 4);
        if (!types || !ids) return;
        for (std::size_t i = 0; i < 4 && i < types->size() && i < ids->size(); ++i) {
            words[half * 8 + i] = (*types)[i];
            words[half * 8 + 4 + i] = (*ids)[i];
            if (!warning && (*types)[i] != 0u && (*types)[i] != training_p1_character_) {
                warning = std::format("{}Right stick {} is set to an ally's arte: it does nothing in a duel",
                                      half == 1 ? "L1 + " : "", kStick[i]);
            }
        }
    }
    if (words != training_shortcut_words_) {
        training_shortcut_words_ = words;
        logInfo("TRAINING: shortcuts types {:x} {:x} {:x} {:x} ids {:x} {:x} {:x} {:x} / L1 types {:x} {:x} {:x} {:x} "
                "ids {:x} {:x} {:x} {:x}",
                words[0], words[1], words[2], words[3], words[4], words[5], words[6], words[7], words[8], words[9],
                words[10], words[11], words[12], words[13], words[14], words[15]);
    }
    training_shortcut_warning_ = std::move(warning);
}

void DebugOverlay::applyTrainingStrategy(bool run_away) {
    // Run away: the opponent's third Strategy category (record +0x4680; +0x4678 holds eight, one per category) set
    // to "Be Careful" (18: keep your distance below 75% HP; snapshot diff, RaeveinFG, 2026-12-20). The player's own
    // choice is put back when the option changes or the duel ends, so the save keeps it.
    constexpr std::uint32_t kStrategyDistance = 0x4680;
    constexpr std::uint32_t kBeCareful = 18;
    const std::uint32_t record = recordOfPlayer(1, training_p2_character_);
    if (run_away && !training_strategy_saved_) {
        const auto words = readCharacterWords(record, kStrategyDistance, 1);
        if (!words || words->empty()) return;
        training_strategy_saved_ = (*words)[0];
        const std::array<std::pair<std::uint32_t, std::uint32_t>, 1> fields{{{kStrategyDistance, kBeCareful}}};
        writeCharacterFields(record, fields, false);
        logInfo("TRAINING: run away, Strategy {} -> {}", *training_strategy_saved_, kBeCareful);
    } else if (!run_away && training_strategy_saved_) {
        const std::array<std::pair<std::uint32_t, std::uint32_t>, 1> fields{
                {{kStrategyDistance, *training_strategy_saved_}}};
        writeCharacterFields(record, fields, false);
        logInfo("TRAINING: Strategy back to {}", *training_strategy_saved_);
        training_strategy_saved_.reset();
    }
}

void DebugOverlay::updateTrainingInput() {
    // F7, L3 + R3 or the pad's touchpad click.
    const bool reset = training_reset_.exchange(false, std::memory_order_relaxed) | takePvpTrainingReset();
    const bool artes = takePvpTrainingArtesMenu();
    if (versus_duel_ && pvpTrainingTogether()) updateTrainingTogether(reset);
    if (!training_duel_) return;
    if (artes) openArtesInFight();
    checkTrainingShortcuts();
    if (reset) {
        resetTraining();
        logInfo("TRAINING: both back at their starts");
    }
    // The F2 window's Opponent row changed it (CPU moves the opponent to controller index 3 from the next actor
    // update on).
    if (const auto wanted = static_cast<TrainingBehaviour>(pvpTrainingBehaviour()); wanted != training_behaviour_) {
        training_behaviour_ = wanted;
        setPadScriptOn(1, 0, 0);
        setPadScriptStick(1, std::nullopt);
        noteTraining({});  // the line itself names the opponent
        logInfo("TRAINING: opponent -> {}", trainingBehaviourName(training_behaviour_));
    }
    applyTrainingStrategy(versus_duel_ && training_behaviour_ == TrainingBehaviour::RunAway);
    if (!versus_duel_) {
        training_duel_ = false;
        training_ = false;  // the Local VS key opens Local VS again, not training
        setPvpTraining(false, kTrainingStand);
        endTrainingDummy();
        setPadScriptOn(1, 0, 0);
        setPadScriptStick(1, std::nullopt);
        logInfo("TRAINING: duel over, player 2's port given back");
        return;
    }
    // The dummy: the port counts as plugged in without a controller, and the game's pad read fills in what the dummy
    // does (core/training_dummy.h).
    if (training_behaviour_ == TrainingBehaviour::Stand) setPadScriptHeld(1, 0, 0);
    // CPU and Run away: controller index 3, the game's AI plays the opponent. Player 2: no script, controller 2.
}

void DebugOverlay::openLocalVsSelect() {
    // Not during a battle: Ready would queue a second battle on top of the running one, and the game
    // freezes in the battle transition.
    local_vs_.emplace();
    local_vs_->setWeapons(loadLocalVsWeapons());
    local_vs_->setCostumes(loadLocalVsCostumes());
    local_vs_->setYuriAvailable(yuriAvailable());
    const std::span<const GuestFighter> guests = loadedGuests();
    std::vector<std::string> names;
    // Online there is only Yuri, who comes first when there are two.
    for (const GuestFighter& guest : guests.first(online_ ? 1 : guests.size())) names.push_back(guest.name);
    local_vs_->setGuestNames(std::move(names));
    if (!online_ && !online_waiting_) {
        std::vector<OtherGuest> others;
        for (GuestFighter& guest : guestFighters()) {
            if (std::ranges::find(guests, guest.id, &GuestFighter::id) == guests.end())
                others.push_back({.id = std::move(guest.id), .name = std::move(guest.name)});
        }
        local_vs_->setOtherGuests(std::move(others));
    }
    for (std::size_t guest = 0; guest < guests.size(); ++guest) {
        local_vs_->setInputChoice(guests[guest].dpad_controls, guest);
        std::vector<WeaponOption> swords;
        for (YuriSword& sword : readYuriSwords(guest))
            swords.push_back({.number = sword.number, .name = std::move(sword.name)});
        local_vs_->setYuriSwords(std::move(swords), guest);
    }
    local_vs_inputs_ = {};  // buttons still down from the game act only after a new press
    local_vs_status_.clear();
    if (training_) {
        // Training goes straight to the fighters (RaeveinFG, 2026-12-20): the opponent and HP recovery are
        // set in the duel's F2 window, starting from the last values used.
        applyTrainingDefaults();
    } else {
        // Local VS goes straight to the fighters too: the character versions decide stats, TP and AC now.
        applyLocalVsDefaults();
    }
    local_vs_open_.store(true, std::memory_order_relaxed);
    setPadHeldByOverlay(true);
    if (online_) openOnline();
}

int DebugOverlay::selectPlayer(std::uint32_t port) const {
    if (!online_lobby_) return static_cast<int>(port);
    return port == 0 ? online_lobby_->self() : -1;
}

void DebugOverlay::updateFieldSelect() {
    // Select held in the field (cellPadGetData asks): the Versus menu opens as with F6. Ignored in a battle or while a
    // Versus screen is already up. Players open it on the title only (see gameModeFixed()).
    if (!gameModeFixed() || !takeVersusMenuRequest()) return;
    if (!versusMode() || pvpInBattle() || local_vs_ || field_entry_ || versus_duel_) return;
    local_vs_toggle_.store(true, std::memory_order_relaxed);
    logInfo("VERSUS: Select held in the field, Versus menu");
}

void DebugOverlay::updateFieldHold() {
    if (!versus_duel_ && (local_vs_ || field_entry_) && pvpInBattle()) {
        // An enemy had touched the party just before the page opened. A duel started from the page now would run inside
        // that battle.
        logInfo("VERSUS: a battle on the field began, the page closes");
        if (online_ || online_waiting_) closeOnline();
        field_entry_ = false;
        field_entry_picked_ = false;
        closeLocalVs();
        leaveVersus("a battle of the story began");
    }
    // Also from the end of a duel until the party is complete again and the page is back.
    const bool in_versus = versusMode() && !gameModeFixed();
    tox2HoldField(in_versus || localVsOpen() || versus_duel_ || after_duel_ != After::Field || forfeit_return_ ||
                  party_restore_pending_);
}

void DebugOverlay::updateLocalVs() {
    // After a forfeit the players go back to the fighter select once the field is back (2026-12-20).
    if (forfeit_return_ && !local_vs_ && !versus_duel_ && versusMode() && !pvpInBattle()) {
        forfeit_return_ = false;
        logInfo("LOCALVS: back to the fighter select after the forfeit");
        openLocalVsSelect();
    }
    // The party is put back some seconds after the battle, and the next match changes it again.
    if (after_duel_ != After::Field && !local_vs_ && !versus_duel_ && !party_restore_pending_ && !pvpInBattle()) {
        const bool same_training = std::exchange(after_duel_, After::Field) == After::Training;
        if (online_waiting_) endWaiting();
        training_ = same_training;
        openLocalVsSelect();
        for (int player = 0; same_training && player < 2; ++player) {
            PlayerPick pick = training_picks_[static_cast<std::size_t>(player)];
            pick.ready = false;
            pick.row = SelectRow::Character;
            local_vs_->setPick(player, pick);
        }
    }
    if (local_vs_toggle_.exchange(false, std::memory_order_relaxed)) {
        if (local_vs_) {
            if (online_ || online_waiting_) closeOnline();
            closeLocalVs();
        } else if (field_entry_) {
            // F6 again while the field menu is up closes it.
            field_entry_ = false;
            local_vs_open_.store(false, std::memory_order_relaxed);
            leaveVersus("F6 in its menu");
        } else if (versus_duel_) {
            // The duel may still be loading, when there is no battle yet.
            local_vs_open_.store(false, std::memory_order_relaxed);
        } else if (versusMode() && !pvpInBattle() && !field_entry_picked_ && (gameModeFixed() || versus_on_field_)) {
            // F6 in the field: the Versus menu first (Local VS or Training), drawn by updateVersusEntry.
            field_entry_ = true;
            local_vs_open_.store(true, std::memory_order_relaxed);
        } else if (versusMode() && !pvpInBattle() && field_entry_picked_) {
            field_entry_picked_ = false;
            openLocalVsSelect();
        } else {
            local_vs_open_.store(false, std::memory_order_relaxed);
        }
    }
    if (!local_vs_) return;
    if (updateTrainingSetup()) return;
    pollArteCatalog();
    if (updateOnline()) return;
    if (updateQuestionPage(true)) return;
    if (updateRoundsPrompt()) return;
    if (updateLocalVsRules()) return;
    if (updateArteSelect()) return;

    // Each pad drives its own half: port 0 is P1, port 1 is P2 (--multi-pad order). The game sees neither while
    // the screen is up.
    const std::array<SelectSample, 2> samples = sampleSelectPads();
    for (std::uint32_t port = 0; port < 2; ++port) {
        for (const SelectAction action : local_vs_inputs_[port].update(samples[port], SelectInput::Clock::now())) {
            if (!training_) {
                if (const int player = selectPlayer(port); player >= 0) local_vs_->apply(player, action);
                continue;
            }
            // Training: either pad picks player 1's fighter, then the opponent. Back on the opponent's top row
            // takes player 1 out of ready instead of leaving the screen.
            const PlayerPick& opponent = local_vs_->pick(1);
            if (!local_vs_->pick(0).ready) {
                local_vs_->apply(0, action);
            } else if (action == SelectAction::Back && !opponent.ready && opponent.row == SelectRow::Character) {
                local_vs_->apply(0, action);
            } else {
                local_vs_->apply(1, action);
            }
        }
    }

    if (const OtherGuest* other = local_vs_->restartFor()) {
        logInfo("LOCALVS: starting again with {}", other->name);
        const std::string name = other->name;
        if (!chooseGuestForNextStart(other->id))
            local_vs_status_ = std::format("{} could not be chosen: {} cannot be written.", name, kGuestChoice);
        else if (!restartProgram())
            local_vs_status_ = std::format("Close the game and start it again to play with {}.", name);
        local_vs_->forgetRestart();
    }

    if (local_vs_->cancelled()) {
        // Back from the top row returns to the rules; the picks are kept for when the players come back.
        local_vs_->resume();
        if (online_) {
            logInfo("ONLINE: left the lobby");
            leaveOnlineLobby(std::nullopt);
        } else if (online_waiting_) {
            logInfo("ONLINE: no training, back to the players");
            endWaiting();
            openLocalVsSelect();
        } else if (training_) {
            // No setup screen before the fighters: Back from the top row leaves Training.
            logInfo("TRAINING: left from the fighter select");
            training_ = false;
            closeLocalVs();
        } else {
            // Back from the top row returns to the rounds prompt; Back there leaves Local VS.
            logInfo("LOCALVS: back to the rounds prompt");
            rounds_prompt_ = local_vs_rounds_to_win_ == 2 ? 1 : 0;
        }
        local_vs_inputs_ = {};
        return;
    }
    if (!online_) local_vs_->tick(LocalVsModel::Clock::now());
    if (!online_ && local_vs_->started()) {
        // The artes are set between the fighters and the match (Training too: P1 sets theirs, RaeveinFG).
        if (!artes_chosen_ && openArteSelect(*local_vs_)) return;
        if (const std::optional<std::string> error = applyLocalVsPicks(*local_vs_)) {
            // Keep the picks; both players stay on the screen, no longer ready, and can try again.
            local_vs_status_ = *error;
            local_vs_->unready();
            artes_chosen_.reset();
        } else {
            writeChosenArtes();
            if (versusMode()) startVersusDuel();
            closeLocalVs();
            return;
        }
    }
    const DialogButtons buttons = dialogButtons();
    std::optional<OnlineSelectInfo> online;
    if (online_lobby_) {
        online = OnlineSelectInfo{.player = online_lobby_->self(), .line = onlineLineText(), .names = onlineNames()};
    }
    drawLocalVsScreen(*local_vs_, training_ || online_training_ ? 0u : local_vs_rounds_to_win_, local_vs_status_,
                      padButtonName(buttons.enter), padButtonName(buttons.back), local_vs_fonts_,
                      online ? &*online : nullptr);
}

void DebugOverlay::startVersusDuel(std::uint64_t seed) {
    // Straight into the duel: the game's own start-battle command takes the fighters to the arena, and the match starts
    // there by itself. The HUD keeps the renderer drawing through the load.
    // A new duel starts from nothing: no match or score left from the last one.
    endPvpMatch();
    resetPvpScore();
    flee_finished_seen_ = false;
    party_restore_pending_ = trimLocalVsParty();
    party_battle_seen_ = false;
    party_battle_gone_since_.reset();
    // TOX2_FIXED_LOCAL_VS=1 (tests): a duel on one PC that runs by its own frames, as an online one does.
    if (online_ || std::getenv("TOX2_FIXED_LOCAL_VS") != nullptr) {  // NOLINT(concurrency-mt-unsafe): only read
        startFixedFight(seed);
        chooseFightSong(local_vs_->costumePacks(), seed);
    } else {
        chooseFightSong(local_vs_->costumePacks());
    }
    online_duel_ = online_;
    after_duel_ = After::Field;
    if (training_) training_picks_ = {local_vs_->pick(0), local_vs_->pick(1)};
    if (online_waiting_) online_pick_ = local_vs_->pick(0);  // a match from here on starts with the same fighter
    requestBattle(kLocalVsBattle);
    setPvpLocalVsBattle(true);
    // The arena's enemy is frozen and its logic position (hits, lock-on) kept below the arena from its first frame; the
    // match would do both only a second later.
    setPvpFreeze(true);
    setPvpHideEnemies(true);
    // Local VS rounds restart from the start positions, so the winner does not need to back off; the trainer keeps its
    // own setting.
    setPvpBackOff(false);
    versus_duel_ = true;
    forgetLastDuel();
    setPvpLocalVsDuel(true);
    if (online_) {
        setPvpTraining(online_training_, kTrainingHuman, online_training_);
    } else {
        setPvpTraining(training_, static_cast<std::uint32_t>(training_behaviour_));
    }
    training_duel_ = training_;
    training_switched_at_.reset();
    training_p1_character_ = local_vs_->pick(0).character;
    training_p2_character_ = local_vs_->pick(1).character;
    training_shortcut_warning_.reset();
    versus_duel_seen_ = false;
    resetVersusTopBar();
    beginMatchFlow(pvpTraining(), local_vs_rounds_to_win_);
    hud_visible_.store(true, std::memory_order_relaxed);
}

void DebugOverlay::finishVersusDuel() {
    versus_duel_ = false;
    setPvpLocalVsDuel(false);
    putStoryLooksBack();
    versus_duel_gone_since_.reset();
    endMatchFlow();
    endPvpMatch();
    resetPvpScore();
    hud_visible_.store(false, std::memory_order_relaxed);
    noteFightOver();
    if (fixedFight()) endFixedFight();
    if (pvpTrainingTogether()) endTrainingTogether();
    if (online_duel_ || online_waiting_) after_duel_ = After::Online;
    online_duel_ = false;
}

void DebugOverlay::record(VkCommandBuffer cmd, const Presenter::Target& target) {
    if (failed()) return;
    if (!initialized_.load(std::memory_order_acquire)) {
        if (target.view == VK_NULL_HANDLE || !initialize(target)) return;
    } else if (target.format != color_format_) {
        logOnce("overlay-format", "tox2: overlay: surface format changed, overlay skipped for that image");
        return;
    }

    const auto now = FrameStatsHistory::Clock::now();
    state_.refresh(sources_, now);

    ImGuiContextScope scope(imgui_);
    updateFaces(cmd);
    ImGuiIO& io = ImGui::GetIO();
    if (overlay_platform::usesPointCoordinates()) {
        io.DisplaySize = ImVec2(static_cast<float>(target.width) / scale_, static_cast<float>(target.height) / scale_);
        io.DisplayFramebufferScale = ImVec2(scale_, scale_);
    } else {
        io.DisplaySize = ImVec2(static_cast<float>(target.width), static_cast<float>(target.height));
    }
    // The platform backend's NewFrame is not used: the Win32 one's key workaround calls GetKeyState on the
    // calling thread, which would report every key up here and release Shift and Ctrl each frame.
    io.DeltaTime = last_frame_time_.time_since_epoch().count() == 0
                           ? kFirstDeltaTime
                           : std::clamp(std::chrono::duration<float>(now - last_frame_time_).count(), kMinDeltaTime,
                                        kMaxDeltaTime);
    last_frame_time_ = now;

    // The match state is changed here, on the renderer's thread, where the PvP window changes it too.
    if (match_toggle_.exchange(false, std::memory_order_relaxed)) togglePvpMatch();
    if (party_restore_pending_) {
        // The game loads the field right after the battle. Nothing is changed before that is done, or the leader could
        // get half of his files from Yuri and half from Ludger. The Versus menu comes up right after it, so it should
        // not take longer than it has to (RaeveinFG, 2026-12-28, who held Select and saw nothing).
        constexpr auto kFieldLoaded = std::chrono::seconds(5);
        const auto clock_now = std::chrono::steady_clock::now();
        if (pvpInBattle()) {
            party_battle_seen_ = true;
            party_battle_gone_since_.reset();
        } else if (party_battle_seen_ && !versus_duel_) {  // after the duel's own 2 s check
            if (!party_battle_gone_since_) party_battle_gone_since_ = clock_now;
            // Asked anew for a while: right after the battle its last state could still be there.
            constexpr auto kLeaving = std::chrono::seconds(1);
            if (clock_now - *party_battle_gone_since_ < kLeaving) awaitField(versus_from_title_);
            const bool loaded = fieldIsThere() || clock_now - *party_battle_gone_since_ >= kFieldLoaded;
            if (loaded && yuriFilesIdle()) {
                restoreLocalVsParty();
                party_restore_pending_ = false;
            }
        }
    }
    if (versus_duel_) {
        // The battle counts as over once the fighters are gone for a while. The battle menu also hides them (the
        // actors stop while it is open), and setting up artes there can take minutes, so without a declined
        // rematch (whose flee is the only way a Versus battle ends) the wait is long. While the flee runs it is
        // never over by this check. The match settings stay out of the field afterwards: they belong before the
        // battle.
        const auto kOver = match_leaving_ ? std::chrono::seconds(10) : std::chrono::seconds(900);
        const auto clock_now = std::chrono::steady_clock::now();
        // A finished flee ends the Versus battle as soon as the battle is gone, without the 10 s wait: a field battle
        // that starts right after (the leader landed near enemies) is then a normal one, with its menu, not the duel.
        // Ending it while the battle still ran (at the full flee bar) made player 2 an ally and woke the arena's
        // enemy (2026-12-20).
        // Training keeps the battle menu, so its flee is the player's own; it ends the duel the same way (2026-12-20:
        // without this the duel stayed on for 15 minutes and Select in the field did nothing).
        if (takePvpFleeFinished() && (match_leaving_ || training_)) flee_finished_seen_ = true;
        if (flee_finished_seen_ && !pvpInBattle()) {
            logInfo("LOCALVS: the flee finished and the battle is gone, the Versus battle is over");
            flee_finished_seen_ = false;
            flee_started_.reset();
            releaseFleePads();
            finishVersusDuel();
        } else if (pvpInBattle() || flee_started_) {
            if (pvpInBattle()) versus_duel_seen_ = true;
            versus_duel_gone_since_.reset();
        } else if (versus_duel_seen_) {
            if (!versus_duel_gone_since_) versus_duel_gone_since_ = clock_now;
            if (clock_now - *versus_duel_gone_since_ >= kOver) finishVersusDuel();
        }
    }
    updateMatch();
    updateTrainingInput();
    updateFlee();
    updateTransformBlock();
    if (takePvpHudWanted()) hud_visible_.store(true, std::memory_order_relaxed);

    // The HUD takes mouse input too, so ImGui has to count as focused while only the HUD is up.
    const bool focused = anyVisible() || hudVisible();
    if (focused != hud_focus_) {
        hud_focus_ = focused;
        io.AddFocusEvent(focused);
    }

    ImGui_ImplVulkan_NewFrame();
    ImGui::NewFrame();
    updateStartHint();
    updateVersusEntry();
    updateFieldSelect();
    updateOnlineWaiting();
    updateLocalVs();
    if (versusFieldIsBare()) {
        // At once, so that the field does not show for a frame between two pages.
        openVersusMenuOnField();
        updateVersusEntry();
    }
    if (versus_on_field_ && localVsOpen()) keepStory();  // before F2 or a match changes anything
    updateFieldHold();
    updateTrainingPage();
    const bool covered = updateCover();
    if (!covered) drawRoster();
    if (visible()) drawOverlayWindow(state_, sources_);
    if (pvpVisible()) {
        if (versusMode()) {
            drawPvpWindow();
        } else {
            drawTrainerWindow();
        }
    }
    if (covered) {
        // Nothing of the duel shows any more.
    } else if (versus_duel_) {
        // Only the duel's own bar, and not while the battle menu, which training has, hides the fighters.
        if (versus_duel_seen_ && pvpInBattle()) {
            if (!mysticSceneShown()) {
                drawMatch();
                drawArteCalls();
                drawTrainingHud();
            } else if (cutInFrame() < 0.0f && waitIsWorthANotice()) {
                drawNotice("Waiting for the other player...");
            }
            if (cutInFrame() >= 0.0f) drawCutIn(cutInGuest(), cutInFrame(), cutInScene());
        } else if (versus_duel_seen_ && training_duel_) {
            drawQuestionPlate(true);
        }
    } else if (hudVisible()) {
        drawPvpHud(state_);
    }
    ImGui::Render();

    VkRenderingAttachmentInfo color{};
    color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    color.imageView = target.view;
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo rendering{};
    rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    rendering.renderArea = {{0, 0}, {target.width, target.height}};
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &color;
    vkCmdBeginRendering(cmd, &rendering);
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmd);
    vkCmdEndRendering(cmd);
}

void DebugOverlay::destroyFaces() {
    setVersusFaces(0, 0, 0);
    setMenuArt(0, 0, 0);
    if (faces_descriptor_ != VK_NULL_HANDLE) ImGui_ImplVulkan_RemoveTexture(faces_descriptor_);
    faces_descriptor_ = VK_NULL_HANDLE;
    if (faces_view_ != VK_NULL_HANDLE) vkDestroyImageView(context_.device(), faces_view_, nullptr);
    faces_view_ = VK_NULL_HANDLE;
    if (faces_sampler_ != VK_NULL_HANDLE) vkDestroySampler(context_.device(), faces_sampler_, nullptr);
    faces_sampler_ = VK_NULL_HANDLE;
    if (faces_image_ != VK_NULL_HANDLE) vmaDestroyImage(context_.allocator(), faces_image_, faces_allocation_);
    faces_image_ = VK_NULL_HANDLE;
    faces_allocation_ = nullptr;
    if (faces_staging_ != VK_NULL_HANDLE)
        vmaDestroyBuffer(context_.allocator(), faces_staging_, faces_staging_allocation_);
    faces_staging_ = VK_NULL_HANDLE;
    faces_staging_allocation_ = nullptr;
}

void DebugOverlay::updateFaces(VkCommandBuffer cmd) {
    if (faces_staging_ != VK_NULL_HANDLE && ++faces_staging_records_ > RsxRenderer::kFramesInFlight + 1) {
        vmaDestroyBuffer(context_.allocator(), faces_staging_, faces_staging_allocation_);
        faces_staging_ = VK_NULL_HANDLE;
        faces_staging_allocation_ = nullptr;
    }
    if (!faces_started_) {
        // The VFS is set up before the guest runs, so the install can be found by the time the overlay draws.
        const auto usrdir = gameUsrdir();
        faces_started_ = true;
        if (!usrdir) {
            logInfo("tox2: faces: no game install found, the HUD shows player tags");
            return;
        }
        faces_loading_ = std::async(
                std::launch::async, [dir = *usrdir, letters = names_codes_]() -> std::optional<LoadedPictures> {
                    std::optional<FaceAtlas> atlas = loadFaceAtlas(dir);
                    if (!atlas) atlas = FaceAtlas{.width = kFaceAtlasWidth, .height = 0, .rgba = {}, .present = 0};
                    const std::span<const GuestFighter> guests = loadedGuests();
                    const auto read = [&guests](std::size_t guest, const char* name) {
                        return readGuestFile(guests[guest], name);
                    };
                    for (std::size_t guest = 0; atlas->height == kFaceHeight && guest < guests.size(); ++guest) {
                        const std::vector<std::uint8_t> png = read(guest, kYuriPortrait);
                        const auto picture = png.empty() ? std::nullopt : decodePngRgba8(png);
                        if (picture && replaceFace(*atlas, static_cast<int>(guestFace(guest)) - 1, *picture)) {
                            logInfo("tox2: faces: {}'s portrait read", guests[guest].name);
                        }
                    }
                    const bool art = appendVersusHudArt(*atlas);
                    for (std::size_t guest = 0; guest < guests.size(); ++guest) {
                        const std::vector<std::uint8_t> png = read(guest, kYuriSwordPictures);
                        constexpr std::uint32_t kMaxSide = 8192;  // 29 weapons of a guest are 5,916 high
                        const auto pictures = png.empty() ? std::nullopt : decodePngRgba8(png, kMaxSide);
                        if (pictures && appendYuriSwords(*atlas, *pictures, guest)) {
                            logInfo("tox2: faces: pictures of {} swords for {} read",
                                    pictures->height / guests[guest].sword_picture_height, guests[guest].name);
                        }
                    }
                    // The mark looks the same whoever has the link, so the first guest with pictures of it is enough.
                    for (std::size_t guest = 0; guest < guests.size(); ++guest) {
                        const std::vector<std::uint8_t> png = read(guest, kChaseMarkPictures);
                        const auto pictures = png.empty() ? std::nullopt : decodePngRgba8(png, 2048);
                        if (!pictures || !appendChaseMark(*atlas, *pictures)) continue;
                        logInfo("tox2: faces: the chase's mark for {} read", guests[guest].name);
                        break;
                    }
                    for (std::size_t guest = 0; guest < guests.size(); ++guest) {
                        const std::vector<std::uint8_t> png = read(guest, kCutInPicture);
                        const auto picture = png.empty() ? std::nullopt : decodePngRgba8(png, 8192);
                        std::istringstream list = openGuestText(guests[guest], kCutInList);
                        if (!picture || !list) continue;
                        appendCutIn(*atlas, *picture, readCutIn(list), guest);
                        logInfo("tox2: faces: the cut-in of {} read", guests[guest].name);
                    }
                    // One counter for everybody who has it, too.
                    const auto counts = std::ranges::find(guests, true, &GuestFighter::tc_gauge);
                    if (counts != guests.end()) {
                        if (const auto sheet = readTcPictures(counts->folder())) appendTcCounter(*atlas, *sheet);
                    }
                    // Last, so that the atlas has its full width.
                    std::optional<MenuArtSet> menu = appendMenuArt(*atlas, dir, letters);
                    if (atlas->present == 0 && !art && !menu) return std::nullopt;
                    return LoadedPictures{.atlas = std::move(*atlas), .menu = std::move(menu)};
                });
        return;
    }
    if (!faces_loading_.valid() || faces_loading_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        return;
    }
    std::optional<LoadedPictures> loaded = faces_loading_.get();
    if (!loaded) {
        logInfo("tox2: faces: the portraits could not be read, the HUD shows player tags");
        return;
    }
    const FaceAtlas* const atlas = &loaded->atlas;

    VkImageCreateInfo image_info{};
    image_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    image_info.imageType = VK_IMAGE_TYPE_2D;
    image_info.format = VK_FORMAT_R8G8B8A8_UNORM;
    image_info.extent = {atlas->width, atlas->height, 1};
    image_info.mipLevels = 1;
    image_info.arrayLayers = 1;
    image_info.samples = VK_SAMPLE_COUNT_1_BIT;
    image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    image_info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VmaAllocationCreateInfo image_alloc{};
    image_alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    VkBufferCreateInfo buffer_info{};
    buffer_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    buffer_info.size = atlas->rgba.size();
    buffer_info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    VmaAllocationCreateInfo buffer_alloc{};
    buffer_alloc.usage = VMA_MEMORY_USAGE_AUTO;
    buffer_alloc.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo mapped{};
    VkSamplerCreateInfo sampler_info{};
    sampler_info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sampler_info.magFilter = VK_FILTER_LINEAR;
    sampler_info.minFilter = VK_FILTER_LINEAR;
    sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler_info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler_info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    bool ok = vmaCreateImage(context_.allocator(), &image_info, &image_alloc, &faces_image_, &faces_allocation_,
                             nullptr) == VK_SUCCESS;
    if (!ok) faces_image_ = VK_NULL_HANDLE;
    if (ok) {
        VkImageViewCreateInfo view_info{};
        view_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view_info.image = faces_image_;
        view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view_info.format = VK_FORMAT_R8G8B8A8_UNORM;
        view_info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        ok = vkCreateImageView(context_.device(), &view_info, nullptr, &faces_view_) == VK_SUCCESS;
        if (!ok) faces_view_ = VK_NULL_HANDLE;  // not guaranteed to be reset on failure
    }
    if (ok) {
        ok = vkCreateSampler(context_.device(), &sampler_info, nullptr, &faces_sampler_) == VK_SUCCESS;
        if (!ok) faces_sampler_ = VK_NULL_HANDLE;
    }
    if (ok) {
        ok = vmaCreateBuffer(context_.allocator(), &buffer_info, &buffer_alloc, &faces_staging_,
                             &faces_staging_allocation_, &mapped) == VK_SUCCESS &&
             mapped.pMappedData != nullptr;
    }
    if (ok) {
        std::memcpy(mapped.pMappedData, atlas->rgba.data(), atlas->rgba.size());
        vmaFlushAllocation(context_.allocator(), faces_staging_allocation_, 0, VK_WHOLE_SIZE);
        g_first_vk_error.store(VK_SUCCESS);
        faces_descriptor_ =
                ImGui_ImplVulkan_AddTexture(faces_sampler_, faces_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        ok = g_first_vk_error.load() == VK_SUCCESS;
        if (!ok) faces_descriptor_ = VK_NULL_HANDLE;  // the allocation failed, so there is no set to free
    }
    if (!ok) {
        logWarn("tox2: faces: the face texture could not be created, the HUD shows player tags");
        destroyFaces();
        return;
    }

    auto barrier = [&](VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access, VkPipelineStageFlags2 dst_stage,
                       VkAccessFlags2 dst_access, VkImageLayout from, VkImageLayout to) {
        VkImageMemoryBarrier2 info{};
        info.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        info.srcStageMask = src_stage;
        info.srcAccessMask = src_access;
        info.dstStageMask = dst_stage;
        info.dstAccessMask = dst_access;
        info.oldLayout = from;
        info.newLayout = to;
        info.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        info.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        info.image = faces_image_;
        info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkDependencyInfo dependency{};
        dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dependency.imageMemoryBarrierCount = 1;
        dependency.pImageMemoryBarriers = &info;
        vkCmdPipelineBarrier2(cmd, &dependency);
    };
    barrier(VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {atlas->width, atlas->height, 1};
    vkCmdCopyBufferToImage(cmd, faces_staging_, faces_image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    barrier(VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    faces_staging_records_ = 0;
    setVersusFaces(reinterpret_cast<std::uint64_t>(faces_descriptor_), atlas->present, atlas->height);
    logInfo("tox2: faces: {} portraits loaded from the game install", std::popcount(atlas->present));
    if (loaded->menu) {
        setMenuArt(reinterpret_cast<std::uint64_t>(faces_descriptor_), atlas->width, atlas->height,
                   std::move(*loaded->menu));
        logInfo("tox2: menus: the game's own menu pieces read, the pictures take {} x {}", atlas->width, atlas->height);
    } else {
        logInfo("tox2: menus: the game's own menu pieces could not be read, the Versus pages keep their panels");
    }
}

}  // namespace tox2
