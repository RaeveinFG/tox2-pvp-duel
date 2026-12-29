#pragma once

// Yuri as a pick of his own on the Versus character select. For the game he is a second Ludger with an outfit, artes
// and motions of his own. While he is picked, the archive index entries of the outfit he takes over point at
// replacement files; no other fighter is offered that outfit.
//
// The replacement files come from the player's own games and are never shipped: without the folder kYuriFolder next to
// the program there is no such pick. Each file in it is named like the archive file it stands in for, or by the
// archive's hash of that name where the name is not known ("$018E21F4.BTLDB").
//
// The tables the game reads only once, at its start (hits, effects, texts, battle sounds), are the exception: they
// stand in for the game's own all the time. Such a file must hold everything the game's own holds, unchanged, and may
// only add to it.
//
// His swords, motions, sword trails and scripts stand in for nothing, so that he and Ludger can be in one fight. They
// have names the archive does not use, get entries of their own and are there whoever is picked. The swords have such
// names in the folder already. The others are there under Ludger's names (MTN_CHR_RUT_..., BTL_MA_PC_RUT_...) and go by
// _YUR_ in the archive (see GuestFighter::tag); his rows in the game's tables ask for those (setYuriTables()).
//
// How: the game keeps the archive index (FILEHEADER.TOFHDB) in memory and looks each file up there when it loads it.
// The replacement entries point past the end of TLFILE.TLDAT, and reads there are answered from memory (the same way
// as core/versus_labels.h).

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/arte_commands.h"
#include "core/burst_arte.h"
#include "core/guest_scene.h"
#include "core/guest_voice.h"
#include "core/region.h"
#include "core/scene_look.h"

namespace tox2 {

inline constexpr const char* kYuriFolder = "localvs-yuri";

// Yuri is not the only guest there can be: any folder kGuestFolders + id with a kGuestAbout in it is one, made the same
// way. Such a folder can also come in one file, mods/ID.fighter (core/fighter_packages.h), which goes first when both
// are there. The program holds the files of one of them, chosen at its start, or of two that were made to go together
// (see GuestFighter::with): their hits, texts and sounds are in tables the game reads only once. The names below say
// Yuri, who was the first one, for whichever guest that is; what belongs to him alone asks for GuestFighter::isYuri().
inline constexpr std::string_view kGuestFolders = "localvs-";
inline constexpr std::string_view kYuriId = "yuri";
// About a guest other than Yuri, one "key=value" a line: name, note (up to two lines for the character select) and run,
// the running speed in the game's units (Ludger's when it is left out).
inline constexpr const char* kGuestAbout = "guest.txt";
// The id of the guest to start with, next to the program. The environment variable kGuestVariable goes first.
inline constexpr const char* kGuestChoice = "guest-fighter.txt";
inline constexpr const char* kGuestVariable = "TOX2_GUEST";

// Ludger's own attacks, by their numbers in the game's tables. A guest has the same ones under other numbers.
inline constexpr std::array<std::uint16_t, 112> kLudgerNumbers{
        0x4d0, 0x4d1, 0x4d2, 0x4d3, 0x4d5, 0x4d6, 0x4d7, 0x4d8, 0x4d9, 0x4da, 0x4db, 0x4dc, 0x4dd, 0x4de, 0x4df, 0x4e0,
        0x4e1, 0x4e2, 0x4e3, 0x4e4, 0x4e5, 0x4e6, 0x4e7, 0x4e9, 0x4ea, 0x4eb, 0x4ec, 0x4ee, 0x4f0, 0x4f1, 0x4f8, 0x4f9,
        0x4fa, 0x4fb, 0x4fc, 0x4fd, 0x4fe, 0x4ff, 0x502, 0x503, 0x504, 0x505, 0x506, 0x507, 0x508, 0x509, 0x50a, 0x50b,
        0x50c, 0x56b, 0x56c, 0x56d, 0x56e, 0x583, 0x584, 0x585, 0x586, 0x587, 0x588, 0x589, 0x58a, 0x5c6, 0x5c7, 0x5c8,
        0x5c9, 0x5ca, 0x5cb, 0x5cc, 0x5cd, 0x5e6, 0x5e7, 0x5e8, 0x5e9, 0x5ea, 0x5eb, 0x5ec, 0x5ed, 0x5ee, 0x5ef, 0x5f0,
        0x66a, 0x66b, 0x67c, 0x67d, 0x67e, 0x67f, 0x680, 0x681, 0x688, 0x689, 0x68a, 0x68b, 0x68c, 0x68d, 0x68e, 0x68f,
        0x690, 0x691, 0x692, 0x693, 0x6d6, 0x6f8, 0x6f9, 0x700, 0x71d, 0x71e, 0x71f, 0x720, 0x721, 0x722, 0x723, 0x8c9};
static_assert(std::ranges::is_sorted(kLudgerNumbers));
constexpr bool isLudgerNumber(std::uint32_t attack) {
    return attack <= 0xffffu && std::ranges::binary_search(kLudgerNumbers, static_cast<std::uint16_t>(attack));
}

// Yuri's artes have numbers of their own in the game's tables, so that he and Ludger can meet: Ludger's number with
// kYuriNumbers added, where the game has none. Everything outside the running fight (kYuriArtes, the loadouts, the
// online messages) goes by Ludger's numbers.
inline constexpr std::uint32_t kYuriNumbers = 0x500;
// The number for one of Ludger's; any other number, 0 among them, stays. `numbers` is GuestFighter::numbers.
constexpr std::uint32_t yuriNumber(std::uint32_t attack, std::uint32_t numbers = kYuriNumbers) {
    return isLudgerNumber(attack) ? attack + numbers : attack;
}

// The size of one picture in kYuriSwordPictures, unless the fighter says another height.
inline constexpr std::uint32_t kYuriSwordWidth = 640;
inline constexpr std::uint32_t kYuriSwordHeight = 88;

struct GuestFighter {
    std::string id{kYuriId};
    std::string name = "Yuri";
    std::array<std::string, 2> note{"Versus rules. His own Vesperia artes,", "8 plain and 8 with L1."};
    // Yuri runs as fast as Jude, not as fast as Ludger (Raven and RaeveinFG, 2026-12-24). Both have Dash; with the
    // Agility each of them has, 613 comes to what Jude's 600 does.
    std::optional<float> run = 613.0f;
    // The D-pad controls: the D-pad moves, the left stick runs, and each arte has its motion (see
    // core/arte_commands.h). "controls=dpad" in kGuestAbout.
    bool dpad_controls = false;
    // The motions of their own for coming down from a step and from a backstep, "landings=141,142". Ludger has one for
    // every landing, which is made for a jump. 0: that one.
    std::array<std::uint32_t, 2> step_landings{};
    // Strings of normals of their own, "normals=own": see OwnNormal in core/versus_rules.h. The scripts of the folder
    // then hold one attack each.
    bool own_normals = false;
    // "counter=tc": a gauge in the place of AC, core/tc_counter.h.
    bool tc_gauge = false;
    // How near they run to the opponent for one of those on the ground, "normals_range=30", in the unit of the arte
    // table. Ludger's normals start from further away, because he slides on while they begin (see standsForAttack()).
    std::optional<float> normals_range;
    // The height of one picture in kYuriSwordPictures, "picture=204": a wide weapon needs more than a sword.
    std::uint32_t sword_picture_height = kYuriSwordHeight;

    // What tells two guests apart who are in the program together. The folder has the names and numbers of Ludger's
    // files and attacks, and the program gives the guest their own.
    //
    // The letters in the names of files and texts where Ludger's have RUT, "tag=ABC".
    std::string tag = "YUR";
    // Added to Ludger's attack numbers, "numbers=550" (hex). With 0x550 they meet neither the game's own nor Yuri's.
    std::uint32_t numbers = kYuriNumbers;
    // How the labels of their battle sounds start, "sounds=SEL_AB_BTL_". No longer than Yuri's.
    std::string sounds = "SEL_YU_BTL_";
    // The costume with their model, "outfit=4000399" (hex), from a costume pack. 0: the model is in the folder and
    // stands in for Ludger's Gambler Outfit.
    std::uint32_t outfit = 0;
    // The id of a guest whose hits, texts and sounds the tables of this folder have as well, "with=yuri", and the
    // number of that guest's tables they were made from (startTablesNumber()), "with_tables=1a2b3c4d".
    std::string with;
    std::uint32_t with_tables = 0;

    // Where their files are when they come in a fighter file, the "folder" in it.
    std::filesystem::path packaged;

    bool isYuri() const { return id == kYuriId; }
    std::filesystem::path folder() const {
        return packaged.empty() ? std::filesystem::path(std::string(kGuestFolders) + id) : packaged;
    }
};
// A file of theirs, empty when there is none. Everything that reads one goes through here, because a folder inside a
// fighter file is not one for the C++ library.
std::vector<std::uint8_t> readGuestFile(const GuestFighter& guest, std::string_view name);
// The same for a list, to be read line by line. It tests as false when there is none.
std::istringstream openGuestText(const GuestFighter& guest, std::string_view name);
// Every guest whose folder or fighter file is there, Yuri first.
std::vector<GuestFighter> guestFighters();
// The one with that id, else the first; nothing when there is none.
std::optional<GuestFighter> chooseGuest(std::span<const GuestFighter> guests, std::string_view id);
// Whether the folder has a hair model. It stands in for the hair of the Gambler Outfit, and all outfits of that guest
// need it on top. The outfits of another guest have their hair already.
bool hasHairModel(const GuestFighter& guest);
// The number of the tables in a guest's folder that the game reads once, at its start. Another table, another number.
std::uint32_t startTablesNumber(const GuestFighter& guest);
// So many files the guests of a run can add to the game's list of its files. They take the places of the texts in four
// languages that this release never reads.
inline constexpr std::size_t kGuestFilePlaces = [] {
    std::size_t places = 0;
    for (const Region::UnreadTexts& texts : kRegion.unread_texts) places += texts.files;
    return places;
}();
// Who is in the program when it starts with `chosen`: that guest alone, or two who go together, the one that the
// other's tables are made from first. Two whose files do not all find one of the `places` do not go together.
std::vector<GuestFighter> guestsOfRun(std::span<const GuestFighter> guests, const GuestFighter& chosen,
                                      std::size_t places = kGuestFilePlaces);
inline constexpr std::size_t kMostGuests = 2;
// The guests of this run of the program, at least one: Yuri when no folder is there. yuriAvailable() says whether they
// can be picked. Below, `guest` is a place in this list.
std::span<const GuestFighter> loadedGuests();
const GuestFighter& guestFighter(std::size_t guest = 0);
// For tests: others than the start chose. The files stay, until forgetGuestFiles() has the folders read again.
void setGuestFighters(std::vector<GuestFighter> guests);
void forgetGuestFiles();
// Makes `id` the guest of the next start. False when that could not be written down.
bool chooseGuestForNextStart(std::string_view id);
// His portrait in that folder, framed like the game's own (152x104, see core/game_faces.h). Optional.
inline constexpr const char* kYuriPortrait = "portrait.png";
// His artes in that folder, one per line: Ludger's attack number (hex) whose script and motion his files replace, the
// arte slot it starts on (0 neutral, 1 up, 2 side, 3 down, 4..7 right stick up, left, right, down, 8..15 the same with
// L1 held, 16 on no button), what differs from Ludger's arte as "tp=18 element=0 air=0", and its name. Optional.
// More words of that kind: "range=150" is how close he runs to the opponent before it starts, "weapon=0" makes an arte
// of Ludger's hammer or guns one of his swords, "stun=0" keeps its hits from stunning, and "of=505" makes it the
// altered version of another of his artes (attack number in hex); it may stand there more than once, for a version that
// belongs to several artes. "burst=1" to "burst=5" make it a burst arte (core/burst_arte.h).
inline constexpr const char* kYuriArtes = "artes.txt";
inline constexpr std::uint8_t kYuriArteOnNoButton = 16;
// What the hits of his artes do to a fighter who is in the air, one per line: the number of the hit record (hex), push
// and lift in units a second, and for a hit that draws them up the height above the attacker that it draws them to.
// "level=55:15" stands for a lift that has them 55 above the attacker's place 15 frames later.
// Optional; it belongs to the hit table next to it.
inline constexpr const char* kYuriAirHits = "air.txt";
// The lines they speak with their own voice, by motion and frame (core/guest_voice.h). Optional: without it Yuri speaks
// with Ludger's voice. With it the lines that the game asks for ("Damage_01") are theirs too, by the same label.
inline constexpr const char* kGuestLines = "voice.txt";
// The swords he can hold, one per line: the number of its model (see yuriSwordModel()) and its name. He starts with the
// first one. Optional.
inline constexpr const char* kYuriSwords = "swords.txt";
// Pictures of those swords for the character select, one below the other in the order of the list. Each lies on its
// side with a clear edge above and below. Optional.
inline constexpr const char* kYuriSwordPictures = "swords.png";
// The pictures of the mark of a chase, see overlay/chase_mark.h.
inline constexpr const char* kChaseMarkPictures = "chase-mark.png";
// The picture of the cut-in of Yuri's mystic arte and the list of how it moves (core/cut_in.h). Optional, both or none.
inline constexpr const char* kCutInPicture = "cut-in.png";
inline constexpr const char* kCutInList = "cut-in.txt";
// A mystic arte that is one long scene of its own: what happens when (core/guest_scene.h). Without it "mystic=1" is
// Yuri's (core/savage_wolf.h). Its cut-in has the frames of the whole arte, with everything else that is drawn over the
// picture.
inline constexpr const char* kGuestScene = "mystic-scene.txt";
// The shots of the camera during Yuri's bursts and his mystic arte, and where that arte has him when
// (readGuestCamera() in core/burst_camera.h). Optional: without it the picture keeps the duel's camera, and the mystic
// arte does not start.
inline constexpr const char* kGuestCamera = "camera.txt";
// How the picture looks during that arte (core/scene_look.h). Optional.
inline constexpr const char* kSceneLook = "scene-look.txt";

// The archive's hash of a file name with its extension ("CHR_RUT_500.TOMDLB"); letter case does not matter.
std::uint32_t archiveNameHash(std::string_view name);

// A completed read of FILEHEADER.TOFHDB at `offset` into `data`, which stays the game's copy of the index.
void guestFighterOnHeaderRead(std::uint64_t offset, std::uint8_t* data, std::uint64_t size);

// A read of TLFILE.TLDAT at `offset`: the bytes written to `data` when the range is a replacement file, else nullopt.
std::optional<std::uint64_t> guestFighterRead(std::uint64_t offset, std::uint8_t* data, std::uint64_t size);

// Whether Yuri's files are there and the game's index has an entry for each of them.
bool yuriAvailable();
// Points Ludger's entries at Yuri's files or back at his own. Takes effect the next time the game loads them. False
// when the index in memory is not as expected; then nothing is changed.
bool setYuri(bool on);
bool yuriActive();
// Whether the game has read none of Yuri's files for some seconds, so that it is not in the middle of loading him. Also
// true while they are out.
bool yuriFilesIdle();
// The size of the replacement file with this archive name, 0 when there is none.
std::size_t yuriFileSize(std::string_view name);
// Whether the battle sounds of the folder have one with that label ("SEL_YU_BTL_DEATH").
bool guestHasSound(std::string_view label);
bool soundBankHas(std::span<const std::uint8_t> bank, std::string_view label);

// Reads a file of the game's archive by the hash of its name.
using GameFileReader = std::function<std::optional<std::vector<std::uint8_t>>(std::uint32_t)>;
// Puts Yuri's pictures (the files GUI_*.TOTEXP of the folder: his faces on the battle screen, his portrait in the
// menus) over Ludger's, or puts Ludger's back. The game loads these once, at its start, and keeps them in video
// memory, `video`, so that is where they are exchanged. There is room for those of one guest.
void setYuriPictures(std::span<std::uint8_t> video, bool on, const GameFileReader& read_game_file,
                     std::size_t guest = 0);

enum class ChaseMove : std::uint8_t { None, Warp, Finisher, Launch };

struct YuriArte {
    std::uint16_t attack = 0;
    std::uint8_t slot = kYuriArteOnNoButton;
    std::string name;
    std::optional<std::uint32_t> tp;
    std::optional<std::uint32_t> element;  // the game's number, 0 for none
    std::optional<bool> air;               // can be used in the air
    std::optional<std::uint32_t> weapon;   // the weapon of Ludger's it belongs to: 0 swords, 1 hammer, 2 guns
    std::optional<std::uint32_t> range;    // the distance to the opponent it starts at when he runs up to them
    bool stuns = true;
    std::optional<ArteCommand> command;  // the motion and button it has at first, "command=236n"
    // "chase=1", "chase=2" and "chase=3": no arte to pick but the warp, the Finisher and the launch of the chase
    // (core/chase_link.h). The launch is the strong attack of L1 and the attack button.
    ChaseMove chase = ChaseMove::None;
    // The artes this one takes the place of while R2 is held; empty: not an altered arte.
    std::vector<std::uint16_t> altered_from;
    // "burst=1" to "burst=5": the burst arte of that element (core/burst_arte.h), which only its own trigger brings.
    std::optional<BurstElement> burst;
    bool mystic = false;  // "mystic=1": their mystic arte, which only its own trigger brings
};
// Whether an arte is one to pick and to put on a button. Altered artes, bursts, mystic artes and the moves of a chase
// are not (RaeveinFG, 2026-12-27).
inline bool isRegularArte(const YuriArte& arte) {
    return arte.altered_from.empty() && !arte.burst && !arte.mystic && arte.chase == ChaseMove::None;
}
// The artes of kYuriArtes; a line that does not read as one is left out.
std::vector<YuriArte> readYuriArtes(std::size_t guest = 0);
// The altered version of `attack` among `artes`; null when it has none.
const YuriArte* alteredVersionOf(std::span<const YuriArte> artes, std::uint32_t attack);

struct YuriSword {
    std::uint32_t number = 0;  // of its model
    std::string name;
};
// Which picture of kYuriSwordPictures: whose, and the sword's place in their list.
struct YuriSwordPicture {
    std::size_t guest = 0;
    std::size_t index = 0;
};
// The swords of kYuriSwords; a line that does not read as one is left out.
std::vector<YuriSword> readYuriSwords(std::size_t guest = 0);
// The name of the model with that number, 900 to 999: WPN_SWO_918_RUT. The game's own numbers end at 525.
std::string yuriSwordModel(std::uint32_t number);

// Whether a number belongs to a guest of this run, and Ludger's number for it; any other number stays.
bool isYuriNumber(std::uint32_t attack);
std::uint32_t ludgerNumber(std::uint32_t attack);

// Ludger's change to another weapon. For the game it is one of the attacks that every fighter has.
inline constexpr std::uint32_t kWeaponChange = 0x4d4;
// Whether `attack` is none of that guest's: the change of the weapon, an attack of Ludger or of another guest, an arte
// that their kYuriArtes does not name, or a normal or strong attack of a weapon they never hold. Such an attack runs
// with Ludger's script on a body without the motions for it, and may never end (RaeveinFG, 2026-12-25: a guest whom the
// computer played stood still with Ludger's hammer). `kind` and `weapon`: from its row in the arte table.
bool foreignToGuest(std::size_t guest, std::uint32_t attack, std::uint32_t kind, std::uint32_t weapon);

// Fields of the record a guest fights with, by their offsets: the first weapon in hand, which a save can have
// otherwise, and Ludger's other two locked, as they are for him early in the story. The buttons and the computer ask
// for that before they change the weapon.
inline constexpr std::array<std::pair<std::uint32_t, std::uint32_t>, 3> kOnlyTheFirstWeapon{
        {{0x4958u, 0u}, {0x49c4u, 0x01000000u}, {0x4a2cu, 0x01000000u}}};

// The room the guests' rows in the game's tables need: how many bytes the game still has to set aside (0 when it has,
// or without their files), and where they are. Each guest has kYuriTablesBytes.
inline constexpr std::uint32_t kYuriTablesBytes = 0x10000;
std::uint32_t yuriTablesRoom();
void setYuriTablesPlace(std::uint32_t address);

// Who fights at the party positions 0 and 1: 0 for the game's own fighters, else 1 + the guest.
using YuriPositions = std::array<std::uint8_t, 2>;
// Makes Yuri's rows next to Ludger's: a fighter row and an attack list that name his own files and numbers, and a row
// per arte with the TP costs, elements and texts of kYuriArtes. The texts are looked up under his own keys
// (STR_BTL_MA_PC_YUR_...), which only his text table has. False when the game's tables are not there. With nobody at
// `positions` his rows stay, and the answers below are those for a fight without him.
bool setYuriTables(std::uint8_t* base, const YuriPositions& positions, bool ludger_too = false);
// His fighter row and his attack list when the fighter at `position` is Yuri, else 0.
std::uint32_t yuriFighterRow(std::uint32_t position);
std::uint32_t yuriAttackList(std::uint32_t position);
// The guest whose fighter row `row` is; every fighter has one of their own. Nothing for the game's own fighters.
std::optional<std::size_t> guestOfRow(std::uint32_t row);
bool isYuriFighterRow(std::uint32_t row);
// While a guest fights without Ludger: the key of the guest's own name for a key of Ludger's name, of player 1's when
// both are guests. Empty for every other key.
std::string yuriTextKey(std::string_view key);

// While he fights, by his own numbers: the altered version of one of his artes (0 when it has none), whether an attack
// is such a version, and whether its hits may stun. The answers for any other attack are 0, false and true.
std::uint32_t yuriAlteredArte(std::uint32_t attack);
bool yuriArteAltered(std::uint32_t attack);
bool yuriArteStuns(std::uint32_t attack);
// The burst arte of that element while Yuri fights, the plain one where his folder has none of it; 0 without either.
std::uint32_t yuriBurst(BurstElement element);
bool isYuriBurst(std::uint32_t attack);
// The mystic arte of that guest while they fight, 0 where their folder has none.
std::uint32_t guestMystic(std::size_t guest);
bool isGuestMystic(std::uint32_t attack);
// The scene that it is while they fight, null where their folder has none (kGuestScene).
std::shared_ptr<const GuestScene> guestScene(std::size_t guest);
// What their kGuestCamera has while they fight, null without it.
struct GuestCamera;
std::shared_ptr<const GuestCamera> guestCamera(std::size_t guest);
// The number of a move of the chase while that guest fights, else 0. There is no link without warp and Finisher.
std::uint32_t guestChaseMove(ChaseMove move, std::size_t guest = 0);

// The game has one push and one lift per hit, Vesperia has others for a fighter who is in the air.
struct AirHit {
    float push = 0.0f;
    float lift = 0.0f;  // below 0 the hit strikes the fighter down
    // The hit draws a fighter who is lower up to this height above the attacker, see drawnLift() in versus_rules.h.
    std::optional<float> draws_to;
    // The hit brings the fighter to a height above where the attacker is now, in so many frames, wherever they are:
    // also from the ground, if the hit lifts whoever stands. See levelLift() in versus_rules.h.
    struct Level {
        float height = 0.0f;
        std::uint32_t frames = 0;
    };
    std::optional<Level> level;
    // The hit passes over whoever stands on the ground, as if it did not reach them ("air" at the end of the line).
    bool only_in_air = false;
    // The hit passes over whoever lies on the ground ("standing" at the end of the line).
    bool not_lying = false;
};
// While he fights: what the hit record does in the air. None for a record that kYuriAirHits leaves
// out.
std::optional<AirHit> yuriAirHit(std::uint32_t record);
// Whether that guest has lines of their own in the fight, and the one that comes in this battle frame, see
// Speech::frame(). `attack` is by Ludger's numbers.
bool guestHasLines(std::size_t guest);
std::optional<VoiceLine> guestLineNow(std::size_t guest, Speech& speech, std::uint32_t attack, std::uint32_t motion,
                                      float time, std::uint32_t draw);
// The next frame of `look` by that guest's list, see SceneLook::frame().
PictureLook guestLookNow(std::size_t guest, SceneLook& look, std::uint32_t motion, float time);

}  // namespace tox2
