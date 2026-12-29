// The game's own menu pieces (core/menu_art.h) and the Versus pages drawn with them, without the game's files: the
// pictures and letters here are made up. Needs no GPU.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/game_faces.h"
#include "core/menu_art.h"
#include "imgui.h"
#include "overlay/arte_names.h"
#include "overlay/game_look.h"
#include "overlay/local_vs_model.h"
#include "overlay/local_vs_screen.h"
#include "overlay/start_screen.h"
#include "overlay/online_menu.h"
#include "overlay/training_page.h"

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

void testStartHint() {
    const auto looks = [](const std::optional<StartHint::Look>& look, float left, float strength) {
        return look && std::abs(look->left - left) < 0.001f && std::abs(look->strength - strength) < 0.001f;
    };
    StartHint quiet;  // --mode names the game: nobody asks for it
    CHECK(!quiet.up() && !quiet.takesPresses() && !quiet.frame(0.0, true) && !quiet.up());

    // It waits for the pictures, stands for ten seconds, goes, and does not come back.
    StartHint hint;
    hint.ask();
    CHECK(hint.up() && hint.takesPresses());
    CHECK(!hint.frame(100.0, false) && !hint.frame(101.0, false) && hint.up() && hint.takesPresses());
    CHECK(looks(hint.frame(102.0, true), 1.0f, 0.0f));
    CHECK(looks(hint.frame(103.0, true), 0.9f, 1.0f));
    CHECK(looks(hint.frame(111.9, true), 0.01f, 1.0f) && hint.takesPresses());
    CHECK(looks(hint.frame(112.0, true), 0.01f, 1.0f) && !hint.takesPresses() && hint.up());
    CHECK(looks(hint.frame(112.1, true), 0.01f, 0.6f));
    CHECK(!hint.frame(112.3, true) && !hint.up());
    hint.press();
    CHECK(!hint.frame(113.0, true) && !hint.up() && !hint.takesPresses());

    // Pictures that do not come hold it back for a moment only.
    StartHint slow;
    slow.ask();
    CHECK(!slow.frame(0.0, false) && !slow.frame(3.9, false) && slow.frame(4.0, false));

    // The first press closes it, but not one before anybody can have read it.
    StartHint pressed;
    pressed.ask();
    pressed.press();
    CHECK(pressed.frame(0.0, true) && pressed.takesPresses());
    pressed.press();
    CHECK(pressed.frame(0.4, true) && pressed.takesPresses());
    CHECK(pressed.frame(2.0, true) && pressed.takesPresses());
    pressed.press();
    CHECK(looks(pressed.frame(3.0, true), 0.8f, 1.0f) && !pressed.takesPresses());
    CHECK(looks(pressed.frame(3.1, true), 0.8f, 0.6f));
    CHECK(!pressed.frame(3.3, true) && !pressed.up());

    StartHint dropped;  // the overlay has failed
    dropped.ask();
    dropped.drop();
    CHECK(!dropped.up() && !dropped.takesPresses() && !dropped.frame(0.0, true));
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

// The names of the artes next to the life bars, in the window as it is.
void testArteNames(const LocalVsFonts& fonts, bool& sound) {
    using Look = ArteNameLine::Look;
    struct Extent {
        int corners = 0;
        float left = 1e6f, top = 1e6f, right = -1e6f, bottom = -1e6f;  // in a picture 1080 high
        int letters = 0;  // red, green and blue together, of the corner drawn last: the letters come after the rest
    };
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float unit = display.y / 1080.0f, width = display.x / unit;
    std::array<ArteNameLine, 2> lines;
    const auto shown = [&] {
        Extent all{.corners = corners([&] { drawArteNames(ImGui::GetBackgroundDrawList(), display, lines, fonts); },
                                      sound)};
        for (const ImDrawList* list : ImGui::GetDrawData()->CmdLists) {
            for (const ImDrawVert& corner : list->VtxBuffer) {
                all.left = std::min(all.left, corner.pos.x / unit);
                all.right = std::max(all.right, corner.pos.x / unit);
                all.top = std::min(all.top, corner.pos.y / unit);
                all.bottom = std::max(all.bottom, corner.pos.y / unit);
                const auto part = [&](int shift) { return static_cast<int>((corner.col >> shift) & 0xffu); };
                all.letters = part(IM_COL32_R_SHIFT) + part(IM_COL32_G_SHIFT) + part(IM_COL32_B_SHIFT);
            }
        }
        return all;
    };
    CHECK(shown().corners == 0);
    std::array<int, 2> plain{}, by_motion{};
    for (const Look look : {Look::Bars, Look::Counter}) {
        // Beside the counter with its sign, under the round marks and over the combo counter.
        lines = {ArteNameLine{.name = "Wind Lance", .look = look}, ArteNameLine{}};
        const Extent first = shown();
        CHECK(first.left > 360.0f && first.right < 720.0f && first.top > 217.0f && first.bottom < 270.0f);
        // Player 2's is the mirror image.
        std::swap(lines[0], lines[1]);
        const Extent second = shown();
        CHECK(second.corners == first.corners && second.top == first.top && second.bottom == first.bottom);
        CHECK(std::fabs(second.left - (width - first.right)) < 1.0f);
        CHECK(std::fabs(second.right - (width - first.left)) < 1.0f);
        // Both at once; a real motion for one of them.
        lines[0] = lines[1];
        const auto at = static_cast<std::size_t>(look);
        plain[at] = shown().corners;
        CHECK(plain[at] == first.corners + second.corners);
        lines[0].by_motion = true;
        by_motion[at] = shown().corners;
        // Without the motion the letters are duller, in the look that knows the difference, and still light.
        lines[1] = {};
        CHECK((shown().letters > first.letters) == (look == Look::Counter) && first.letters > 3 * 170);
        // A long name gets smaller letters and stays away from the middle.
        lines = {ArteNameLine{}, ArteNameLine{.name = std::string(70, 'w'), .look = look}};
        const Extent longest = shown();
        CHECK(longest.left > width - 860.0f && longest.left < width - 780.0f);
        CHECK(longest.top >= second.top - 1.0f && longest.bottom <= second.bottom + 1.0f);
        lines[1].strength = 0.0f;
        CHECK(shown().corners == 0);
        lines[1].strength = 0.4f;
        CHECK(shown().corners == longest.corners);
    }
    // Letters that the font has not got come from the one for names, all others never do.
    const auto from_atlas = [&](const char* name, ImFont* names) {
        LocalVsFonts with = fonts;
        with.names = names;
        lines = {ArteNameLine{.name = name, .look = Look::Counter}, ArteNameLine{}};
        corners([&] { drawArteNames(ImGui::GetBackgroundDrawList(), display, lines, with); }, sound);
        double places = 0;
        for (const ImDrawVert& corner : ImGui::GetDrawData()->CmdLists[0]->VtxBuffer)
            places += corner.uv.x + corner.uv.y;
        return places;
    };
    ImFont* const spare = ImGui::GetIO().Fonts->Fonts.back();
    CHECK(from_atlas("Wind Lance", spare) == from_atlas("Wind Lance", nullptr));
    CHECK(from_atlas("Wind \xe3\x83\xab", spare) != from_atlas("Wind \xe3\x83\xab", nullptr));
    // Only the look that goes with the TC counter lights up, and the two are not the same.
    CHECK(by_motion[0] == plain[0] && by_motion[1] > plain[1] && plain[0] != plain[1]);
}

// The pages with rows, in the window and in the look as they are.
void testRowsPages(const LocalVsFonts& fonts, bool& sound) {
    // Gives how many corners are in the middle of the page: the gears at its edges turn, so theirs come and go.
    const auto count = [&](const auto& draw) {
        CHECK(corners(draw, sound) > 0);
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        const float unit = std::min(display.x / GamePage::kWidth, display.y / GamePage::kHeight);
        int middle = 0;
        for (const ImDrawList* list : ImGui::GetDrawData()->CmdLists) {
            for (const ImDrawVert& corner : list->VtxBuffer)
                middle += std::fabs(corner.pos.x - display.x * 0.5f) < 400.0f * unit ? 1 : 0;
        }
        return middle;
    };
    constexpr std::string_view kOk = "cross", kBack = "circle";
    LocalVsRules rules;
    TrainingSetup setup;
    for (int i = 0; i < 8; ++i) {
        count([&] { drawLocalVsRules(rules, kOk, kBack, fonts); });
        count([&] { drawTrainingSetup(setup, kOk, kBack, fonts); });
        (void)rules.apply(SelectAction::Down);
        (void)setup.apply(SelectAction::Down);
    }
    for (const int row : {0, 1}) count([&] { drawRoundsPrompt(row, kOk, kBack, fonts); });
    count([&] { drawOnlineWait("Waiting for One...", "", kBack, fonts); });
    count([&] { drawOnlineWait(std::string(90, 'w'), std::string(200, 'w'), kBack, fonts); });
    CHECK(count([&] { drawCover("Soon", 1.0f, fonts); }) > count([&] { drawCover("Soon", 0.5f, fonts); }));

    // The Training page: every tab, and on both sides of the page the fight stays in sight.
    for (const TrainingCompany company :
         {TrainingCompany::Alone, TrainingCompany::AloneOnline, TrainingCompany::Together}) {
        for (const TrainingTab tab : TrainingPage(company, 0).tabs()) {
            const TrainingPage training(company, 1, {.tab = tab, .row = 2});
            count([&] { drawTrainingPage(training, kOk, kBack, fonts); });
            if (!gameLookLoaded()) continue;
            const ImVec2 display = ImGui::GetIO().DisplaySize;
            const float unit = std::min(display.x / GamePage::kWidth, display.y / GamePage::kHeight);
            int darkest = 0;
            for (const ImDrawList* list : ImGui::GetDrawData()->CmdLists) {
                for (const ImDrawVert& corner : list->VtxBuffer) {
                    if (std::fabs(corner.pos.x - display.x * 0.5f) > 470.0f * unit)
                        darkest = std::max(darkest, static_cast<int>((corner.col >> IM_COL32_A_SHIFT) & 0xffu));
                }
            }
            CHECK(darkest > 0 && darkest < 100);
        }
    }

    // The players online: six of them have room, and the others come with the cursor.
    const auto now = OnlineMenu::TimePoint{} + std::chrono::hours(1);
    const OnlineNetworkView network{.ready = true};
    const auto online = [&](const OnlineMenu& menu) {
        return count([&] { drawOnlineMenu(menu, network, now, kOk, kBack, fonts); });
    };
    std::vector<int> drawn;
    for (std::size_t players = 0; players <= 8; ++players) {
        OnlineMenu menu("Me", players % 2 == 0 ? net::Wish::Match : net::Wish::Training);
        std::vector<OnlineRow> rows;
        for (std::size_t i = 0; i < players; ++i) {
            rows.push_back({.id = i + 1,
                            .name = "Somebody",
                            .note = {},
                            .state = {},
                            .line = net::LineKind::Cable,
                            .ping_ms = 20.0f});
        }
        menu.setRows(rows);
        drawn.push_back(online(menu));
        for (std::size_t row = 0; row < players + 3; ++row) {
            (void)menu.apply(SelectAction::Down, now);
            online(menu);
        }
    }
    if (gameLookLoaded()) {
        const int each = drawn[4] - drawn[2];  // of two more
        CHECK(each > 0 && drawn[6] - drawn[4] == each && drawn[8] == drawn[6]);
    }
    OnlineMenu menu("Me", net::Wish::Match);
    menu.setRows({{.id = 1,
                   .name = "A long name 1234",
                   .note = {},
                   .state = {},
                   .line = net::LineKind::WiFi,
                   .ping_ms = {}}});
    (void)menu.apply(SelectAction::Accept, now);
    CHECK(menu.page() == OnlinePage::Waiting);
    online(menu);
    menu.waitForConnection("One");
    online(menu);
    menu.showMessage("One did not answer.");
    const int message = online(menu);
    menu.showPlayers();
    menu.setQuestion(net::PlayerList::Question{}, "One", now);
    CHECK(menu.page() == OnlinePage::Question);
    const int question = online(menu);
    if (gameLookLoaded()) CHECK(question > message);
    // Every key of the page for the name; only a word gets the cursor, which would hide the letters around it.
    OnlineMenu naming("Me", net::Wish::Match);
    for (const SelectAction action : {SelectAction::Down, SelectAction::Accept}) (void)naming.apply(action, now);
    CHECK(naming.page() == OnlinePage::Name);
    std::vector<int> lines;
    for (int row = 0; row <= NameEntry::kKeyRow; ++row) {
        lines.push_back(online(naming));
        (void)naming.apply(SelectAction::Down, now);
    }
    constexpr int kCursor = 5 * 4;
    if (gameLookLoaded()) CHECK(lines[0] == lines[4] && lines[5] == lines[0] + kCursor);

    // The question after a match: who has decided gets a word in the place of the cursor.
    if (gameLookLoaded()) {
        const std::array<GamePage::Fighter, 2> fighters = {
                {{.number = 1, .name = "One"}, {.number = 2, .name = "Two"}}};
        const auto rematch = [&](bool one, bool two, int choice) {
            return corners([&] { drawRematchInGameLook(fighters, {choice, 0}, {one, two}, kOk, kBack, fonts); },
                           sound);  // all of them: there are no gears that turn
        };
        const int open = rematch(false, false, 0);
        CHECK(open == rematch(false, false, 1) && rematch(true, false, 0) == rematch(false, true, 0));
        const int ready = 5 * 8;  // letters with their outline
        CHECK(rematch(true, false, 0) == open - kCursor + ready);
        // The windows of the two players stand over a question only when both have a name.
        const auto asks = [&](const std::array<std::string, 2>& names) {
            return count([&] {
                drawRowsInGameLook("##page", "Online", "", "Yes?", {{.label = "Yes", .value = "", .lit = true}}, "",
                                   {{kOk, "Answer"}}, fonts, names);
            });
        };
        CHECK(asks({"One", "Two"}) > asks({}) && asks({"One", ""}) == asks({}));
        // A long note goes on two lines: it reaches further down than a short one.
        const auto noteEnds = [&](std::string_view note) {
            corners([&] { drawRowsInGameLook("##page", "", "", "", {}, note, {}, fonts); }, sound);
            const ImVec2 display = ImGui::GetIO().DisplaySize;
            float lowest = 0.0f;
            for (const ImDrawList* list : ImGui::GetDrawData()->CmdLists) {
                for (const ImDrawVert& corner : list->VtxBuffer) {
                    const bool help_colour = (corner.col & 0xffffffu) == (IM_COL32(200, 200, 200, 0) & 0xffffffu);
                    if (help_colour) lowest = std::max(lowest, corner.pos.y / display.y);
                }
            }
            return lowest;
        };
        const std::string sentence(40, 'w');
        CHECK(noteEnds(sentence + ", " + sentence) > noteEnds(sentence) + 0.005f);
    }
}

// The lines under a guest with two versions of their controls are about the one that is picked, on every row.
void testNoteOfInputs() {
    LocalVsModel model;
    model.setYuriAvailable(true);
    model.setInputChoice(true, 0);
    while (!model.pick(0).yuri) model.apply(0, SelectAction::Right);
    const std::array<std::string, 2> own = selectNote(model, 0);
    while (model.pick(0).row != SelectRow::Inputs) model.apply(0, SelectAction::Down);
    CHECK(selectNote(model, 0)[0] == "The D-pad moves, artes by motion.");
    model.apply(0, SelectAction::Right);
    const std::array<std::string, 2> tales = selectNote(model, 0);
    CHECK(model.pick(0).inputs == InputStyle::Tales && tales[0] == "Left stick, Cross and a direction,");
    model.apply(0, SelectAction::Down);
    CHECK(model.pick(0).row != SelectRow::Inputs && selectNote(model, 0) == tales && tales != own);
}

void testPages() {
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.Fonts->AddFontDefault();
    ImFontConfig large;  // for names, see testArteNames()
    large.SizePixels = 26.0f;
    io.Fonts->AddFontDefault(&large);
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
            VersusEntryMenu menu;
            for (std::size_t row = 0; row < kVersusEntryRowCount; ++row) {
                CHECK(corners([&] { drawVersusEntryMenu(menu, "cross", "circle", fonts, row == 0); }, sound) > 0);
                menu.apply(SelectAction::Down);
            }
            for (const float left : {1.0f, 0.3f, 0.0f}) {
                CHECK(corners([&] { drawStartHint({.left = left}, fonts); }, sound) > 0);
            }
            CHECK(corners([&] { drawStartHint({.strength = 0.0f}, fonts); }, sound) > 0);
            for (const ImDrawList* list : ImGui::GetDrawData()->CmdLists) {
                for (const ImDrawVert& corner : list->VtxBuffer) sound = sound && (corner.col & IM_COL32_A_MASK) == 0;
            }
            LocalVsModel model;
            model.setYuriAvailable(true);
            const OnlineSelectInfo online{.player = 1, .line = "41 ms", .names = {"One", "\xe3\x83\xab, quick"}};
            model.setInputChoice(true, 0);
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
            // The same fighter with everybody's inputs: L1 has no rows of the arte button.
            artes[0].stick_only = false;
            artes[0].commands = {};
            artes[0].list.clear();
            artes[0].tabs = {"Artes", "L1 Artes"};
            const int with_rows = corners([&] { drawArteSelect(artes, "cross", "circle", fonts); }, sound);
            artes[0].taken = {{"L1 + Circle", "up"}, {"L1 + Cross", "away"}};
            for (const int row : {0, 5, 8}) {
                artes[0].row = row;
                const int without = corners([&] { drawArteSelect(artes, "cross", "circle", fonts); }, sound);
                CHECK(without > 0 && without < with_rows);
            }
            artes[0].taken.clear();
            testArteNames(fonts, sound);
            testRowsPages(fonts, sound);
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
    testStartHint();
    testPages();
    testNoteOfInputs();
    std::printf("game look tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed != 0 ? 1 : 0;
}
