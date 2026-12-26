// The game's own menu pieces (core/menu_art.h) and the Versus pages drawn with them, without the game's files: the
// pictures and letters here are made up. Needs no GPU.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "core/game_faces.h"
#include "core/menu_art.h"
#include "imgui.h"
#include "overlay/game_look.h"
#include "overlay/local_vs_model.h"
#include "overlay/local_vs_screen.h"

namespace {

using namespace tox2;

int g_passed = 0;
int g_failed = 0;

void check(bool ok, const char* what, int line) {
    if (ok) {
        ++g_passed;
        return;
    }
    ++g_failed;
    std::printf("FAILED line %d: %s\n", line, what);
}
#define CHECK(condition) check((condition), #condition, __LINE__)

std::vector<std::uint8_t> meta(std::uint16_t width, std::uint16_t height, std::uint8_t format) {
    std::vector<std::uint8_t> out(0x40);
    std::copy_n("MTEX", 4, out.begin());
    out[0x0e] = static_cast<std::uint8_t>(width >> 8);
    out[0x0f] = static_cast<std::uint8_t>(width & 0xff);
    out[0x10] = static_cast<std::uint8_t>(height >> 8);
    out[0x11] = static_cast<std::uint8_t>(height & 0xff);
    out[0x14] = format;
    return out;
}

void testPictures() {
    // Two points in rows, stored as opacity, red, green, blue.
    const std::vector<std::uint8_t> row = {10, 20, 30, 40, 50, 60, 70, 80};
    const auto plain = decodeGamePicture(meta(2, 1, 0xa5), row);
    CHECK(plain && !plain->opaque);
    CHECK(plain && plain->image.pixels == std::vector<std::uint8_t>({20, 30, 40, 10, 60, 70, 80, 50}));

    // In Z order the points of a 4 x 2 picture come as 0 1 / 2 3, then the next square.
    std::vector<std::uint8_t> squares(8 * 4);
    for (std::size_t i = 0; i < 8; ++i) squares[i * 4 + 1] = static_cast<std::uint8_t>(i);
    const auto turned = decodeGamePicture(meta(4, 2, 0x85), squares);
    std::vector<std::uint8_t> red;
    for (std::size_t i = 0; turned && i < 8; ++i) red.push_back(turned->image.pixels[i * 4]);
    CHECK(red == std::vector<std::uint8_t>({0, 1, 4, 5, 2, 3, 6, 7}));
    CHECK(!decodeGamePicture(meta(3, 2, 0x85), squares));  // no Z order for such a width

    // One block with the colours red and blue (little-endian 5:6:5); the first point is blue, the others are red.
    const std::vector<std::uint8_t> block = {0x00, 0xf8, 0x1f, 0x00, 0x01, 0x00, 0x00, 0x00};
    const auto packed = decodeGamePicture(meta(4, 4, 0xa6), block);
    CHECK(packed && packed->opaque);
    CHECK(packed && packed->image.pixels[0] == 0 && packed->image.pixels[2] == 255);
    CHECK(packed && packed->image.pixels[4] == 255 && packed->image.pixels[6] == 0);

    CHECK(!decodeGamePicture(meta(4, 4, 0xa6), std::span(block).first(7)));
    CHECK(!decodeGamePicture(meta(2, 1, 0xa5), std::span(row).first(7)));
    CHECK(!decodeGamePicture(meta(2, 1, 0xa1), row));  // a format the menus do not use
    CHECK(!decodeGamePicture(meta(0, 1, 0xa5), row));
    CHECK(!decodeGamePicture(row, row));
}

void testLight() {
    RgbaImage light{.width = 2, .height = 1, .pixels = {100, 50, 0, 255, 0, 0, 0, 255}};
    lightToOpacity(light);
    CHECK(light.pixels == std::vector<std::uint8_t>({255, 127, 0, 100, 255, 127, 0, 0}));
}

void testMissingFiles() {
    FaceAtlas atlas{.width = 8, .height = 1, .rgba = std::vector<std::uint8_t>(32, 7), .present = 0};
    CHECK(!appendMenuArt(atlas, std::filesystem::path("no-such-folder")));
    CHECK(atlas.height == 1 && atlas.rgba.size() == 32);
}

MenuArtSet madeUpArt() {
    MenuArtSet art;
    const AtlasRect somewhere{.x = 1, .y = 1, .w = 62, .h = 62};
    art.pieces.fill(somewhere);
    art.buttons.fill(somewhere);
    art.tooth_colours.fill({120, 40, 150});
    art.light_colours.fill({0, 0, 0});
    for (char32_t code = ' '; code <= '~'; ++code) {
        if (code == 'q') continue;  // a letter the font does not have
        art.letters[code] = {.face = somewhere, .edge = somewhere, .advance = 18};
    }
    art.weapons[7] = somewhere;
    return art;
}

// Draws one page and tells how many corners it took; false in `sound` when one of them is nowhere.
template <typename Draw>
int corners(const Draw& draw, bool& sound) {
    ImGui::GetIO().DeltaTime = 0.37f;
    ImGui::NewFrame();
    draw();
    ImGui::Render();
    const ImDrawData* data = ImGui::GetDrawData();
    for (const ImDrawList* list : data->CmdLists) {
        for (const ImDrawVert& corner : list->VtxBuffer) {
            sound = sound && std::isfinite(corner.pos.x) && std::isfinite(corner.pos.y) && corner.uv.x >= 0 &&
                    corner.uv.x <= 1 && corner.uv.y >= 0 && corner.uv.y <= 1;
        }
    }
    return data->TotalVtxCount;
}

void testPages() {
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    unsigned char* pixels = nullptr;
    int width = 0;
    int height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    io.Fonts->SetTexID(1);

    const std::array<ImVec2, 4> sizes = {ImVec2(1280, 720), ImVec2(1920, 1080), ImVec2(2560, 1080), ImVec2(640, 480)};
    const LocalVsFonts fonts;
    for (const bool game_look : {false, true}) {
        setMenuArt(game_look ? 2 : 0, 64, 64, game_look ? madeUpArt() : MenuArtSet{});
        CHECK(gameLookLoaded() == game_look);
        for (const ImVec2 size : sizes) {
            io.DisplaySize = size;
            bool sound = true;
            for (const bool has_save : {true, false}) {
                VersusEntryMenu menu(has_save);
                for (std::size_t row = 0; row < kVersusEntryRowCount; ++row) {
                    CHECK(corners([&] { drawVersusEntryMenu(menu, "cross", "circle", fonts, row == 0); }, sound) > 0);
                    menu.apply(SelectAction::Down);
                }
                menu.apply(SelectAction::Accept);
                CHECK(menu.asksForSave() == !has_save);
                CHECK(corners([&] { drawVersusEntryMenu(menu, "cross", "circle", fonts); }, sound) > 0);
            }
            LocalVsModel model;
            model.setYuriAvailable(true);
            const OnlineSelectInfo online{.player = 1, .line = "41 ms", .names = {"One", "\xe3\x83\xab, quick"}};
            for (int step = 0; step < 8; ++step) {
                CHECK(corners([&] { drawLocalVsScreen(model, 3, "", "cross", "circle", fonts); }, sound) > 0);
                CHECK(corners([&] { drawLocalVsScreen(model, 0, "No", "a", "", fonts, &online); }, sound) > 0);
                model.apply(0, step < 7 ? SelectAction::Down : SelectAction::Accept);
                model.apply(1, step % 2 == 0 ? SelectAction::Right : SelectAction::Down);
            }
            std::array<ArteSelectHalf, 2> artes;
            artes[0] = {.fighter = "One", .face = 1, .loadout = 2, .weapon = 7, .tabs = {"Artes", "L1 Artes"}};
            artes[0].slots = {"First", "An arte with a very long name that has to shrink", "", "Fourth", "", "", "",
                              "Last"};
            artes[0].altered[1] = "Another   16 TP";
            artes[0].note = {"A note", "Another"};
            for (int row = 0; row <= 8; ++row) {
                artes[0].row = artes[1].row = row;
                artes[0].ready = row == 8;
                artes[1].away = row % 2 == 0;
                artes[1].ready = row % 4 == 0;
                CHECK(corners([&] { drawArteSelect(artes, "cross", "circle", fonts); }, sound) > 0);
            }
            // A fighter whose artes have a motion and a button of their own: shortcuts, and the list of them all.
            artes[0].stick_only = true;
            artes[0].commands = {"236n", "", "632146a", "22g", "", "", "", ""};
            artes[0].ready = false;
            artes[0].tabs = {"Right stick", "Commands 1", "Commands 2"};
            for (const std::size_t entries : {0u, 1u, 10u, 12u, 31u}) {
                artes[0].tab = entries == 0u ? 0 : 2;
                artes[0].list.assign(entries, {.arte = "An arte", .command = "2363214a", .tp = 23, .in_air = true});
                CHECK(corners([&] { drawArteSelect(artes, "cross", "circle", fonts); }, sound) > 0);
            }
            CHECK(sound);
        }
    }

    // A weapon's picture is one more piece; a weapon without one leaves the place empty.
    io.DisplaySize = ImVec2(1280, 720);
    const auto window = [&](std::optional<std::uint32_t> weapon, std::optional<YuriSwordPicture> yuri_sword = {}) {
        bool sound = true;
        const int count = corners(
                [&] {
                    const GamePage page(ImGui::GetForegroundDrawList(), *ImGui::GetMainViewport(), fonts, 0.0);
                    page.fighter(100, 100, 386,
                                 {.face = 1, .number = 1, .name = "One", .weapon = weapon, .yuri_sword = yuri_sword});
                },
                sound);
        CHECK(sound);
        return count;
    };
    CHECK(window(7) == window(std::nullopt) + 4);
    CHECK(window(8) == window(std::nullopt));
    CHECK(window(std::nullopt, YuriSwordPicture{}) == window(std::nullopt));            // Yuri's folder is not there
    CHECK(window(std::nullopt, YuriSwordPicture{.guest = 1}) == window(std::nullopt));  // nor a second guest

    // A line is as wide as its letters, a space is narrower, and a letter the font lacks still takes room.
    ImGui::NewFrame();
    io.DisplaySize = ImVec2(1280, 720);
    const GamePage page(ImGui::GetForegroundDrawList(), *ImGui::GetMainViewport(), fonts, 0.0);
    CHECK(std::abs(page.width(kLetterCell, "Two") - 54.0f) < 0.01f);
    CHECK(page.width(kLetterCell, " ") < 18.0f);
    CHECK(page.width(kLetterCell, "q") > 0.0f);
    CHECK(page.width(kLetterCell, "") == 0.0f);
    ImGui::EndFrame();

    setMenuArt(0, 0, 0);
    CHECK(!gameLookLoaded());
    ImGui::DestroyContext();
}

}  // namespace

int main() {
    testPictures();
    testLight();
    testMissingFiles();
    testPages();
    std::printf("game look tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed != 0 ? 1 : 0;
}
