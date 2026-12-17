#include "overlay/debug_overlay.h"

#include <algorithm>
#include <cmath>
#include <optional>

#include "core/game_mode.h"
#include "core/log.h"
#include "imgui.h"
#include "imgui_impl_vulkan.h"
#include "overlay/imgui_context.h"
#include "overlay/overlay_panels.h"
#include "overlay/start_screen.h"
#include "hle/hle.h"
#include "hle/save_dialog_model.h"
#include "overlay/overlay_platform.h"
#include "render/vk_renderer.h"

namespace tox2 {

namespace {

constexpr float kBaseFontSize = 13.0f;
constexpr float kMinDeltaTime = 1e-4f;
constexpr float kMaxDeltaTime = 0.1f;
constexpr float kFirstDeltaTime = 1.0f / 60.0f;
// Only the font atlas needs a descriptor; the rest is room for textures a later panel may register.
constexpr std::uint32_t kDescriptorCount = 4;

// The backend reports failures through a plain function pointer without user data. One overlay exists
// at a time, so a global is enough.
std::atomic<VkResult> g_first_vk_error{VK_SUCCESS};

void recordVkResult(VkResult result) {
    if (result >= VK_SUCCESS) return;
    VkResult expected = VK_SUCCESS;
    g_first_vk_error.compare_exchange_strong(expected, result);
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
            if (vulkan_backend_) ImGui_ImplVulkan_Shutdown();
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
    if (visible()) drawOverlayWindow(state_, sources_);
    if (pvpVisible()) {
        if (versusMode()) {
            drawPvpWindow();
        } else {
            drawTrainerWindow();
        }
    }
    if (hudVisible()) drawPvpHud(state_);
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

}  // namespace tox2
