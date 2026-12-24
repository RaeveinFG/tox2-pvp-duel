#include "overlay/training_panels.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>

#include "imgui.h"
#include "input/pad_buttons.h"
#include "overlay/overlay_panels.h"

namespace tox2 {

namespace {

constexpr ImU32 rgba(std::uint32_t rgb, float alpha = 1.0f) {
    return IM_COL32((rgb >> 16) & 0xffu, (rgb >> 8) & 0xffu, rgb & 0xffu, static_cast<int>(alpha * 255.0f + 0.5f));
}

constexpr std::uint32_t kPlate = 0x0b051d, kText = 0xffffff, kLabel = 0xcfc6f5;

// Chosen so that people with any of the common colour blindnesses can tell each pair apart on the dark plate.
constexpr std::uint32_t stateColor(FrameState state) {
    switch (state) {
        case FrameState::Free: return 0x2c2350;
        case FrameState::Startup: return 0x2fc98a;
        case FrameState::Active: return 0xf0414f;
        case FrameState::Recovery: return 0x3d8bf0;
        case FrameState::Stun: return 0xf2b632;
        case FrameState::Step: return 0xa79fc4;
    }
    return 0x2c2350;
}

// Text with a shadow, its right end at `at.x` when `right`.
void words(ImDrawList* draw, float size, ImVec2 at, ImU32 color, const std::string& text, bool right = false) {
    ImFont* font = ImGui::GetFont();
    if (right) at.x -= font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()).x;
    const float shadow = std::max(1.0f, size * 0.08f);
    draw->AddText(font, size, ImVec2(at.x + shadow, at.y + shadow), IM_COL32(0, 0, 0, 200), text.c_str());
    draw->AddText(font, size, at, color, text.c_str());
}

// The meter's place, in units of a 1080-line screen from its middle.
constexpr float kCellWidth = 7.0f, kRowHeight = 16.0f, kRowGap = 5.0f, kTop = 940.0f;
constexpr float kHalf = kCellWidth * FrameMeter::kCells * 0.5f;
constexpr float kLeftSide = 214.0f, kRightSide = 86.0f;

struct Row {
    ImDrawList* draw;
    float left, top, u;

    // Whole pixels, or the cells would look unequal.
    float edge(int cell) const { return std::round(left + static_cast<float>(cell) * kCellWidth * u); }
    float height() const { return std::round(kRowHeight * u); }
};

void drawCell(const Row& row, int place, const FrameCell& cell, float alpha) {
    const ImVec2 from(row.edge(place), row.top);
    const ImVec2 to(row.edge(place + 1) - std::max(1.0f, std::floor(row.u)), row.top + row.height());
    row.draw->AddRectFilled(from, to, rgba(stateColor(cell.state), alpha));
    const float line = std::max(2.0f, std::round(3.0f * row.u));
    if (cell.untouchable) row.draw->AddRectFilled(from, ImVec2(to.x, from.y + line), rgba(0xffffff, alpha));
    if (cell.shot && cell.state != FrameState::Active) {
        row.draw->AddRectFilled(ImVec2(from.x, to.y - line), to, rgba(stateColor(FrameState::Active), alpha));
    }
}

// How long each stretch of equal cells was, at its end. The one that still grows gets no number yet, and short ones
// have no room for it.
void drawLengths(const Row& row, const FrameMeter& meter, int player, int first) {
    const float size = 13.0f * row.u;
    const int last = meter.count() - 1;
    for (int end = first; end <= last; ++end) {
        const FrameState state = meter.cell(player, end).state;
        const bool over = end < last ? meter.cell(player, end + 1).state != state : meter.resting();
        if (state == FrameState::Free || !over) continue;
        int length = 1;
        while (end - length >= std::max(0, meter.count() - 2 * FrameMeter::kCells) &&
               meter.cell(player, end - length).state == state) {
            ++length;
        }
        const int shown = std::min(length, end - first + 1);
        const std::string text = std::to_string(length);
        const float width = ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()).x + 3.0f * row.u;
        if (width > static_cast<float>(shown) * kCellWidth * row.u) continue;
        words(row.draw, size, ImVec2(row.edge(end + 1 - first) - 2.0f * row.u, row.top + (row.height() - size) * 0.5f),
              rgba(kText), text, true);
    }
}

std::string frameText(int frame) { return frame > 0 ? std::to_string(frame) : std::string("-"); }

// A stick's direction as on a number pad: an arrow, or a dot for the middle.
void drawDirection(ImDrawList* draw, ImVec2 middle, float size, std::uint8_t direction, ImU32 color) {
    const float x = static_cast<float>((direction - 1) % 3 - 1);
    const float y = static_cast<float>(1 - (direction - 1) / 3);
    if (direction == 5) {
        draw->AddCircleFilled(middle, size * 0.12f, color);
        return;
    }
    const float length = std::hypot(x, y);
    const ImVec2 ahead(x / length * size * 0.5f, y / length * size * 0.5f);
    const auto point = [&](float along, float across) {
        return ImVec2(middle.x + ahead.x * along - ahead.y * across, middle.y + ahead.y * along + ahead.x * across);
    };
    draw->AddTriangleFilled(point(1.0f, 0.0f), point(0.0f, 0.75f), point(0.0f, -0.75f), color);
    draw->AddLine(point(0.1f, 0.0f), point(-0.9f, 0.0f), color, size * 0.2f);
}

// The four symbols in the colours they have on the controller, on a dark disc.
void drawSymbol(ImDrawList* draw, ImVec2 middle, float size, PadButton button) {
    constexpr std::uint32_t kGreen = 0x40e2a0, kRed = 0xff6666, kBlue = 0x7cb2e8, kPink = 0xff69f8;
    draw->AddCircleFilled(middle, size * 0.5f, IM_COL32(20, 14, 40, 255));
    const float half = size * 0.24f, line = std::max(1.5f, size * 0.09f);
    const auto at = [&](float x, float y) { return ImVec2(middle.x + x * half, middle.y + y * half); };
    switch (button) {
        case PadButton::Triangle:
            draw->AddTriangle(at(0.0f, -1.15f), at(1.1f, 0.8f), at(-1.1f, 0.8f), rgba(kGreen), line);
            break;
        case PadButton::Circle: draw->AddCircle(middle, half * 1.05f, rgba(kRed), 0, line); break;
        case PadButton::Cross:
            draw->AddLine(at(-0.9f, -0.9f), at(0.9f, 0.9f), rgba(kBlue), line);
            draw->AddLine(at(-0.9f, 0.9f), at(0.9f, -0.9f), rgba(kBlue), line);
            break;
        case PadButton::Square: draw->AddRect(at(-0.9f, -0.9f), at(0.9f, 0.9f), rgba(kPink), 0.0f, 0, line); break;
        default: break;
    }
}

}  // namespace

void drawFrameMeter(const FrameMeter& meter) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImDrawList* draw = ImGui::GetBackgroundDrawList();
    const float u = viewport->Size.y / 1080.0f;
    const float mid = viewport->Pos.x + viewport->Size.x * 0.5f;
    const float left = std::round(mid - kHalf * u);
    const float right = left + 2.0f * kHalf * u;
    const float top = viewport->Pos.y + kTop * u;
    constexpr float kHead = 18.0f, kPad = 6.0f, kLabelSize = 13.0f, kNumberSize = 17.0f;
    draw->AddRectFilled(ImVec2(left - kLeftSide * u, top - (kHead + kPad) * u),
                        ImVec2(right + kRightSide * u, top + (2.0f * kRowHeight + kRowGap + kPad) * u),
                        rgba(kPlate, 0.72f), 8.0f * u);

    // The columns' right ends, from the cells' edges.
    constexpr float kFirst = -134.0f, kLands = -80.0f, kTotal = -14.0f, kAdvantage = 70.0f;
    const auto label = [&](float x, const char* text) {
        words(draw, kLabelSize * u, ImVec2(x, top - (kHead + 1.0f) * u), rgba(kLabel), text, true);
    };
    label(left + kFirst * u, "START");
    label(left + kLands * u, "HIT");
    label(left + kTotal * u, "TOTAL");
    label(right + kAdvantage * u, "ADV");

    // This round of the row, over what is left of the one before; a gap between the two shows where it goes on.
    constexpr int kGap = 3;
    const int first = meter.count() == 0 ? 0 : (meter.count() - 1) / FrameMeter::kCells * FrameMeter::kCells;
    const int filled = meter.count() - first;
    for (int player = 0; player < 2; ++player) {
        const Row row{.draw = draw,
                      .left = left,
                      .top = std::round(top + static_cast<float>(player) * (kRowHeight + kRowGap) * u),
                      .u = u};
        for (int place = 0; place < FrameMeter::kCells; ++place) {
            const bool old = place >= filled + kGap && first > 0;
            drawCell(row, place,
                     place < filled ? meter.cell(player, first + place)
                     : old          ? meter.cell(player, first - FrameMeter::kCells + place)
                                    : FrameCell{},
                     place < filled ? 1.0f
                     : old          ? 0.4f
                                    : 0.6f);
        }
        drawLengths(row, meter, player, first);

        const float text_y = row.top + (row.height() - kNumberSize * u) * 0.5f;
        words(draw, kNumberSize * u, ImVec2(left - (kLeftSide - 10.0f) * u, text_y), rgba(kPlayerColors[player]),
              player == 0 ? "P1" : "P2");
        const FrameNumbers& numbers = meter.numbers(player);
        const auto number = [&](float x, const std::string& text) {
            words(draw, kNumberSize * u, ImVec2(x, text_y), rgba(kText), text, true);
        };
        number(left + kFirst * u, frameText(numbers.first_active));
        number(left + kLands * u, frameText(numbers.lands));
        number(left + kTotal * u, frameText(numbers.over ? numbers.total : 0));
        const std::optional<int> advantage = meter.advantage(player);
        number(right + kAdvantage * u, !advantage        ? std::string("-")
                                       : *advantage == 0 ? std::string("0")
                                                         : std::format("{:+}", *advantage));
    }
}

void drawAttackData(const std::array<AttackData, 2>& data) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImDrawList* draw = ImGui::GetBackgroundDrawList();
    const float u = viewport->Size.y / 1080.0f;
    constexpr float kWidth = 300.0f, kEdge = 24.0f, kTopLine = 330.0f, kRow = 27.0f, kPad = 9.0f, kSize = 18.0f;
    constexpr std::array<float, 2> kColumns = {214.0f, 286.0f};  // the right ends
    const float left = viewport->Pos.x + viewport->Size.x - (kEdge + kWidth) * u;
    const float top = viewport->Pos.y + kTopLine * u;
    draw->AddRectFilled(ImVec2(left, top), ImVec2(left + kWidth * u, top + (6.0f * kRow + 2.0f * kPad - 4.0f) * u),
                        rgba(kPlate, 0.72f), 8.0f * u);
    const auto line = [&](int row, const char* label, auto&& text, auto&& color) {
        const float y = top + (kPad + static_cast<float>(row) * kRow) * u;
        words(draw, kSize * u, ImVec2(left + 14.0f * u, y), rgba(kLabel), label);
        for (std::size_t player = 0; player < data.size(); ++player) {
            words(draw, kSize * u, ImVec2(left + kColumns[player] * u, y), color(player), text(player), true);
        }
    };
    const auto white = [](std::size_t) { return rgba(kText); };
    const auto number = [&](int AttackData::* value) {
        return [&data, value](std::size_t player) { return frameText(data[player].*value); };
    };
    line(
            0, "DAMAGE", [](std::size_t player) { return std::string(player == 0 ? "P1" : "P2"); },
            [](std::size_t player) { return rgba(kPlayerColors[player]); });
    line(1, "Last hit", number(&AttackData::last), white);
    line(2, "Combo", number(&AttackData::damage), white);
    line(
            3, "of full HP",
            [&](std::size_t player) {
                return data[player].damage > 0 ? std::to_string(data[player].percent) + "%" : std::string("-");
            },
            white);
    line(4, "Hits", number(&AttackData::hits), white);
    line(5, "Best combo", number(&AttackData::best_damage), white);
}

void drawInputHistory(const InputHistory& history, int player) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImDrawList* draw = ImGui::GetBackgroundDrawList();
    const float u = viewport->Size.y / 1080.0f;
    constexpr float kWidth = 236.0f, kEdge = 24.0f, kTopLine = 490.0f, kRow = 29.0f, kPad = 6.0f, kMark = 25.0f;
    const float left =
            player == 0 ? viewport->Pos.x + kEdge * u : viewport->Pos.x + viewport->Size.x - (kEdge + kWidth) * u;
    const float top = viewport->Pos.y + kTopLine * u;
    if (history.size() == 0) return;
    draw->AddRectFilled(ImVec2(left, top),
                        ImVec2(left + kWidth * u, top + (static_cast<float>(history.size()) * kRow + 2.0f * kPad) * u),
                        rgba(kPlate, 0.62f), 8.0f * u);
    struct Mark {
        PadButton button;
        const char* name;  // none for the four with a symbol
    };
    constexpr std::array<Mark, 12> kMarks = {{{PadButton::Cross, nullptr},
                                              {PadButton::Circle, nullptr},
                                              {PadButton::Square, nullptr},
                                              {PadButton::Triangle, nullptr},
                                              {PadButton::L1, "L1"},
                                              {PadButton::R1, "R1"},
                                              {PadButton::L2, "L2"},
                                              {PadButton::R2, "R2"},
                                              {PadButton::L3, "L3"},
                                              {PadButton::R3, "R3"},
                                              {PadButton::Start, "ST"},
                                              {PadButton::Select, "SE"}}};
    for (std::size_t back = 0; back < history.size(); ++back) {
        const InputEntry& entry = history.entry(back);
        const float middle = top + (kPad + (static_cast<float>(back) + 0.5f) * kRow) * u;
        constexpr float kCount = 17.0f;
        words(draw, kCount * u, ImVec2(left + 44.0f * u, middle - kCount * 0.5f * u), rgba(kLabel),
              std::to_string(entry.frames), true);
        float x = left + 66.0f * u;
        drawDirection(draw, ImVec2(x, middle), kMark * u, entry.left, rgba(kText));
        x += (kMark + 6.0f) * u;
        if (entry.right != 5) {
            // The right stick, in a ring.
            draw->AddCircle(ImVec2(x, middle), kMark * 0.52f * u, rgba(kLabel), 0, std::max(1.0f, 1.5f * u));
            drawDirection(draw, ImVec2(x, middle), kMark * 0.62f * u, entry.right, rgba(kLabel));
            x += (kMark + 6.0f) * u;
        }
        for (const Mark& mark : kMarks) {
            if ((entry.buttons & padButtonBit(mark.button)) == 0) continue;
            if (x + kMark * 0.5f * u > left + kWidth * u) break;  // a hand that lies on the controller
            if (mark.name == nullptr) {
                drawSymbol(draw, ImVec2(x, middle), kMark * u, mark.button);
            } else {
                const float half = kMark * 0.5f * u;
                draw->AddRectFilled(ImVec2(x - half, middle - half * 0.8f), ImVec2(x + half, middle + half * 0.8f),
                                    IM_COL32(20, 14, 40, 255), 5.0f * u);
                const float size = 14.0f * u;
                const ImVec2 extent = ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0.0f, mark.name);
                words(draw, size, ImVec2(x - extent.x * 0.5f, middle - extent.y * 0.5f), rgba(kText), mark.name);
            }
            x += (kMark + 3.0f) * u;
        }
    }
}

}  // namespace tox2
