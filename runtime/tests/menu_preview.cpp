// Paints a Versus page into a PNG without a GPU or the game running, to look at the layout. It reads the pieces from
// the player's own install, so the picture is for this PC only and nothing of it belongs in the repository.
//
// tox2_menu_preview <usrdir> <page> <picture.png> [width height [seconds [background.png [yuri folder]]]]

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/fighter_packages.h"
#include "core/game_faces.h"
#include "core/game_items.h"
#include "core/guest_fighter.h"
#include "core/menu_art.h"
#include "core/png_image.h"
#include "imgui.h"
#include "overlay/arte_names.h"
#include "overlay/game_look.h"
#include "overlay/local_vs_model.h"
#include "overlay/local_vs_screen.h"
#include "overlay/overlay_panels.h"
#include "overlay/start_screen.h"
#include "render/frame_dump.h"

namespace {

using namespace tox2;

struct Texture {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    const std::uint8_t* rgba = nullptr;
};

// What the GPU does with the overlay's triangles: linear sampling and normal opacity.
class Painter {
public:
    Painter(int width, int height)
        : width_(width),
          height_(height),
          rgb_(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3) {}

    void background(const RgbaImage& picture) {
        for (int y = 0; y < height_; ++y) {
            for (int x = 0; x < width_; ++x) {
                const auto from =
                        static_cast<std::size_t>(y * static_cast<int>(picture.height) / height_) * picture.width +
                        static_cast<std::size_t>(x * static_cast<int>(picture.width) / width_);
                for (std::size_t c = 0; c < 3; ++c) {
                    at(x, y)[c] = static_cast<float>(picture.pixels[from * 4 + c]) / 255.0f;
                }
            }
        }
    }

    void triangle(const std::array<ImDrawVert, 3>& v, const ImVec4& clip, const Texture& texture) {
        const auto edge = [](const ImVec2& a, const ImVec2& b, float x, float y) {
            return (b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x);
        };
        const float area = edge(v[0].pos, v[1].pos, v[2].pos.x, v[2].pos.y);
        if (area == 0.0f) return;
        const auto [min_x, max_x] = std::minmax({v[0].pos.x, v[1].pos.x, v[2].pos.x});
        const auto [min_y, max_y] = std::minmax({v[0].pos.y, v[1].pos.y, v[2].pos.y});
        const int x0 = std::max({0, static_cast<int>(std::floor(min_x)), static_cast<int>(clip.x)});
        const int y0 = std::max({0, static_cast<int>(std::floor(min_y)), static_cast<int>(clip.y)});
        const int x1 = std::min({width_, static_cast<int>(std::ceil(max_x)), static_cast<int>(clip.z)});
        const int y1 = std::min({height_, static_cast<int>(std::ceil(max_y)), static_cast<int>(clip.w)});
        std::array<bool, 3> on_edge{};
        for (std::size_t i = 0; i < 3; ++i) {
            // Two triangles share an edge: only one of them paints the points on it.
            const ImVec2& a = v[(i + 1) % 3].pos;
            const ImVec2& b = v[(i + 2) % 3].pos;
            const float dx = (b.x - a.x) * (area > 0 ? 1.0f : -1.0f);
            const float dy = (b.y - a.y) * (area > 0 ? 1.0f : -1.0f);
            on_edge[i] = dy < 0 || (dy == 0 && dx > 0);
        }
        for (int y = y0; y < y1; ++y) {
            for (int x = x0; x < x1; ++x) {
                const float px = static_cast<float>(x) + 0.5f;
                const float py = static_cast<float>(y) + 0.5f;
                const std::array<float, 3> w = {edge(v[1].pos, v[2].pos, px, py) / area,
                                                edge(v[2].pos, v[0].pos, px, py) / area,
                                                edge(v[0].pos, v[1].pos, px, py) / area};
                bool inside = true;
                for (std::size_t i = 0; i < 3; ++i) inside = inside && (w[i] > 0 || (w[i] == 0 && on_edge[i]));
                if (!inside) continue;
                const float u = w[0] * v[0].uv.x + w[1] * v[1].uv.x + w[2] * v[2].uv.x;
                const float t = w[0] * v[0].uv.y + w[1] * v[1].uv.y + w[2] * v[2].uv.y;
                std::array<float, 4> colour = sample(texture, u, t);
                for (std::size_t c = 0; c < 4; ++c) {
                    const auto part = [&](std::size_t i) {
                        return static_cast<float>((v[i].col >> (8 * c)) & 0xffu) / 255.0f;
                    };
                    colour[c] *= w[0] * part(0) + w[1] * part(1) + w[2] * part(2);
                }
                float* out = at(x, y);
                for (std::size_t c = 0; c < 3; ++c) out[c] += (colour[c] - out[c]) * colour[3];
            }
        }
    }

    RgbImage picture() const {
        RgbImage image;
        image.width = static_cast<std::uint32_t>(width_);
        image.height = static_cast<std::uint32_t>(height_);
        image.rgb.resize(rgb_.size());
        std::ranges::transform(rgb_, image.rgb.begin(), [](float value) {
            return static_cast<std::uint8_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
        });
        return image;
    }

private:
    float* at(int x, int y) {
        return &rgb_[(static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) + static_cast<std::size_t>(x)) *
                     3];
    }

    static std::array<float, 4> sample(const Texture& texture, float u, float v) {
        const float x = u * static_cast<float>(texture.width) - 0.5f;
        const float y = v * static_cast<float>(texture.height) - 0.5f;
        const float fx = x - std::floor(x);
        const float fy = y - std::floor(y);
        const auto point = [&](int px, int py, std::size_t c) {
            const auto cx = static_cast<std::size_t>(std::clamp(px, 0, static_cast<int>(texture.width) - 1));
            const auto cy = static_cast<std::size_t>(std::clamp(py, 0, static_cast<int>(texture.height) - 1));
            return static_cast<float>(texture.rgba[(cy * texture.width + cx) * 4 + c]) / 255.0f;
        };
        const int ix = static_cast<int>(std::floor(x));
        const int iy = static_cast<int>(std::floor(y));
        std::array<float, 4> out{};
        for (std::size_t c = 0; c < 4; ++c) {
            const float top = point(ix, iy, c) * (1 - fx) + point(ix + 1, iy, c) * fx;
            const float bottom = point(ix, iy + 1, c) * (1 - fx) + point(ix + 1, iy + 1, c) * fx;
            out[c] = top * (1 - fy) + bottom * fy;
        }
        return out;
    }

    int width_;
    int height_;
    std::vector<float> rgb_;
};

std::vector<std::uint8_t> readFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

void press(LocalVsModel& model, int player, std::initializer_list<SelectAction> actions) {
    for (const SelectAction action : actions) model.apply(player, action);
}

LocalVsModel exampleSelect(const std::vector<GameWeapon>& weapons) {
    LocalVsModel model;
    WeaponCatalog catalog;
    for (const GameWeapon& weapon : weapons) {
        WeaponChoices& choices = catalog[weapon.list];
        if (weapon.first) choices.default_index = choices.options.size();
        choices.options.push_back({.number = weapon.number, .name = weapon.name});
    }
    model.setWeapons(catalog);
    CostumeCatalog costumes;
    for (auto& list : costumes) {
        list = {{.item = 1, .hair = 0, .dlc = 0, .name = "Default"},
                {.item = 2, .hair = 0, .dlc = 0, .name = "Spirius Corp. Agent"},
                {.item = 3, .hair = 0, .dlc = 0, .name = "ルドガー「通常」衣装"}};
    }
    model.setCostumes(costumes);
    model.setYuriAvailable(true);
    model.setYuriSwords({{.number = 0, .name = "Nibantboshi"}, {.number = 1, .name = "Second Star"}});
    return model;
}

// The artes page with made-up choices. `kind`: "" for two fighters, "yuri", "ludger" or "online".
std::array<ArteSelectHalf, 2> exampleArtes(std::string_view kind) {
    ArteSelectHalf one;
    one.fighter = "Milla";
    one.face = 2;
    one.loadout = 1;
    one.weapon = 1;
    one.tabs = {"Artes", "L1 Artes"};
    one.slots = {"Wind Lance", "Cleansing Flood", "Flare Bomb", "Splash", "Binding Sphere",
                 "",           "Assault Dance",   "Tempest"};
    one.tp = {12, 24, 16, 14, 20, 0, 18, 22};
    one.row = 3;
    ArteSelectHalf two = one;
    two.fighter = "Gaius";
    two.face = 7;
    two.loadout = 2;
    two.tab = 1;
    two.row = 0;
    if (kind == "yuri") {
        one.fighter = "Yuri";
        one.face = kYuriFace;
        one.yuri_sword = YuriSwordPicture{};
        one.slots = {"Azure Edge", "Dragon Swarm", "Destruction Field", "Wolf Strike", "", "Ghost Wolf",
                     "",           "Fatal Fury"};
        one.altered[0] = "Azure Wolf Edge   16 TP";
        one.altered[2] = "A long name of an arte of his   24 TP";
        one.note = {"R2 + arte: its altered version", "Hold R1: 1 extra pickup per combo, +1 AC"};
        two.ready = true;
    } else if (kind == "guest") {
        // Shortcuts on the right stick, and on the other half the list of what starts each arte.
        one.fighter = two.fighter = "A guest";
        one.face = two.face = kYuriFace;
        one.tabs = two.tabs = {"Right stick", "Commands"};
        one.stick_only = two.stick_only = true;
        one.slots = {"Rising Arte", "Back Arte", "Forward Arte", "Falling Arte", "Whirl", "Water Arte", "", "Hook"};
        one.commands = {"236n", "214n", "46n", "28n", "623n", "214a", "", "421n"};
        one.note = two.note = {"Shortcuts for the motions. See the next tab.",
                               "Left or right twice: dash.  Left stick: run."};
        two.list = {{"Forward Arte", "46n", 4, true},
                    {"Rising Arte", "236n", 6, true},
                    {"Three Thrusts", "646n", 12},
                    {"Water Arte", "214a", 7, true},
                    {"Falling Arte", "28n", 9, true},
                    {"Back Arte", "214n", 5, true},
                    {"Hook", "421n", 22},
                    {"Whirl", "623n", 25, true},
                    {"Bubbles", "236g", 10},
                    {"A Long Name of an Arte", "632146a", 19},
                    {"Column of Water", "28a", 16},
                    {"Rows of Ice", "412364a", 23}};
    } else if (kind == "guest-twenty") {
        // The same with more artes than one tab can show in lines of a good size: both of its tabs next to each other.
        one.fighter = two.fighter = "A guest";
        one.face = two.face = kYuriFace;
        one.tabs = two.tabs = {"Right stick", "Commands 1", "Commands 2"};
        one.stick_only = two.stick_only = true;
        one.tab = 1;
        two.tab = 2;
        one.row = two.row = 0;
        one.note = two.note = {"Blue mark (3 artes): L1 + Circle up, L1 + Cross away.",
                               "Square: warp, 3 times.  Hold the button: Finisher."};
        one.list = {{"Forward Arte", "46n", 4, true},
                    {"Rising Arte", "236n", 6, true},
                    {"Three Thrusts", "646n", 12},
                    {"Water Arte", "214a", 7, true},
                    {"Falling Arte", "28n", 9, true},
                    {"Back Arte", "214n", 5, true},
                    {"Hook", "421n", 22},
                    {"Whirl", "623n", 25, true},
                    {"Bubbles", "236g", 10},
                    {"A Long Name of an Arte", "632146a", 19}};
        two.list = {{"Column of Water", "28a", 16},
                    {"Rows of Ice", "412364a", 23},
                    {"Pulling Cut", "412364n", 21},
                    {"Water Dance", "421a", 8},
                    {"Whirl over the Head", "2363214a", 17, true},
                    {"Flower of Ice from Above", "2141236a", 25, true},
                    {"Snow Storm", "236236a", 30, true},
                    {"Ring of Ice", "623a", 21, true},
                    {"Five Icicles", "22g", 13, true},
                    {"Seven Blades", "236236g", 27}};
    } else if (kind == "tales" || kind == "tales-l1") {
        // Such a guest with everybody's inputs, and what L1 leaves free.
        one.fighter = two.fighter = "A guest";
        one.face = two.face = kYuriFace;
        one.slots = {"Rising Arte", "Column of Water", "Forward Arte", "Falling Arte",
                     "Whirl",       "Water Arte",      "Snow Storm",   "Hook"};
        one.note = two.note = {"Blue mark (3 artes): L1 + Circle up, L1 + Cross away.",
                               "Square: warp, 2 times.  Hold the button: Finisher."};
        two = one;
        two.tab = 1;
        two.row = 5;
        two.taken = {{"L1 + Circle", "launch, up"}, {"L1 + Cross", "knock away"}};
        two.slots = {"", "", "", "", "Ring of Ice", "Seven Blades", "Five Icicles", "Whirl over the Head"};
    } else if (kind == "ludger") {
        one.fighter = "Ludger";
        one.face = 9;
        one.tabs = {"Dual Swords", "Hammer", "Guns"};
        one.tab = 2;
        one.row = 8;
        one.note[0] = "Swap the weapon in battle with L1 + R1.";
    } else if (kind == "online") {
        one.player = "RaeveinFG";
        two.player = "A long player name 24 ch";
        two.away = true;
        two.loadout = 0;
    }
    return {one, two};
}

// Draws the page called `name`; false when there is none.
bool drawPage(std::string_view name, const std::vector<GameWeapon>& weapons, const LocalVsFonts& fonts) {
    using enum SelectAction;
    if (name.starts_with("menu")) {
        VersusEntryMenu menu;
        const int down = name.size() == 5 ? name.back() - '0' : 0;
        for (int i = 0; i < down; ++i) menu.apply(Down);
        drawVersusEntryMenu(menu, "circle", "cross", fonts, false);
        return true;
    }
    if (name.starts_with("artes")) {
        const std::size_t dash = name.find('-');
        drawArteSelect(exampleArtes(dash == name.npos ? "" : name.substr(dash + 1)), "circle", "cross", fonts);
        return true;
    }
    if (name.starts_with("names")) {
        // The names of the artes in a duel; the picture of one belongs behind them.
        std::array<ArteNameLine, 2> lines;
        lines[0] = {.name = "Rising Arte", .by_motion = name != "names", .look = ArteNameLine::Look::Counter};
        lines[1] = {.name = "Lightning Strike"};
        drawArteNames(ImGui::GetBackgroundDrawList(), ImGui::GetIO().DisplaySize, lines, fonts);
        return true;
    }
    if (name.starts_with("hint")) {
        // A number after it is how many seconds it has been up. TOX2_MODS names a folder with fighter files.
        if (const char* mods = std::getenv("TOX2_MODS"))
            loadFighterPackages(mods, {});  // NOLINT(concurrency-mt-unsafe)
        StartHint hint;
        hint.ask();
        hint.frame(0.0, true);
        const std::string seconds(name.substr(4));
        if (const auto look = hint.frame(seconds.empty() ? 3.0 : std::atof(seconds.c_str()), true)) {
            drawStartHint(*look, fonts);
        }
        return true;
    }
    if (name == "corner") {
        drawCornerLine(rosterText("79EFB684", "0C3A91F2"), fonts);
        return true;
    }
    if (name == "online-fighters") {
        using Kind = FighterDifference::Kind;
        const std::vector<FighterDifference> differences{{.name = "Yuri", .kind = Kind::Other},
                                                         {.name = "Ines", .kind = Kind::OnlyHere},
                                                         {.name = "A guest of theirs", .kind = Kind::OnlyThere}};
        drawFighterDifferences(differences, {"79EFB684", "0C3A91F2"}, "A long player name 24 ch", "cross", "circle",
                               fonts);
        return true;
    }
    LocalVsModel model = exampleSelect(weapons);
    std::string status;
    std::optional<OnlineSelectInfo> online;
    std::uint32_t rounds = 3;
    if (name == "select") {
        press(model, 0, {Down, Down, Right});
        press(model, 1, {Down, Down, Down, Right, Right});
    } else if (name == "select-control") {
        press(model, 0, {Down, Down, Down, Down, Down, Right});
        press(model, 1, {Down, Down, Down, Down, Down, Left});
    } else if (name == "select-yuri") {
        press(model, 0, {Right, Down, Down});
        press(model, 1, {Left, Up});
    } else if (name == "select-inputs") {
        // Player 1 on the row of a guest who has both versions, player 2 on the other one.
        model.setInputChoice(true, 0);
        press(model, 0, {Right, Down, Down, Down, Down, Down});
        press(model, 1, {Left, Up, Down, Down, Down, Down, Down, Right});
    } else if (name == "select-ready") {
        press(model, 0, {Down, Down, Down, Down, Down, Down, Accept});
        press(model, 1, {Down, Down, Down, Down, Down, Down, Accept});
        model.tick(LocalVsModel::Clock::now());
    } else if (name == "select-chaos") {
        press(model, 0, {Down, Down, Down, Down, Right});
        press(model, 1, {Down, Down, Down, Down, Down, Down, Accept});
        rounds = 0;
    } else if (name == "select-online") {
        online = OnlineSelectInfo{
                .player = 1, .line = "42 ms, steady", .names = {"RaeveinFG", "A long player name 24 ch"}};
    } else if (name.starts_with("select-pair") && name.back() >= '1' && name.back() <= '8') {
        // Character N with the weapon of their gear and the one after them with another weapon's look.
        const auto first = static_cast<std::uint32_t>(name.back() - '0');
        model.setPicks({PlayerPick{.character = first}, PlayerPick{.character = first + 1, .skin_index = 9}});
    } else if (name == "select-status") {
        status = "The picks could not be applied: load a save first, then try again.";
    } else {
        return false;
    }
    drawLocalVsScreen(model, rounds, status, "circle", "cross", fonts, online ? &*online : nullptr);
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 4) {
        std::puts("tox2_menu_preview <usrdir> <page> <picture.png> [width height [seconds [background.png [yuri]]]]");
        return 2;
    }
    const std::filesystem::path usrdir = argv[1];
    const int width = argc > 5 ? std::atoi(argv[4]) : 1280;
    const int height = argc > 5 ? std::atoi(argv[5]) : 720;
    const float seconds = argc > 6 ? static_cast<float>(std::atof(argv[6])) : 0.0f;

    // As DebugOverlay::updateFaces() does it.
    std::optional<FaceAtlas> atlas = loadFaceAtlas(usrdir);
    if (!atlas) atlas = FaceAtlas{.width = kFaceAtlasWidth, .height = 0, .rgba = {}, .present = 0};
    const std::filesystem::path yuri = argc > 8 ? argv[8] : "";
    if (!yuri.empty()) {
        const auto face = decodePngRgba8(readFile(yuri / kYuriPortrait));
        if (face) replaceFace(*atlas, static_cast<int>(kYuriFace) - 1, *face);
    }
    appendVersusHudArt(*atlas);
    if (!yuri.empty()) {
        constexpr std::uint32_t kMaxSide = 4096;
        const auto swords = decodePngRgba8(readFile(yuri / kYuriSwordPictures), kMaxSide);
        if (swords) appendYuriSwords(*atlas, *swords);
    }
    constexpr std::u32string_view kNameLetters = U"ルドガー「通常」衣装ジュパの剣ミラマクスウェ";
    std::optional<MenuArtSet> art = appendMenuArt(*atlas, usrdir, std::span(kNameLetters));
    std::printf("atlas %u x %u, menu pieces %s, letters %zu\n", atlas->width, atlas->height, art ? "read" : "missing",
                art ? art->letters.size() : 0);

    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(static_cast<float>(width), static_cast<float>(height));
    unsigned char* font_pixels = nullptr;
    int font_width = 0;
    int font_height = 0;
    io.Fonts->GetTexDataAsRGBA32(&font_pixels, &font_width, &font_height);
    constexpr ImTextureID kFontTexture = 1, kFacesTexture = 2;
    io.Fonts->SetTexID(kFontTexture);
    const Texture fonts_texture{static_cast<std::uint32_t>(font_width), static_cast<std::uint32_t>(font_height),
                                font_pixels};
    const Texture faces_texture{atlas->width, atlas->height, atlas->rgba.data()};
    setVersusFaces(kFacesTexture, atlas->present, atlas->height);
    if (art) setMenuArt(kFacesTexture, atlas->width, atlas->height, std::move(*art));

    io.DeltaTime = 1.0f / 60.0f + seconds;
    ImGui::NewFrame();
    if (!drawPage(argv[2], loadGameWeapons(usrdir), LocalVsFonts{})) {
        std::printf("no page called %s\n", argv[2]);
        return 2;
    }
    ImGui::Render();

    Painter painter(width, height);
    if (argc > 7 && std::string_view(argv[7]) != "-") {
        constexpr std::uint32_t kMaxSide = 4096;
        const auto field = decodePngRgba8(readFile(argv[7]), kMaxSide);
        if (field) painter.background(*field);
    }
    const ImDrawData* data = ImGui::GetDrawData();
    for (const ImDrawList* list : data->CmdLists) {
        for (const ImDrawCmd& command : list->CmdBuffer) {
            const Texture& texture = command.GetTexID() == kFacesTexture ? faces_texture : fonts_texture;
            for (unsigned int i = 0; i + 2 < command.ElemCount; i += 3) {
                std::array<ImDrawVert, 3> corners;
                for (unsigned int k = 0; k < 3; ++k) {
                    const ImDrawIdx index = list->IdxBuffer[static_cast<int>(command.IdxOffset + i + k)];
                    corners[k] = list->VtxBuffer[static_cast<int>(command.VtxOffset + index)];
                }
                painter.triangle(corners, command.ClipRect, texture);
            }
        }
    }
    std::printf("%d corners in %d lists\n", data->TotalVtxCount, data->CmdListsCount);
    std::string error;
    if (!writePngRgb(argv[3], painter.picture(), error)) {
        std::printf("%s\n", error.c_str());
        return 1;
    }
    return 0;
}
