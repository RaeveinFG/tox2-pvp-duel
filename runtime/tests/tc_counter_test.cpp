// Tests of the TC gauge (core/tc_counter.h) and of its display (overlay/tc_counter.h). Without the game and a GPU.
//
// To look at the display: tox2_tc_counter_tests --picture OUT.png BACKGROUND.png FOLDER TC RING AGE SIGN TC RING AGE
// SIGN paints the counters of player 1 and 2 over a picture that has the shape of the screen. FOLDER may hold a sheet
// of its own. RING: 0 none, 1 a basic attack is back, 2 all TC are back. SIGN: 0 to 100 percent of the wait for the
// mark, 101 it can come, 102 it is on.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/tc_counter.h"
#include "imgui.h"
#include "overlay/tc_counter.h"
#include "render/frame_dump.h"

namespace {

using tox2::TcGauge;
using tox2::TcShown;
using Ring = tox2::TcShown::Ring;

int g_passed = 0;
int g_failed = 0;

void check(bool ok, const char* what, int line) {
    ++(ok ? g_passed : g_failed);
    if (!ok) std::printf("line %d failed: %s\n", line, what);
}
#define CHECK(condition) check((condition), #condition, __LINE__)

using Bytes = std::array<unsigned char, sizeof(TcGauge)>;
Bytes bytesOf(const TcGauge& gauge) {
    Bytes bytes{};
    std::memcpy(bytes.data(), &gauge, sizeof gauge);
    return bytes;
}

using tox2::Footwork;

void rest(TcGauge& gauge, int frames, bool opponent_free = true, Footwork feet = Footwork::Standing) {
    for (int i = 0; i < frames; ++i) gauge.frame(true, opponent_free, true, feet);
}
void act(TcGauge& gauge, int frames, bool opponent_free = false) {
    for (int i = 0; i < frames; ++i) gauge.frame(false, opponent_free, false, Footwork::Moving);
}

// What her attacks cost, by Ludger's numbers for them.
void testCosts() {
    using tox2::TcCost;
    for (const std::uint32_t basic : tox2::kOwnNormals)
        CHECK(tox2::tcCost(basic, false, false, false) == TcCost::Basic);
    // The button of the strong attacks brings the last attack of a string in the air at any time.
    CHECK(tox2::tcCost(0x4e0u, false, false, true) == TcCost::Knock);
    CHECK(tox2::tcCost(0x4dfu, false, false, true) == TcCost::Basic);
    for (const std::uint32_t strong : {0x583u, 0x585u})
        CHECK(tox2::tcCost(strong, false, false, false) == TcCost::Knock);
    CHECK(tox2::tcCost(0x508u, true, true, false) == TcCost::Launch);  // whatever the table says
    CHECK(tox2::isStrong(TcCost::Knock) && tox2::isStrong(TcCost::Launch) && !tox2::isStrong(TcCost::Basic) &&
          !tox2::isStrong(TcCost::Arte) && !tox2::isStrong(TcCost::Nothing));
    CHECK(tox2::tcCost(0x502u, true, false, false) == TcCost::Arte);
    for (const std::uint32_t dodge : {0x584u, 0x586u})
        CHECK(tox2::tcCost(dodge, false, false, false) == TcCost::Nothing);
}

void testArtesTakeOneEach() {
    TcGauge gauge;
    gauge.start();
    CHECK(gauge.tc() == 5u && gauge.canUseArte() && gauge.shown() == TcShown{.tc = 5u});
    // The small ring comes with every second one: at 3 and at 1 when the gauge was full.
    constexpr std::array kRings{Ring::None, Ring::BasicBack, Ring::None, Ring::BasicBack, Ring::None};
    for (std::uint32_t i = 0; i < 5u; ++i) {
        CHECK(gauge.canUseArte());
        gauge.arteStarts(false);
        CHECK(gauge.shown() == (TcShown{.tc = 4u - i, .ring = kRings[i]}));
        act(gauge, 40);
        CHECK(gauge.tc() == 4u - i && gauge.shown().ring == Ring::None);
    }
    // At 0 nothing comes out, and nothing changes. Everything else goes on.
    const Bytes empty = bytesOf(gauge);
    CHECK(!gauge.canUseArte() && gauge.canUseBasic(false) && gauge.canUseBasic(true) && gauge.canKnock() &&
          gauge.canLaunch());
    gauge.arteStarts(false);
    CHECK(bytesOf(gauge) == empty);
}

// One at a time and at the speed of AC, which is slower for the first one after 0.
void testTcComeBackLikeAc() {
    struct Speed {
        Footwork feet;
        std::uint32_t first, next;
    };
    for (const auto& [feet, first, next] : {Speed{Footwork::Standing, 72u, 48u}, Speed{Footwork::Approaching, 96u, 72u},
                                            Speed{Footwork::Moving, 240u, 216u}}) {
        TcGauge gauge;
        gauge.start();
        for (int i = 0; i < 5; ++i) gauge.arteStarts(false);
        int chimes = 0;
        const std::uint32_t full = first + 4u * next;
        for (std::uint32_t frame = 1; frame <= full + 30u; ++frame) {
            gauge.frame(true, true, true, feet);
            chimes += gauge.chimes() ? 1 : 0;
            CHECK(gauge.tc() == (frame < first ? 0u : std::min(5u, 1u + (frame - first) / next)));
            CHECK((gauge.shown().ring == Ring::AllBack) == (frame >= full && frame < full + 18u));
            if (frame == full) CHECK(gauge.shown().ring_age == 0u);
        }
        CHECK(chimes == 1);
        // After that nothing is left of it: the gauge is the same as at the start of a round, byte by byte.
        TcGauge fresh;
        fresh.start();
        CHECK(bytesOf(gauge) == bytesOf(fresh));
    }
    // The ways add up to the same point: half of it standing, half of it going forward.
    TcGauge gauge;
    gauge.start();
    gauge.arteStarts(false);
    rest(gauge, 24);
    rest(gauge, 35, true, Footwork::Approaching);
    CHECK(gauge.tc() == 4u);
    rest(gauge, 1, true, Footwork::Approaching);
    CHECK(gauge.tc() == 5u);
}

void testTheClockWaits() {
    // It stands still while nothing is earned and goes on where it was, whether the opponent is free or not.
    for (const bool free : {true, false}) {
        for (const int before : {0, 1, 30, 47}) {
            TcGauge gauge;
            gauge.start();
            gauge.arteStarts(false);
            rest(gauge, before, free);
            act(gauge, 200, free);
            for (int i = 0; i < 200; ++i) gauge.frame(true, free, false, Footwork::Standing);
            CHECK(gauge.tc() == 4u);
            rest(gauge, 47 - before, free);
            CHECK(gauge.tc() == 4u);
            rest(gauge, 1, free);
            CHECK(gauge.tc() == 5u);
        }
    }
    // Every arte starts it anew, and so does a step that cancels a basic attack. A basic attack only stops it.
    for (const bool arte : {true, false}) {
        TcGauge gauge;
        gauge.start();
        gauge.arteStarts(false);
        rest(gauge, 40);
        arte ? gauge.arteStarts(false) : gauge.stepCancels();
        CHECK(gauge.tc() == 3u);
        rest(gauge, 47);
        CHECK(gauge.tc() == 3u);
        rest(gauge, 1);
        CHECK(gauge.tc() == 4u);
        rest(gauge, 40);
        gauge.basicStarts(false);
        act(gauge, 25);
        rest(gauge, 8);
        CHECK(gauge.tc() == 5u);
    }
}

// It costs one TC, gives no basic attack back, and with none left it takes nothing.
void testStepCancels() {
    TcGauge gauge;
    gauge.start();
    for (int i = 0; i < 4; ++i) gauge.basicStarts(false);
    for (std::uint32_t left = 5u; left != 0u; --left) {
        CHECK(gauge.tc() == left);
        gauge.stepCancels();
        CHECK(gauge.shown().ring == Ring::None && !gauge.canUseBasic(false));
    }
    const Bytes empty = bytesOf(gauge);
    gauge.stepCancels();
    CHECK(gauge.tc() == 0u && !gauge.canUseArte() && bytesOf(gauge) == empty);
    // The count of TC spent on artes goes on over it.
    gauge.start();
    for (int i = 0; i < 4; ++i) gauge.basicStarts(false);
    gauge.arteStarts(false);
    gauge.stepCancels();
    CHECK(!gauge.canUseBasic(false));
    gauge.arteStarts(false);
    CHECK(gauge.basics(false) == 1u && gauge.tc() == 2u);
}

void testWhatRestIs() {
    const std::vector<std::uint32_t> resting{0u,   1u,    2u,    3u,    4u,    5u,    6u,    9u,    0xau, 0xbu,
                                             0xeu, 0x17u, 0x18u, 0x19u, 0x1au, 0x1bu, 0x1fu, 0x20u, 0x21u};
    for (std::uint32_t action = 0; action < 0x40u; ++action)
        CHECK(tox2::tcRests(action) == (std::ranges::find(resting, action) != resting.end()));
}

void testBasicAttacks() {
    TcGauge gauge;
    gauge.start();
    CHECK(gauge.basics(false) == 4u && gauge.basics(true) == 3u);
    // Two counts: what is used on the ground is not missing in the air.
    for (std::uint32_t i = 0; i < 4u; ++i) {
        CHECK(gauge.canUseBasic(false));
        gauge.basicStarts(false);
    }
    CHECK(!gauge.canUseBasic(false) && gauge.basics(true) == 3u);
    for (std::uint32_t i = 0; i < 3u; ++i) {
        CHECK(gauge.canUseBasic(true));
        gauge.basicStarts(true);
    }
    CHECK(!gauge.canUseBasic(true) && gauge.tc() == 5u);
    gauge.basicStarts(false);
    gauge.basicStarts(true);
    CHECK(gauge.basics(false) == 0u && gauge.basics(true) == 0u);
    // Jumping and landing give nothing back while the opponent is held, and neither does rest.
    act(gauge, 40);
    rest(gauge, 40, false);
    CHECK(!gauge.canUseBasic(false) && !gauge.canUseBasic(true));
    // Nor does the opponent getting free while the fighter still attacks: whiffing goes no further than 4.
    act(gauge, 40, true);
    CHECK(!gauge.canUseBasic(false) && !gauge.canUseBasic(true));
    rest(gauge, 1);
    CHECK(gauge.basics(false) == 4u && gauge.basics(true) == 3u);
}

void testSpentTcGiveABasicBack() {
    TcGauge gauge;
    gauge.start();
    for (int i = 0; i < 4; ++i) gauge.basicStarts(false);
    for (int i = 0; i < 3; ++i) gauge.basicStarts(true);
    gauge.arteStarts(false);
    CHECK(gauge.basics(false) == 0u);
    gauge.arteStarts(false);  // on the ground
    CHECK(gauge.basics(false) == 1u && gauge.basics(true) == 0u);
    gauge.arteStarts(false);
    gauge.arteStarts(true);  // in the air
    CHECK(gauge.basics(false) == 1u && gauge.basics(true) == 1u);
    gauge.arteStarts(false);
    CHECK(gauge.basics(false) == 1u && gauge.basics(true) == 1u && gauge.tc() == 0u);
    // When none is missing where the fighter is, it is one of the other count.
    for (const bool in_air : {false, true}) {
        gauge.start();
        gauge.basicStarts(!in_air);
        gauge.basicStarts(!in_air);
        gauge.arteStarts(in_air);
        gauge.arteStarts(in_air);
        CHECK(gauge.basics(false) == (in_air ? 3u : 4u) && gauge.basics(true) == (in_air ? 3u : 2u));
        gauge.basicStarts(in_air);
        gauge.arteStarts(in_air);
        gauge.arteStarts(in_air);
        CHECK(gauge.basics(false) == (in_air ? 3u : 4u) && gauge.basics(true) == (in_air ? 3u : 2u));
    }
    // Never more than the full count.
    gauge.start();
    for (int i = 0; i < 4; ++i) gauge.arteStarts(i % 2 != 0);
    CHECK(gauge.basics(false) == 4u && gauge.basics(true) == 3u);
}

// The longest string on the ground: six basic attacks and five artes (Raven, 2026-12-24).
void testTheLongestString() {
    TcGauge gauge;
    gauge.start();
    int basics = 0, artes = 0;
    for (bool any = true; any;) {
        any = false;
        while (gauge.canUseBasic(false)) {
            gauge.basicStarts(false);
            act(gauge, 20);
            ++basics;
            any = true;
        }
        if (gauge.canUseArte()) {
            gauge.arteStarts(false);
            act(gauge, 50);
            ++artes;
            any = true;
        }
    }
    CHECK(basics == 6 && artes == 5);
}

void testTheCountOfSpentTc() {
    // A new string starts it again, and so does everything coming back at once: the rings are at 3 and at 1 then.
    TcGauge gauge;
    gauge.start();
    gauge.arteStarts(false);
    rest(gauge, 80);
    CHECK(gauge.tc() == 5u);
    gauge.arteStarts(false);
    CHECK(gauge.tc() == 4u && gauge.shown().ring != Ring::BasicBack);
    gauge.refill();
    gauge.arteStarts(false);
    CHECK(gauge.tc() == 4u && gauge.shown().ring != Ring::BasicBack);
    // A warp does not: it gives no TC back.
    gauge.warps();
    gauge.arteStarts(false);
    CHECK((gauge.shown() == TcShown{.tc = 3u, .ring = Ring::BasicBack}));
}

void testStrongAttacksAndWarp() {
    // Each of the two once, in either order.
    for (const bool launch_first : {true, false}) {
        TcGauge either;
        either.start();
        CHECK(either.canKnock() && either.canLaunch());
        launch_first ? either.launchStarts() : either.knockStarts();
        CHECK(either.canKnock() == launch_first && either.canLaunch() != launch_first);
        launch_first ? either.knockStarts() : either.launchStarts();
        CHECK(!either.canKnock() && !either.canLaunch());
        rest(either, 5, false);
        CHECK(!either.canKnock() && !either.canLaunch());
        rest(either, 1);
        CHECK(either.canKnock() && either.canLaunch());
    }
    TcGauge gauge;
    gauge.start();
    gauge.strongInLink();
    for (int i = 0; i < 4; ++i) gauge.basicStarts(false);
    for (int i = 0; i < 2; ++i) gauge.basicStarts(true);
    gauge.arteStarts(false);
    act(gauge, 30);
    rest(gauge, 5, false);
    CHECK(!gauge.canKnock() && !gauge.canLaunch() && !gauge.canUseBasic(false));
    gauge.warps();
    CHECK(gauge.canKnock() && gauge.canLaunch() && gauge.tc() == 4u);
    CHECK(gauge.basics(false) == 4u && gauge.basics(true) == 3u);
    gauge.knockStarts();
    gauge.knockStarts();
    CHECK(!gauge.canKnock() && gauge.canLaunch());
    rest(gauge, 1);
    CHECK(gauge.canKnock());
}

void testEverythingBackAtOnce() {
    // The chime sounds once, whether the hit is counted before the frame or after it.
    for (const bool before : {false, true}) {
        TcGauge gauge;
        gauge.start();
        for (int i = 0; i < 4; ++i) gauge.basicStarts(false);
        for (int i = 0; i < 3; ++i) gauge.arteStarts(false);
        act(gauge, 30);
        int chimes = 0;
        for (int frame = 0; frame < 40; ++frame) {
            if (frame == 5 && before) gauge.refill();
            gauge.frame(false, false, false, Footwork::Standing);
            chimes += gauge.chimes() ? 1 : 0;
            if (frame == 5 && !before) gauge.refill();
        }
        CHECK(chimes == 1 && gauge.tc() == 5u && gauge.shown().ring == Ring::None);
        CHECK(gauge.basics(false) == 1u);  // the one that two artes gave back, no more
    }
    // Nothing was missing: no ring and no chime.
    TcGauge gauge;
    gauge.start();
    gauge.refill();
    CHECK(gauge.shown() == TcShown{.tc = 5u});
}

// What a rollback does: it goes back to a saved frame and plays the frames after it again.
void testSavedAndPutBack() {
    const auto play = [](TcGauge& gauge, std::uint32_t from, std::uint32_t to, std::uint32_t seed) {
        for (std::uint32_t frame = from; frame < to; ++frame) {
            const std::uint32_t random = (frame * 2654435761u + seed * 40503u) >> 16;
            gauge.frame(random % 3u != 0u, random % 7u != 0u, random % 5u != 0u, static_cast<Footwork>(random % 3u));
            const bool in_air = (random & 64u) != 0u;
            if (random % 11u == 0u && gauge.canUseArte()) gauge.arteStarts(in_air);
            if (random % 13u == 0u && gauge.canUseBasic(in_air)) gauge.basicStarts(in_air);
            if (random % 17u == 0u) gauge.stepCancels();
            if (random % 97u == 0u && gauge.canKnock()) gauge.knockStarts();
            if (random % 89u == 0u && gauge.canLaunch()) gauge.launchStarts();
            if (random % 113u == 0u) gauge.warps();
            if (random % 131u == 0u) gauge.refill();
        }
    };
    for (std::uint32_t seed = 0; seed < 20u; ++seed) {
        TcGauge gauge;
        gauge.start();
        play(gauge, 0u, 500u, seed);
        const Bytes saved = bytesOf(gauge);
        play(gauge, 500u, 900u, seed);
        const Bytes later = bytesOf(gauge);
        play(gauge, 0u, 60u, seed + 1000u);
        std::memcpy(static_cast<void*>(&gauge), saved.data(), saved.size());
        play(gauge, 500u, 900u, seed);
        CHECK(bytesOf(gauge) == later);
        CHECK(gauge.tc() <= 5u && gauge.basics(false) <= 4u && gauge.basics(true) <= 3u);
    }
}

// What was measured: half widths, strengths and colours in every second frame.
void testRings() {
    using tox2::tcRings;
    const auto near = [](float a, float b) { return std::fabs(a - b) < 0.001f; };
    constexpr std::array<std::array<float, 4>, 8> kAllBack{{{44, 26, 0.33f, 155},
                                                            {38, 40, 0.67f, 155},
                                                            {33, 54, 1.0f, 155},
                                                            {31, 57, 0.83f, 171},
                                                            {30, 61, 0.67f, 188},
                                                            {29, 64, 0.5f, 205},
                                                            {27, 68, 0.33f, 221},
                                                            {26, 71, 0.16f, 238}}};
    constexpr std::array<float, 8> kBasicBack{44, 38, 33, 27, 22, 16, 11, 5};
    for (std::uint32_t i = 0; i < 8u; ++i) {
        const tox2::TcRings all = tcRings(Ring::AllBack, 2u * i + 2u), one = tcRings(Ring::BasicBack, 2u * i + 2u);
        CHECK(near(all.half[0], kAllBack[i][0]) && near(all.half[1], kAllBack[i][1]));
        CHECK(near(all.strength, kAllBack[i][2]) && near(all.colour[2] * 255.0f, kAllBack[i][3]));
        CHECK(near(one.half[0], kBasicBack[i]) && one.half[1] == 0.0f && near(one.strength, all.strength));
        CHECK(all.colour[0] == 0.0f && one.colour == all.colour);
    }
    for (std::uint32_t age = 3; age < 16u; age += 2u) {
        const tox2::TcRings now = tcRings(Ring::AllBack, age), last = tcRings(Ring::AllBack, age - 1u),
                            next = tcRings(Ring::AllBack, age + 1u);
        CHECK(near(now.half[1], (last.half[1] + next.half[1]) / 2.0f));
        CHECK(near(now.strength, (last.strength + next.strength) / 2.0f));
    }
    CHECK(near(tcRings(Ring::AllBack, 1u).strength, 0.165f) && near(tcRings(Ring::AllBack, 17u).strength, 0.08f));
    for (const Ring ring : {Ring::BasicBack, Ring::AllBack}) {
        for (const std::uint32_t age : {0u, 18u, 19u, 1000u}) CHECK(tcRings(ring, age).half[0] == 0.0f);
    }
    CHECK(tcRings(Ring::None, 6u).half == (std::array<float, 2>{}));
}

// How much of a piece of the sheet can be seen, from 0 to 1.
float seen(const tox2::RgbaImage& sheet, const tox2::TcPiece& piece) {
    const auto scale = static_cast<float>(sheet.width) / tox2::kTcSheetWidth;
    double sum = 0.0, points = 0.0;
    for (auto y = static_cast<std::uint32_t>(piece.y * scale); y < (piece.y + piece.height) * scale; ++y) {
        for (auto x = static_cast<std::uint32_t>(piece.x * scale); x < (piece.x + piece.width) * scale; ++x) {
            sum += sheet.pixels[(std::size_t{y} * sheet.width + x) * 4 + 3] / 255.0;
            points += 1.0;
        }
    }
    return static_cast<float>(sum / points);
}

void testSheet() {
    std::vector<tox2::TcPiece> pieces{tox2::kTcRing, tox2::kTcSwirl, tox2::kTcSign};
    for (std::uint32_t digit = 0; digit < 10u; ++digit) pieces.push_back(tox2::tcDigit(digit));
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        const tox2::TcPiece& a = pieces[i];
        CHECK(a.x >= 0.0f && a.y >= 0.0f && a.x + a.width <= tox2::kTcSheetWidth &&
              a.y + a.height <= tox2::kTcSheetHeight);
        for (std::size_t j = 0; j < i; ++j) {
            const tox2::TcPiece& b = pieces[j];
            CHECK(a.x >= b.x + b.width || b.x >= a.x + a.width || a.y >= b.y + b.height || b.y >= a.y + a.height);
        }
    }
    // The drawing in the program has something at every place, and nothing around the pieces.
    const std::optional<tox2::RgbaImage> own = tox2::readTcPictures("no such folder");
    CHECK(own.has_value());
    if (!own) return;
    CHECK(own->width == 384u && own->height == 1224u);
    for (const tox2::TcPiece& piece : pieces) CHECK(seen(*own, piece) > 0.05f && seen(*own, piece) < 0.95f);
    CHECK(seen(*own, {22.0f, 179.0f, 10.0f, 25.0f}) == 0.0f && seen(*own, {56.0f, 179.0f, 8.0f, 25.0f}) == 0.0f);
}

void testSheetOfAFolder() {
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "tox2_tc_counter_tests";
    std::filesystem::create_directories(folder);
    const auto with = [&folder](std::uint32_t width, std::uint32_t height) {
        std::string error;
        CHECK(tox2::writePngRgb(folder / tox2::kTcCounterPictures,
                                {width, height, std::vector<std::uint8_t>(std::size_t{width} * height * 3, 0x40)},
                                error));
        return tox2::readTcPictures(folder);
    };
    std::optional<tox2::RgbaImage> sheet = with(128, 408);
    CHECK(sheet && sheet->width == 128u && sheet->height == 408u && sheet->pixels[0] == 0x40);
    // One that does not have the shape, or is no picture, is not used.
    for (const auto& [width, height] : {std::pair{128u, 400u}, std::pair{100u, 204u}, std::pair{32u, 102u}}) {
        sheet = with(width, height);
        CHECK(sheet && sheet->width == 384u);
    }
    std::ofstream(folder / tox2::kTcCounterPictures, std::ios::binary) << "no picture";
    sheet = tox2::readTcPictures(folder);
    CHECK(sheet && sheet->width == 384u);
    std::filesystem::remove_all(folder);
}

// The corners of what drawTcCounter() draws, four for each piece.
std::vector<ImDrawVert> drawn(const TcShown& shown, ImVec2 middle, float across, bool mirrored,
                              const std::optional<tox2::TcPictures>& pictures) {
    ImGui::NewFrame();
    ImDrawList* const list = ImGui::GetBackgroundDrawList();
    const int before = list->VtxBuffer.Size;
    tox2::drawTcCounter(list, shown, middle, across, mirrored, pictures);
    std::vector<ImDrawVert> corners(list->VtxBuffer.begin() + before, list->VtxBuffer.end());
    ImGui::EndFrame();
    return corners;
}

void startImGui() {
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1920, 1080);
    io.DeltaTime = 1.0f / 60.0f;
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    io.Fonts->SetTexID(1);
}

void testDrawing() {
    const auto near = [](float a, float b) { return std::fabs(a - b) < 0.01f; };
    // The sheet is somewhere in a larger texture.
    const tox2::TcPictures pictures{.texture = 2, .from = {0.5f, 0.25f}, .to = {0.75f, 0.5f}};
    const auto u = [&](float x) { return 0.5f + 0.25f * x / tox2::kTcSheetWidth; };
    const auto v = [&](float y) { return 0.25f + 0.25f * y / tox2::kTcSheetHeight; };
    const ImVec2 middle(234, 226);
    constexpr float kAcross = 180.0f;  // 3 to a point
    for (const bool mirrored : {false, true}) {
        for (std::uint32_t tc = 0; tc <= 9u; ++tc) {
            const std::vector<ImDrawVert> corners = drawn({.tc = tc}, middle, kAcross, mirrored, pictures);
            CHECK(corners.size() == 8u);
            if (corners.size() != 8u) return;
            // The swirl fills the place of the gear and is turned for player 2.
            const tox2::TcPiece& swirl = tox2::kTcSwirl;
            CHECK(near(corners[0].pos.x, 144) && near(corners[2].pos.x, 324) && near(corners[0].pos.y, 169) &&
                  near(corners[2].pos.y, 283));
            CHECK(near(corners[mirrored ? 2 : 0].uv.x, u(swirl.x)) && near(corners[mirrored ? 0 : 2].uv.x, u(62.0f)));
            CHECK(near(corners[0].uv.y, v(swirl.y)) && near(corners[2].uv.y, v(swirl.y + swirl.height)));
            // The number lies towards the outer side of the screen and is never turned.
            const tox2::TcPiece digit = tox2::tcDigit(tc);
            const float x = mirrored ? 249.0f : 219.0f;
            CHECK(near(corners[4].pos.x, x - 30) && near(corners[6].pos.x, x + 30) && near(corners[4].pos.y, 190) &&
                  near(corners[6].pos.y, 262));
            CHECK(near(corners[4].uv.x, u(digit.x)) && near(corners[6].uv.x, u(digit.x + digit.width)) &&
                  near(corners[4].uv.y, v(digit.y)));
            CHECK(corners[0].col == IM_COL32_WHITE && corners[4].col == IM_COL32_WHITE);
        }
    }
    // The rings lie on top, from the same middle as the swirl.
    const std::vector<ImDrawVert> all =
            drawn({.tc = 5, .ring = Ring::AllBack, .ring_age = 6}, middle, kAcross, false, pictures);
    CHECK(all.size() == 16u);
    if (all.size() == 16u) {
        CHECK(near(all[8].pos.x, 234 - 99) && near(all[10].pos.y, 226 + 99) && near(all[12].pos.x, 234 - 162));
        CHECK(all[8].col == IM_COL32(0, 255, 155, 255) && near(all[8].uv.x, u(0)) && near(all[10].uv.y, v(64)));
    }
    CHECK(drawn({.tc = 3, .ring = Ring::BasicBack, .ring_age = 6}, middle, kAcross, false, pictures).size() == 12u);
    CHECK(drawn({.tc = 3, .ring = Ring::BasicBack, .ring_age = 0}, middle, kAcross, false, pictures).size() == 8u);
    // One digit only, and something to read without the pictures.
    const std::vector<ImDrawVert> many = drawn({.tc = 40}, middle, kAcross, false, pictures);
    CHECK(many.size() == 8u && near(many[4].uv.y, v(tox2::tcDigit(9).y)));
    const std::vector<ImDrawVert> plain =
            drawn({.tc = 5, .ring = Ring::AllBack, .ring_age = 6}, middle, kAcross, false, std::nullopt);
    CHECK(plain.size() > 100u);
    CHECK(std::ranges::all_of(plain, [](const ImDrawVert& corner) {
        return std::isfinite(corner.pos.x) && corner.pos.x > 0 && corner.pos.x < 480 && corner.pos.y < 480;
    }));
}

// What a function draws, triangle by triangle, and whether it comes out of the sheet or is a plain shape.
struct Triangle {
    std::array<ImDrawVert, 3> corners;
    bool of_sheet = false;
};
constexpr ImTextureID kSheetTexture = 2;
template <typename Draw>
std::vector<Triangle> triangles(const Draw& draw) {
    ImGui::NewFrame();
    ImDrawList* const list = ImGui::GetBackgroundDrawList();
    draw(list);
    std::vector<Triangle> result;
    for (const ImDrawCmd& command : list->CmdBuffer) {
        for (unsigned int i = command.IdxOffset; i + 2u < command.IdxOffset + command.ElemCount; i += 3u) {
            const auto corner = [&](unsigned int n) {
                return list->VtxBuffer[static_cast<int>(command.VtxOffset) + list->IdxBuffer[static_cast<int>(i + n)]];
            };
            result.push_back({{corner(0), corner(1), corner(2)}, command.GetTexID() == kSheetTexture});
        }
    }
    ImGui::EndFrame();
    return result;
}

float areaOf(const Triangle& triangle) {
    const auto& [a, b, c] = triangle.corners;
    return std::fabs((b.pos.x - a.pos.x) * (c.pos.y - a.pos.y) - (b.pos.y - a.pos.y) * (c.pos.x - a.pos.x)) * 0.5f;
}

void testSign() {
    const auto near = [](float a, float b) { return std::fabs(a - b) < 0.05f; };
    const tox2::TcPictures pictures{.texture = kSheetTexture, .from = {0.0f, 0.0f}, .to = {1.0f, 1.0f}};
    const ImVec2 middle(234, 226);
    constexpr float kAcross = 180.0f;  // 3 to a point: the sign is 72 wide
    const auto sign = [&](const tox2::ChaseSign& what, bool mirrored, float seconds) {
        std::array<std::vector<Triangle>, 2> parts;  // the lit ones and the dark ones
        for (const Triangle& triangle : triangles([&](ImDrawList* list) {
                 tox2::drawChaseSign(list, what, middle, kAcross, mirrored, pictures, seconds);
             })) {
            if (!triangle.of_sheet || areaOf(triangle) == 0.0f) continue;
            parts[triangle.corners[0].col == IM_COL32_WHITE ? 0 : 1].push_back(triangle);
            for (const ImDrawVert& corner : triangle.corners) {
                const float x = corner.uv.x * tox2::kTcSheetWidth, y = corner.uv.y * tox2::kTcSheetHeight;
                CHECK(x > 31.99f && x < 56.01f && y > 178.99f && y < 203.01f);
            }
        }
        return parts;
    };
    const auto area = [](const std::vector<Triangle>& part) {
        float sum = 0.0f;
        for (const Triangle& triangle : part) sum += areaOf(triangle);
        return sum;
    };
    for (const bool mirrored : {false, true}) {
        const float x = mirrored ? 234.0f - 123.0f : 234.0f + 123.0f;
        // Dark, and lit from the top on: a quarter of the wait is over, then half, then all but nothing.
        float last = -1.0f;
        for (const float waited : {0.0f, 0.1f, 0.25f, 0.4f, 0.5f, 0.75f, 0.99f}) {
            const auto [lit, dark] = sign({.ready = false, .waited = waited}, mirrored, 3.0f);
            CHECK(near(area(dark), 72.0f * 72.0f) && area(lit) > last);
            last = area(lit);
            if (waited == 0.25f || waited == 0.5f) CHECK(near(area(lit), 72.0f * 72.0f * waited));
            for (const Triangle& triangle : lit) {
                for (const ImDrawVert& corner : triangle.corners) {
                    // Clockwise for player 1, the other way round for player 2.
                    if (waited <= 0.5f) CHECK(mirrored ? corner.pos.x < x + 0.01f : corner.pos.x > x - 0.01f);
                    if (waited <= 0.25f) CHECK(corner.pos.y < 226.01f);
                }
            }
        }
        // It can come: lit all over and turning. The mark or the link is on: lit and still, whatever the wait says.
        const auto [ready, no_dark] = sign({}, mirrored, 0.0f);
        CHECK(near(area(ready), 72.0f * 72.0f) && no_dark.empty());
        float left = 1e6f, right = 0.0f;
        for (const Triangle& triangle : ready) {
            for (const ImDrawVert& corner : triangle.corners) {
                left = std::min(left, corner.pos.x);
                right = std::max(right, corner.pos.x);
            }
        }
        CHECK(near(left, x - 36.0f) && near(right, x + 36.0f));
        // Next to the number, not on it: that ends 9 points from the middle.
        CHECK(mirrored ? right < 234.0f - 27.0f : left > 234.0f + 27.0f);
        const auto first_corner = [&](const tox2::ChaseSign& what, float seconds) {
            return sign(what, mirrored, seconds)[0][0].corners[1].pos;
        };
        const ImVec2 start = first_corner({}, 0.0f), later = first_corner({}, 2.0f), round = first_corner({}, 9.0f);
        CHECK(!near(start.x, later.x) && near(start.x, round.x) && near(start.y, round.y));
        for (const tox2::ChaseSign& on : {tox2::ChaseSign{.mark = true}, tox2::ChaseSign{.link = true},
                                          tox2::ChaseSign{.ready = false, .waited = 0.3f, .mark = true}}) {
            const auto [lit, dark] = sign(on, mirrored, 2.0f);
            CHECK(near(area(lit), 72.0f * 72.0f) && dark.empty());
            CHECK(near(first_corner(on, 2.0f).x, start.x) && near(first_corner(on, 5.0f).y, start.y));
        }
        // Lines without the pictures.
        for (const float waited : {0.0f, 0.5f, 1.0f}) {
            const std::vector<Triangle> plain = triangles([&](ImDrawList* list) {
                tox2::drawChaseSign(list, {.ready = false, .waited = waited}, middle, kAcross, mirrored, {}, 0.0f);
            });
            CHECK(plain.size() > 40u);
            for (const Triangle& triangle : plain) {
                for (const ImDrawVert& corner : triangle.corners)
                    CHECK(std::fabs(corner.pos.x - x) < 40.0f && std::fabs(corner.pos.y - 226.0f) < 40.0f);
            }
        }
    }
}

// Paints the triangles over a picture as the GPU does it: linear sampling and normal opacity.
void paint(tox2::RgbImage& picture, const std::vector<Triangle>& what, const tox2::RgbaImage& sheet) {
    const auto sampled = [&sheet](float u, float v) {
        const float x = u * static_cast<float>(sheet.width) - 0.5f, y = v * static_cast<float>(sheet.height) - 0.5f;
        const float right = x - std::floor(x), down = y - std::floor(y);
        const auto texel = [&](int dx, int dy, std::size_t c) {
            const int tx = std::clamp(static_cast<int>(std::floor(x)) + dx, 0, static_cast<int>(sheet.width) - 1);
            const int ty = std::clamp(static_cast<int>(std::floor(y)) + dy, 0, static_cast<int>(sheet.height) - 1);
            return static_cast<float>(
                           sheet.pixels[(static_cast<std::size_t>(ty) * sheet.width + static_cast<std::size_t>(tx)) *
                                                4 +
                                        c]) /
                   255.0f;
        };
        std::array<float, 4> colour{};
        for (std::size_t c = 0; c < 4; ++c) {
            colour[c] = std::lerp(std::lerp(texel(0, 0, c), texel(1, 0, c), right),
                                  std::lerp(texel(0, 1, c), texel(1, 1, c), right), down);
        }
        return colour;
    };
    for (const Triangle& triangle : what) {
        const auto& corners = triangle.corners;
        const auto edge = [](const ImVec2& a, const ImVec2& b, float x, float y) {
            return (b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x);
        };
        const float area = edge(corners[0].pos, corners[1].pos, corners[2].pos.x, corners[2].pos.y);
        if (area == 0.0f) continue;
        const auto [left, right] = std::minmax({corners[0].pos.x, corners[1].pos.x, corners[2].pos.x});
        const auto [top, bottom] = std::minmax({corners[0].pos.y, corners[1].pos.y, corners[2].pos.y});
        for (int y = std::max(0, static_cast<int>(top));
             y < std::min(static_cast<int>(picture.height), static_cast<int>(bottom) + 1); ++y) {
            for (int x = std::max(0, static_cast<int>(left));
                 x < std::min(static_cast<int>(picture.width), static_cast<int>(right) + 1); ++x) {
                const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f;
                const std::array<float, 3> share{edge(corners[1].pos, corners[2].pos, px, py) / area,
                                                 edge(corners[2].pos, corners[0].pos, px, py) / area,
                                                 edge(corners[0].pos, corners[1].pos, px, py) / area};
                // A point on the edge that two triangles share belongs to one of them.
                if (share[0] < 0.0f || share[1] < 0.0f || share[2] <= 0.0f) continue;
                const auto mixed = [&](const auto& of) {
                    return share[0] * of(corners[0]) + share[1] * of(corners[1]) + share[2] * of(corners[2]);
                };
                std::array<float, 4> colour{1.0f, 1.0f, 1.0f, 1.0f};
                if (triangle.of_sheet) {
                    colour = sampled(mixed([](const ImDrawVert& corner) { return corner.uv.x; }),
                                     mixed([](const ImDrawVert& corner) { return corner.uv.y; }));
                }
                for (std::size_t c = 0; c < 4; ++c) {
                    colour[c] *= mixed([c](const ImDrawVert& corner) {
                        return static_cast<float>((corner.col >> (8u * c)) & 0xffu) / 255.0f;
                    });
                }
                for (std::size_t c = 0; c < 3; ++c) {
                    std::uint8_t& out =
                            picture.rgb[(static_cast<std::size_t>(y) * picture.width + static_cast<std::size_t>(x)) *
                                                3 +
                                        c];
                    out = static_cast<std::uint8_t>(std::lerp(static_cast<float>(out), colour[c] * 255.0f, colour[3]) +
                                                    0.5f);
                }
            }
        }
    }
}

int paintPicture(int count, char** arguments) {
    if (count != 13) {
        std::printf("--picture OUT.png BACKGROUND.png FOLDER TC RING AGE SIGN TC RING AGE SIGN\n");
        return 1;
    }
    tox2::RgbImage picture;
    std::string error;
    const std::optional<tox2::RgbaImage> sheet = tox2::readTcPictures(arguments[4]);
    if (!sheet || !tox2::readPngRgb(arguments[3], picture, error)) {
        std::printf("%s\n", error.c_str());
        return 1;
    }
    const float unit = static_cast<float>(picture.height) / 1080.0f;
    const tox2::TcPictures pictures{.texture = kSheetTexture, .from = {0, 0}, .to = {1, 1}};
    for (int player = 0; player < 2; ++player) {
        const auto number = [&](int i) {
            return static_cast<std::uint32_t>(std::strtoul(arguments[5 + player * 4 + i], nullptr, 10));
        };
        const ImVec2 middle(player == 0 ? 234.0f * unit : static_cast<float>(picture.width) - 234.0f * unit,
                            (226.0f - tox2::kTcUp) * unit);
        const float across = 188.0f * tox2::kTcSize * unit;
        const TcShown shown{.tc = number(0), .ring = static_cast<Ring>(number(1)), .ring_age = number(2)};
        const tox2::ChaseSign sign{.ready = number(3) > 100u,
                                   .waited = static_cast<float>(std::min(number(3), 100u)) / 100.0f,
                                   .mark = number(3) == 102u};
        paint(picture, triangles([&](ImDrawList* list) {
                  tox2::drawChaseSign(list, sign, middle, across, player == 1, pictures, 1.0f);
                  tox2::drawTcCounter(list, shown, middle, across, player == 1, pictures);
              }),
              *sheet);
    }
    if (tox2::writePngRgb(arguments[2], picture, error)) return 0;
    std::printf("%s\n", error.c_str());
    return 1;
}

}  // namespace

int main(int count, char** arguments) {
    startImGui();
    if (count > 1 && std::string_view(arguments[1]) == "--picture") return paintPicture(count, arguments);
    testCosts();
    testArtesTakeOneEach();
    testTcComeBackLikeAc();
    testTheClockWaits();
    testStepCancels();
    testWhatRestIs();
    testBasicAttacks();
    testSpentTcGiveABasicBack();
    testTheLongestString();
    testTheCountOfSpentTc();
    testStrongAttacksAndWarp();
    testEverythingBackAtOnce();
    testSavedAndPutBack();
    testRings();
    testSheet();
    testSheetOfAFolder();
    testDrawing();
    testSign();
    std::printf("tc counter tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed != 0 ? 1 : 0;
}
