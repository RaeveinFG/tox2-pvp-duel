#include "overlay/overlay_panels.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cfloat>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>
#include <format>
#include <iterator>
#include <utility>
#include <vector>

#include "audio/audio_engine.h"
#include "audio/audio_output.h"
#include "core/guest_dump.h"
#include "core/threads.h"
#include "imgui.h"
#include "pvp_menu/pvp_menu.h"
#include "render/render_scale.h"

namespace tox2 {

namespace {

constexpr float kBaseFontSize = 13.0f;  // the default font size before DPI scaling
constexpr float kWindowOffset = 10.0f;
constexpr float kMinWindowWidth = 440.0f;  // the window grows with its content; this keeps its width steady
constexpr float kMaxWindowWidth = 720.0f;  // a long path or kind name wraps or clips instead of stretching it
constexpr float kFrameGraphHeight = 60.0f;
constexpr float kMinGraphMaxMs = 33.4f;  // keeps a steady 60 Hz line in the lower half of the graph
constexpr double kUsPerMs = 1000.0;

constexpr std::array<const char*, 5> kLogLevelNames = {"trace", "debug", "info", "warn", "error"};

unsigned long long asUll(std::uint64_t value) { return static_cast<unsigned long long>(value); }

double toMs(std::chrono::nanoseconds duration) { return std::chrono::duration<double, std::milli>(duration).count(); }

// Lifetime wait figures per caller class; the rates come from the last two audio refreshes.
void drawGuestLockTable(const OverlayState& state) {
    const OverlayAudioStats& audio = state.audio;
    if (audio.locks.empty()) return;
    ImGui::TextUnformatted("guest lock");
    if (!ImGui::BeginTable("##guest_lock", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) return;
    char over_label[24];
    std::snprintf(over_label, sizeof(over_label), ">%.0f ms /s", static_cast<double>(kGuestLockWaitOverUs) / kUsPerMs);
    ImGui::TableSetupColumn("class");
    ImGui::TableSetupColumn("/s");
    ImGui::TableSetupColumn("wait p99 ms");
    ImGui::TableSetupColumn("wait max ms");
    ImGui::TableSetupColumn(over_label);
    ImGui::TableHeadersRow();
    for (std::size_t i = 0; i < audio.locks.size(); ++i) {
        const OverlayLockRow& row = audio.locks[i];
        const OverlayLockRate rate = i < state.lock_rates.size() ? state.lock_rates[i] : OverlayLockRate{};
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextUnformatted(row.name.c_str());
        ImGui::TableSetColumnIndex(1);
        ImGui::Text("%.0f", rate.acquisitions_per_s);
        ImGui::TableSetColumnIndex(2);
        ImGui::Text("%.2f", row.wait_p99_ms);
        ImGui::TableSetColumnIndex(3);
        ImGui::Text("%.2f", row.wait_max_ms);
        ImGui::TableSetColumnIndex(4);
        ImGui::Text("%.2f", rate.wait_over_per_s);
    }
    ImGui::EndTable();
}

void drawStats(const OverlayState& state) {
    const FrameStatsHistory& frames = state.frames;
    const double fps = frames.flipsPerSecond(FrameStatsHistory::Clock::now());

    ImGui::Text("flip %llu    %.1f flips/s", asUll(frames.flip()), fps);
    ImGui::Text("draws %llu    skipped %llu (total %llu)", asUll(frames.drawsLastFlip()),
                asUll(frames.skippedLastFlip()), asUll(frames.skippedTotal()));

    const float graph_max = std::max(frames.maxFrameTimeMs() * 1.1f, kMinGraphMaxMs);
    char overlay_text[32];
    std::snprintf(overlay_text, sizeof(overlay_text), "max %.1f ms", static_cast<double>(frames.maxFrameTimeMs()));
    const float scale = ImGui::GetFontSize() / kBaseFontSize;
    ImGui::PlotLines("##frame_time", frames.frameTimesMs().data(), static_cast<int>(frames.frameTimeCount()),
                     static_cast<int>(frames.frameTimeOffset()), overlay_text, 0.0f, graph_max,
                     ImVec2(0.0f, kFrameGraphHeight * scale));

    ImGui::SeparatorText("audio");
    const OverlayAudioStats& audio = state.audio;
    if (audio.output.empty()) {
        ImGui::TextUnformatted("n/a (audio not started)");
        return;
    }
    const double period_ms = toMs(kAudioBlockPeriod);
    ImGui::Text("output %s", audio.output.c_str());
    ImGui::Text("producer max %.3f ms of %.3f ms (margin %.3f ms)", audio.max_producer_ms, period_ms,
                period_ms - audio.max_producer_ms);
    ImGui::Text("blocks %llu    periods %llu    notifies failed %llu", asUll(audio.blocks), asUll(audio.periods),
                asUll(audio.notifies_failed));
    ImGui::Text("skipped periods %llu (%.2f/s)", asUll(audio.skipped_blocks), state.skipped_per_s);
    ImGui::Text("underrun frames %llu (%.0f/s)", asUll(audio.underrun_frames), state.underrun_frames_per_s);
    ImGui::Text("dropped blocks %llu", asUll(audio.blocks_dropped));
    ImGui::Text("clock correction %+.1f ppm", audio.clock_ppm);
    ImGui::Text("output fill %.0f frames (target %llu)", audio.mean_fill_frames, asUll(kFillTargetFrames));
    ImGui::Text("unwritten blocks %llu (%.2f/s, runs %llu)", asUll(audio.unwritten_blocks), state.unwritten_per_s,
                asUll(audio.unwritten_runs));
    for (const OverlaySpuRow& spu : audio.spu) {
        ImGui::Text("spu %s busy %.2f/%.2f/%.2f ms, >%.2f ms %llu", spu.name.c_str(), spu.busy_mean_ms, spu.busy_p99_ms,
                    spu.busy_max_ms, period_ms, asUll(spu.busy_over));
    }
    drawGuestLockTable(state);
}

// The renderer applies the choice after the flip that reports it, so the combo shows the pending request until
// the next flip reports the new scale back.
void drawResolutionScale(OverlayState& state, const OverlaySources& sources) {
    // 0 means the renderer has not reported a scale (no renderer behind the overlay).
    ImGui::BeginDisabled(state.resolution_scale == 0);
    const std::uint32_t shown =
            state.resolution_scale_request != 0 ? state.resolution_scale_request : state.resolution_scale;
    char preview[16] = "n/a";
    if (shown != 0) std::snprintf(preview, sizeof(preview), "%ux", shown);
    if (ImGui::BeginCombo("Internal resolution scale", preview)) {
        for (std::uint32_t scale = 1; scale <= kMaxResolutionScale; ++scale) {
            char label[16];
            std::snprintf(label, sizeof(label), "%ux", scale);
            if (ImGui::Selectable(label, scale == shown) && scale != shown) {
                state.resolution_scale_request = scale;
                if (sources.setting_changed)
                    sources.setting_changed(OverlaySetting::ResolutionScale, std::to_string(scale));
            }
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
}

const char* aaModeLabel(AaMode mode) {
    switch (mode) {
        case AaMode::Supersample: return "Supersample";
        case AaMode::Msaa: return "MSAA 2x";
        case AaMode::Dlaa: return "DLAA";
    }
    return "?";
}

// Same pending-request display as the scale combo. The mode is unset when no renderer reports it.
void drawAntiAliasing(OverlayState& state, const OverlaySources& sources) {
    ImGui::BeginDisabled(!state.aa_mode.has_value());
    const std::optional<AaMode> shown = state.aa_mode_request ? state.aa_mode_request : state.aa_mode;
    if (ImGui::BeginCombo("Anti-aliasing", shown ? aaModeLabel(*shown) : "unknown")) {
        for (const AaMode mode : aaModeChoices(state)) {
            const bool selectable = mode != AaMode::Msaa || state.msaa_available;
            ImGui::BeginDisabled(!selectable);
            if (ImGui::Selectable(aaModeLabel(mode), shown == mode) && shown != mode) {
                state.aa_mode_request = mode;
                if (sources.setting_changed) sources.setting_changed(OverlaySetting::AaMode, aaModeName(mode));
            }
            ImGui::EndDisabled();
        }
        if (!state.msaa_available) ImGui::TextDisabled("MSAA is unavailable on this device");
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
}

// Listed only where the device and the presenter can run frame generation. Same pending-request display as the scale
// combo. Without DLAA it is drawn disabled and the saved target stays as it is, so it applies again when DLAA returns.
void drawFrameGen(OverlayState& state, const OverlaySources& sources) {
    if (!state.frame_gen_supported) return;
    const bool selectable = frameGenSelectable(state);
    const FrameGenTarget shown = state.frame_gen_request ? *state.frame_gen_request : state.frame_gen_target;
    ImGui::BeginDisabled(!selectable);
    if (ImGui::BeginCombo("Frame generation", frameGenItemLabel(shown).c_str())) {
        for (const FrameGenTarget target : frameGenChoices(state)) {
            if (ImGui::Selectable(frameGenItemLabel(target).c_str(), target == shown) && target != shown) {
                state.frame_gen_request = target;
                if (sources.setting_changed) {
                    sources.setting_changed(OverlaySetting::FrameGen, frameGenTargetName(target));
                }
            }
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    if (!selectable) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", std::string(frameGenDisabledNote(state)).c_str());
    }
    const std::string status = frameGenStatusLine(state);
    if (!status.empty()) ImGui::TextWrapped("%s", status.c_str());
}

// Listed only where the device can write object motion. Disabled without DLAA, keeping its value.
void drawObjectMotion(OverlayState& state, const OverlaySources& sources) {
    if (!state.object_motion_supported) return;
    const bool selectable = objectMotionSelectable(state);
    bool shown = state.object_motion_request ? *state.object_motion_request : state.object_motion;
    ImGui::BeginDisabled(!selectable);
    if (ImGui::Checkbox("Object motion vectors", &shown)) {
        state.object_motion_request = shown;
        if (sources.setting_changed) sources.setting_changed(OverlaySetting::ObjectMotion, shown ? "on" : "off");
    }
    ImGui::EndDisabled();
    if (!selectable) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", std::string(frameGenDisabledNote(state)).c_str());
    }
}

const char* anisotropyLabel(std::uint32_t level) {
    switch (level) {
        case 1: return "Off";
        case 2: return "2x";
        case 4: return "4x";
        case 8: return "8x";
        case 16: return "16x";
        default: return "?";
    }
}

// Same pending-request display as the scale combo. A level of 0 means no renderer reports one; a device maximum
// below 2 means the samplerAnisotropy feature is missing.
void drawAnisotropy(OverlayState& state, const OverlaySources& sources) {
    const bool unsupported = state.anisotropy != 0 && state.max_anisotropy < 2.0f;
    ImGui::BeginDisabled(state.anisotropy == 0 || unsupported);
    const std::uint32_t shown = state.anisotropy_request != 0 ? state.anisotropy_request : state.anisotropy;
    const char* preview = unsupported ? "unavailable on this device" : shown != 0 ? anisotropyLabel(shown) : "n/a";
    if (ImGui::BeginCombo("Anisotropic filtering", preview)) {
        for (const std::uint32_t level : kAnisotropyLevels) {
            const bool selectable = level == 1 || static_cast<float>(level) <= state.max_anisotropy;
            ImGui::BeginDisabled(!selectable);
            if (ImGui::Selectable(anisotropyLabel(level), level == shown) && level != shown) {
                state.anisotropy_request = level;
                if (sources.setting_changed) sources.setting_changed(OverlaySetting::Anisotropy, anisotropyName(level));
            }
            ImGui::EndDisabled();
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
}

// Same pending-request display as the scale combo. Disabled without a window (nothing reports a status). The
// request is set for every pick, so choosing the current preset snaps a dragged window back; it is only reported
// for saving when it differs from the preset the combo shows.
void drawWindowSize(OverlayState& state, const OverlaySources& sources) {
    ImGui::BeginDisabled(!state.window.has_value());
    WindowStatus shown = state.window.value_or(WindowStatus{});
    if (state.window_size_request) shown.preset = *state.window_size_request;
    const std::string preview = state.window ? windowSizePreviewLabel(shown) : "n/a";
    if (ImGui::BeginCombo("Window size", preview.c_str())) {
        for (const WindowSizePreset preset : kWindowSizePresets) {
            const std::string label = windowSizeItemLabel(preset, shown.available);
            if (ImGui::Selectable(label.c_str(), preset == shown.preset)) {
                state.window_size_request = preset;
                if (preset != shown.preset && sources.setting_changed) {
                    sources.setting_changed(OverlaySetting::WindowSize, windowSizeName(preset));
                }
            }
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
}

const char* flipLimitLabel(RsxFlipLimit limit) {
    switch (limit) {
        case RsxFlipLimit::Vsync: return "VSync (game flip mode)";
        case RsxFlipLimit::Hz60: return "60 Hz";
        case RsxFlipLimit::Off: return "Off";
    }
    return "?";
}

void drawSettings(OverlayState& state, const OverlaySources& sources) {
    ImGui::BeginDisabled(!sources.set_flip_limit);
    if (ImGui::BeginCombo("Flip limiter", flipLimitLabel(state.flip_limit))) {
        for (const RsxFlipLimit limit : {RsxFlipLimit::Vsync, RsxFlipLimit::Hz60, RsxFlipLimit::Off}) {
            if (ImGui::Selectable(flipLimitLabel(limit), limit == state.flip_limit) && limit != state.flip_limit) {
                state.flip_limit = limit;
                sources.set_flip_limit(limit);
                if (sources.setting_changed)
                    sources.setting_changed(OverlaySetting::FrameLimit, rsxFlipLimitName(limit));
            }
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();

    ImGui::BeginDisabled(!sources.set_log_level);
    int level = static_cast<int>(state.log_level);
    if (level >= 0 && level < static_cast<int>(kLogLevelNames.size()) &&
        ImGui::BeginCombo("Log level", kLogLevelNames[static_cast<std::size_t>(level)])) {
        for (int i = 0; i < static_cast<int>(kLogLevelNames.size()); ++i) {
            if (ImGui::Selectable(kLogLevelNames[static_cast<std::size_t>(i)], i == level)) {
                state.log_level = static_cast<LogLevel>(i);
                sources.set_log_level(state.log_level);
            }
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();

    drawResolutionScale(state, sources);
    drawAntiAliasing(state, sources);
    drawFrameGen(state, sources);
    drawObjectMotion(state, sources);
    drawAnisotropy(state, sources);
    drawWindowSize(state, sources);

    if (sources.field_hud_hidden && sources.set_field_hud_hidden) {
        bool hidden = sources.field_hud_hidden();
        if (ImGui::Checkbox("Hide field HUD", &hidden)) sources.set_field_hud_hidden(hidden);
    }

    // Not wired to anything yet; shown so the layout of the finished panel is visible.
    ImGui::SeparatorText("(not implemented)");
    ImGui::BeginDisabled();
    float volume = 1.0f;
    ImGui::SliderFloat("Volume", &volume, 0.0f, 1.0f, "%.2f");
    ImGui::EndDisabled();
}

void drawCapture(OverlayState& state, const OverlaySources& sources) {
    const RsxCaptureStatus& capture = state.capture;

    ImGui::BeginDisabled(!sources.request_capture || !capture.available || capture.pending || capture.recording != 0);
    if (ImGui::Button("Capture next flip")) sources.request_capture();
    ImGui::EndDisabled();
    ImGui::SameLine();

    if (!capture.available) {
        ImGui::TextUnformatted("n/a (no frame builder)");
    } else if (capture.pending) {
        ImGui::TextUnformatted("pending");
    } else if (capture.recording != 0) {
        ImGui::Text("recording frame %u", capture.recording);
    } else if (capture.last_frame == 0) {
        ImGui::TextUnformatted("no capture yet");
    } else if (!capture.last_error.empty()) {
        ImGui::TextWrapped("frame %u failed: %s", capture.last_frame, capture.last_error.c_str());
    } else {
        ImGui::TextWrapped("frame %u -> %s", capture.last_frame, capture.last_path.c_str());
    }

    if (ImGui::Button("Dump next flip as PNG")) state.dump_requested = true;
    ImGui::SameLine();
    if (state.dump_requested) {
        ImGui::TextUnformatted("requested");
    } else if (state.last_dump.empty()) {
        ImGui::TextUnformatted("no dump yet");
    } else {
        ImGui::TextWrapped("%s", state.last_dump.generic_string().c_str());
    }
    ImGui::Text("dumps written %llu    failed %llu    skipped %llu", asUll(state.dumps.written),
                asUll(state.dumps.failed), asUll(state.dumps.skipped));
}

void drawUnimplemented(const OverlayState& state, const OverlaySources& sources) {
    // The filter text must outlive a frame and the model stays free of ImGui types, so it lives here.
    // The overlay is single-instance and drawn from one thread.
    static ImGuiTextFilter filter;
    filter.Draw("Filter", ImGui::GetFontSize() * 14.0f);

    if (!sources.unimplemented) {
        ImGui::TextUnformatted("n/a");
        return;
    }
    const float scale = ImGui::GetFontSize() / kBaseFontSize;
    if (ImGui::BeginTable("##unimplemented", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY,
                          ImVec2(0.0f, 200.0f * scale))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("count", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 6.0f);
        ImGui::TableSetupColumn("kind", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        for (const auto& [kind, count] : state.unimplemented) {
            if (!filter.PassFilter(kind.c_str())) continue;
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::Text("%llu", asUll(count));
            ImGui::TableSetColumnIndex(1);
            ImGui::TextUnformatted(kind.c_str());
        }
        ImGui::EndTable();
    }
    ImGui::Text("dropped (table full) %llu", asUll(state.unimplemented_dropped));
}

// Names by the game's character id (status object +0x08), the US spellings.
const char* pvpCharacterName(std::uint32_t character) {
    static constexpr std::array<const char*, 10> kNames = {"?",     "Jude", "Milla", "Alvin", "Elize",
                                                           "Rowen", "Leia", "Gaius", "Muzet", "Ludger"};
    return character < kNames.size() ? kNames[character] : "?";
}

void drawPvpActorTable(const std::vector<PvpActorInfo>& actors) {
    if (!ImGui::BeginTable("##pvp_actors", 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) return;
    ImGui::TableSetupColumn("Slot");
    ImGui::TableSetupColumn("Role");
    ImGui::TableSetupColumn("HP");
    ImGui::TableSetupColumn("Pad");
    ImGui::TableSetupColumn("Side");
    ImGui::TableSetupColumn("Faction");
    ImGui::TableSetupColumn("Target");
    ImGui::TableHeadersRow();
    for (const PvpActorInfo& info : actors) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::Text("%u", info.slot);
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(info.enemy       ? (info.frozen ? "enemy (frozen)" : "enemy")
                               : info.sidelined ? "party (sidelined)"
                               : info.pad == 0  ? "player 1"
                               : info.pad == 1  ? "player 2"
                                                : "party");
        ImGui::TableNextColumn();
        if (info.hp != 0) {
            ImGui::Text("%u", info.hp);
        } else {
            ImGui::TextUnformatted("-");
        }
        ImGui::TableNextColumn();
        ImGui::Text("%u", info.pad);
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(info.side == 0 ? "party" : "enemy");
        ImGui::TableNextColumn();
        ImGui::Text("%08x", info.faction);
        ImGui::TableNextColumn();
        const auto target = std::find_if(actors.begin(), actors.end(),
                                         [&](const PvpActorInfo& other) { return other.actor == info.target; });
        if (target != actors.end()) {
            ImGui::Text("slot %u", target->slot);
        } else {
            ImGui::TextUnformatted(info.target == 0 ? "-" : "?");
        }
    }
    ImGui::EndTable();
}

// One picker per battle position, written straight into the game's party list. Picking someone already in the
// party trades the two positions, so nobody is listed twice unless `allow_twice`. False when the list is not there.
bool drawPartyPickers(bool allow_twice) {
    const std::optional<std::vector<std::uint32_t>> list = readPartyList();
    if (!list) {
        ImGui::TextUnformatted("Party: list not found (load a save first)");
        return false;
    }
    ImGui::TextUnformatted("Party (opening the menu with Triangle applies it):");
    for (std::uint32_t position = 0; position < 4; position++) {
        const std::uint32_t current = (*list)[position];
        const std::string label = std::format("Position {}##party{}", position + 1, position);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
        if (!ImGui::BeginCombo(label.c_str(), current != 0 ? pvpCharacterName(current) : "(empty)")) continue;
        for (std::uint32_t character = 1; character <= 9; character++) {
            if (!ImGui::Selectable(pvpCharacterName(character), character == current) || character == current) {
                continue;
            }
            const auto other = std::find(list->begin(), list->end(), character);
            if (other != list->end() && !allow_twice) {
                writePartyMember(static_cast<std::uint32_t>(other - list->begin()), current);
            }
            writePartyMember(position, character);
        }
        ImGui::EndCombo();
    }
    return true;
}

// The party pickers as rows of the themed menus: "Position N" and a picker per battle position.
void drawPartyRows() {
    const std::optional<std::vector<std::uint32_t>> list = readPartyList();
    if (!list) {
        ImGui::TextDisabled("load a save first");
        return;
    }
    for (std::uint32_t position = 0; position < 4; position++) {
        const std::uint32_t current = (*list)[position];
        pvp::rowLabel(std::format("Position {}", position + 1).c_str());
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
        const std::string id = std::format("##trainerparty{}", position);
        if (!ImGui::BeginCombo(id.c_str(), current != 0 ? pvpCharacterName(current) : "(empty)")) continue;
        for (std::uint32_t character = 1; character <= 9; character++) {
            if (!ImGui::Selectable(pvpCharacterName(character), character == current) || character == current) {
                continue;
            }
            const auto other = std::find(list->begin(), list->end(), character);
            if (other != list->end()) writePartyMember(static_cast<std::uint32_t>(other - list->begin()), current);
            writePartyMember(position, character);
        }
        ImGui::EndCombo();
    }
    ImGui::TextDisabled("press Triangle to open the menu and apply it");
}

void drawPartyList() {
    // Experimental mirror matches: the same character in two positions, which the game's own menu never allows.
    static bool allow_twice = false;
    if (!drawPartyPickers(allow_twice)) return;
    ImGui::Checkbox("Allow the same character twice (experimental mirror match)", &allow_twice);
    // Writes all nine characters (level, stats, equipment) of the loaded save to the file PvP Characters loads.
    static std::string records_status;
    if (ImGui::Button("Save characters for PvP")) {
        records_status =
                saveCharacterRecords("pvp-characters.bin") ? "saved to pvp-characters.bin" : "not saved, see log";
    }
    ImGui::SameLine();
    ImGui::TextUnformatted(records_status.c_str());
    // Brings every party member to the same PvP level through the game's own level-up, so the stats are the real ones.
    static int levelled_to = 0;
    static int levelled_count = 0;
    ImGui::TextUnformatted("Level party to");
    for (const int level : {30, 50, 100}) {
        ImGui::SameLine();
        if (ImGui::Button(std::format("{}##pvplevel", level).c_str())) {
            levelled_to = level;
            levelled_count = levelCharactersTo(static_cast<std::uint32_t>(level));
        }
    }
    if (levelled_to != 0) {
        ImGui::SameLine();
        ImGui::TextDisabled("%d raised to %d: win one battle", levelled_count, levelled_to);
    }
    if (savingBlocked()) {
        ImGui::SameLine();
        ImGui::TextDisabled("saving blocked until you load a save");
    }
}

// Set when a 1v1 starts, so the overlay opens the HUD with it.
std::atomic<bool> g_hud_wanted{false};

// The shared PvP menu's view of this game: the actor watch's snapshot and the PvP switches in core/threads.h.
class Tox2PvpBackend final : public pvp::Backend {
public:
    const char* windowTitle() const override { return "Tales of Xillia 2 PvP"; }
    const char* banner() const override { return "XILLIA 2"; }
    bool inBattle() const override { return !pvpSnapshot().empty(); }
    std::vector<pvp::Fighter> fighters() const override {
        std::vector<pvp::Fighter> out;
        for (const PvpActorInfo& info : pvpSnapshot()) {
            if (info.enemy || info.slot >= kPvpPartySlots) continue;
            out.push_back(pvp::Fighter{.slot = info.slot,
                                       .name = info.character != 0 ? pvpCharacterName(info.character)
                                                                   : std::format("Member {}", info.slot + 1),
                                       .hp = info.hp,
                                       .hp_known = info.character != 0});
        }
        return out;
    }
    std::uint32_t playerSlot(int player) const override { return player == 0 ? pvpPlayer1Slot() : pvpPlayer2Slot(); }
    void setPlayerSlot(int player, std::uint32_t slot) override {
        if (player == 0) {
            setPvpPlayer1Slot(slot);
        } else {
            setPvpPlayer2Slot(slot);
        }
    }
    bool matchRunning() const override { return pvpHostile(pvpPlayer2Slot()); }
    void startMatch() override {
        setPvpFreeze(true);
        setPvpSideline(true);
        for (std::uint32_t slot = 0; slot < kPvpPartySlots; slot++) setPvpHostile(slot, slot == pvpPlayer2Slot());
        requestPvpHpRefill();
        resetPvpScore();
        setPvpRounds(true);
        setPvpRoundsToWin(2);  // every match starts as best of 3; Bo5 is picked in the HUD after
        requestPvpRoundReset();
        // Both players fight with the characters from pvp-characters.bin. They stay on after the match: switching them
        // off during a battle broke the fighter's sounds and crashed the game when the battle ended.
        if (!pvpCharactersOn()) setPvpCharacters(true, "pvp-characters.bin");
        g_hud_wanted.store(true);
    }
    void endMatch() override {
        for (std::uint32_t slot = 0; slot < kPvpPartySlots; slot++) setPvpHostile(slot, false);
        setPvpSideline(false);
        setPvpFreeze(false);
        setPvpRounds(false);
        setPvpHideEnemies(false);
    }
    bool anythingActive() const override {
        bool hostile = false;
        for (std::uint32_t slot = 0; slot < kPvpPartySlots; slot++) hostile = hostile || pvpHostile(slot);
        return hostile || pvpSideline() || pvpFreeze() || pvpHideEnemies();
    }
    std::uint32_t hpLimit() const override { return pvpHpLimit(); }
    void setHpLimit(std::uint32_t limit) override { setPvpHpLimit(limit); }
    void refillHp() override { requestPvpHpRefill(); }
    bool hpLimitInMenu() const override { return false; }  // set in the PvP HUD (F3/F5)
    bool matchInMenu() const override { return false; }    // started with F3 or from the PvP HUD
    bool freezeEnemies() const override { return pvpFreeze(); }
    void setFreezeEnemies(bool freeze) override { setPvpFreeze(freeze); }
    bool sideline() const override { return pvpSideline(); }
    void setSideline(bool sideline) override { setPvpSideline(sideline); }
    void drawRules(const pvp::Theme& theme) override {
        // Everyone fights with the characters from pvp-characters.bin; the save's own come back when switched off.
        static bool characters_failed = false;
        pvp::rowLabel("PvP Characters");
        // Off is refused during a battle (see startMatch).
        const bool off_refused = pvpCharactersOn() && inBattle();
        ImGui::BeginDisabled(off_refused);
        const bool clicked = pvp::toggle(theme, "characters", pvpCharactersOn());
        ImGui::EndDisabled();
        if (clicked && !off_refused) {
            characters_failed = !setPvpCharacters(!pvpCharactersOn(), "pvp-characters.bin");
        }
        ImGui::SameLine();
        // No build ships with the mod: the file exists only once a player saves their own characters.
        std::error_code exists_error;
        const bool has_build = std::filesystem::exists("pvp-characters.bin", exists_error);
        if (!has_build && !pvpCharactersOn()) {
            characters_failed = false;
            ImGui::TextDisabled("no build yet: Save characters for PvP first");
        } else if (characters_failed) {
            ImGui::TextDisabled("not loaded, see log");
        } else if (pvpCharactersOn()) {
            ImGui::TextDisabled(off_refused ? "saving blocked, off after the battle"
                                            : "saving blocked, off before quitting");
        } else if (savingBlocked()) {
            ImGui::TextDisabled("saving blocked until you load a save");
        } else {
            ImGui::TextDisabled("load on the field, before a battle");
        }
        // Every weapon, headgear, armor and accessory (item ids 0x100-0x3ff), so players can make their own builds.
        // Saving stays allowed. On a save that already holds the gear the switch shows off: switching it on and off
        // again removes the gear.
        pvp::rowLabel("All Gear");
        if (pvp::toggle(theme, "allgear", allGearGiven())) {
            if (allGearGiven()) {
                removeAllGear();
            } else {
                giveAllGear();
            }
        }
        ImGui::SameLine();
        ImGui::TextDisabled(allGearGiven() ? "off removes it, also from a save" : "for custom builds");
    }
    void drawAdvanced() override {
        const std::vector<PvpActorInfo> actors = pvpSnapshot();
        for (std::uint32_t slot = 0; slot < kPvpPartySlots; slot++) {
            std::string name = std::format("Member {}", slot + 1);
            for (const PvpActorInfo& info : actors) {
                if (!info.enemy && info.slot == slot && info.character != 0) name = pvpCharacterName(info.character);
            }
            const std::string label = std::format("{} hostile##h{}", name, slot);
            bool hostile = pvpHostile(slot);
            if (ImGui::Checkbox(label.c_str(), &hostile)) setPvpHostile(slot, hostile);
        }
        if (ImGui::Button("Reload pvp-pad-sites.txt")) requestPvpSiteReload();
        ImGui::SameLine();
        ImGui::TextUnformatted(pvpSiteStatus().c_str());
        drawPartyList();
        if (!actors.empty()) drawPvpActorTable(actors);
    }
};

Tox2PvpBackend& pvpBackend() {
    static Tox2PvpBackend backend;
    return backend;
}

}  // namespace

void togglePvpMatch() {
    Tox2PvpBackend& backend = pvpBackend();
    if (backend.matchRunning()) {
        backend.endMatch();
        logInfo("PVP: F3, 1v1 match off");
    } else if (backend.inBattle()) {
        backend.startMatch();
        logInfo("PVP: F3, 1v1 match on");
    }
}

bool takePvpHudWanted() { return g_hud_wanted.exchange(false); }

void drawOverlayWindow(OverlayState& state, const OverlaySources& sources) {
    // The font is sized for the monitor DPI when the overlay starts, so its size doubles as the scale.
    const float scale = ImGui::GetFontSize() / kBaseFontSize;
    ImGui::SetNextWindowPos(ImVec2(kWindowOffset * scale, kWindowOffset * scale), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(kMinWindowWidth * scale, 0.0f),
                                        ImVec2(kMaxWindowWidth * scale, FLT_MAX));

    // The sections open and close, so the size follows the content on every frame instead of only on the first;
    // otherwise a section opened later is clipped and wide labels are cut off.
    if (ImGui::Begin("tox2", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::SetNextItemOpen(true, ImGuiCond_FirstUseEver);
        if (ImGui::CollapsingHeader("Stats")) drawStats(state);
        if (ImGui::CollapsingHeader("Settings")) drawSettings(state, sources);
        if (ImGui::CollapsingHeader("Capture")) drawCapture(state, sources);
        if (ImGui::CollapsingHeader("RSX unimplemented")) drawUnimplemented(state, sources);
    }
    ImGui::End();
}

// Vanilla's F2 window: items and the party, nothing of the PvP mod, in the Versus menu's look.
void drawTrainerWindow() {
    const float scale = ImGui::GetFontSize() / kBaseFontSize;
    const float x = (kWindowOffset + kMaxWindowWidth + kWindowOffset) * scale;
    pvp::drawThemedWindow("Tales of Xillia 2 Vanilla", "XILLIA 2", "-  VANILLA  -", pvp::Theme{}, scale, x,
                          kWindowOffset * scale, [](const pvp::Theme& theme) {
                              ImGui::SeparatorText("Items");
                              static int items_given = -1;
                              pvp::rowLabel("All Items");
                              if (pvp::choice(theme, "GIVE##allitems", items_given >= 0)) {
                                  items_given = giveAllItems();
                              }
                              if (items_given >= 0) {
                                  ImGui::SameLine();
                                  ImGui::TextDisabled("given; save in the game to keep them");
                              }
                              pvp::rowLabel("All Gear");
                              if (pvp::toggle(theme, "allgear", allGearGiven())) {
                                  if (allGearGiven()) {
                                      removeAllGear();
                                  } else {
                                      giveAllGear();
                                  }
                              }
                              ImGui::SameLine();
                              ImGui::TextDisabled("every weapon, armor and accessory");
                              ImGui::SeparatorText("Party");
                              drawPartyRows();
                          });
}

void drawPvpWindow() {
    Tox2PvpBackend& backend = pvpBackend();
    const float scale = ImGui::GetFontSize() / kBaseFontSize;
    // Opens to the right of where the F1 window opens, so both can be up at once.
    pvp::drawWindow(backend, scale, (kWindowOffset + kMaxWindowWidth + kWindowOffset) * scale, kWindowOffset * scale);
}

namespace {

ImVec4 rgb(int hex, float alpha = 1.0f) {
    return ImVec4(static_cast<float>((hex >> 16) & 0xff) / 255.0f, static_cast<float>((hex >> 8) & 0xff) / 255.0f,
                  static_cast<float>(hex & 0xff) / 255.0f, alpha);
}

// Raven's status panel mockup (tox2-versus-hud-mockup.html): violet gradient, gold frame, gold labels.
// The HUD's text size against the overlay font: it is read from across the room during a fight.
constexpr float kHudScale = 1.5f;
constexpr int kHudTop = 0x251244;
constexpr int kHudBottom = 0x130826;
constexpr int kHudBorder = 0xf0b429;
constexpr int kHudGold = 0xffd94d;
constexpr int kHudPink = 0xe75480;
constexpr int kHudMuted = 0xd4c8ee;  // lighter than the mockup's, for game backgrounds
constexpr int kHudParty = 0x7fb2ff;
constexpr int kHudHostile = 0xff7fa5;
constexpr int kHudKo = 0xff5d5d;
constexpr int kHudPipOff = 0x5a4a85;

// Moves the next item so it ends at the right edge of the window's content.
void alignRight(float width) { ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x - width); }

// A thin gold line across the window, as the mockup's section borders.
void hudRule() {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float right = ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x;
    ImGui::GetWindowDrawList()->AddLine(at, ImVec2(right, at.y), ImGui::GetColorU32(rgb(kHudBorder, 0.45f)));
    ImGui::Dummy(ImVec2(0.0f, ImGui::GetStyle().ItemSpacing.y));
}

// Small outlined tag ("PARTY", "HOSTILE").
void hudBadge(const char* text, const ImVec4& color) {
    ImGui::SetWindowFontScale(0.75f * kHudScale);
    const ImVec2 size = ImGui::CalcTextSize(text);
    const ImVec2 pad(ImGui::GetFontSize() * 0.35f, 0.0f);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float lift = (ImGui::GetTextLineHeight() / 0.75f - size.y) * 0.5f;  // centred on the full-size line
    const ImVec2 from(at.x, at.y + lift);
    const ImVec2 to(at.x + size.x + pad.x * 2.0f, at.y + lift + size.y);
    ImGui::GetWindowDrawList()->AddRect(from, to, ImGui::GetColorU32(color), 3.0f);
    ImGui::GetWindowDrawList()->AddText(ImVec2(from.x + pad.x, from.y), ImGui::GetColorU32(color), text);
    ImGui::SetWindowFontScale(1.0f * kHudScale);
    ImGui::Dummy(ImVec2(to.x - from.x, ImGui::GetTextLineHeight()));
}

// Round pips, `won` of `count` filled.
void hudPips(std::uint32_t won, std::uint32_t count, const ImVec4& on) {
    const float r = ImGui::GetFontSize() * 0.22f;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float y = at.y + ImGui::GetTextLineHeight() * 0.5f;
    for (std::uint32_t i = 0; i < count; i++) {
        ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(at.x + r + static_cast<float>(i) * r * 2.6f, y), r,
                                                    ImGui::GetColorU32(i < won ? on : rgb(kHudPipOff)));
    }
    ImGui::Dummy(ImVec2(r * 2.6f * static_cast<float>(count), ImGui::GetTextLineHeight()));
}

}  // namespace

void drawPvpHud(const OverlayState& state) {
    const float scale = ImGui::GetFontSize() / kBaseFontSize;
    const float width = ImGui::GetFontSize() * kHudScale * 24.0f;
    ImGui::SetNextWindowPos(ImVec2(kWindowOffset * scale, kWindowOffset * scale), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.0f), ImVec2(width, FLT_MAX));
    ImGui::SetNextWindowBgAlpha(0.0f);  // the gradient below is the background
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 2.0f * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f * scale, 12.0f * scale));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f * scale, 6.0f * scale));
    ImGui::PushStyleColor(ImGuiCol_Border, rgb(kHudBorder));
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
                                        ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin("PvP HUD", nullptr, kFlags)) {
        // Vertical gradient with rounded ends: solid rounded caps, the gradient between them.
        {
            ImDrawList* draw = ImGui::GetWindowDrawList();
            const ImVec2 from = ImGui::GetWindowPos();
            const ImVec2 to(from.x + ImGui::GetWindowSize().x, from.y + ImGui::GetWindowSize().y);
            const float r = 10.0f * scale;
            const ImU32 top = ImGui::GetColorU32(rgb(kHudTop, 0.92f));
            const ImU32 bottom = ImGui::GetColorU32(rgb(kHudBottom, 0.92f));
            draw->AddRectFilled(from, ImVec2(to.x, from.y + r), top, r, ImDrawFlags_RoundCornersTop);
            draw->AddRectFilledMultiColor(ImVec2(from.x, from.y + r), ImVec2(to.x, to.y - r), top, top, bottom, bottom);
            draw->AddRectFilled(ImVec2(from.x, to.y - r), to, bottom, r, ImDrawFlags_RoundCornersBottom);
        }
        ImGui::SetWindowFontScale(kHudScale);
        Tox2PvpBackend& backend = pvpBackend();
        const bool in_battle = backend.inBattle();
        const bool running = backend.matchRunning();

        // Title line: XILLIA 2 - VERSUS - on the left, match state and FPS on the right.
        ImGui::TextColored(rgb(kHudGold), "XILLIA 2");
        ImGui::SameLine();
        ImGui::SetWindowFontScale(0.8f * kHudScale);
        ImGui::TextColored(rgb(kHudPink), "- VERSUS -");
        const std::string status = std::format("{}  |  FPS {:.1f}",
                                               running     ? "1v1 - FIGHTING"
                                               : in_battle ? "1v1 - READY (F3)"
                                                           : "NO BATTLE",
                                               state.frames.flipsPerSecond(FrameStatsHistory::Clock::now()));
        alignRight(ImGui::CalcTextSize(status.c_str()).x);
        ImGui::TextColored(rgb(kHudMuted), "%s", status.c_str());
        ImGui::SetWindowFontScale(1.0f * kHudScale);
        hudRule();

        // The two players: name, side, and HP or KO on the right.
        const std::vector<PvpActorInfo> actors = pvpSnapshot();
        for (int player = 0; player < 2 && in_battle; player++) {
            const std::uint32_t slot = backend.playerSlot(player);
            const auto found = std::find_if(actors.begin(), actors.end(), [slot](const PvpActorInfo& info) {
                return !info.enemy && info.slot == slot;
            });
            if (found == actors.end()) continue;
            std::string name =
                    found->character != 0 ? pvpCharacterName(found->character) : std::format("Member {}", slot + 1);
            std::transform(name.begin(), name.end(), name.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
            const bool hostile = pvpHostile(slot);
            ImGui::TextColored(rgb(kHudGold), "P%d", player + 1);
            ImGui::SameLine();
            ImGui::TextUnformatted(name.c_str());
            ImGui::SameLine();
            hudBadge(hostile ? "HOSTILE" : "PARTY", rgb(hostile ? kHudHostile : kHudParty));
            const std::string hp = found->hp == 0 ? std::string("KO") : std::format("{} HP", found->hp);
            alignRight(ImGui::CalcTextSize(hp.c_str()).x);
            ImGui::TextColored(found->hp == 0 ? rgb(kHudKo) : rgb(hostile ? kHudHostile : kHudParty), "%s", hp.c_str());
        }

        // Rounds: best of N on the left, pips and score on the right.
        if (pvpRounds()) {
            hudRule();
            const std::uint32_t to_win = pvpRoundsToWin();
            ImGui::SetWindowFontScale(0.85f * kHudScale);
            ImGui::TextColored(rgb(kHudMuted), "ROUNDS");
            const pvp::Theme round_theme = backend.theme();
            for (const std::uint32_t best : {3u, 5u}) {
                ImGui::SameLine();
                const std::string label = std::format("Bo{}##hudbest", best);
                if (pvp::choice(round_theme, label.c_str(), to_win == best / 2u + 1u))
                    setPvpRoundsToWin(best / 2u + 1u);
            }
            // Reset starts the next set: the score goes to 0, knocked-out members are revived and both refilled.
            ImGui::SameLine();
            if (ImGui::SmallButton("Reset##hudscore")) {
                resetPvpScore();
                requestPvpRoundReset();
            }
            const std::string score = pvpScore(0) >= to_win   ? std::string("P1 WINS")
                                      : pvpScore(1) >= to_win ? std::string("P2 WINS")
                                                              : std::format("{} - {}", pvpScore(0), pvpScore(1));
            const float pips = ImGui::GetFontSize() * 0.22f * 2.6f * static_cast<float>(to_win);
            const ImGuiStyle& style = ImGui::GetStyle();
            const float right = ImGui::CalcTextSize("P1").x + pips + ImGui::CalcTextSize(score.c_str()).x + pips +
                                ImGui::CalcTextSize("P2").x + style.ItemSpacing.x * 4.0f;
            alignRight(right);
            ImGui::TextUnformatted("P1");
            ImGui::SameLine();
            hudPips(pvpScore(0), to_win, rgb(kHudGold));
            ImGui::SameLine();
            ImGui::TextColored(rgb(kHudGold), "%s", score.c_str());
            ImGui::SameLine();
            hudPips(pvpScore(1), to_win, rgb(kHudGold));
            ImGui::SameLine();
            ImGui::TextUnformatted("P2");
            ImGui::SetWindowFontScale(1.0f * kHudScale);
        }

        // The match settings live here and not in the F2 window; small buttons, so the panel stays a HUD.
        hudRule();
        const pvp::Theme theme = backend.theme();
        ImGui::SetWindowFontScale(0.85f * kHudScale);
        ImGui::TextColored(rgb(kHudMuted), "EVEN STATS");
        ImGui::SameLine();
        if (pvp::choice(theme, pvpEvenStats() ? "On##hudstats" : "Off##hudstats", pvpEvenStats())) {
            setPvpEvenStats(!pvpEvenStats());
        }
        ImGui::TextColored(rgb(kHudMuted), "HP");
        for (const std::uint32_t preset : {0u, 1000u, 3000u, 5000u}) {
            char label[16];
            std::snprintf(label, sizeof(label), preset == 0 ? "Off##hudhp" : "%u##hudhp",
                          static_cast<unsigned>(preset));
            ImGui::SameLine();
            if (pvp::choice(theme, label, pvpHpLimit() == preset)) backend.setHpLimit(preset);
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(pvpHpLimit() == 0);
        if (ImGui::SmallButton("Refill##hud")) backend.refillHp();
        ImGui::EndDisabled();
        ImGui::TextColored(rgb(kHudMuted), "DAMAGE");
        for (const std::uint32_t percent : {50u, 100u, 150u, 200u}) {
            ImGui::SameLine();
            const std::string label = std::format("{}%##huddamage", percent);
            if (pvp::choice(theme, label.c_str(), pvpDamagePercent() == percent)) setPvpDamagePercent(percent);
        }
        ImGui::TextColored(rgb(kHudMuted), "TP");
        ImGui::SameLine();
        if (pvp::choice(theme, pvpInfiniteTp() ? "Infinite##hudtp" : "Normal##hudtp", pvpInfiniteTp())) {
            setPvpInfiniteTp(!pvpInfiniteTp());
        }
        ImGui::SameLine();
        ImGui::TextColored(rgb(kHudMuted), "  BACK OFF");
        ImGui::SameLine();
        if (pvp::choice(theme, pvpBackOff() ? "On##hudbackoff" : "Off##hudbackoff", pvpBackOff())) {
            setPvpBackOff(!pvpBackOff());
        }
        ImGui::TextColored(rgb(kHudMuted), "AC");
        ImGui::SameLine();
        if (pvp::choice(theme, "Balance##hudac", pvpAcLimit())) setPvpAcLimit(true);
        ImGui::SameLine();
        if (pvp::choice(theme, "Chaos##hudac", !pvpAcLimit())) setPvpAcLimit(false);
        ImGui::SameLine();
        if (pvpAcLimit()) {
            ImGui::TextColored(rgb(kHudMuted), "max %u, crits and dodges add", static_cast<unsigned>(kPvpMaxAc));
        } else {
            ImGui::TextColored(rgb(kHudMuted), "weapon AC, guard AC");
        }
        ImGui::SetWindowFontScale(1.0f * kHudScale);
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(4);
}

}  // namespace tox2
