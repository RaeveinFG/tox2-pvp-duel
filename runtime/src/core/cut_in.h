#pragma once

// How the picture of a cut-in moves over the screen, and that of the glyph on the opponent that stands for a burst
// (BurstSign in core/burst_arte.h), without any access to the game, so the unit tests can run it. The list is
// "cut-in.txt" in the guest's folder, next to the picture; the numbers in it are those of their own game.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <istream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace tox2 {

// Places in the list are on a screen of this size; those of a glyph are units of the fight, from its middle.
inline constexpr float kCutInScreenWidth = 1280.0f;
inline constexpr float kCutInScreenHeight = 720.0f;

struct CutInCorner {
    float x = 0, y = 0;
    float spread_x = 0, spread_y = 0;  // added to the place, turned and as often as CutInKey says
    float u = 0, v = 0;                // in pixels of the picture
    std::uint32_t colour = 0;          // RRGGBBAA, which the picture is multiplied with
};
// What all triangles of a track have at `frame`; between two keys it changes evenly.
struct CutInKey {
    float frame = 0;
    float alpha = 0;
    float slide_u = 0, slide_v = 0;  // in pixels of the picture
    float spread = 1;
    float turn = 0;  // of the spread, in degrees, clockwise on the screen
};
struct CutInPiece {
    std::uint32_t scene = 0;
    std::uint32_t track = 0;
    float from = 0, until = 0;  // in frames; no longer there in the last one
    bool light = false;         // in their own game it is added to what is behind it
    std::array<CutInCorner, 3> corners{};
};
// How the glyph of a burst looks: the colour of the ring (above 1 it is brighter than its picture), and the scene with
// its arrow, which begins again after `loop` frames. 0: none.
struct GlyphLook {
    std::array<float, 3> tint{};
    std::uint32_t arrow = 0;
    float loop = 1;
};
inline constexpr std::uint32_t kGlyphRing = 2;  // its scene in the list
struct CutIn {
    static constexpr std::size_t kTracks = 64;
    static constexpr std::size_t kGlyphs = 6;  // by the number of the burst's element, from 1 on
    std::array<std::vector<CutInKey>, kTracks> tracks;
    std::vector<CutInPiece> pieces;  // in the order in which they lie over each other
    std::array<std::optional<GlyphLook>, kGlyphs> glyphs;

    CutInKey at(std::uint32_t track, float frame) const {
        const std::vector<CutInKey>& keys = tracks[track];
        if (keys.empty()) return {.frame = frame};
        const auto next = std::ranges::find_if(keys, [&](const CutInKey& key) { return key.frame > frame; });
        if (next == keys.begin()) return keys.front();
        if (next == keys.end()) return keys.back();
        const CutInKey& last = *(next - 1);
        const float part = (frame - last.frame) / (next->frame - last.frame);
        return {.frame = frame,
                .alpha = std::lerp(last.alpha, next->alpha, part),
                .slide_u = std::lerp(last.slide_u, next->slide_u, part),
                .slide_v = std::lerp(last.slide_v, next->slide_v, part),
                .spread = std::lerp(last.spread, next->spread, part),
                .turn = std::lerp(last.turn, next->turn, part)};
    }
};

// "scene NUMBER" for the lines after it, "key TRACK FRAME ALPHA SLIDE_U SLIDE_V SPREAD TURN", in the order of the
// frames, "tint ELEMENT RED GREEN BLUE ARROW LOOP" for a glyph, and "piece TRACK FROM UNTIL", or "light" for one that
// is added, with X, Y, SPREAD_X, SPREAD_Y, U, V and RRGGBBAA of each corner. Everything else is left out.
inline CutIn readCutIn(std::istream& file) {
    CutIn list;
    std::uint32_t scene = 0;
    for (std::string text; std::getline(file, text);) {
        std::istringstream words(text);
        std::string kind;
        std::uint32_t track = 0;
        if (!(words >> kind >> track) || track >= CutIn::kTracks) continue;
        if (kind == "scene") {
            scene = track;
        } else if (kind == "key") {
            CutInKey key;
            if (!(words >> key.frame >> key.alpha >> key.slide_u >> key.slide_v >> key.spread)) continue;
            if (!(words >> key.turn)) key.turn = 0.0f;
            std::vector<CutInKey>& keys = list.tracks[track];
            if (keys.empty() || keys.back().frame < key.frame) keys.push_back(key);
        } else if (kind == "tint") {
            GlyphLook look;
            for (float& part : look.tint) words >> part;
            if (words >> look.arrow >> look.loop && track < list.glyphs.size() && look.loop > 0.0f)
                list.glyphs[track] = look;
        } else if (kind == "piece" || kind == "light") {
            CutInPiece piece{.scene = scene, .track = track, .light = kind == "light"};
            words >> piece.from >> piece.until;
            for (CutInCorner& c : piece.corners)
                words >> c.x >> c.y >> c.spread_x >> c.spread_y >> c.u >> c.v >> std::hex >> c.colour >> std::dec;
            if (words) list.pieces.push_back(piece);
        }
    }
    return list;
}

}  // namespace tox2
