#pragma once

// Yuri as a pick of his own on the Versus character select. He plays through Ludger's fighter slot: while he is picked,
// the archive index entries of Ludger's model and battle animations point at replacement files. Every other time they
// point at Ludger's own.
//
// The replacement files come from the player's own games and are never shipped: without the folder kYuriFolder next to
// the program there is no such pick. Each file in it is named like the archive file it stands in for, or by the
// archive's hash of that name where the name is not known ("$018E21F4.BTLDB").
//
// The tables the game reads only once, at its start (hits, effects, texts, battle sounds), are the exception: they
// stand in for the game's own all the time. Such a file must hold everything the game's own holds, unchanged, and may
// only add to it.
//
// His swords stand in for nothing. The game keeps the models of the weapons the loaded save wears, by name, so a sword
// under one of Ludger's names would look like Ludger's own whenever the save wears that one. They have names the
// archive does not use, get entries of their own and are there whoever is picked.
//
// How: the game keeps the archive index (FILEHEADER.TOFHDB) in memory and looks each file up there when it loads it.
// The replacement entries point past the end of TLFILE.TLDAT, and reads there are answered from memory (the same way
// as core/versus_labels.h).

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace tox2 {

inline constexpr const char* kYuriFolder = "localvs-yuri";
// His portrait in that folder, framed like the game's own (152x104, see core/game_faces.h). Optional.
inline constexpr const char* kYuriPortrait = "portrait.png";
// His artes in that folder, one per line: Ludger's attack number (hex) whose script and motion his files replace, the
// arte slot it starts on (0 neutral, 1 up, 2 side, 3 down, 4..7 right stick up, left, right, down, 8..15 the same with
// L1 held, 16 on no button), what differs from Ludger's arte as "tp=18 element=0 air=0", and its name. Optional.
// More words of that kind: "range=150" is how close he runs to the opponent before it starts, "weapon=0" makes an arte of
// Ludger's hammer or guns one of his swords, "stun=0" keeps its hits from stunning, and "of=505" makes it the altered
// version of another of his artes (attack number in hex); it may stand there more than once, for a version that belongs
// to several artes.
inline constexpr const char* kYuriArtes = "artes.txt";
inline constexpr std::uint8_t kYuriArteOnNoButton = 16;
// What the hits of his artes do to a fighter who is in the air, one per line: the number of the hit record (hex), push
// and lift in units a second. Optional; it belongs to the hit table next to it.
inline constexpr const char* kYuriAirHits = "air.txt";
// The swords he can hold, one per line: the number of its model (see yuriSwordModel()) and its name. He starts with the
// first one. Optional.
inline constexpr const char* kYuriSwords = "swords.txt";
// Pictures of those swords for the character select, one below the other in the order of the list. Each lies on its
// side with a clear edge above and below. Optional.
inline constexpr const char* kYuriSwordPictures = "swords.png";
inline constexpr std::uint32_t kYuriSwordWidth = 640;
inline constexpr std::uint32_t kYuriSwordHeight = 88;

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

// Reads a file of the game's archive by the hash of its name.
using GameFileReader = std::function<std::optional<std::vector<std::uint8_t>>(std::uint32_t)>;
// Puts Yuri's pictures (the files GUI_*.TOTEXP of the folder: his faces on the battle screen, his portrait in the
// menus) over Ludger's, or puts Ludger's back. The game loads these once, at its start, and keeps them in video
// memory, `video`, so that is where they are exchanged.
void setYuriPictures(std::span<std::uint8_t> video, bool on, const GameFileReader& read_game_file);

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
    // The artes this one takes the place of while R2 is held; empty: not an altered arte.
    std::vector<std::uint16_t> altered_from;
};
// The artes of kYuriArtes; a line that does not read as one is left out.
std::vector<YuriArte> readYuriArtes();
// The altered version of `attack` among `artes`; null when it has none.
const YuriArte* alteredVersionOf(std::span<const YuriArte> artes, std::uint32_t attack);

struct YuriSword {
    std::uint32_t number = 0;  // of its model
    std::string name;
};
// The swords of kYuriSwords; a line that does not read as one is left out.
std::vector<YuriSword> readYuriSwords();
// The name of the model with that number, 900 to 999: WPN_SWO_918_RUT. The game's own numbers end at 525.
std::string yuriSwordModel(std::uint32_t number);

// What makes an altered arte break the limits on ground hits, knockdowns and launches, for one more AC. RaeveinFG tries
// the first one and keeps the second as the fallback (2026-12-23); the line "limits opener" in kYuriArtes picks it.
enum class LimitBreak {
    BothTriggers,  // L2 held together with R2
    Opener,        // a regular arte opened the combo; after an altered opener the whole combo keeps to the limits
};
LimitBreak readYuriLimitBreak();  // from the file
LimitBreak yuriLimitBreak();      // the one in force, read when his artes went into the arte table

// Gives Ludger's artes in the game's arte table the texts, TP costs and elements of kYuriArtes, or takes them back out.
// The texts are looked up under Yuri's keys (STR_BTL_MA_PC_YUR_...), which only his text table has.
void setYuriArteRows(std::uint8_t* base, bool on);
// While his artes are in the table: the key of Yuri's own name for a key of Ludger's name. Empty for every other key.
std::string yuriTextKey(std::string_view key);

// While his artes are in the table: the altered version of one of them (0 when it has none), whether an attack is such
// a version, and whether its hits may stun. The answers for any other attack are 0, false and true.
std::uint32_t yuriAlteredArte(std::uint32_t attack);
bool yuriArteAltered(std::uint32_t attack);
bool yuriArteStuns(std::uint32_t attack);

// The game has one push and one lift per hit, Vesperia has others for a fighter who is in the air.
struct AirHit {
    float push = 0.0f;
    float lift = 0.0f;  // below 0 the hit strikes the fighter down
};
// While his artes are in the table: what the hit record does in the air. None for a record that kYuriAirHits leaves
// out.
std::optional<AirHit> yuriAirHit(std::uint32_t record);

}  // namespace tox2
