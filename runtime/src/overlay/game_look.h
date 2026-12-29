#pragma once

// The Versus pages in the look of Xillia 2's own menus, drawn with the pieces core/menu_art.h reads from the player's
// game. Places and sizes are in points of the game's menu page, 1280 x 720, and were measured on the real main menu
// (2026-12-24). Without the pieces the pages keep Raven's panels (overlay/local_vs_screen.h).

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/menu_art.h"
#include "imgui.h"
#include "overlay/local_vs_screen.h"

namespace tox2 {

// Hands the pieces over with the texture that holds them; texture 0 takes them back. Renderer's thread.
void setMenuArt(std::uint64_t texture, std::uint32_t width, std::uint32_t height, MenuArtSet art = {});
bool gameLookLoaded();

enum class Align : std::uint8_t { Left, Middle, Right };

// Colours of a line of text: from the top of the letters to their bottom, and the outline (0: none).
struct TextColours {
    ImU32 top = IM_COL32_WHITE;
    ImU32 bottom = IM_COL32_WHITE;
    ImU32 outline = 0;
};

// A page over the whole window, in the game's points. Between ImGui::Begin and ImGui::End.
class GamePage {
public:
    static constexpr float kWidth = 1280.0f, kHeight = 720.0f;  // points

    GamePage(ImDrawList* draw, const ImGuiViewport& viewport, const LocalVsFonts& fonts, double seconds);

    // The dark page with its gears, and the line at the top: the icon, the title and what the page is for.
    void backdrop() const;
    void header(const char* title, std::string_view explanation) const;
    // The same as a band from `x` on, `width` wide, with soft edges: what goes on behind the page stays in sight on
    // both sides of it.
    void bandBackdrop(float x, float width) const;
    void bandHeader(float x, float width, const char* title, std::string_view explanation) const;
    // A dark plate with soft edges, for a few lines over a running fight.
    void softPlate(float x, float y, float width, float height) const;

    // How wide a line is. Letters the game's font does not have come from the overlay's fonts.
    float width(float size, std::string_view text) const;
    // `y` is the top of the letters' cells. Returns the line's width.
    float text(float size, float x, float y, const TextColours& colours, std::string_view text,
               Align align = Align::Left) const;
    // The same with a faint shadow, or with the mirror image that the game puts under titles.
    float shadedText(float size, float x, float y, ImU32 colour, std::string_view text,
                     Align align = Align::Left) const;
    float mirroredText(float size, float x, float y, ImU32 colour, std::string_view text,
                       Align align = Align::Left) const;

    // A fighter: face, number, name and level, `width` wide. `ready` lights it up.
    struct Fighter {
        std::uint32_t face = 0;  // as versusFaceLoaded() counts
        int number = 1;
        std::string name;
        bool name_beside = false;  // the name fills the window instead of standing under the face
        std::string level = {};
        const char* level_label = "Lv.";
        float level_label_end = 118;                      // from the window's right end
        std::string player = {};                          // the player's own name, online
        std::optional<std::uint32_t> weapon = {};         // the item number of the weapon to show next to the face
        std::optional<YuriSwordPicture> yuri_sword = {};  // or a guest's sword
        bool ready = false;
        float strength = 1.0f;  // below 1 it stands back
    };
    void fighter(float x, float y, float width, const Fighter& fighter) const;

    // The light behind a chosen row: its gear's middle at (x, y), as wide as the row needs.
    void rowLight(float x, float y, float width, float height) const;
    // The same light without the gear, for a word among others; (x, y) is its top left corner.
    void wordLight(float x, float y, float width, float height) const;
    void plate(float x, float y, float width, float height) const;
    // The gold cursor, its tip at (x, y).
    void cursor(float x, float y, float size = 1.0f) const;
    // A small arrow next to a value that left and right change; (x, y) is its middle.
    void arrow(float x, float y, bool left) const;
    float symbol(std::string_view button, float x, float y, float height) const;
    // An arrow around (x, y) in the direction of a number pad's digit: 6 to the right, 3 down and to the right.
    void direction(char digit, float x, float y, float size, ImU32 colour) const;

    // Three small bars that grow to the right, `lit` of them in `colour`; their right end and their foot are given.
    void bars(float right, float foot, int lit, ImU32 colour) const;

    // An icon of the main menu around (x, y); a chosen one glows.
    void icon(MenuArt icon, float x, float y, float side, bool chosen) const;
    // The line at the bottom: symbols and what they do, in the middle of the page.
    struct Help {
        std::string_view button;  // "updown", "leftright" or the name of a pad button
        std::string text;
    };
    static constexpr float kHelpTop = 635;
    void helpLine(const std::vector<Help>& entries, float top = kHelpTop) const;

    ImVec2 at(float x, float y) const { return {origin_.x + x * scale_, origin_.y + y * scale_}; }
    float scale() const { return scale_; }
    ImDrawList* draw() const { return draw_; }

private:
    struct Corner {
        float x, y;  // points
        float u, v;  // 0 to 1 within the piece
        ImU32 colour;
    };
    void quad(const AtlasRect& piece, const std::array<Corner, 4>& corners) const;
    void piece(const AtlasRect& piece, float x, float y, float w, float h, ImU32 colour = IM_COL32_WHITE) const;
    void piece(MenuArt art, float x, float y, float w, float h, ImU32 colour = IM_COL32_WHITE) const;
    // Part of a piece, from u0 to u1 across.
    void slice(MenuArt art, float x, float y, float w, float h, float u0, float u1, ImU32 colour) const;
    // A ring of `repeats` copies of a piece around (x, y); `turned` in degrees, clockwise. Without `colours` it is
    // white.
    struct Ring {
        MenuArt art;
        float x, y;
        float inner, outer;
        int repeats;
        float turned;
        float v_outer = 0.0f, v_inner = 1.0f;
        const MenuArtSet::Colours* colours = nullptr;
        bool mirrored = false;                       // the colours run the other way round
        float colour_at = 0.0f, colour_step = 0.0f;  // place in `colours` at 0 degrees, and per degree
    };
    void ring(const Ring& ring) const;
    void bigGears() const;
    ImFont* spareFont(char32_t code) const;

    template <typename Each>
    float eachLetter(float size, std::string_view text, const Each& each) const;

    ImDrawList* draw_;
    LocalVsFonts fonts_;
    ImVec2 screen_from_;
    ImVec2 screen_to_;
    ImVec2 origin_;
    float scale_ = 1.0f;
    double seconds_ = 0.0;
};

// One row of a page: a label and its value, or something to press when `value` is empty.
struct MenuRow {
    std::string label;
    std::string value;
    bool lit = false;
    bool changes = true;  // left and right change the value
};

// The pages. Their arguments are those of the functions in overlay/local_vs_screen.h that call them when the pieces are
// there.
void drawVersusEntryInGameLook(const VersusEntryMenu& menu, std::string_view enter, std::string_view back,
                               const LocalVsFonts& fonts, bool in_field);
void drawLocalVsInGameLook(const LocalVsModel& model, std::uint32_t rounds_to_win, const std::string& status,
                           std::string_view enter, std::string_view back, const LocalVsFonts& fonts,
                           const OnlineSelectInfo* online);
void drawArteSelectInGameLook(const std::array<ArteSelectHalf, 2>& halves, std::string_view enter,
                              std::string_view back, const LocalVsFonts& fonts);
// A page with a few rows: `question` stands large above them, `note` under them. With `players` their names stand in
// windows at the top, as the fighters do on their page.
void drawRowsInGameLook(const char* id, const char* title, std::string_view line, std::string_view question,
                        const std::vector<MenuRow>& rows, std::string_view note,
                        const std::vector<GamePage::Help>& help, const LocalVsFonts& fonts,
                        const std::array<std::string, 2>& players = {});
void drawPlayersInGameLook(const OnlineMenu& menu, const std::string& empty_hint, std::string_view note,
                           const std::vector<GamePage::Help>& help, const LocalVsFonts& fonts);
void drawNameInGameLook(const NameEntry& entry, std::string_view note, const std::vector<GamePage::Help>& help,
                        const LocalVsFonts& fonts);
// The question after a match, over the fight: what each player points at, 0 for yes, and who has decided.
void drawRematchInGameLook(const std::array<GamePage::Fighter, 2>& fighters, const std::array<int, 2>& choice,
                           const std::array<bool, 2>& locked, std::string_view enter, std::string_view back,
                           const LocalVsFonts& fonts);
void drawTrainingInGameLook(const TrainingPage& training, std::string_view line, const std::vector<MenuRow>& rows,
                            std::string_view note, const std::vector<GamePage::Help>& help, const LocalVsFonts& fonts);

}  // namespace tox2
