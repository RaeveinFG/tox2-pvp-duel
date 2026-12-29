#include "core/fighter_packages.h"
#include "overlay/local_vs_screen.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <chrono>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "core/guest_fighter.h"
#include "core/training_options.h"
#include "overlay/game_look.h"
#include "overlay/overlay_panels.h"
#include "overlay/ui_font.h"

namespace tox2 {
namespace {

// The layout is Raven's mockup at 1920x1080, in pixels; everything is scaled by the screen height / 1080.
constexpr float kLayoutHeight = 1080.0f;
constexpr float kPanelWidth = 1240.0f;
constexpr float kPanelBorder = 5.0f;
constexpr float kPanelRounding = 22.0f;
constexpr float kPadTop = 44.0f, kPadSide = 52.0f, kPadBottom = 38.0f;
constexpr float kTitleSize = 58.0f, kTitleSpacing = 22.0f;
constexpr float kSubSize = 27.0f, kSubGap = 10.0f;
constexpr float kColumnsGap = 36.0f, kColumnGap = 30.0f;
constexpr float kCardBorder = 4.0f, kCardRounding = 16.0f;
constexpr float kCardPadTop = 26.0f, kCardPadSide = 30.0f, kCardPadBottom = 24.0f;
constexpr float kTagSize = 34.0f, kTagGap = 14.0f;
constexpr float kFaceRadius = 46.0f;
constexpr float kRowSize = 29.0f, kRowPadY = 9.0f, kRowPadX = 10.0f;
constexpr float kNoteSize = 23.0f, kNoteLine = 1.45f;
constexpr float kSwordHeight = 68.0f;  // the picture of Yuri's sword, across the card
constexpr float kFootGap = 34.0f, kTestSize = 27.0f, kControlsSize = 23.0f, kControlsLine = 1.5f;

constexpr ImU32 rgba(int r, int g, int b, float a = 1.0f) {
    return IM_COL32(r, g, b, static_cast<int>(a * 255.0f + 0.5f));
}

constexpr ImU32 kPanelBg = rgba(38, 20, 84, 0.97f);
constexpr ImU32 kGold = rgba(0xff, 0xb6, 0x2e);
constexpr ImU32 kTitle = rgba(0xff, 0xd2, 0x3e);
constexpr ImU32 kTitleShadow = rgba(0x7a, 0x4d, 0x00);
constexpr ImU32 kSub = rgba(0xe8, 0xe2, 0xff);
constexpr ImU32 kCardBg = rgba(16, 8, 40, 0.65f);
constexpr ImU32 kFaceBg = rgba(16, 8, 40);
constexpr ImU32 kKey = rgba(0xcf, 0xc6, 0xf5);
constexpr ImU32 kNote = rgba(0xd9, 0xf2, 0xff);
constexpr ImU32 kReady = rgba(0xb9, 0xff, 0xce);
constexpr ImU32 kSelectedBg = rgba(0xff, 0xb6, 0x2e, 0.16f);
constexpr std::array<ImU32, 2> kPlayerColor = {rgba(0x37, 0xb6, 0xff), rgba(0xff, 0x5f, 0x9e)};

// Draws text in one of the screen's fonts at a layout size, scaled. Without a bold font, bold is the regular one
// drawn twice, one pixel apart.
class Painter {
public:
    Painter(ImDrawList* draw, const LocalVsFonts& fonts, float scale)
        : draw_(draw),
          regular_(fonts.regular != nullptr ? fonts.regular : ImGui::GetFont()),
          bold_(fonts.bold),
          title_(fonts.title),
          names_(fonts.names),
          scale_(scale) {}

    float px(float layout) const { return layout * scale_; }

    float width(float size, const char* text, bool bold = false) const {
        return font(text, bold, size)->CalcTextSizeA(px(size), FLT_MAX, 0.0f, text).x;
    }

    void text(float size, ImVec2 at, ImU32 color, const char* text, bool bold = false) const {
        draw_->AddText(font(text, bold, size), px(size), at, color, text);
        if (bold && bold_ == nullptr) draw_->AddText(regular_, px(size), ImVec2(at.x + 1.0f, at.y), color, text);
    }

    // Centred between `left` and `right`; returns the y under the line.
    float centred(float size, float left, float right, float y, ImU32 color, const char* text, bool bold = false,
                  float line = 1.25f) const {
        this->text(size, ImVec2(left + (right - left - width(size, text, bold)) * 0.5f, y), color, text, bold);
        return y + px(size) * line;
    }

    ImDrawList* draw() const { return draw_; }

private:
    // Page titles (the title size) use the title font when there is one.
    ImFont* font(const char* text, bool bold, float size) const {
        if (names_ != nullptr && beyondLatin1(text)) return names_;
        if (size >= kTitleSize && title_ != nullptr) return title_;
        return bold && bold_ != nullptr ? bold_ : regular_;
    }

    ImDrawList* draw_;
    ImFont* regular_;
    ImFont* bold_;
    ImFont* title_;
    ImFont* names_;
    float scale_;
};

// The pad names are lower case ("circle"); the pages write them like the game's own help line.
std::string capitalised(std::string_view name) {
    std::string text(name);
    if (!text.empty() && text[0] >= 'a' && text[0] <= 'z') text[0] = static_cast<char>(text[0] - 'a' + 'A');
    return text;
}

// A page's panel: Raven's menu panel, or a gold-edged box without the art.
void panel(const Painter& p, ImVec2 from, ImVec2 to) {
    if (drawMenuPiece(p.draw(), MenuPiece::MenuPanel, from, to, p.px(1.0f))) return;
    p.draw()->AddRectFilled(from, to, kPanelBg, p.px(kPanelRounding));
    p.draw()->AddRect(from, to, kGold, p.px(kPanelRounding), 0, p.px(kPanelBorder));
}

// The selected row's highlight: Raven's row piece, or a gold-edged box without the art.
void litRow(const Painter& p, ImVec2 from, ImVec2 to, MenuPiece piece = MenuPiece::RowHighlight) {
    // The art has a cursor arrow at its left end: the row starts further left so the arrow clears the text.
    if (drawMenuPiece(p.draw(), piece, ImVec2(from.x - p.px(20.0f), from.y), to, p.px(1.0f))) return;
    p.draw()->AddRectFilled(from, to, kSelectedBg, p.px(8.0f));
    p.draw()->AddRect(from, to, kGold, p.px(8.0f), 0, p.px(3.0f));
}

float rowHeight() { return kRowSize * 1.25f + 2.0f * kRowPadY; }
float noteHeight() { return 2.0f * kNoteSize * kNoteLine + 12.0f; }

// A half's height in layout pixels: every fighter has the Version row and its two explanation lines.
float cardHeight(const LocalVsModel& model, int player) {
    const PlayerPick& pick = model.pick(player);
    // Character, Level, Version, Control, Ready, plus the skin of the weapon and the costume. Yuri also has a picture
    // of his sword.
    float height = kCardPadTop + kTagSize * 1.2f + kTagGap + rowHeight() * 5.0f + noteHeight() + kCardPadBottom;
    if (model.shows(player, SelectRow::Skin)) height += rowHeight();
    if (model.costume(player) != nullptr) height += rowHeight();
    if (model.shows(player, SelectRow::Inputs)) height += rowHeight();
    if (pick.yuri && yuriSwordLoaded({pick.guest, pick.skin_index})) height += kSwordHeight;
    return height;
}

// One player's card: the rows, the cursor and the Ready state.
void drawCard(const Painter& p, const LocalVsModel& model, int player, const std::string& name, ImVec2 from,
              float width, float height, const std::string& cancel_hint) {
    const PlayerPick& pick = model.pick(player);
    const WeaponOption* skin = model.skin(player);
    const CostumeOption* costume = model.costume(player);
    ImDrawList* draw = p.draw();
    const ImU32 color = kPlayerColor[player];
    const ImVec2 to(from.x + width, from.y + p.px(height));
    if (!drawMenuPiece(draw, pick.ready ? MenuPiece::CardReady : MenuPiece::CardNormal, from, to, p.px(1.0f))) {
        draw->AddRectFilled(from, to, kCardBg, p.px(kCardRounding));
        draw->AddRect(from, to, pick.ready ? kReady : color, p.px(kCardRounding), 0, p.px(kCardBorder));
    }

    struct Row {
        SelectRow row;
        std::string key;
        std::string value;
    };
    std::vector<Row> rows;
    rows.push_back({SelectRow::Character, "Character", model.name(player)});
    if (model.shows(player, SelectRow::Level)) {
        rows.push_back({SelectRow::Level, "Level", std::format("{}", pick.level())});
    }
    if (model.shows(player, SelectRow::Skin)) {
        rows.push_back({SelectRow::Skin, "Skin", skin != nullptr ? skin->name : "Default"});
    }
    if (costume != nullptr) rows.push_back({SelectRow::Costume, "Costume", costume->name});
    if (model.otherGuest(player) == nullptr) {
        rows.push_back({SelectRow::Variant, "Version",
                        pick.yuri ? characterVersionName(kFirstCharacter, pick.version)
                                  : characterVersionName(pick.character, pick.version)});
        if (model.shows(player, SelectRow::Inputs)) {
            rows.push_back({SelectRow::Inputs, "Inputs", inputStyleName(pick.inputs)});
        }
        rows.push_back({SelectRow::Control, "Control", controlModeName(pick.control)});
    }
    rows.push_back({SelectRow::Ready, pick.ready ? "READY" : "Ready", pick.ready ? cancel_hint : ""});

    const float left = from.x + p.px(kCardPadSide);
    const float right = to.x - p.px(kCardPadSide);
    float y = from.y + p.px(kCardPadTop);
    const char* tag = player == 0 ? "P1" : "P2";
    p.text(kTagSize, ImVec2(left, y), color, tag, true);
    if (!name.empty()) {
        constexpr float kNameGap = 16.0f;
        p.text(kRowSize, ImVec2(left + p.width(kTagSize, tag, true) + p.px(kNameGap), y + p.px(kTagSize - kRowSize)),
               IM_COL32_WHITE, name.c_str(), true);
    }
    // The character's portrait, as a medallion on the card's top edge so the rows keep their places. P2's face is
    // mirrored so the two face each other.
    {
        const ImVec2 centre(right - p.px(kFaceRadius), from.y + p.px(kCardPadTop * 0.5f));
        const std::uint32_t face = selectFace(model, player);
        if (versusFaceLoaded(face)) {
            draw->AddCircleFilled(centre, p.px(kFaceRadius + 6.0f), kFaceBg);
            drawFaceDisc(draw, centre, p.px(kFaceRadius), face, player == 1);
            draw->AddCircle(centre, p.px(kFaceRadius + 2.0f), pick.ready ? kReady : color, 0, p.px(kCardBorder));
            draw->AddCircle(centre, p.px(kFaceRadius + 5.0f), kGold, 0, p.px(2.0f));
        }
    }
    y += p.px(kTagSize * 1.2f + kTagGap);
    for (const Row& row : rows) {
        const bool lit = !pick.ready && pick.row == row.row;
        const ImVec2 row_from(left - p.px(kRowPadX), y);
        const ImVec2 row_to(right + p.px(kRowPadX), y + p.px(rowHeight()));
        if (lit) {
            litRow(p, row_from, row_to);
        }
        const float text_y = y + p.px(kRowPadY);
        const bool is_ready = row.row == SelectRow::Ready;
        const ImU32 key_color = is_ready ? kReady : (lit ? IM_COL32_WHITE : kKey);
        p.text(kRowSize, ImVec2(left, text_y), key_color, row.key.c_str(), lit || is_ready);
        if (!row.value.empty()) {
            // Arrows show that left and right change the value.
            const std::string shown = !is_ready && lit ? "<  " + row.value + "  >" : row.value;
            const ImU32 value_color = is_ready ? kReady : IM_COL32_WHITE;
            // Long names get smaller letters instead of running into the label.
            constexpr float kKeyGap = 18.0f;
            const float room = right - left - p.width(kRowSize, row.key.c_str(), true) - p.px(kKeyGap);
            const float size = kRowSize * std::min(1.0f, room / p.width(kRowSize, shown.c_str(), true));
            p.text(size, ImVec2(right - p.width(size, shown.c_str(), true), text_y + p.px((kRowSize - size) * 0.5f)),
                   value_color, shown.c_str(), true);
        }
        y += p.px(rowHeight());
        // Yuri's sword goes under its row, or under the level when he has only the one.
        const bool last_look = row.row == (model.shows(player, SelectRow::Skin) ? SelectRow::Skin : SelectRow::Level);
        if (last_look && pick.yuri &&
            drawYuriSword(draw, ImVec2(left, y), ImVec2(right, y + p.px(kSwordHeight)),
                          {pick.guest, pick.skin_index})) {
            y += p.px(kSwordHeight);
        }
        if (row.row == (model.otherGuest(player) != nullptr ? SelectRow::Character : SelectRow::Variant)) {
            // The chosen version, explained, so players know what they pick.
            float note_y = y + p.px(6.0f);
            for (const std::string& line : selectNote(model, player)) {
                p.text(kNoteSize, ImVec2(left, note_y), kNote, line.c_str());
                note_y += p.px(kNoteSize * kNoteLine);
            }
            y += p.px(noteHeight());
        }
    }
}

}  // namespace

std::uint32_t selectFace(const LocalVsModel& model, int player) {
    if (model.otherGuest(player) != nullptr) return 0;
    const PlayerPick& pick = model.pick(player);
    return pick.yuri ? guestFace(pick.guest) : pick.character;
}

std::array<std::string, 2> selectNote(const LocalVsModel& model, int player) {
    if (const OtherGuest* other = model.otherGuest(player))
        return {"Ready closes the game and starts it again",
                std::format("with {}. Save your story first.", other->name)};
    const PlayerPick& pick = model.pick(player);
    // A guest's own lines are about their own controls, so with everybody's inputs these stand there on every row.
    if (model.shows(player, SelectRow::Inputs) && pick.inputs == InputStyle::Tales)
        return {"Left stick, Cross and a direction,", "like everybody else. 12 free slots."};
    if (pick.row == SelectRow::Inputs && !pick.ready)
        return {"The D-pad moves, artes by motion.", "8 free slots as shortcuts."};
    if (pick.yuri) return guestFighter(pick.guest).note;
    const std::array<const char*, 2> note = characterVersionDescription(pick.character, pick.version);
    return {note[0], note[1]};
}

void drawLocalVsScreen(const LocalVsModel& model, std::uint32_t rounds_to_win, const std::string& status,
                       std::string_view enter, std::string_view back, const LocalVsFonts& fonts,
                       const OnlineSelectInfo* online) {
    if (gameLookLoaded()) {
        drawLocalVsInGameLook(model, rounds_to_win, status, enter, back, fonts, online);
        return;
    }
    std::string rounds_line = rounds_to_win == 0 ? std::string("Training: pick your fighter, then the opponent.")
                                                 : std::format("Pick your fighter. Best of {}.", rounds_to_win * 2 - 1);
    if (online != nullptr) {
        const std::string kind = rounds_to_win == 0 ? "Training" : std::format("Best of {}", rounds_to_win * 2 - 1);
        rounds_line = std::format("You are P{}. {}.  \xc2\xb7  {}", online->player + 1, kind, online->line);
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    // Fit the 1240 px panel into narrow windows too.
    const float scale = std::min(viewport->Size.y / kLayoutHeight, viewport->Size.x / (kPanelWidth + 2.0f * kPadSide));

    ImGui::SetNextWindowPos(viewport->Pos);
    ImGui::SetNextWindowSize(viewport->Size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.043f, 0.02f, 0.114f, 0.88f));
    ImGui::Begin("##localvs", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoInputs);
    const Painter p(ImGui::GetWindowDrawList(), fonts, scale);
    ImDrawList* draw = p.draw();

    const float card = std::max(cardHeight(model, 0), cardHeight(model, 1));
    const float height = kPadTop + kTitleSize * 1.15f + kSubGap + kSubSize * 1.25f + kColumnsGap + card + kFootGap +
                         kTestSize * 1.3f + 12.0f + 2.0f * kControlsSize * kControlsLine + kPadBottom;
    const ImVec2 from(viewport->Pos.x + (viewport->Size.x - p.px(kPanelWidth)) * 0.5f,
                      viewport->Pos.y + std::max(0.0f, (viewport->Size.y - p.px(height)) * 0.5f));
    const ImVec2 to(from.x + p.px(kPanelWidth), from.y + p.px(height));
    for (int i = 3; i >= 1; --i) {
        // A soft gold glow around the panel.
        const float grow = p.px(6.0f * static_cast<float>(i));
        draw->AddRect(ImVec2(from.x - grow, from.y - grow), ImVec2(to.x + grow, to.y + grow),
                      rgba(0xff, 0xb6, 0x2e, 0.07f), p.px(kPanelRounding) + grow, 0, p.px(6.0f));
    }
    panel(p, from, to);

    const float left = from.x + p.px(kPadSide);
    const float right = to.x - p.px(kPadSide);
    float y = from.y + p.px(kPadTop);

    // Title with wide letter spacing and a dark drop shadow.
    const char* const title = online != nullptr ? "ONLINE" : "LOCAL VS";
    float title_width = 0.0f;
    for (const char* c = title; *c != '\0'; ++c) {
        const char glyph[2] = {*c, '\0'};
        title_width += p.width(kTitleSize, glyph, true) + p.px(kTitleSpacing);
    }
    title_width -= p.px(kTitleSpacing);
    float x = left + (right - left - title_width) * 0.5f;
    for (const char* c = title; *c != '\0'; ++c) {
        const char glyph[2] = {*c, '\0'};
        p.text(kTitleSize, ImVec2(x, y + p.px(2.0f)), kTitleShadow, glyph, true);
        p.text(kTitleSize, ImVec2(x, y), kTitle, glyph, true);
        x += p.width(kTitleSize, glyph, true) + p.px(kTitleSpacing);
    }
    y += p.px(kTitleSize * 1.15f + kSubGap);
    y = p.centred(kSubSize, left, right, y, kSub, rounds_line.c_str());
    y += p.px(kColumnsGap);

    const std::string back_name = capitalised(back);
    const std::string cancel_hint = back_name + ": cancel";

    const float gap = p.px(kColumnGap);
    const float card_width = (right - left - gap) * 0.5f;
    const std::array<std::string, 2> names = online != nullptr ? online->names : std::array<std::string, 2>{};
    drawCard(p, model, 0, names[0], ImVec2(left, y), card_width, card, cancel_hint);
    drawCard(p, model, 1, names[1], ImVec2(left + card_width + gap, y), card_width, card, cancel_hint);
    y += p.px(card + kFootGap);

    const int seconds = model.secondsLeft(LocalVsModel::Clock::now());
    std::string headline;
    ImU32 headline_color = kGold;
    if (!status.empty()) {
        headline = status;
    } else if (seconds > 0) {
        headline = std::format("Starting in {}...  {} cancels", seconds, back_name);
        headline_color = kReady;
    } else if (std::ranges::any_of(std::array{0, 1}, [&model](int player) {
                   return model.pick(player).version == CharacterVersion::Chaos;
               })) {
        headline = "A player picked Chaos: the game's own ailment rules for both. Artes stay Balanced.";
    } else {
        headline = "Artes: set on the next page, after both players are ready.";
        headline_color = kSub;
    }
    y = p.centred(kTestSize, left, right, y, headline_color, headline.c_str(), true, 1.3f);
    y += p.px(12.0f);

    y = p.centred(kControlsSize, left, right, y, kSub,
                  online != nullptr ? "Each player picks on their own PC. Up/down: row \xc2\xb7 left/right: change"
                                    : "Each player uses their own controller. Up/down: row \xc2\xb7 left/right: change",
                  false, kControlsLine);
    const std::string buttons =
            std::format("{}: next / ready \xc2\xb7 {}: back, or leave from the top row \xc2\xb7 F6 closes",
                        capitalised(enter), back_name);
    p.centred(kControlsSize, left, right, y, kSub, buttons.c_str(), false, kControlsLine);

    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

namespace {

// A page in the middle of the screen: the darkened game behind it, the panel, a title and a line under it. The page is
// drawn between its construction and its end.
class PageFrame {
public:
    // `width` and `content` (the height of everything under the line) are in layout pixels. A page that is too large
    // for the screen shrinks, with a small margin.
    PageFrame(const char* id, const LocalVsFonts& fonts, float width, float content, const char* title,
              const char* subtitle)
        : painter_(openWindow(id, fonts, width, content + kAround)) {
        const Painter& p = painter_;
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        const float height = content + kAround;
        const ImVec2 from(viewport->Pos.x + (viewport->Size.x - p.px(width)) * 0.5f,
                          viewport->Pos.y + std::max(0.0f, (viewport->Size.y - p.px(height)) * 0.5f));
        const ImVec2 to(from.x + p.px(width), from.y + p.px(height));
        for (int i = 3; i >= 1; --i) {
            // A soft gold glow around the panel, as on the character select.
            const float grow = p.px(6.0f * static_cast<float>(i));
            p.draw()->AddRect(ImVec2(from.x - grow, from.y - grow), ImVec2(to.x + grow, to.y + grow),
                              rgba(0xff, 0xb6, 0x2e, 0.07f), p.px(kPanelRounding) + grow, 0, p.px(6.0f));
        }
        panel(p, from, to);
        left = from.x + p.px(kPadSide);
        right = to.x - p.px(kPadSide);
        y = from.y + p.px(kPadTop);
        p.centred(kTitleSize, left, right + p.px(3.0f), y + p.px(2.0f), kTitleShadow, title, true);
        y = p.centred(kTitleSize, left, right, y, kTitle, title, true, 1.15f) + p.px(kSubGap);
        y = p.centred(kSubSize, left, right, y, kSub, subtitle) + p.px(kColumnsGap);
    }
    ~PageFrame() {
        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);
    }
    PageFrame(const PageFrame&) = delete;
    PageFrame& operator=(const PageFrame&) = delete;

    const Painter& painter() const { return painter_; }

    // The end of every page: a note and two lines about the pad.
    static constexpr float kFootHeight =
            kFootGap + kNoteSize * kNoteLine + 12.0f + 2.0f * kControlsSize * kControlsLine;
    void foot(std::string_view note, const std::vector<GamePage::Help>& help) {
        const Painter& p = painter_;
        y += p.px(kFootGap);
        y = p.centred(kNoteSize, left, right, y, kNote, std::string(note).c_str(), false, kNoteLine) + p.px(12.0f);
        // The directions in one line and the buttons in the next, in words: this look has no pictures of them.
        std::array<std::string, 2> lines;
        for (const GamePage::Help& entry : help) {
            const bool up_down = entry.button == "updown", moves = up_down || entry.button == "leftright";
            std::string& line = lines[moves ? 0 : 1];
            if (!line.empty()) line += " \xc2\xb7 ";
            line += moves ? std::string(up_down ? "Up/down" : "Left/right") : capitalised(entry.button);
            line += ": " + entry.text;
        }
        for (const std::string& line : lines)
            y = p.centred(kControlsSize, left, right, y, kSub, line.c_str(), false, kControlsLine);
    }

    // The area inside the panel; `y` goes down as the page is drawn.
    float left = 0.0f;
    float right = 0.0f;
    float y = 0.0f;

private:
    // The title, the line under it and the panel's edges.
    static constexpr float kAround =
            kPadTop + kTitleSize * 1.15f + kSubGap + kSubSize * 1.25f + kColumnsGap + kPadBottom;

    static Painter openWindow(const char* id, const LocalVsFonts& fonts, float width, float height) {
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        const float scale = std::min({viewport->Size.y / kLayoutHeight, viewport->Size.x / (width + 2.0f * kPadSide),
                                      viewport->Size.y * 0.96f / height});
        ImGui::SetNextWindowPos(viewport->Pos);
        ImGui::SetNextWindowSize(viewport->Size);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.043f, 0.02f, 0.114f, 0.88f));
        ImGui::Begin(id, nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoInputs);
        return Painter(ImGui::GetWindowDrawList(), fonts, scale);
    }

    Painter painter_;
};

// Names next to each other, the chosen one lit. The marks on both sides show how to change it.
void drawTabs(PageFrame& page, std::span<const char* const> names, std::size_t chosen, float tab_width,
              const char* before, const char* after) {
    const Painter& p = page.painter();
    const float middle = (page.left + page.right) * 0.5f;
    const float half = p.px(tab_width) * static_cast<float>(names.size()) * 0.5f;
    const float height = p.px(rowHeight());
    const float text_y = page.y + p.px(kRowPadY);
    float left = middle - half;
    for (std::size_t i = 0; i < names.size(); ++i) {
        const float right = left + p.px(tab_width);
        const bool lit = i == chosen;
        if (lit) {
            p.draw()->AddRectFilled(ImVec2(left, page.y), ImVec2(right, page.y + height), kSelectedBg, p.px(8.0f));
            p.draw()->AddRect(ImVec2(left, page.y), ImVec2(right, page.y + height), kGold, p.px(8.0f), 0, p.px(3.0f));
        }
        p.centred(kRowSize, left, right, text_y, lit ? IM_COL32_WHITE : kKey, names[i], lit);
        left = right;
    }
    const float out = half + p.px(24.0f);
    p.text(kRowSize, ImVec2(middle - out - p.width(kRowSize, before, true), text_y), kGold, before, true);
    p.text(kRowSize, ImVec2(middle + out, text_y), kGold, after, true);
    page.y += height;
}

constexpr float kRowsGap = 8.0f;
// Where the text of a row begins and ends. The arrow of the highlight reaches further into the row on the left.
constexpr float kRowTextLeft = kRowPadX + 20.0f, kRowTextRight = kRowPadX + 10.0f;

void drawPageRow(PageFrame& page, const MenuRow& row) {
    const Painter& p = page.painter();
    const ImVec2 row_from(page.left, page.y);
    const ImVec2 row_to(page.right, page.y + p.px(rowHeight()));
    if (row.lit) litRow(p, row_from, row_to);
    const float text_y = page.y + p.px(kRowPadY);
    if (row.value.empty()) {
        p.centred(kRowSize, page.left, page.right, text_y, row.lit ? kReady : kKey, row.label.c_str(), true);
    } else {
        p.text(kRowSize, ImVec2(page.left + p.px(kRowTextLeft), text_y), row.lit ? IM_COL32_WHITE : kKey,
               row.label.c_str(), row.lit);
        // Arrows show that left and right change the value.
        const std::string shown = row.lit && row.changes ? "<  " + row.value + "  >" : row.value;
        const float right = page.right - p.px(kRowTextRight);
        p.text(kRowSize, ImVec2(right - p.width(kRowSize, shown.c_str(), true), text_y), IM_COL32_WHITE, shown.c_str(),
               true);
    }
    page.y += p.px(rowHeight() + kRowsGap);
}

// A page with a few rows, a note on the chosen one and what the pad does. `asks`: its line is a question or an answer,
// which stands large above the rows in the game's look.
struct RowsPage {
    const char* id;
    const char* title;
    std::string line;
    bool asks = false;
    std::vector<MenuRow> rows;
    std::string note;
    std::vector<GamePage::Help> help;
    std::array<std::string, 2> players;  // of an online match; empty elsewhere
};

void drawRowsPage(const RowsPage& what, const LocalVsFonts& fonts) {
    if (gameLookLoaded()) {
        drawRowsInGameLook(what.id, what.title, what.asks ? "" : what.line, what.asks ? what.line : "", what.rows,
                           what.note, what.help, fonts, what.players);
        return;
    }
    constexpr float kRulesWidth = 900.0f;
    const float rows_height = static_cast<float>(what.rows.size()) * (rowHeight() + kRowsGap);
    std::string title = what.title;
    for (char& letter : title) {
        if (letter >= 'a' && letter <= 'z') letter = static_cast<char>(letter - 'a' + 'A');
    }
    PageFrame page(what.id, fonts, kRulesWidth, rows_height + PageFrame::kFootHeight, title.c_str(), what.line.c_str());
    for (const MenuRow& row : what.rows) drawPageRow(page, row);
    page.y -= page.painter().px(kRowsGap);
    page.foot(what.note, what.help);
}

}  // namespace

void drawLocalVsRules(const LocalVsRules& rules, std::string_view enter, std::string_view back,
                      const LocalVsFonts& fonts) {
    std::vector<MenuRow> rows;
    for (std::size_t i = 0; i < kRulesRowCount; ++i) {
        const auto row = static_cast<RulesRow>(i);
        rows.push_back({LocalVsRules::label(row), row == RulesRow::Continue ? std::string() : rules.valueText(row),
                        rules.row() == row});
    }
    drawRowsPage(
            {.id = "##localvsrules",
             .title = "Rules",
             .line = "Set the match, then pick your fighters.",
             .rows = std::move(rows),
             .note = LocalVsRules::note(rules.row()),
             .help = {{"updown", "Row"}, {"leftright", "Change"}, {enter, "Next"}, {back, "Leave"}, {"F6", "Close"}},
             .players = {}},
            fonts);
}

namespace {

// "236n" in words: players read arrows and buttons, never number notation (RaeveinFG, 2026-12-25).
std::string commandWords(std::string_view command) {
    constexpr std::array<const char*, 9> kWords{"Down-Back", "Down",    "Down-Forward", "Back",      "Neutral",
                                                "Forward",   "Up-Back", "Up",           "Up-Forward"};
    if (command.empty()) return {};
    std::string out;
    for (const char digit : command.substr(0, command.size() - 1))
        out += std::format("{}{}", out.empty() ? "" : ", ", kWords[static_cast<std::size_t>(digit - '1')]);
    const char button = command.back();
    return out + (button == 'a' ? " + Cross" : button == 'g' ? " + Square" : " + Circle");
}

}  // namespace

void drawArteSelect(const std::array<ArteSelectHalf, 2>& halves, std::string_view enter, std::string_view back,
                    const LocalVsFonts& fonts) {
    if (gameLookLoaded()) {
        drawArteSelectInGameLook(halves, enter, back, fonts);
        return;
    }
    constexpr float kWidth = 1600.0f;
    constexpr float kGap = 8.0f;
    constexpr float kHalfGap = 40.0f;
    constexpr float kAlteredTopSize = 26.0f, kAlteredTopY = 2.0f, kAlteredSize = 19.0f, kAlteredY = 30.0f;
    constexpr float kNoteSize = 21.0f;
    // The right stick order after Up follows the record's slots and is not confirmed in game yet.
    constexpr std::array<const char*, 8> kDirections = {
            "Neutral",         "Up", "Side", "Down", "Right stick Up", "Right stick Left", "Right stick Right",
            "Right stick Down"};
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float scale = std::min(viewport->Size.y / kLayoutHeight, viewport->Size.x / (kWidth + 2.0f * kPadSide));
    ImGui::SetNextWindowPos(viewport->Pos);
    ImGui::SetNextWindowSize(viewport->Size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.043f, 0.02f, 0.114f, 0.88f));
    ImGui::Begin("##artes", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoInputs);
    const Painter p(ImGui::GetWindowDrawList(), fonts, scale);
    ImDrawList* draw = p.draw();
    constexpr float kRows = 10.0f;  // tabs, four directions, four shortcuts, ready
    const float height = kPadTop + kTitleSize * 1.15f + kSubGap + kSubSize * 1.25f + kColumnsGap + kRowSize * 1.6f +
                         kRows * (rowHeight() + kGap) + kFootGap + 2.0f * kControlsSize * kControlsLine + kPadBottom;
    const ImVec2 from(viewport->Pos.x + (viewport->Size.x - p.px(kWidth)) * 0.5f,
                      viewport->Pos.y + std::max(0.0f, (viewport->Size.y - p.px(height)) * 0.5f));
    const ImVec2 to(from.x + p.px(kWidth), from.y + p.px(height));
    panel(p, from, to);
    const float left = from.x + p.px(kPadSide);
    const float right = to.x - p.px(kPadSide);
    float y = from.y + p.px(kPadTop);
    y = p.centred(kTitleSize, left, right, y, kTitle, "ARTES", true, 1.15f) + p.px(kSubGap);
    y = p.centred(kSubSize, left, right, y, kSub,
                  "Mastered artes, with the Versus balance changes. Pick one per direction.") +
        p.px(kColumnsGap);
    const float half_width = (right - left - p.px(kHalfGap)) * 0.5f;
    for (int player = 0; player < 2; ++player) {
        const ArteSelectHalf& half = halves[static_cast<std::size_t>(player)];
        const float x0 = left + static_cast<float>(player) * (half_width + p.px(kHalfGap));
        const float x1 = x0 + half_width;
        float row_y = y;
        std::string header = std::format("P{}  \xc2\xb7  {}", player + 1, half.fighter);
        if (half.loadout != 0) header += std::format("  \xc2\xb7  Loadout {}", half.loadout);
        p.text(kRowSize, ImVec2(x0, row_y),
               player == 0 ? IM_COL32(0x38, 0xbd, 0xf8, 0xff) : IM_COL32(0xff, 0x4f, 0x9a, 0xff), header.c_str(), true);
        row_y += p.px(kRowSize * 1.6f);
        if (half.away) {
            const float middle = row_y + p.px(kRows * (rowHeight() + kGap) * 0.4f);
            p.centred(kRowSize, x0, x1, middle, half.ready ? kReady : kKey,
                      half.ready ? "READY" : "Picks their artes...", true);
            continue;
        }
        const int first_slot_row = half.tabs.empty() ? 0 : 1;
        // Row 0 for Ludger: the weapon tabs, the active one lit.
        if (!half.tabs.empty()) {
            const float tab_width = (x1 - x0) / static_cast<float>(half.tabs.size());
            for (std::size_t t = 0; t < half.tabs.size(); ++t) {
                const ImVec2 a(x0 + tab_width * static_cast<float>(t) + p.px(4.0f), row_y);
                const ImVec2 b(a.x + tab_width - p.px(8.0f), row_y + p.px(rowHeight()));
                const bool active = static_cast<int>(t) == half.tab;
                if (!drawMenuPiece(draw, active ? MenuPiece::TabActive : MenuPiece::TabNormal, a, b, p.px(1.0f))) {
                    draw->AddRectFilled(a, b, active ? kSelectedBg : kPanelBg, p.px(8.0f));
                    draw->AddRect(a, b, active && half.row == 0 && !half.ready ? kGold : rgba(0x96, 0x7a, 0x3e, 1.0f),
                                  p.px(8.0f), 0, p.px(active ? 3.0f : 1.5f));
                } else if (active && half.row == 0 && !half.ready) {
                    draw->AddRect(a, b, kGold, p.px(8.0f), 0, p.px(2.0f));  // the tab row has the cursor
                }
                p.centred(kRowSize, a.x, b.x, row_y + p.px(kRowPadY), active ? IM_COL32_WHITE : kKey,
                          half.tabs[t].c_str(), active);
            }
        }
        row_y += p.px(rowHeight() + kGap);
        // The list of what starts each arte takes the place of the rows.
        if (!half.list.empty()) {
            constexpr float kLineSize = 22.0f;
            const float step = 8.0f * p.px(rowHeight() + kGap) / static_cast<float>(half.list.size());
            for (const ArteSelectHalf::Command& entry : half.list) {
                p.text(kLineSize, ImVec2(x0 + p.px(kRowPadX), row_y), IM_COL32_WHITE, entry.arte.c_str(), true);
                const std::string input = commandWords(entry.command);
                p.text(kLineSize, ImVec2(x1 - p.px(kRowPadX) - p.width(kLineSize, input.c_str()), row_y), kKey,
                       input.c_str());
                row_y += step;
            }
        }
        for (int slot = 0; slot < static_cast<int>(kDirections.size()) && half.list.empty(); ++slot) {
            if (const auto line = static_cast<std::size_t>(slot); line < kStickPlace && !half.taken.empty()) {
                if (line < half.taken.size()) {
                    const std::string words = half.taken[line][0] + ": " + half.taken[line][1];
                    p.text(kRowSize, ImVec2(x0 + p.px(kRowPadX), row_y + p.px(kRowPadY)), kKey, words.c_str());
                }
                row_y += p.px(rowHeight() + kGap);
                continue;
            }
            const bool lit = !half.ready && half.row == first_slot_row + slot;
            const ImVec2 a(x0, row_y);
            const ImVec2 b(x1, row_y + p.px(rowHeight()));
            if (lit) {
                litRow(p, a, b, MenuPiece::ArteRowHighlight);
            }
            const float text_y = row_y + p.px(kRowPadY);
            const float inset = p.px(kRowPadX);
            const std::string label = half.stick_only ? std::format("{}{}", slot < 4 ? "" : "L1 + ",
                                                                    kDirections[static_cast<std::size_t>(slot % 4 + 4)])
                                                      : kDirections[static_cast<std::size_t>(slot)];
            p.text(kRowSize, ImVec2(x0 + inset, text_y), lit ? IM_COL32_WHITE : kKey, label.c_str(), lit);
            const std::string& name = half.slots[static_cast<std::size_t>(slot)];
            std::string value = name.empty() ? std::string("(empty)") : name;
            if (!name.empty()) value += std::format("   {} TP", half.tp[static_cast<std::size_t>(slot)]);
            if (const std::string& command = half.commands[static_cast<std::size_t>(slot)]; !command.empty())
                value += std::format("   [{}]", commandWords(command));
            if (lit) value = "<  " + value + "  >";
            const std::string& altered = half.altered[static_cast<std::size_t>(slot)];
            // An arte with an altered version takes two lines, both in the height of the row.
            const float value_size = altered.empty() ? kRowSize : kAlteredTopSize;
            p.text(value_size,
                   ImVec2(x1 - inset - p.width(value_size, value.c_str(), true),
                          altered.empty() ? text_y : row_y + p.px(kAlteredTopY)),
                   IM_COL32_WHITE, value.c_str(), true);
            if (!altered.empty()) {
                const std::string line = "R2: " + altered;
                p.text(kAlteredSize, ImVec2(x1 - inset - p.width(kAlteredSize, line.c_str()), row_y + p.px(kAlteredY)),
                       kReady, line.c_str());
            }
            row_y += p.px(rowHeight() + kGap);
        }
        p.centred(kRowSize, x0, x1, row_y + p.px(kRowPadY), half.ready ? kReady : kKey,
                  half.ready ? "READY" : "Press to ready", true);
        const std::string note = half.note[1].empty() ? half.note[0] : half.note[0] + "  \xc2\xb7  " + half.note[1];
        if (!note.empty()) p.centred(kNoteSize, x0, x1, row_y + p.px(rowHeight() + 2.0f), kReady, note.c_str());
    }
    y += p.px(kRowSize * 1.6f + kRows * (rowHeight() + kGap) + kFootGap);
    y = p.centred(
            kControlsSize, left, right, y, kSub,
            "Up/down: row \xc2\xb7 left/right: change \xc2\xb7 L2/R2: loadout (kept for next time) \xc2\xb7 L1/R1: tab (Ludger: "
            "his weapons, swapped in battle with L1 + R1)",
            false, kControlsLine);
    const std::string buttons = std::format("{}: ready \xc2\xb7 {}: not ready, or back to the fighters",
                                            capitalised(enter), capitalised(back));
    p.centred(kControlsSize, left, right, y, kSub, buttons.c_str(), false, kControlsLine);
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

namespace {

// What a row of the Training page is set to; nothing for one that does something when it is picked.
std::string trainingRowValue(const TrainingPage& training, const TrainingPageRow& row) {
    if (row.kind == TrainingPageRow::Kind::Control) return trainingControlName(training.control());
    if (row.kind != TrainingPageRow::Kind::Option) return {};
    std::string value = trainingChoiceText(row.option);
    // These rows do nothing while the CPU or player 2 controls the opponent.
    if (training.tab() == TrainingTab::Opponent && !training.dummyFights()) value += " (Dummy only)";
    return value;
}

}  // namespace

void drawTrainingPage(const TrainingPage& training, std::string_view enter, std::string_view back,
                      const LocalVsFonts& fonts) {
    std::vector<MenuRow> rows;
    for (std::size_t i = 0; i < training.rows().size(); ++i) {
        const TrainingPageRow& row = training.rows()[i];
        rows.push_back(
                {.label = trainingRowName(row), .value = trainingRowValue(training, row), .lit = i == training.row()});
    }
    const char* const note = trainingRowNote(training.rows()[training.row()], training.together());
    constexpr float kWidth = 900.0f;
    constexpr float kTabsGap = 22.0f;
    // As high as the longest tab, so that the page stays where it is when the tab changes.
    const float rows_height = static_cast<float>(training.mostRows()) * (rowHeight() + kRowsGap) - kRowsGap;
    const char* subtitle = !training.together() ? "The fighters wait while this page is open."
                           : training.tab() == TrainingTab::Display
                                   ? "Only what you see yourself. Your fighter waits meanwhile."
                                   : "Every setting counts for both of you. Your fighter waits meanwhile.";
    const std::vector<GamePage::Help> help = {
            {"updown", "Row"}, {"leftright", "Change"}, {"L1/R1", "Page"}, {enter, "Pick"}, {back, "Close"}};
    if (gameLookLoaded()) {
        drawTrainingInGameLook(training, subtitle, rows, note, help, fonts);
        return;
    }
    PageFrame page("##trainingpage", fonts, kWidth, rowHeight() + kTabsGap + rows_height + PageFrame::kFootHeight,
                   "TRAINING", subtitle);
    const Painter& p = page.painter();
    std::vector<const char*> tabs;
    std::size_t chosen = 0;
    for (const TrainingTab tab : training.tabs()) {
        if (tab == training.tab()) chosen = tabs.size();
        tabs.push_back(trainingTabName(tab));
    }
    drawTabs(page, tabs, chosen, 220.0f, "L1", "R1");
    page.y += p.px(kTabsGap);

    const float rows_end = page.y + p.px(rows_height);
    for (const MenuRow& row : rows) drawPageRow(page, row);
    page.y = rows_end;
    page.foot(note, help);
}

void drawRoundsPrompt(int row, std::string_view enter, std::string_view back, const LocalVsFonts& fonts) {
    drawRowsPage({.id = "##localvsrounds",
                  .title = "Local VS",
                  .line = "How many rounds?",
                  .rows = {{"Best of 5", "first to 3 rounds", row == 0, false},
                           {"Best of 3", "first to 2 rounds", row == 1, false}},
                  .note = row == 0 ? "The standard match, as online." : "A shorter match.",
                  .help = {{"updown", "Row"}, {enter, "Next"}, {back, "Leave"}, {"F6", "Close"}},
                  .players = {}},
                 fonts);
}

void drawTrainingSetup(const TrainingSetup& setup, std::string_view enter, std::string_view back,
                       const LocalVsFonts& fonts) {
    std::vector<MenuRow> rows;
    for (std::size_t i = 0; i < kTrainingRowCount; ++i) {
        const auto row = static_cast<TrainingRow>(i);
        rows.push_back({TrainingSetup::label(row), setup.valueText(row), setup.row() == row});
    }
    drawRowsPage(
            {.id = "##training",
             .title = "Training",
             .line = "Set the opponent, then pick both fighters.",
             .rows = std::move(rows),
             .note = std::string(setup.note()),
             .help = {{"updown", "Row"}, {"leftright", "Change"}, {enter, "Next"}, {back, "Leave"}, {"F6", "Close"}},
             .players = {}},
            fonts);
}

namespace {

constexpr float kOnlineWidth = 1000.0f;

// Three small bars that grow to the right, their right end at `right` and their foot at `bottom`.
void drawSignal(const Painter& p, float right, float bottom, const std::optional<float>& ping_ms) {
    constexpr int kBars = 3;
    constexpr float kWidth = 7.0f, kGap = 4.0f, kLowest = 9.0f, kStep = 7.0f;
    const LineQuality line = ping_ms ? lineQuality(*ping_ms) : LineQuality{};
    float x = right - p.px(static_cast<float>(kBars) * (kWidth + kGap) - kGap);
    for (int bar = 0; bar < kBars; ++bar) {
        const ImU32 color = bar < line.bars ? rgba(line.color >> 16 & 255, line.color >> 8 & 255, line.color & 255)
                                            : rgba(255, 255, 255, 0.18f);
        const float height = p.px(kLowest + kStep * static_cast<float>(bar));
        p.draw()->AddRectFilled(ImVec2(x, bottom - height), ImVec2(x + p.px(kWidth), bottom), color, p.px(1.5f));
        x += p.px(kWidth + kGap);
    }
}

// What the player is here for.
void drawWishTabs(PageFrame& page, net::Wish wish) {
    constexpr std::array kWishes = {net::Wish::Match, net::Wish::Training};
    const std::array<const char*, 2> names = {wishText(kWishes[0]), wishText(kWishes[1])};
    drawTabs(page, names, wish == kWishes[0] ? 0 : 1, 300.0f, "<", ">");
}

void drawPlayerRow(const Painter& p, const OnlineRow& row, bool lit, ImVec2 from, ImVec2 to) {
    constexpr float kPingWidth = 100.0f, kSignalWidth = 46.0f, kLineWidth = 96.0f, kStateSize = 25.0f;
    if (lit) litRow(p, from, to);
    const bool free = row.note.empty();
    const ImU32 name_color = lit ? IM_COL32_WHITE : free ? kKey : rgba(0xcf, 0xc6, 0xf5, 0.55f);
    const ImU32 side_color = rgba(0xd9, 0xf2, 0xff, free ? 0.9f : 0.55f);
    const float text_y = from.y + p.px(kRowPadY);
    const float state_y = text_y + p.px((kRowSize - kStateSize) * 0.6f);
    p.text(kRowSize, ImVec2(from.x + p.px(kRowTextLeft), text_y), name_color, row.name.c_str(), lit || free);

    float right = to.x - p.px(kRowTextRight);
    const std::string ping =
            row.ping_ms ? std::format("{}{:.0f} ms", row.about ? "~" : "", *row.ping_ms) : std::string("-");
    p.text(kStateSize, ImVec2(right - p.width(kStateSize, ping.c_str()), state_y), side_color, ping.c_str());
    right -= p.px(kPingWidth);
    drawSignal(p, right, from.y + p.px(rowHeight() * 0.5f + 11.0f), row.ping_ms);
    right -= p.px(kSignalWidth);
    const char* line = row.line == net::LineKind::Cable ? "cable" : row.line == net::LineKind::WiFi ? "Wi-Fi" : "";
    p.text(kStateSize, ImVec2(right - p.width(kStateSize, line), state_y), side_color, line);
    right -= p.px(kLineWidth);
    p.text(kStateSize, ImVec2(right - p.width(kStateSize, row.state.c_str()), state_y), side_color, row.state.c_str());
}

// Shows as many players as fit; the others scroll into view with the cursor.
void drawPlayers(PageFrame& page, const OnlineMenu& menu, const OnlineNetworkView& network, int shown) {
    constexpr float kInset = 10.0f;
    const Painter& p = page.painter();
    const float row_height = p.px(rowHeight());
    const ImVec2 from(page.left, page.y);
    const ImVec2 to(page.right, page.y + static_cast<float>(shown) * row_height + p.px(2.0f * kInset));
    p.draw()->AddRectFilled(from, to, kCardBg, p.px(kCardRounding));
    const std::vector<OnlineRow>& rows = menu.rows();
    const int count = static_cast<int>(rows.size());
    if (rows.empty()) {
        const float y = p.centred(kRowSize, from.x, to.x, (from.y + to.y) * 0.5f - p.px(kRowSize * 1.4f), kKey,
                                  "Nobody else is here yet.");
        p.centred(kNoteSize, from.x, to.x, y + p.px(10.0f), kNote, emptyListHint(network).c_str());
    }
    const int first = std::clamp(menu.row() - shown + 1, 0, std::max(count - shown, 0));
    for (int i = first; i < std::min(count, first + shown); ++i) {
        const float y = from.y + p.px(kInset) + static_cast<float>(i - first) * row_height;
        drawPlayerRow(p, rows[i], menu.row() == i, ImVec2(from.x + p.px(kInset), y),
                      ImVec2(to.x - p.px(kInset), y + row_height));
    }
    // Small arrows where the list goes on.
    const float middle = (from.x + to.x) * 0.5f;
    const float size = p.px(8.0f);
    if (first > 0) {
        p.draw()->AddTriangleFilled(ImVec2(middle - size, from.y), ImVec2(middle + size, from.y),
                                    ImVec2(middle, from.y - size), kGold);
    }
    if (first + shown < count) {
        p.draw()->AddTriangleFilled(ImVec2(middle - size, to.y), ImVec2(middle + size, to.y),
                                    ImVec2(middle, to.y + size), kGold);
    }
    page.y = to.y;
}

void drawPlayersPage(const OnlineMenu& menu, const OnlineNetworkView& network, std::string_view enter,
                     std::string_view back, const LocalVsFonts& fonts) {
    const int count = static_cast<int>(menu.rows().size());
    const int row = menu.row();
    const int train_row = count + static_cast<int>(OnlineMenu::Fixed::Train);
    const int name_row = count + static_cast<int>(OnlineMenu::Fixed::Name);
    const int back_row = count + static_cast<int>(OnlineMenu::Fixed::Back);
    const char* game = menu.wish() == net::Wish::Training ? "train" : "play a match";
    std::string note;
    std::vector<GamePage::Help> help = {{"updown", "Player"}, {"leftright", "Match or training"}};
    if (row == train_row) {
        note = "You train alone, and the others still see you and can ask you.";
        help.push_back({enter, "Train"});
    } else if (row == name_row) {
        note = "The name the others see.";
        help.push_back({enter, "Change"});
    } else if (row == back_row) {
        note = "Leave Online.";
    } else {
        const OnlineRow& player = menu.rows()[static_cast<std::size_t>(row)];
        note = player.note.empty() ? std::format("Ask {} to {} with you.", player.name, game) : player.note;
        if (player.note.empty()) help.push_back({enter, "Ask"});
    }
    help.push_back({back, "Leave"});
    if (gameLookLoaded()) {
        drawPlayersInGameLook(menu, emptyListHint(network), note, help, fonts);
        return;
    }
    constexpr int kShown = 6;
    constexpr float kGap = 18.0f;
    constexpr float kFixed = static_cast<float>(OnlineMenu::kFixedRows);
    const float content = rowHeight() + kGap + kShown * rowHeight() + 20.0f + kGap + kFixed * (rowHeight() + kRowsGap) +
                          PageFrame::kFootHeight;
    PageFrame page("##online", fonts, kOnlineWidth, content, "ONLINE", "Who do you want to play with?");
    const Painter& p = page.painter();
    drawWishTabs(page, menu.wish());
    page.y += p.px(kGap);
    drawPlayers(page, menu, network, kShown);
    page.y += p.px(kGap);
    drawPageRow(page, {.label = "Train while you wait", .value = "", .lit = row == train_row});
    drawPageRow(page, {.label = "Your name", .value = menu.name(), .lit = row == name_row, .changes = false});
    drawPageRow(page, {.label = "Back", .value = "", .lit = row == back_row});
    page.y -= p.px(kRowsGap);
    page.foot(note, help);
}

void drawNamePage(const NameEntry& entry, std::string_view enter, std::string_view back, const LocalVsFonts& fonts) {
    const std::string note = std::format("Up to {} letters.", net::kMaxNameBytes);
    const std::vector<GamePage::Help> help = {
            {"updown", "Row"}, {"leftright", "Letter"}, {enter, "Pick"}, {back, "Back, the old name stays"}};
    if (gameLookLoaded()) {
        drawNameInGameLook(entry, note, help, fonts);
        return;
    }
    constexpr float kLetterSize = 34.0f, kCell = 58.0f, kNameHeight = 74.0f, kGap = 16.0f;
    constexpr auto kLetterRows = static_cast<float>(NameEntry::kLetters.size());
    const float content = kNameHeight + kGap + (kLetterRows + 1.0f) * kCell + kGap + PageFrame::kFootHeight;
    PageFrame page("##onlinename", fonts, kOnlineWidth, content, "YOUR NAME", "The others see it in the list.");
    const Painter& p = page.painter();
    const float middle = (page.left + page.right) * 0.5f;

    // The name on a line of its own, and a mark where the next letter goes.
    const ImVec2 field_from(middle - p.px(260.0f), page.y);
    const ImVec2 field_to(middle + p.px(260.0f), page.y + p.px(kNameHeight));
    p.draw()->AddRectFilled(field_from, field_to, kCardBg, p.px(kCardRounding));
    p.draw()->AddRect(field_from, field_to, kGold, p.px(kCardRounding), 0, p.px(2.0f));
    const std::string shown = entry.name() + (entry.name().size() < net::kMaxNameBytes ? "_" : "");
    p.centred(kLetterSize, field_from.x, field_to.x, field_from.y + p.px((kNameHeight - kLetterSize) * 0.45f),
              IM_COL32_WHITE, shown.c_str(), true);
    page.y = field_to.y + p.px(kGap);

    const float cell = p.px(kCell);
    const float grid_left = middle - cell * NameEntry::kColumns * 0.5f;
    const auto drawKey = [&](const char* text, bool lit, ImVec2 from, ImVec2 to, ImU32 color) {
        if (lit) {
            p.draw()->AddRectFilled(from, to, kSelectedBg, p.px(8.0f));
            p.draw()->AddRect(from, to, kGold, p.px(8.0f), 0, p.px(3.0f));
        }
        p.centred(kRowSize, from.x, to.x, from.y + p.px((kCell - kRowSize) * 0.4f), lit ? IM_COL32_WHITE : color, text,
                  true);
    };
    for (int row = 0; row < static_cast<int>(NameEntry::kLetters.size()); ++row) {
        for (int column = 0; column < NameEntry::kColumns; ++column) {
            const std::array<char, 2> letter = {NameEntry::kLetters[row][column], '\0'};
            const ImVec2 from(grid_left + cell * static_cast<float>(column), page.y);
            drawKey(letter.data(), entry.row() == row && entry.column() == column, from,
                    ImVec2(from.x + cell, from.y + cell), kKey);
        }
        page.y += cell;
    }
    constexpr std::array<const char*, NameEntry::kKeyCount> kKeys = {"Space", "Delete", "Done"};
    const float key_width = cell * NameEntry::kColumns / static_cast<float>(NameEntry::kKeyCount);
    for (int key = 0; key < NameEntry::kKeyCount; ++key) {
        const ImVec2 from(grid_left + key_width * static_cast<float>(key), page.y + p.px(kGap * 0.5f));
        drawKey(kKeys[key], entry.row() == NameEntry::kKeyRow && entry.column() == key, from,
                ImVec2(from.x + key_width, from.y + cell), kReady);
    }
    page.y += cell + p.px(kGap);
    page.foot(note, help);
}

}  // namespace

void drawOnlineMenu(const OnlineMenu& menu, const OnlineNetworkView& network, OnlineMenu::TimePoint now,
                    std::string_view enter, std::string_view back, const LocalVsFonts& fonts) {
    switch (menu.page()) {
        case OnlinePage::Players: drawPlayersPage(menu, network, enter, back, fonts); return;
        case OnlinePage::Name:
            if (menu.nameEntry()) drawNamePage(*menu.nameEntry(), enter, back, fonts);
            return;
        case OnlinePage::Waiting: {
            std::string text;
            std::string note;
            if (menu.connecting()) {
                text = std::format("Connecting to {}...", menu.otherName());
                note = "This takes a moment.";
            } else {
                const auto waited = std::chrono::duration_cast<std::chrono::seconds>(now - menu.waitingSince());
                const auto left = std::max(net::PlayerList::kAnswerWithin - waited, std::chrono::seconds(0));
                text = std::format("Waiting for {}...", menu.otherName());
                note = std::format("{} has {} seconds to answer.", menu.otherName(), left.count());
            }
            drawRowsPage({.id = "##online",
                          .title = "Online",
                          .line = text,
                          .asks = true,
                          .rows = {},
                          .note = note,
                          .help = {{back, "Stop"}},
                          .players = {menu.name(), menu.otherName()}},
                         fonts);
            return;
        }
        case OnlinePage::Question: {
            const bool training = menu.question() && menu.question()->wish == net::Wish::Training;
            const std::string text = training ? std::format("{} wants to train with you.", menu.otherName())
                                              : std::format("{} wants to play a match with you.", menu.otherName());
            drawRowsPage({.id = "##online",
                          .title = "Online",
                          .line = text,
                          .asks = true,
                          .rows = {{.label = "Yes", .value = "", .lit = menu.row() == 0},
                                   {.label = "No", .value = "", .lit = menu.row() == 1}},
                          .note = training ? "No rounds: both train together." : "Best of 5.",
                          .help = {{"updown", "Yes or no"}, {enter, "Answer"}, {back, "No"}},
                          .players = {menu.name(), menu.otherName()}},
                         fonts);
            return;
        }
        case OnlinePage::Message:
            drawRowsPage({.id = "##online",
                          .title = "Online",
                          .line = menu.message(),
                          .asks = true,
                          .rows = {{.label = "OK", .value = "", .lit = true}},
                          .note = "",
                          .help = {{enter, "Next"}},
                          .players = {}},
                         fonts);
            return;
    }
}

void drawOnlineWait(const std::string& text, std::string_view note, std::string_view back, const LocalVsFonts& fonts) {
    drawRowsPage({.id = "##onlinewait",
                  .title = "Online",
                  .line = text,
                  .asks = true,
                  .rows = {},
                  .note = std::string(note),
                  .help = {{back, "Leave"}},
                  .players = {}},
                 fonts);
}

void drawFighterDifferences(const std::vector<FighterDifference>& differences,
                            const std::array<std::string, 2>& rosters, const std::string& other, std::string_view enter,
                            std::string_view back, const LocalVsFonts& fonts) {
    using Kind = FighterDifference::Kind;
    constexpr std::size_t kMostRows = 5;
    std::vector<MenuRow> rows;
    for (const FighterDifference& difference : differences) {
        if (rows.size() == kMostRows) break;
        rows.push_back({.label = difference.name,
                        .value = difference.kind == Kind::OnlyHere    ? "Only you"
                                 : difference.kind == Kind::OnlyThere ? "Only " + other
                                                                      : "Not the same files",
                        .lit = false,
                        .changes = false});
    }
    std::string note = "Only fighters that are the same on both PCs can be picked.";
    if (!rosters[0].empty() || !rosters[1].empty()) note += " " + rosterText(rosters[0], rosters[1]);
    drawRowsPage({.id = "##onlinefighters",
                  .title = "Online",
                  .line = "Your fighters are not the same.",
                  .asks = false,
                  .rows = std::move(rows),
                  .note = std::move(note),
                  .help = {{enter, "Go on"}, {back, "Leave"}},
                  .players = {}},
                 fonts);
}

void drawCornerLine(const std::string& text, const LocalVsFonts& fonts) {
    const ImGuiViewport& viewport = *ImGui::GetMainViewport();
    ImDrawList* const draw = ImGui::GetForegroundDrawList();
    constexpr float kSize = 17, kFromRight = 18, kFromFoot = 26;
    constexpr ImU32 kText = IM_COL32(232, 232, 232, 255);
    if (gameLookLoaded()) {
        const GamePage page(draw, viewport, fonts, ImGui::GetTime());
        page.shadedText(kSize, GamePage::kWidth - kFromRight, GamePage::kHeight - kFromFoot, kText, text, Align::Right);
        return;
    }
    const float unit = viewport.Size.y / GamePage::kHeight;
    ImFont* const font = fonts.regular != nullptr ? fonts.regular : ImGui::GetFont();
    const float size = kSize * unit;
    const float width = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()).x;
    const ImVec2 at(viewport.Pos.x + viewport.Size.x - kFromRight * unit - width,
                    viewport.Pos.y + viewport.Size.y - kFromFoot * unit);
    draw->AddText(font, size, ImVec2(at.x + unit, at.y + unit), IM_COL32(0, 0, 0, 200), text.c_str());
    draw->AddText(font, size, at, kText, text.c_str());
}

void drawCover(const std::string& text, float appeared, const LocalVsFonts& fonts) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->Pos);
    ImGui::SetNextWindowSize(viewport->Size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.043f, 0.02f, 0.114f, std::clamp(appeared, 0.0f, 1.0f)));
    ImGui::Begin("##cover", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoInputs);
    if (appeared >= 1.0f && gameLookLoaded()) {
        constexpr float kSize = 34, kMiddle = 340;
        const GamePage page(ImGui::GetWindowDrawList(), *viewport, fonts, ImGui::GetTime());
        page.mirroredText(kSize, GamePage::kWidth * 0.5f, kMiddle - kSize * 0.5f, IM_COL32_WHITE, text, Align::Middle);
    } else if (appeared >= 1.0f) {
        const Painter p(ImGui::GetWindowDrawList(), fonts, viewport->Size.y / kLayoutHeight);
        const float middle = viewport->Pos.y + viewport->Size.y * 0.5f;
        p.centred(kSubSize, viewport->Pos.x, viewport->Pos.x + viewport->Size.x, middle - p.px(kSubSize), kSub,
                  text.c_str());
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

std::array<VersusEntryText, kVersusEntryRowCount> versusEntryTexts(bool in_field) {
    return {{
            {VersusEntryRow::LocalVs, "Local VS", "Two players, one PC: best of 5 or 3, then your fighters."},
            {VersusEntryRow::Training, "Training", "Practise against an opponent that stands, guards or fights."},
            {VersusEntryRow::Online, "Online", "Two players, two PCs: see who is there and ask them."},
            {VersusEntryRow::Back, "Back", in_field ? "Close this menu." : "Return to the title."},
    }};
}

void drawVersusEntryMenu(const VersusEntryMenu& menu, std::string_view enter, std::string_view back,
                         const LocalVsFonts& fonts, bool in_field) {
    if (gameLookLoaded()) {
        drawVersusEntryInGameLook(menu, enter, back, fonts, in_field);
        return;
    }
    constexpr float kMenuWidth = 760.0f;
    constexpr float kItemSize = 40.0f, kItemPadY = 14.0f, kItemGap = 10.0f, kHintSize = 23.0f;
    const std::array<VersusEntryText, kVersusEntryRowCount> items = versusEntryTexts(in_field);

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float scale = std::min(viewport->Size.y / kLayoutHeight, viewport->Size.x / (kMenuWidth + 2.0f * kPadSide));
    ImGui::SetNextWindowPos(viewport->Pos);
    ImGui::SetNextWindowSize(viewport->Size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.043f, 0.02f, 0.114f, 0.75f));
    ImGui::Begin("##versusentry", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoInputs);
    const Painter p(ImGui::GetWindowDrawList(), fonts, scale);

    const float item = kItemSize * 1.25f + kHintSize * 1.3f + 2.0f * kItemPadY;
    const float rows = static_cast<float>(items.size()) * (item + kItemGap);
    const float height =
            kPadTop + kTitleSize * 1.15f + kColumnsGap + rows + kFootGap + kControlsSize * 1.5f + kPadBottom;
    const ImVec2 from(viewport->Pos.x + (viewport->Size.x - p.px(kMenuWidth)) * 0.5f,
                      viewport->Pos.y + std::max(0.0f, (viewport->Size.y - p.px(height)) * 0.5f));
    const ImVec2 to(from.x + p.px(kMenuWidth), from.y + p.px(height));
    panel(p, from, to);

    const float left = from.x + p.px(kPadSide);
    const float right = to.x - p.px(kPadSide);
    float y = from.y + p.px(kPadTop);
    p.centred(kTitleSize, left, right + p.px(3.0f), y + p.px(2.0f), kTitleShadow, "VERSUS", true);
    y = p.centred(kTitleSize, left, right, y, kTitle, "VERSUS", true, 1.15f) + p.px(kColumnsGap);

    for (const VersusEntryText& entry : items) {
        const bool selected = menu.row() == entry.row;
        const ImVec2 box_from(left, y);
        const ImVec2 box_to(right, y + p.px(item));
        if (selected) {
            litRow(p, box_from, box_to);
        }
        const float line =
                p.centred(kItemSize, left, right, y + p.px(kItemPadY), selected ? kTitle : kSub, entry.label, true);
        p.centred(kHintSize, left, right, line, kNote, entry.note);
        y += p.px(item + kItemGap);
    }
    y += p.px(kFootGap - kItemGap);
    const std::string controls = std::string(enter) + ": select   " + std::string(back) + ": back";
    p.centred(kControlsSize, left, right, y, kKey, controls.c_str());

    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

}  // namespace tox2
