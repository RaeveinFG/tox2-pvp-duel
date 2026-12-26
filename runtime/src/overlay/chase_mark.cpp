#include "overlay/chase_mark.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace tox2 {

namespace {

// The game's picture on the screen.
struct Screen {
    ImDrawList* draw;
    ImVec2 middle;
    float height;

    [[nodiscard]] ImVec2 at(const PicturePoint& point) const {
        return {middle.x + point.x * height, middle.y + point.y * height};
    }
};

ImU32 colour(const std::array<float, 3>& rgb, float alpha) {
    return ImGui::ColorConvertFloat4ToU32(ImVec4(rgb[0], rgb[1], rgb[2], std::clamp(alpha, 0.0f, 1.0f)));
}

// A piece of one of the pictures, given in parts of that picture, around the middle of the mark. `width` is the whole
// picture's on the screen, `shift` moves the piece.
void drawPiece(const Screen& screen, const MarkPictures& pictures, int picture, ImVec2 middle, float width, float turn,
               float strength, ImVec2 piece_from = {0.0f, 0.0f}, ImVec2 piece_to = {1.0f, 1.0f}, ImVec2 shift = {}) {
    if (strength <= 0.0f || width <= 0.0f) return;
    const float sine = std::sin(turn), cosine = std::cos(turn);
    const auto corner = [&](float u, float v) {
        const float x = (u - 0.5f) * width, y = (v - 0.5f) * width;
        return ImVec2(middle.x + shift.x + x * cosine - y * sine, middle.y + shift.y + x * sine + y * cosine);
    };
    const ImVec2 half((pictures.to.x - pictures.from.x) * 0.5f, (pictures.to.y - pictures.from.y) * 0.5f);
    const ImVec2 start(pictures.from.x + static_cast<float>(picture % 2) * half.x,
                       pictures.from.y + static_cast<float>(picture / 2) * half.y);
    const auto texture = [&](float u, float v) { return ImVec2(start.x + u * half.x, start.y + v * half.y); };
    const ImVec2 a = piece_from, b = piece_to;
    screen.draw->AddImageQuad(pictures.texture, corner(a.x, a.y), corner(b.x, a.y), corner(b.x, b.y), corner(a.x, b.y),
                              texture(a.x, a.y), texture(b.x, a.y), texture(b.x, b.y), texture(a.x, b.y),
                              colour({1.0f, 1.0f, 1.0f}, strength));
}

void drawMark(const Screen& screen, const ChaseLink::Mark& mark, const PicturePoint& place,
              const std::optional<MarkPictures>& pictures) {
    const MarkLook look = markLook(mark);
    const ImVec2 middle = screen.at(place);
    const float unit = place.unit * screen.height;
    // From the middle to where the three points go when they fly apart: up, and down to both sides.
    constexpr float kSide = 0.8660254f;
    constexpr std::array<ImVec2, 3> kWays{ImVec2(0.0f, -1.0f), ImVec2(-kSide, 0.5f), ImVec2(kSide, 0.5f)};
    if (!pictures) {
        constexpr std::array<float, 3> kBlue{0.35f, 0.75f, 1.0f};
        const float thick = std::max(1.5f * unit, 1.0f);
        screen.draw->AddCircle(middle, 32.0f * unit * look.ring_a.size, colour(kBlue, look.ring_a.strength), 48, thick);
        screen.draw->AddCircle(middle, 21.0f * unit * look.ring_b.size, colour(kBlue, look.ring_b.strength), 40, thick);
        for (const ImVec2& way : kWays) {
            const float inner = (18.0f + look.points.out) * unit, outer = (45.0f + look.points.out) * unit;
            screen.draw->AddLine(ImVec2(middle.x + way.x * inner, middle.y + way.y * inner),
                                 ImVec2(middle.x + way.x * outer, middle.y + way.y * outer),
                                 colour(kBlue, look.points.strength), thick * 2.0f);
        }
        return;
    }
    enum { kRingA, kRingB, kPoints, kBubble };
    const float width = kMarkWidth * unit;
    // The rim of the bubble almost touches the edge of its picture.
    drawPiece(screen, *pictures, kBubble, middle, look.bubble_across * unit, 0.0f, look.bubble_strength);
    drawPiece(screen, *pictures, kRingB, middle, width * look.ring_b.size, look.ring_b.turn, look.ring_b.strength);
    drawPiece(screen, *pictures, kRingA, middle, width * look.ring_a.size, look.ring_a.turn, look.ring_a.strength);
    constexpr std::array<std::array<ImVec2, 2>, 3> kPieces{{{ImVec2(0.25f, 0.0f), ImVec2(0.75f, 0.5f)},
                                                            {ImVec2(0.0f, 0.5f), ImVec2(0.5f, 1.0f)},
                                                            {ImVec2(0.5f, 0.5f), ImVec2(1.0f, 1.0f)}}};
    for (std::size_t i = 0; i < kWays.size(); ++i) {
        const ImVec2 shift(kWays[i].x * look.points.out * unit, kWays[i].y * look.points.out * unit);
        drawPiece(screen, *pictures, kPoints, middle, width, 0.0f, look.points.strength, kPieces[i][0], kPieces[i][1],
                  shift);
    }
}

// Two circles of light around the opponent, each drawn by a ball that runs round it.
void drawHoops(const Screen& screen, const ChaseView& view, const std::array<float, 3>& middle, std::uint32_t age,
               float spent) {
    constexpr int kPieces = 72;
    constexpr float kCore = 3.0f, kGlow = 9.0f, kBall = 5.0f;  // thickness and radius in the game's units
    constexpr float kBehind = 0.45f;                           // of the part that is behind the opponent
    const std::array<float, 3> glow = hoopColour(spent);
    // The core is almost white, as light is.
    const std::array<float, 3> core{std::lerp(glow[0], 1.0f, 0.6f), std::lerp(glow[1], 1.0f, 0.6f),
                                    std::lerp(glow[2], 1.0f, 0.6f)};
    const float strength = hoopStrength(age);
    const std::optional<PicturePoint> centre = inPicture(view, middle);
    if (!centre) return;
    for (int hoop = 0; hoop < 2; ++hoop) {
        const auto place = [&](int piece) {
            const std::array<float, 3> spot =
                    hoopSpot(hoop, age, static_cast<float>(piece) / static_cast<float>(kPieces));
            return inPicture(view, {middle[0] + spot[0], middle[1] + spot[1], middle[2] + spot[2]});
        };
        std::optional<PicturePoint> last = place(0);
        const std::optional<PicturePoint> ball = last;
        for (int piece = 1; piece <= kPieces; ++piece) {
            const std::optional<PicturePoint> next = place(piece);
            if (last && next) {
                const float left = 1.0f - static_cast<float>(piece) / static_cast<float>(kPieces);
                const float shown = strength * left * (next->depth > centre->depth ? kBehind : 1.0f);
                const float unit = next->unit * screen.height;
                const ImVec2 a = screen.at(*last), b = screen.at(*next);
                screen.draw->AddLine(a, b, colour(glow, shown * 0.35f), kGlow * unit);
                screen.draw->AddLine(a, b, colour(core, shown), std::max(kCore * unit, 1.0f));
            }
            last = next;
        }
        if (ball) {
            const float unit = ball->unit * screen.height;
            screen.draw->AddCircleFilled(screen.at(*ball), kBall * 2.4f * unit, colour(glow, strength * 0.35f));
            screen.draw->AddCircleFilled(screen.at(*ball), kBall * unit, colour(core, strength));
        }
    }
}

// The outline of a spike, one half of it: so far from its middle line, and along it from where the three cross, towards
// the ornate lower end. In the game's units.
constexpr std::array<ImVec2, 9> kSpikeOutline{ImVec2(0.0f, -77.0f), ImVec2(3.4f, -50.0f), ImVec2(1.4f, -10.0f),
                                              ImVec2(2.2f, 10.0f),  ImVec2(6.0f, 62.0f),  ImVec2(12.5f, 64.0f),
                                              ImVec2(14.5f, 71.0f), ImVec2(8.5f, 75.0f),  ImVec2(0.0f, 112.0f)};
constexpr std::array<ImVec2, 4> kSpikeInside{ImVec2(0.8f, 6.0f), ImVec2(2.8f, 64.0f), ImVec2(5.0f, 76.0f),
                                             ImVec2(0.0f, 102.0f)};

// Three crossed spikes of blue light through the opponent.
void drawSpikes(const Screen& screen, const ChaseLink::Spikes& spikes, const PicturePoint& place) {
    constexpr std::array<float, 3> kGlow{0.28f, 0.42f, 1.0f}, kCore{0.74f, 0.88f, 1.0f}, kBlade{0.45f, 0.85f, 1.0f};
    constexpr float kSide = 0.873f;    // 50 degrees
    constexpr float kUpright = 0.88f;  // the upright one is shorter
    constexpr float kThick = 1.3f, kWide = 5.0f;
    const SpikesLook look = spikesLook(spikes);
    if (look.strength <= 0.0f) return;
    const ImVec2 middle = screen.at(place);
    const float unit = place.unit * screen.height;
    for (const float angle : {0.0f, -kSide, kSide}) {
        const float length = angle == 0.0f ? kUpright : 1.0f;
        const float sine = std::sin(angle), cosine = std::cos(angle);
        const auto at = [&](ImVec2 point, float half) {
            const float across = point.x * half * unit, along = (point.y * length + look.out) * unit;
            return ImVec2(middle.x + across * cosine + along * sine, middle.y - across * sine + along * cosine);
        };
        const std::array<ImVec2, 4> blade{at({0.0f, 68.0f}, 1.0f), at({5.0f, 76.0f}, 1.0f), at({0.0f, 104.0f}, 1.0f),
                                          at({5.0f, 76.0f}, -1.0f)};
        screen.draw->AddQuadFilled(blade[0], blade[1], blade[2], blade[3], colour(kBlade, look.strength * 0.55f));
        const auto line = [&](const ImVec2& a, const ImVec2& b) {
            for (const float half : {1.0f, -1.0f}) {
                screen.draw->AddLine(at(a, half), at(b, half), colour(kGlow, look.strength * 0.4f), kWide * unit);
                screen.draw->AddLine(at(a, half), at(b, half), colour(kCore, look.strength),
                                     std::max(kThick * unit, 1.0f));
            }
        };
        for (std::size_t i = 1; i < kSpikeOutline.size(); ++i) line(kSpikeOutline[i - 1u], kSpikeOutline[i]);
        for (std::size_t i = 1; i < kSpikeInside.size(); ++i) line(kSpikeInside[i - 1u], kSpikeInside[i]);
    }
}

}  // namespace

void drawChaseLinks(ImDrawList* draw, const ChaseView& view, ImVec2 from, ImVec2 to,
                    const std::optional<MarkPictures>& pictures) {
    const Screen screen{
            .draw = draw, .middle = ImVec2((from.x + to.x) * 0.5f, (from.y + to.y) * 0.5f), .height = to.y - from.y};
    draw->PushClipRect(from, to, true);
    for (std::size_t player = 0; player < view.links.size(); ++player) {
        const ChaseLink& chase = view.links[player];
        std::array<float, 3> middle = view.opponents[player];
        middle[1] += kMarkUp;
        if (const std::optional<float> spent = chase.spent()) drawHoops(screen, view, middle, chase.linkAge(), *spent);
        const std::optional<ChaseLink::Mark> mark = chase.mark();
        const std::optional<ChaseLink::Spikes> spikes = chase.spikes();
        const std::optional<PicturePoint> place = mark || spikes ? inPicture(view, middle) : std::nullopt;
        if (!place) continue;
        if (spikes) drawSpikes(screen, *spikes, *place);
        if (mark) drawMark(screen, *mark, *place, pictures);
    }
    draw->PopClipRect();
}

}  // namespace tox2
