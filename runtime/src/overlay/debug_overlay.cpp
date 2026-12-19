#include "overlay/debug_overlay.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <optional>

#include "core/game_faces.h"
#include "core/game_mode.h"
#include "core/guest_dump.h"
#include "core/threads.h"
#include "core/versus_title.h"
#include "core/log.h"
#include "imgui.h"
#include "imgui_impl_vulkan.h"
#include "overlay/imgui_context.h"
#include "overlay/overlay_panels.h"
#include "overlay/local_vs_screen.h"
#include "overlay/start_screen.h"
#include "hle/hle.h"
#include "hle/save_dialog_model.h"
#include "overlay/overlay_platform.h"
#include "render/vk_renderer.h"

namespace tox2 {

namespace {

constexpr float kBaseFontSize = 13.0f;
// The Local VS screen draws text from 23 to 58 px at 1080p; one large raster keeps it sharp when scaled down.
constexpr float kLocalVsFontPixels = 64.0f;

// A font from the Windows font folder, or null when it is not there.
ImFont* addSystemFont(const char* file, float pixels) {
#ifdef _WIN32
    const char* windir = std::getenv("WINDIR");  // NOLINT(concurrency-mt-unsafe): read once at startup
    if (windir == nullptr) return nullptr;
    const std::filesystem::path path = std::filesystem::path(windir) / "Fonts" / file;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) return nullptr;
    ImFontConfig config;
    config.OversampleH = 1;
    config.OversampleV = 1;
    return ImGui::GetIO().Fonts->AddFontFromFileTTF(path.string().c_str(), pixels, &config);
#else
    (void)file;
    (void)pixels;
    return nullptr;
#endif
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

// The training duel's line under the top bar's round emblem, where the score pips are in Local VS (training has
// none): the opponent's behaviour and the keys, gold for a moment after a change.
void drawTrainingLine(std::string_view behaviour, bool lit) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float u = viewport->Size.y / 900.0f;  // the top bar's unit
    const std::string text = std::format(
            "Opponent: {}   \xc2\xb7   F2: training settings   \xc2\xb7   F7 or touchpad: reset   \xc2\xb7   F8: artes",
            behaviour);
    ImFont* font = ImGui::GetFont();
    const float size = 19.0f * u;
    const ImVec2 extent = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str());
    const ImVec2 at(viewport->Pos.x + (viewport->Size.x - extent.x) * 0.5f,
                    viewport->Pos.y + 150.0f * u - extent.y * 0.5f);
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    const float pad = 10.0f * u;
    draw->AddRectFilled(ImVec2(at.x - pad, at.y - pad * 0.5f),
                        ImVec2(at.x + extent.x + pad, at.y + extent.y + pad * 0.5f), IM_COL32(11, 5, 29, 190),
                        8.0f * u);
    draw->AddText(font, size, at, lit ? IM_COL32(0xfd, 0xe6, 0x8a, 0xff) : IM_COL32(0xe0, 0xf2, 0xfe, 0xff),
                  text.c_str());
}

// Training sets never end: nobody reaches this many round wins.
constexpr std::uint32_t kTrainingRoundsToWin = 99;
// Guard in Xillia 2's default controls: Square (digital2 0x80). Not checked in game yet.
constexpr std::uint16_t kTrainingGuardButton = 0x80;

// The save Local VS loads by itself (its directory name, "BLJS10188_SAVE1_003"), kept next to the executable.
constexpr const char* kLocalVsSaveFile = "localvs-save.txt";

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

// The rules page's starting values: the match settings as they are now, and the Rounds Local VS last played.
LocalVsRuleValues currentLocalVsRules(std::uint32_t rounds_to_win) {
    LocalVsRuleValues values;
    values.rounds_to_win = rounds_to_win;
    values.even_stats = pvpEvenStats();
    values.hp_limit = pvpHpLimit();
    values.damage_percent = pvpDamagePercent();
    values.infinite_tp = pvpInfiniteTp();
    values.ac_limit = pvpAcLimit();
    return values;
}

}  // namespace

DebugOverlay::DebugOverlay(VkContext& context, OverlaySources sources)
    : context_(context), sources_(std::move(sources)) {}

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

MessageRoute DebugOverlay::onWindowMessage(const WindowMessage& message) {
    MessageRoute route;
    const std::optional<KeyMessage> key = overlay_platform::keyOf(message);
    if (key && key->scan_code == kOverlayToggleScanCode) {
        if (key->down && !key->repeat) setVisible(!visible());
        route.withhold_key = true;
        return route;
    }
    if (key && key->scan_code == kPvpWindowToggleScanCode) {
        if (key->down && !key->repeat) setPvpVisible(!pvpVisible());
        route.withhold_key = true;
        return route;
    }
    // While the start screen is up, the arrow keys and W/S move between its cards and Enter or Space picks one;
    // none of them reach the game then.
    if (key && gameModeOpen()) {
        constexpr std::uint32_t kUp = 0xE048, kDown = 0xE050, kW = 0x11, kS = 0x1F;
        constexpr std::uint32_t kEnter = 0x1C, kPadEnter = 0xE01C, kSpace = 0x39;
        const std::uint32_t code = key->scan_code;
        const bool move = code == kUp || code == kDown || code == kW || code == kS;
        const bool pick = code == kEnter || code == kPadEnter || code == kSpace;
        if (move || pick) {
            if (key->down && move) start_move_.store(code == kUp || code == kW ? -1 : 1, std::memory_order_relaxed);
            if (key->down && !key->repeat && pick) start_confirm_.store(true, std::memory_order_relaxed);
            route.withhold_key = true;
            return route;
        }
    }
    // F3 and F5 belong to the PvP mod; in Vanilla they reach the game like any other key.
    if (key && key->scan_code == kPvpMatchToggleScanCode && versusMode()) {
        if (key->down && !key->repeat) {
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
        writeLocalVsSave(lastListLoadPick());
        if (!localVsOpen() && versusMode()) {
            local_vs_open_.store(true, std::memory_order_relaxed);
            local_vs_toggle_.store(true, std::memory_order_relaxed);
        }
    }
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
    // Without the overlay there is no start screen to ask on; the game runs as Versus, as it did before the choice.
    if (gameModeOpen()) {
        setGameMode(GameMode::Versus);
        logInfo("tox2: game mode: Versus (no start screen)");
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
    local_vs_fonts_.regular = addSystemFont("segoeui.ttf", std::round(kLocalVsFontPixels * scale));
    local_vs_fonts_.bold = addSystemFont("segoeuib.ttf", std::round(kLocalVsFontPixels * scale));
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

void DebugOverlay::updateRematch() {
    const auto now = std::chrono::steady_clock::now();
    const std::uint32_t to_win = pvpRoundsToWin();
    const bool decided =
            versus_duel_ && versus_duel_seen_ && pvpRounds() && (pvpScore(0) >= to_win || pvpScore(1) >= to_win);
    if (!decided) {
        set_decided_since_.reset();
        rematch_declined_ = false;
        if (rematch_open_) {
            rematch_open_ = false;
            setPadHeldByOverlay(false);
        }
        return;
    }
    if (!rematch_open_ && !rematch_declined_) {
        // "P1 WINS" stays up alone for a moment before the prompt.
        constexpr auto kResultShown = std::chrono::seconds(2);
        if (!set_decided_since_) set_decided_since_ = now;
        if (now - *set_decided_since_ < kResultShown) return;
        rematch_open_ = true;
        rematch_choice_ = {};
        rematch_locked_ = {};
        rematch_inputs_ = {};  // buttons still down from the fight act only after a new press
        setPadHeldByOverlay(true);
        logInfo("LOCALVS: rematch prompt open");
    }
    if (!rematch_open_) return;
    // Port 0 answers for P1, port 1 for P2; the game sees neither pad while the prompt is up.
    const std::array<SelectSample, 2> samples = sampleSelectPads();
    for (std::uint32_t port = 0; port < 2; ++port) {
        for (const SelectAction action : rematch_inputs_[port].update(samples[port], SelectInput::Clock::now())) {
            if (action == SelectAction::Accept) {
                rematch_locked_[port] = true;
            } else if (action == SelectAction::Back) {
                rematch_locked_[port] = false;
            } else if (!rematch_locked_[port]) {
                rematch_choice_[port] ^= 1;
            }
        }
    }
    if (!rematch_locked_[0] || !rematch_locked_[1]) return;
    if (rematch_choice_[0] == 0 && rematch_choice_[1] == 0) {
        resetPvpScore();
        requestPvpRoundReset();
        requestPvpPlaceBoth();
        requestPvpReviveDowned();  // the last round's loser is still down: no Life Bottle in Local VS
        logInfo("LOCALVS: rematch, both players said yes");
    } else {
        rematch_declined_ = true;
        flee_started_ = std::chrono::steady_clock::now();
        flee_tries_ = 1;
        flee_snaps_ = 0;
        logInfo("LOCALVS: no rematch, leaving the battle");
    }
    rematch_open_ = false;
    setPadHeldByOverlay(false);
}

void DebugOverlay::startRoundIntro() {
    round_phase_ = RoundPhase::Round;
    round_phase_since_ = std::chrono::steady_clock::now();
    if (!round_holds_pad_) {
        round_holds_pad_ = true;
        setPadHeldByOverlay(true);
    }
}

void DebugOverlay::endRoundFlow() {
    round_phase_ = RoundPhase::None;
    setPvpTpHold(false);
    setPadScriptOn(0, 0, 0);
    setPadScriptOn(1, 0, 0);
    if (round_holds_pad_) {
        round_holds_pad_ = false;
        // The rematch prompt holds the pads itself while it is open.
        if (!rematch_open_) setPadHeldByOverlay(false);
    }
}

bool DebugOverlay::playersStanding() const {
    const std::vector<PvpActorInfo> actors = pvpSnapshot();
    for (const std::uint32_t slot : {pvpPlayer1Slot(), pvpPlayer2Slot()}) {
        const auto found = std::find_if(actors.begin(), actors.end(),
                                        [slot](const PvpActorInfo& info) { return !info.enemy && info.slot == slot; });
        if (found == actors.end() || found->hp == 0) return false;
    }
    return true;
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

void DebugOverlay::updateRoundFlow() {
    if (!versus_duel_ || !versus_duel_seen_) {
        if (round_phase_ != RoundPhase::None) endRoundFlow();
        round_score_seen_ = -1;
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    const std::uint32_t to_win = pvpRoundsToWin();
    const int score = static_cast<int>(pvpScore(0) + pvpScore(1));
    const bool decided = pvpScore(0) >= to_win || pvpScore(1) >= to_win;
    if (round_score_seen_ < 0) round_score_seen_ = score;
    if (score > round_score_seen_) {
        // A round went to someone: K.O., and nobody moves until the next round starts. A decided set shows K.O.
        // and then the result and the rematch prompt.
        round_score_seen_ = score;
        round_phase_ = RoundPhase::Ko;
        round_phase_since_ = now;
        if (!decided && !round_holds_pad_) {
            round_holds_pad_ = true;
            setPadHeldByOverlay(true);
        }
    } else if (score < round_score_seen_) {
        // The score went back (rematch): the new set starts with its round 1.
        round_score_seen_ = score;
        startRoundIntro();
    }
    using std::chrono::milliseconds;
    const auto in_phase = now - round_phase_since_;
    // The taunt at "ROUND n" gives TP back: TP stays as it was until the pads are released.
    setPvpTpHold(round_phase_ == RoundPhase::Round || round_phase_ == RoundPhase::Fight);
    switch (round_phase_) {
        case RoundPhase::None: break;
        case RoundPhase::Ko:
            if (decided) {
                if (in_phase >= milliseconds(2000)) endRoundFlow();
            } else if (in_phase >= milliseconds(2000)) {
                // The loser lies until both are back at their starts, then stands up at full HP (as by Recall).
                requestPvpPlaceBoth();
                requestPvpReviveDowned();
                round_phase_ = RoundPhase::StandUp;
                round_phase_since_ = now;
            }
            break;
        case RoundPhase::StandUp:
            if ((in_phase >= milliseconds(1200) && playersStanding()) || in_phase >= milliseconds(6000)) {
                round_phase_ = RoundPhase::Round;
                round_phase_since_ = now;
            }
            break;
        case RoundPhase::Round: {
            // Both fighters taunt (L3, digital1 0x02) at the start of "ROUND n", as a fighting game's intro.
            constexpr std::uint16_t kTaunt = 0x02;
            // It starts a little into the banner, when the stand-up and the move back are done, and is held long enough
            // for the game to read it as a press.
            const bool taunting = in_phase >= milliseconds(400) && in_phase < milliseconds(700);
            if (taunting && !round_taunt_logged_) {
                round_taunt_logged_ = true;
                tox2::logInfo("VERSUS: round intro taunt (L3 on both pads)");
            } else if (!taunting) {
                round_taunt_logged_ = false;
            }
            setPadScriptOn(0, taunting ? kTaunt : 0, 0);
            setPadScriptOn(1, taunting ? kTaunt : 0, 0);
            if (in_phase >= milliseconds(1500)) {
                round_phase_ = RoundPhase::Fight;
                round_phase_since_ = now;
            }
            break;
        }
        case RoundPhase::Fight:
            if (in_phase >= milliseconds(800)) endRoundFlow();
            break;
    }
}

const char* DebugOverlay::roundBanner() {
    switch (round_phase_) {
        case RoundPhase::Ko:
        case RoundPhase::StandUp: return "K.O.";
        case RoundPhase::Round:
            round_banner_ = std::format("ROUND {}", round_score_seen_ + 1);
            return round_banner_.c_str();
        case RoundPhase::Fight: return "FIGHT!";
        case RoundPhase::None: break;
    }
    return nullptr;
}

void DebugOverlay::updateTitleLoad() {
    if (!title_load_started_) return;
    using std::chrono::milliseconds;
    const auto at = std::chrono::steady_clock::now() - *title_load_started_;
    // Back from the Versus menu the title's cursor is on Continue again (seen 2026-12-18), so only the confirm button
    // is pressed, held 150 ms, once the title takes input again. Player 1's pad is ignored until then: a press of
    // their own during the wait moved the cursor to New Game.
    const std::uint16_t confirm = dialogButtons().enter == PadButton::Circle ? 0x20 : 0x40;  // digital2
    if (at >= milliseconds(2500) && at < milliseconds(2650)) {
        setPadScriptHeld(0, 0, confirm);
    } else {
        setPadScriptHeld(0, 0, 0);
    }
    if (at >= milliseconds(2800)) {
        setPadScriptOn(0, 0, 0);
        title_load_started_.reset();
        logInfo("VERSUS: title Continue pressed for Local VS");
    }
}

void DebugOverlay::updateFlee() {
    if (!flee_started_) return;
    if (!versus_duel_) {
        setPadScript(0, 0);
        flee_started_.reset();
        return;
    }
    using std::chrono::milliseconds;
    const auto at = std::chrono::steady_clock::now() - *flee_started_;
    // Each press is held for 150 ms, with time for the menu to open and move between them.
    constexpr std::uint16_t kLeft = 0x80;      // digital1
    constexpr std::uint16_t kTriangle = 0x10;  // digital2
    constexpr std::uint16_t kCircle = 0x20;    // digital2
    if (at < milliseconds(150)) {
        setPadScript(0, kTriangle);
    } else if (at >= milliseconds(600) && at < milliseconds(750)) {
        setPadScript(kLeft, 0);
    } else if (at >= milliseconds(1100) && at < milliseconds(1250)) {
        setPadScript(0, kCircle);
    } else {
        setPadScript(0, 0);
    }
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
            setPadScript(0, 0);
            logInfo("LOCALVS: flee done ({} tries)", flee_tries_);
        }
    }
}

void DebugOverlay::closeLocalVs() {
    local_vs_.reset();
    local_vs_rules_.reset();
    training_setup_.reset();
    local_vs_open_.store(false, std::memory_order_relaxed);
    setPadHeldByOverlay(false);
}

bool DebugOverlay::versusEntryOpen() { return versusEntryRequested(); }

std::array<SelectSample, 2> DebugOverlay::sampleSelectPads() const {
    const DialogButtons buttons = dialogButtons();
    const auto bit = [](PadButton button) { return static_cast<PadButtons>(1u << static_cast<unsigned>(button)); };
    std::array<SelectSample, 2> samples{};
    for (std::uint32_t port = 0; port < 2; ++port) {
        const PadPortState pad = pollHostPad(port);
        if (!pad.connected) continue;
        SelectSample& sample = samples[port];
        const PadSample state = padSampleFromState(pad);
        const auto held = [&](PadButton button) { return (state.buttons & bit(button)) != 0; };
        const auto stick_x = static_cast<std::uint8_t>(pad.button[kPadButtonAnalogLeftX]);
        sample.up = held(PadButton::Up) || state.left_y < DialogInput::kStickLow;
        sample.down = held(PadButton::Down) || state.left_y > DialogInput::kStickHigh;
        sample.left = held(PadButton::Left) || stick_x < DialogInput::kStickLow;
        sample.right = held(PadButton::Right) || stick_x > DialogInput::kStickHigh;
        sample.accept = held(buttons.enter);
        sample.back = held(buttons.back);
    }
    return samples;
}

void DebugOverlay::updateVersusEntry() {
    if (!versusEntryRequested()) {
        if (versus_entry_) {
            versus_entry_.reset();
            setPadHeldByOverlay(false);
        }
        return;
    }
    if (!versus_entry_) {
        versus_entry_.emplace();
        versus_entry_inputs_ = {};  // the button that picked Download Shop acts only after a new press
        setPadHeldByOverlay(true);
    }
    // Either pad drives the menu.
    const std::array<SelectSample, 2> samples = sampleSelectPads();
    std::optional<VersusEntryChoice> choice;
    for (std::uint32_t port = 0; port < 2 && !choice; ++port) {
        for (const SelectAction action : versus_entry_inputs_[port].update(samples[port], SelectInput::Clock::now())) {
            choice = versus_entry_->apply(action);
            if (choice) break;
        }
    }
    if (choice) {
        const bool local_vs = *choice != VersusEntryChoice::Back;
        training_ = *choice == VersusEntryChoice::Training;
        if (local_vs) {
            local_vs_after_load_ = saveLoadCount();
            // The save Local VS last loaded loads again without the list; the first time the list shows as usual.
            const std::string remembered = readLocalVsSave();
            setNextLoadPick(remembered);
            title_load_started_ = std::chrono::steady_clock::now();
            logInfo("VERSUS: loading {} for Local VS",
                    remembered.empty() ? std::string("a save picked in the list") : std::format("'{}'", remembered));
        }
        logInfo("VERSUS: menu -> {}", !local_vs   ? "back"
                                      : training_ ? "Training (opens after the next save load)"
                                                  : "Local VS (opens after the next save load)");
        answerVersusEntry();
        versus_entry_.reset();
        setPadHeldByOverlay(false);
        return;
    }
    const DialogButtons buttons = dialogButtons();
    drawVersusEntryMenu(*versus_entry_, padButtonName(buttons.enter), padButtonName(buttons.back), local_vs_fonts_);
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
        const LocalVsRuleValues& rules = local_vs_rules_->values();
        local_vs_rounds_to_win_ = rules.rounds_to_win;
        setPvpEvenStats(rules.even_stats);
        setPvpHpLimit(rules.hp_limit);
        setPvpDamagePercent(rules.damage_percent);
        setPvpInfiniteTp(rules.infinite_tp);
        setPvpAcLimit(rules.ac_limit);
        logInfo("LOCALVS: rules: best of {}, even stats {}, HP {}, damage {}%, TP {}, AC {}",
                rules.rounds_to_win * 2 - 1, rules.even_stats ? "on" : "off", rules.hp_limit, rules.damage_percent,
                rules.infinite_tp ? "infinite" : "normal", rules.ac_limit ? "balance" : "chaos");
        local_vs_rules_.reset();
        local_vs_inputs_ = {};  // the button that pressed Continue acts on the character select only after a new press
        return false;
    }
    const DialogButtons buttons = dialogButtons();
    drawLocalVsRules(*local_vs_rules_, padButtonName(buttons.enter), padButtonName(buttons.back), local_vs_fonts_);
    return true;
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
        training_behaviour_ = training_values_.behaviour;
        // Plain rules to start from: full HP, normal damage and TP, the AC limit on. The F2 window changes them in
        // the duel.
        setPvpEvenStats(false);
        setPvpHpLimit(0);
        setPvpDamagePercent(100);
        setPvpInfiniteTp(false);
        setPvpAcLimit(true);
        setPvpTrainingRecover(static_cast<std::uint32_t>(training_values_.recover));
        logInfo("TRAINING: opponent {}, recover HP {}", trainingBehaviourName(training_behaviour_),
                trainingRecoverName(training_values_.recover));
        training_setup_.reset();
        local_vs_inputs_ = {};  // the button that pressed Continue acts on the character select only after a new press
        return false;
    }
    const DialogButtons buttons = dialogButtons();
    drawTrainingSetup(*training_setup_, padButtonName(buttons.enter), padButtonName(buttons.back), local_vs_fonts_);
    return true;
}

void DebugOverlay::updateTrainingInput() {
    // F7 or the pad's touchpad click.
    const bool reset = training_reset_.exchange(false, std::memory_order_relaxed) | takePvpTrainingReset();
    const bool artes = takePvpTrainingArtesMenu();
    if (!training_duel_) return;
    if (artes && !training_artes_started_) {
        training_artes_started_ = std::chrono::steady_clock::now();
        logInfo("TRAINING: artes menu requested");
    }
    if (training_artes_started_) {
        // Triangle opens the battle menu. Its cursor stays where it was last (Items, say), so Up moves it to Artes
        // at the top, the confirm button opens that page and a second confirm opens its arte list. The menu takes input
        // only after its opening animation, so each step waits; each press is held 150 ms. Player 1's pad is ignored
        // meanwhile.
        using std::chrono::milliseconds;
        const auto at = std::chrono::steady_clock::now() - *training_artes_started_;
        const std::uint16_t confirm = dialogButtons().enter == PadButton::Circle ? 0x20 : 0x40;  // digital2
        constexpr std::uint16_t kTriangle = 0x10;                                                // digital2
        constexpr std::uint16_t kUp = 0x10;                                                      // digital1
        if (at < milliseconds(150)) {
            setPadScriptHeld(0, 0, kTriangle);
        } else if (at < milliseconds(1000)) {
            setPadScriptHeld(0, 0, 0);
        } else if (at < milliseconds(1150)) {
            setPadScriptHeld(0, kUp, 0);
        } else if (at < milliseconds(1450)) {
            setPadScriptHeld(0, 0, 0);
        } else if (at < milliseconds(1600)) {
            setPadScriptHeld(0, 0, confirm);
        } else if (at < milliseconds(2000)) {
            setPadScriptHeld(0, 0, 0);
        } else if (at < milliseconds(2150)) {
            setPadScriptHeld(0, 0, confirm);
        } else {
            setPadScriptOn(0, 0, 0);
            training_artes_started_.reset();
        }
    }
    if (reset) {
        // The rematch's move: player 2 at the arena enemy's start, player 1 at their own, facing each other; the
        // round reset revives and refills both.
        requestPvpPlaceBoth();
        requestPvpRoundReset();
        logInfo("TRAINING: F7 -> both back at their starts");
    }
    // The F2 window's Opponent row changed it (CPU moves the opponent to controller index 3 from the next actor
    // update on).
    if (const auto wanted = static_cast<TrainingBehaviour>(pvpTrainingBehaviour()); wanted != training_behaviour_) {
        training_behaviour_ = wanted;
        setPadScriptOn(1, 0, 0);
        training_switched_at_ = std::chrono::steady_clock::now();
        logInfo("TRAINING: opponent -> {}", trainingBehaviourName(training_behaviour_));
    }
    if (!versus_duel_) {
        training_duel_ = false;
        training_ = false;
        if (training_artes_started_) {
            setPadScriptOn(0, 0, 0);
            training_artes_started_.reset();
        }  // the Local VS key opens Local VS again, not training
        setPvpTraining(false, kTrainingStand);
        setPadScriptOn(1, 0, 0);
        logInfo("TRAINING: duel over, player 2's port given back");
        return;
    }
    switch (training_behaviour_) {
        case TrainingBehaviour::Stand: setPadScriptHeld(1, 0, 0); break;
        case TrainingBehaviour::Guard: setPadScriptHeld(1, 0, kTrainingGuardButton); break;
        case TrainingBehaviour::Cpu: break;  // controller index 3: the game's AI plays the opponent
    }
}

void DebugOverlay::updateLocalVs() {
    if (local_vs_toggle_.exchange(false, std::memory_order_relaxed)) {
        if (local_vs_) {
            closeLocalVs();
        } else if (versusMode() && !pvpInBattle()) {
            // Not during a battle: Ready would queue a second battle on top of the running one, and the game
            // freezes in the battle transition.
            local_vs_.emplace();
            local_vs_->setWeapons(loadLocalVsWeapons());
            local_vs_inputs_ = {};  // buttons still down from the game act only after a new press
            local_vs_status_.clear();
            if (training_) {
                training_setup_.emplace(training_values_);
            } else {
                local_vs_rules_.emplace(currentLocalVsRules(local_vs_rounds_to_win_));
            }
            local_vs_open_.store(true, std::memory_order_relaxed);
            setPadHeldByOverlay(true);
        } else {
            local_vs_open_.store(false, std::memory_order_relaxed);
        }
    }
    if (!local_vs_) return;
    if (updateTrainingSetup()) return;
    if (updateLocalVsRules()) return;

    // Each pad drives its own half: port 0 is P1, port 1 is P2 (--multi-pad order). The game sees neither while
    // the screen is up.
    const std::array<SelectSample, 2> samples = sampleSelectPads();
    for (std::uint32_t port = 0; port < 2; ++port) {
        for (const SelectAction action : local_vs_inputs_[port].update(samples[port], SelectInput::Clock::now())) {
            if (!training_) {
                local_vs_->apply(static_cast<int>(port), action);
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

    if (local_vs_->cancelled()) {
        // Back from the top row returns to the rules; the picks are kept for when the players come back.
        local_vs_->resume();
        if (training_) {
            training_setup_.emplace(training_values_);
        } else {
            local_vs_rules_.emplace(currentLocalVsRules(local_vs_rounds_to_win_));
        }
        local_vs_inputs_ = {};
        return;
    }
    local_vs_->tick(LocalVsModel::Clock::now());
    if (local_vs_->started()) {
        if (const std::optional<std::string> error = applyLocalVsPicks(*local_vs_)) {
            // Keep the picks; both players stay on the screen, no longer ready, and can try again.
            local_vs_status_ = *error;
            local_vs_->unready();
        } else {
            // Straight into the duel: the game's own start-battle command takes the fighters to the arena, and
            // the match starts there by itself. The HUD keeps the renderer drawing through the load.
            if (versusMode()) {
                // A new duel starts from nothing: no match or score left from the last one.
                endPvpMatch();
                resetPvpScore();
                rematch_declined_ = false;
                party_restore_pending_ = trimLocalVsParty();
                party_battle_seen_ = false;
                requestBattle(kLocalVsBattle);
                setPvpLocalVsBattle(true);
                // The arena's enemy is frozen and its logic position (hits, lock-on) kept below the arena from its
                // first frame; the match would do both only a second later.
                setPvpFreeze(true);
                setPvpHideEnemies(true);
                // Local VS rounds restart from the start positions, so the winner does not need to back off; the
                // trainer keeps its own setting.
                setPvpBackOff(false);
                auto_match_pending_ = true;
                versus_duel_ = true;
                setPvpLocalVsDuel(true);
                setPvpTraining(training_, static_cast<std::uint32_t>(training_behaviour_));
                training_duel_ = training_;
                versus_duel_seen_ = false;
                resetVersusTopBar();
                auto_match_battle_since_.reset();
                hud_visible_.store(true, std::memory_order_relaxed);
            }
            closeLocalVs();
            return;
        }
    }
    const DialogButtons buttons = dialogButtons();
    drawLocalVsScreen(*local_vs_, training_ ? 0u : local_vs_rounds_to_win_, local_vs_status_,
                      padButtonName(buttons.enter), padButtonName(buttons.back), local_vs_fonts_);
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
        if (pvpInBattle()) {
            party_battle_seen_ = true;
        } else if (party_battle_seen_ && !versus_duel_) {  // after the duel's own 2 s check
            restoreLocalVsParty();
            party_restore_pending_ = false;
        }
    }
    if (versus_duel_) {
        // The battle counts as over once the fighters are gone for a while. The battle menu also hides them (the
        // actors stop while it is open), and setting up artes there can take minutes, so without a declined
        // rematch (whose flee is the only way a Versus battle ends) the wait is long. While the flee runs it is
        // never over by this check. The match settings stay out of the field afterwards: they belong before the
        // battle.
        const auto kOver = rematch_declined_ ? std::chrono::seconds(10) : std::chrono::seconds(900);
        const auto clock_now = std::chrono::steady_clock::now();
        if (pvpInBattle() || flee_started_) {
            if (pvpInBattle()) versus_duel_seen_ = true;
            versus_duel_gone_since_.reset();
        } else if (versus_duel_seen_) {
            if (!versus_duel_gone_since_) versus_duel_gone_since_ = clock_now;
            if (clock_now - *versus_duel_gone_since_ >= kOver) {
                versus_duel_ = false;
                setPvpLocalVsDuel(false);
                versus_duel_gone_since_.reset();
                endPvpMatch();
                resetPvpScore();
                hud_visible_.store(false, std::memory_order_relaxed);
            }
        }
    }
    if (auto_match_pending_) {
        // The actors appear when the battle loads; F3's start needs them in place, so wait a little longer.
        constexpr auto kSettle = std::chrono::seconds(1);
        if (!pvpInBattle()) {
            auto_match_battle_since_.reset();
        } else if (!auto_match_battle_since_) {
            auto_match_battle_since_ = std::chrono::steady_clock::now();
        } else if (std::chrono::steady_clock::now() - *auto_match_battle_since_ >= kSettle) {
            startPvpMatch();
            // The match starts as best of 3 (the trainer's default); Local VS plays what its rules page set and
            // training never ends a set.
            setPvpRoundsToWin(training_duel_ ? kTrainingRoundsToWin : local_vs_rounds_to_win_);
            startRoundIntro();
            auto_match_pending_ = false;
            setPvpLocalVsBattle(false);
        }
    }
    updateRematch();
    updateTrainingInput();
    updateFlee();
    updateRoundFlow();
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
    if (gameModeOpen()) {
        if (const int move = start_move_.exchange(0, std::memory_order_relaxed); move != 0) {
            start_highlight_ = std::clamp(start_highlight_ + move, 0, 1);
        }
        bool confirm = start_confirm_.exchange(false, std::memory_order_relaxed);
        // Both controllers can choose: up and down on the d-pad or a stick move, Cross or Circle picks. The pad
        // provider is set before the guest runs and the start screen draws only once the game flips, so the provider
        // is not replaced under this poll; its poll reads a snapshot and does not block.
        static DialogInput pad_inputs[2] = {DialogInput({PadButton::Cross, PadButton::Circle}),
                                            DialogInput({PadButton::Cross, PadButton::Circle})};
        for (std::uint32_t port = 0; port < 2; ++port) {
            const PadPortState pad = pollHostPad(port);
            const auto actions = pad_inputs[port].update(pad.connected ? padSampleFromState(pad) : PadSample{},
                                                         DialogInput::Clock::now());
            for (const DialogAction action : actions) {
                if (action == DialogAction::Up) start_highlight_ = 0;
                if (action == DialogAction::Down) start_highlight_ = 1;
                if (action == DialogAction::Accept || action == DialogAction::Back) confirm = true;
            }
        }
        if (const std::optional<GameMode> picked = drawStartScreen(start_highlight_, confirm)) {
            setGameMode(*picked);
            logInfo("tox2: game mode: {} (start screen)", *picked == GameMode::Versus ? "Versus" : "Vanilla");
        }
    }
    updateVersusEntry();
    updateLocalVs();
    if (visible()) drawOverlayWindow(state_, sources_);
    if (pvpVisible()) {
        if (versusMode()) {
            drawPvpWindow();
        } else {
            drawTrainerWindow();
        }
    }
    if (versus_duel_) {
        // During the duel only its own bar, and not while the battle menu hides the fighters.
        if (versus_duel_seen_ && pvpInBattle()) {
            drawVersusTopBar(rematch_declined_);
            if (const char* banner = roundBanner()) drawRoundBanner(banner);
            if (rematch_open_) drawRematchPrompt(rematch_choice_, rematch_locked_);
            if (training_duel_ && !pvpVisible()) {  // the F2 window shows the same and more
                const bool lit = training_switched_at_ &&
                                 std::chrono::steady_clock::now() - *training_switched_at_ < std::chrono::seconds(2);
                drawTrainingLine(trainingBehaviourName(training_behaviour_), lit);
            }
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
    setVersusFaces(0, 0);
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
        faces_loading_ = std::async(std::launch::async, [dir = *usrdir] { return loadFaceAtlas(dir); });
        return;
    }
    if (!faces_loading_.valid() || faces_loading_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        return;
    }
    const std::optional<FaceAtlas> atlas = faces_loading_.get();
    if (!atlas) {
        logInfo("tox2: faces: the portraits could not be read, the HUD shows player tags");
        return;
    }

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
    setVersusFaces(reinterpret_cast<std::uint64_t>(faces_descriptor_), atlas->present);
    logInfo("tox2: faces: {} portraits loaded from the game install", std::popcount(atlas->present));
}

}  // namespace tox2
