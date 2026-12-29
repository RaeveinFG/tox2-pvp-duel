#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "core/chase_look.h"
#include "core/cut_in.h"
#include "core/game_faces.h"
#include "core/guest_fighter.h"
#include "core/online_fight.h"
#include "imgui.h"
#include "overlay/local_vs_model.h"
#include "overlay/overlay_model.h"

namespace tox2 {

// 0xRRGGBB, player 1 first.
inline constexpr std::array<int, 2> kPlayerColors = {0x37b6ff, 0xff5f9e};

// How good a line is for a fight: one to three bars and their colour (0xRRGGBB).
struct LineQuality {
    int bars = 0;
    int color = 0;
};
LineQuality lineQuality(float ping_ms);

// Draws the overlay's single "tox2" window with its four sections (stats, settings, capture, RSX
// unimplemented). Must be called between ImGui::NewFrame and ImGui::Render, on the thread that owns
// `state`. User actions go through the provider callbacks in `sources` (a missing provider disables the
// control) and `state.dump_requested`; the cached values in `state` are refreshed by OverlayState::refresh.
void drawOverlayWindow(OverlayState& state, const OverlaySources& sources);
// The PvP window (F2).
void drawPvpWindow();
// The Vanilla game's F2 window: All Items, All Gear and the party pickers.
void drawTrainerWindow();
// The PvP HUD (F5): FPS, the 1v1 state, both players' HP and the rules switched on, in a window that takes no input.
void drawPvpHud(const OverlayState& state);
// Local VS's in-battle display: the two players' life bars across the top, as a fighting game, with the rounds
// between them. Its match settings are not shown: they are chosen before the battle.
// declined: the players turned the rematch down; the bar says how to leave. players: their names in an online fight,
// player 1 first; empty ones are left out.
void drawVersusTopBar(bool declined, const std::array<std::string, 2>& players = {});
// How the connection of an online fight does, on a plate between the two players' ones at the bottom.
void drawConnectionPlate(const ConnectionView& connection);
// The characters' portraits as one texture laid out as core/game_faces.h's FaceAtlas, with the match HUD pieces
// below them when appendVersusHudArt added them; texture 0 until loaded. `height` is the texture's height.
void setVersusFaces(std::uint64_t texture, std::uint32_t present, std::uint32_t height);
// Adds the match HUD pieces (embedded PNGs) under the portraits in `atlas`, growing it. False when a piece could not
// be decoded; the HUD is then drawn without them. Runs on any thread, before setVersusFaces hands the texture over.
bool appendVersusHudArt(FaceAtlas& atlas);

// Raven's menu pieces (assets/versus-menu, SPEC-drop1/3).
enum class MenuPiece {
    CardNormal,
    CardSelected,
    CardReady,
    RowNormal,
    RowHighlight,
    BadgeReady,
    ArteRowNormal,
    ArteRowHighlight,
    TabNormal,
    TabActive,
    DirNeutral,
    DirUp,
    DirSide,
    DirDown,
    MenuPanel,
    MenuTitle,
    RoundRibbonSlot,  // drawn by the round banner code, not through drawMenuPiece
    TrainingWindow,
};
// Whether the menu pieces are loaded (with the HUD art).
bool menuArtLoaded();
// The font for the round ribbon text (Cinzel); null for the overlay's own.
void setVersusTitleFont(ImFont* font);
// The F2 window's background in Local VS and Training: the Training window frame (pvp::BackgroundHook).
bool drawDuelWindowFrame(ImDrawList* draw, ImVec2 min, ImVec2 max);
// Draws `piece` so its visible panel fills `min`..`max` (a glow margin baked into the piece is drawn outside), the
// edges kept at `scale` of their size (9-slice); fixed-size pieces are stretched whole. False when not loaded.
bool drawMenuPiece(ImDrawList* draw, MenuPiece piece, ImVec2 min, ImVec2 max, float scale);
// Whether character `character`'s (1 Jude .. 9 Ludger) portrait is loaded.
// kYuriFace is Yuri's, once his picture is in the atlas, or another guest's: guestFace() counts on for loadedGuests().
inline constexpr std::uint32_t kYuriFace = 10;
constexpr std::uint32_t guestFace(std::size_t guest) { return kYuriFace + static_cast<std::uint32_t>(guest); }
static_assert(kYuriFace == kFaceCount && kFaceCount + static_cast<int>(kMostGuests) - 1 == kFacePlaces);
bool versusFaceLoaded(std::uint32_t character);
// Draws that portrait clipped to a circle, mirrored left to right when asked. False when it is not loaded.
bool drawFaceDisc(ImDrawList* draw, ImVec2 centre, float radius, std::uint32_t character, bool mirrored);
// Adds the pictures of the mark of a chase (kChaseMarkPictures) to `atlas`. False when they are no square.
bool appendChaseMark(FaceAtlas& atlas, const RgbaImage& pictures);
// Adds the picture of a guest's cut-in (kCutInPicture) to `atlas`; `list` says how it moves (kCutInList).
void appendCutIn(FaceAtlas& atlas, const RgbaImage& picture, CutIn list, std::size_t guest);
// Draws `scene` of it over the game's picture, so many frames after it has begun.
void drawCutIn(std::size_t guest, float frame, std::uint32_t scene = 0);
// Adds the sheet of the TC counter (readTcPictures() in overlay/tc_counter.h) to `atlas`.
void appendTcCounter(FaceAtlas& atlas, const RgbaImage& sheet);
// Draws the marks and hoops of the chases in `view` and the glyphs of the bursts over the game's picture.
void drawChaseLinksOver(const ChaseView& view);
// Adds the pictures of a guest's swords (kYuriSwordPictures) as a column on the right of `atlas`. False when they do
// not have the size they should. Runs like appendVersusHudArt, after it.
bool appendYuriSwords(FaceAtlas& atlas, const RgbaImage& pictures, std::size_t guest = 0);
// Whether there is a picture of that sword.
bool yuriSwordLoaded(const YuriSwordPicture& sword);
// Draws it as large as it fits into the middle of `min`..`max`. False when there is none.
bool drawYuriSword(ImDrawList* draw, ImVec2 min, ImVec2 max, const YuriSwordPicture& sword);
// The same with the sword turned to point up and right, as the game's own pictures of long weapons do, in a square
// `side` wide.
bool drawYuriSwordDiagonal(ImDrawList* draw, ImVec2 min, float side, const YuriSwordPicture& sword);
// The rematch / reset prompt: each player's Yes/No choice (0 Yes, 1 No) and whether they confirmed it.
// A big centred announcement over the arena ("K.O.", "ROUND 2", "FIGHT!").
void drawRoundBanner(const char* text);
// Something a fighter says: a strip near the bottom of the screen with their portrait, name and words.
void drawSpeechLine(std::uint32_t face, const char* name, const char* text);
// What `player`'s fighter says when they are knocked out, as such a line. Nothing for Yuri, who speaks it.
void drawKnockOutLine(int player);
// A line in the middle of the screen, for what the players have to know during a fight.
void drawNotice(const char* text);
struct LocalVsFonts;
void drawRematchPrompt(const std::array<int, 2>& choice, const std::array<bool, 2>& locked, const LocalVsFonts& fonts);
// Forgets the full HP drawn for each player, at the start of a new Local VS battle.
void resetVersusTopBar();
// F3: starts the 1v1 match as the PvP window's button does (in battle only), or ends a running one.
void togglePvpMatch();
// Whether a battle is running.
bool pvpInBattle();
// Local VS: starts the 1v1 match the way F3 does. The match flow (core/match_rounds.h) calls it from the fight's thread
// once both fighters are there.
void startPvpMatch();
// Local VS: ends the 1v1 match when its battle is over, so the next duel starts its own.
void endPvpMatch();
// Local VS: empties party positions 3 and 4 for the coming battle, so only the two players fight, keeping the list
// as it was; restoreLocalVsParty puts it back after the battle. False when the list could not be read or written.
bool trimLocalVsParty();
void restoreLocalVsParty();
// Local VS: puts P1's character in party position 1 and P2's in position 2 (trading places with whoever held
// them), raises both to the picked level and gives All Gear. Returns the reason when it could not, or nothing.
// Keeps the Local VS rules in force after the pick: empties L1 artes added to Balanced Ludger. Cheap when no
// rule is on; call it regularly (the overlay does every few frames).
void enforceLocalVsLocks();
// The weapons for the Local VS skin row and the costumes for its costume row, those of the installed DLC packs too,
// from the player's own game files. Empty (no row) when these cannot be read. The first call reads the files, which
// takes a tenth of a second or so; any thread.
WeaponCatalog loadLocalVsWeapons();
CostumeCatalog loadLocalVsCostumes();
// `build` is the Versus build to start from, the bytes of its file; empty for this PC's own.
std::optional<std::string> applyLocalVsPicks(const LocalVsModel& model, std::span<const std::uint8_t> build = {});
// This PC's Versus build, made from the loaded save when there is none yet; nothing when that does not work either.
std::optional<std::vector<std::uint8_t>> ownVersusBuild();
// True once after a 1v1 started, so the overlay can open the HUD with it.
bool takePvpHudWanted();

}  // namespace tox2
