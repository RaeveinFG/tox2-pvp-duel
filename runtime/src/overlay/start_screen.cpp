#include "overlay/start_screen.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <string>
#include <string_view>
#include <vector>

#include "core/fighter_packages.h"
#include "imgui.h"
#include "overlay/game_look.h"

namespace tox2 {
namespace {

constexpr double kPatience = 4.0;  // for the pictures of the menus, which take about a second to read
constexpr double kUnread = 0.5;    // a press this early was meant for something else, like the shortcut on the desktop
constexpr double kFade = 0.25;

// The title screen writes the row in capitals.
constexpr std::array<std::string_view, 3> kWhere = {"Versus: pick ", "VERSUS", " on the title screen."};
constexpr std::string_view kWhereWhole = "Versus: pick VERSUS on the title screen.";
constexpr std::string_view kUnder = "Your story stays as it is.";
constexpr std::string_view kClose = "Any button closes this.";

constexpr ImU32 rgba(int r, int g, int b, int a = 255) { return IM_COL32(r, g, b, a); }

void drawInGameLook(const ImGuiViewport& viewport, float left, const LocalVsFonts& fonts) {
    constexpr float kMiddle = 640, kTop = 246;
    constexpr float kBig = 40, kSmall = 27, kClosing = 21, kFighters = 23, kFighterRow = 30;
    const std::vector<std::string> fighters = fighterLines(fighterPackages());
    const float bottom = 474 + kFighterRow * static_cast<float>(fighters.size());
    constexpr ImU32 kGrey = rgba(200, 200, 200);
    constexpr ImU32 kPurple = rgba(130, 56, 240), kPink = rgba(208, 60, 150);
    constexpr TextColours kLit = {IM_COL32_WHITE, IM_COL32_WHITE, kPurple};
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const GamePage page(draw, viewport, fonts, ImGui::GetTime());
    const ImVec2 from(viewport.Pos.x, page.at(0, kTop).y);
    const ImVec2 to(viewport.Pos.x + viewport.Size.x, page.at(0, bottom).y);
    // A strip of the menus' page across the window. Some of the logos are white, so it gets darker than the page.
    draw->PushClipRect(from, to, true);
    draw->AddRectFilled(from, to, rgba(0, 0, 0, 190));
    page.backdrop();
    draw->PopClipRect();
    const float line = 2.0f * page.scale();
    draw->AddRectFilledMultiColor(from, ImVec2(to.x, from.y + line), kPurple, kPink, kPink, kPurple);
    // The lower edge is the time that is left.
    draw->AddRectFilled(ImVec2(from.x, to.y - line), to, rgba(130, 56, 240, 70));
    const float half = viewport.Size.x * 0.5f * left;
    const float middle = viewport.Pos.x + viewport.Size.x * 0.5f;
    draw->AddRectFilledMultiColor(ImVec2(middle - half, to.y - line), ImVec2(middle + half, to.y), kPurple, kPink,
                                  kPink, kPurple);

    const float whole = page.width(kBig, kWhereWhole);
    float x = kMiddle - whole * 0.5f;
    constexpr float kWhereTop = kTop + 48;
    x += page.shadedText(kBig, x, kWhereTop, IM_COL32_WHITE, kWhere[0]);
    constexpr float kAround = 12;
    page.wordLight(x - kAround, kWhereTop - 1, page.width(kBig, kWhere[1]) + 2 * kAround, kBig + 6);
    x += page.text(kBig, x, kWhereTop, kLit, kWhere[1]);
    page.shadedText(kBig, x, kWhereTop, IM_COL32_WHITE, kWhere[2]);
    page.shadedText(kSmall, kMiddle, kWhereTop + 66, IM_COL32_WHITE, kUnder, Align::Middle);
    float row = kWhereTop + 108;
    for (const std::string& line_of_fighters : fighters) {
        page.shadedText(kFighters, kMiddle, row, IM_COL32_WHITE, line_of_fighters, Align::Middle);
        row += kFighterRow;
    }
    page.shadedText(kClosing, kMiddle, row + 8, kGrey, kClose, Align::Middle);
}

// Raven's colours, for an install whose menu pictures cannot be read.
void drawOnPanel(const ImGuiViewport& viewport, float left, const LocalVsFonts& fonts) {
    constexpr ImU32 kPanel = rgba(0x1c, 0x0d, 0x35, 240), kGold = rgba(0xf0, 0xb4, 0x29);
    const float unit = viewport.Size.y / 1080.0f;
    ImFont* const strong = fonts.bold != nullptr ? fonts.bold : ImGui::GetFont();
    ImFont* const plain = fonts.regular != nullptr ? fonts.regular : ImGui::GetFont();
    struct Line {
        ImFont* font;
        float size;
        ImU32 colour;
        std::string_view text;
    };
    std::vector<Line> lines = {{strong, 40.0f * unit, rgba(0xff, 0xd9, 0x4d), kWhereWhole},
                               {plain, 28.0f * unit, IM_COL32_WHITE, kUnder}};
    const std::vector<std::string> fighters = fighterLines(fighterPackages());
    for (const std::string& line : fighters) lines.push_back({plain, 24.0f * unit, IM_COL32_WHITE, line});
    lines.push_back({plain, 22.0f * unit, rgba(0xb9, 0xa8, 0xd9), kClose});
    const auto extent = [](const Line& line) {
        return line.font->CalcTextSizeA(line.size, FLT_MAX, 0.0f, line.text.data(),
                                        line.text.data() + line.text.size());
    };
    const float pad = 36.0f * unit, gap = 16.0f * unit;
    float width = 0.0f, height = 2.0f * pad - gap;
    for (const Line& line : lines) {
        width = std::max(width, extent(line).x);
        height += extent(line).y + gap;
    }
    // On a narrow window the lines shrink together.
    const float room = viewport.Size.x - 4.0f * pad;
    const float fitting = width > room ? room / width : 1.0f;
    const ImVec2 middle(viewport.Pos.x + viewport.Size.x * 0.5f, viewport.Pos.y + viewport.Size.y * 0.5f);
    const float half = width * fitting * 0.5f + pad;
    const ImVec2 from(middle.x - half, middle.y - height * 0.5f);
    const ImVec2 to(middle.x + half, middle.y + height * 0.5f);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(from, to, kPanel, 10.0f * unit);
    draw->AddRect(from, to, kGold, 10.0f * unit, 0, 2.0f * unit);
    float y = from.y + pad;
    for (const Line& line : lines) {
        const ImVec2 size = extent(line);
        draw->AddText(line.font, line.size * fitting, ImVec2(middle.x - size.x * fitting * 0.5f, y), line.colour,
                      line.text.data(), line.text.data() + line.text.size());
        y += size.y + gap;
    }
    const float reach = (half - pad) * left;
    const float bar = to.y - pad * 0.5f;
    draw->AddRectFilled(ImVec2(middle.x - reach, bar), ImVec2(middle.x + reach, bar + 3.0f * unit), kGold);
}

}  // namespace

std::optional<StartHint::Look> StartHint::frame(double now, bool ready) {
    const bool pressed = pressed_.exchange(false, std::memory_order_relaxed);
    State state = state_.load(std::memory_order_relaxed);
    const auto go = [&](State next) {
        state = next;
        since_ = now;
        state_.store(next, std::memory_order_relaxed);
    };
    if (state == State::Asked) {
        if (!since_) since_ = now;
        if (!ready && now - *since_ < kPatience) return std::nullopt;
        go(State::Shown);
    }
    if (state == State::Shown) {
        const double shown = now - *since_;
        if (shown < kSeconds && !(pressed && shown >= kUnread)) {
            left_ = static_cast<float>(1.0 - shown / kSeconds);
            return Look{.left = left_, .strength = static_cast<float>(std::min(shown / kFade, 1.0))};
        }
        go(State::Leaving);
    }
    if (state == State::Leaving) {
        const double leaving = now - *since_;
        if (leaving < kFade) return Look{.left = left_, .strength = static_cast<float>(1.0 - leaving / kFade)};
        drop();
    }
    since_.reset();
    return std::nullopt;
}

StartHint& startHint() {
    static StartHint hint;
    return hint;
}

void drawStartHint(const StartHint::Look& look, const LocalVsFonts& fonts) {
    const ImGuiViewport& viewport = *ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport.Pos);
    ImGui::SetNextWindowSize(viewport.Size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::Begin("##starthint", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoBackground);
    if (gameLookLoaded()) {
        drawInGameLook(viewport, look.left, fonts);
    } else {
        drawOnPanel(viewport, look.left, fonts);
    }
    if (look.strength < 1.0f) {
        for (ImDrawVert& corner : ImGui::GetWindowDrawList()->VtxBuffer) {
            const auto opacity = static_cast<float>(corner.col >> IM_COL32_A_SHIFT);
            const auto kept = static_cast<ImU32>(opacity * std::max(look.strength, 0.0f) + 0.5f);
            corner.col = (corner.col & ~IM_COL32_A_MASK) | (kept << IM_COL32_A_SHIFT);
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
}

}  // namespace tox2
