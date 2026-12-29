#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace tox2 {

// A guest range written to a host file when the process stops.
struct GuestDumpSpec {
    std::uint32_t addr;
    std::uint32_t size;
    std::string file;
};

// Parses "ADDR:SIZE:FILE". ADDR and SIZE are decimal or 0x-prefixed hex, SIZE is at least 1 and the range
// must lie inside the 32-bit guest space. FILE is everything after the second colon, so it may hold a
// drive letter. On failure returns nullopt and sets `error`.
std::optional<GuestDumpSpec> parseGuestDumpSpec(std::string_view text, std::string& error);

// Adds a dump. The first call installs the stop hook that writes every dump, in the order added, before the
// census. A range that is not fully committed at the stop is logged as such and writes no file.
bool addGuestDump(GuestDumpSpec spec);

// Queues a snapshot of guest memory on a worker thread and returns at once; false when one is already
// running. The committed pages of the main, user1m and user64k regions are written to
// snapshots/snap<N>_<region>.bin (N counting up from 1), with a snapshots/snap<N>.txt index that maps
// each run in a file back to its guest address, so two snapshots taken around a change can be diffed
// offline by guest address. The caller is the window thread, which must not block, and the guest keeps
// running while the copy is made.
bool requestGuestSnapshot();

// The game's party list: big-endian u32 character ids (1 Jude .. 9 Ludger, 0 empty), the four battle members
// first. The game keeps two copies 0xb4 bytes apart in the user64k heap; both follow the party menu's Swap
// Members. Found by searching memory on the user's save; the addresses are checked before use. A battle builds
// its fighters from the list when it starts, so a change mid-battle shows only on the HUD.
inline constexpr std::uint32_t kPartyListSlots = 9;
// The ids in the first copy, or nothing when either copy is not committed or holds anything but 0-9.
std::optional<std::vector<std::uint32_t>> readPartyList();
// Writes `character` (0-9) at `position` in both copies; false when the list is not there.
bool writePartyMember(std::uint32_t position, std::uint32_t character);

// The block with the party lists and the character records. The game allocates it after its data tables, so the
// address changes with their sizes (Yuri's tables are larger than the game's). Read from the game's own pointer.
std::uint32_t partyBlock();

// Character records: one block of kCharacterRecordBytes per character id 1-9, kCharacterRecordStride apart from
// Jude's, which is kCharacterRecordsOffset into the party block. Each holds the character's level, HP/TP, stats and
// equipment (weapon at +0xf0); a battle fighter's +0x4c points at its record. Found by comparing the records battles
// log, on the user's saves.
inline constexpr std::uint32_t kCharacterRecordsOffset = 0x140u;
inline constexpr std::uint32_t kCharacterRecordStride = 0x6fe0u;
inline constexpr std::uint32_t kCharacterRecordBytes = 0x6fe0u;
std::uint32_t characterRecord(std::uint32_t character);

// Two players with the same character: the game has one record per character, so player 2's is kept here, and the game
// copies it into a record of its own each time it builds player 2's fighter (tox2/second_record.h). It goes by this
// number in readCharacterWords() and writeCharacterFields(). A write also reaches the fighter while there is one.
inline constexpr std::uint32_t kSecondRecord = 0x100;
// Fills it from `character`'s record as it is now, and has the game use it until endSecondRecord(). False when that
// record is not there.
bool startSecondRecord(std::uint32_t character);
void endSecondRecord();
bool secondRecordOn();
// Which record `player` (0 or 1) fights with: `character`'s, or for player 2 the second one while there is one.
std::uint32_t recordOfPlayer(std::size_t player, std::uint32_t character);

// Writes the nine records to `path`; false when a record is missing or does not carry its id at +0x08.
bool saveCharacterRecords(const std::string& path);
// Writes the records from `path` into the loaded save's memory (not to disk); false when the file or the
// records do not check out.
bool loadCharacterRecords(const std::string& path);
// PvP characters: on, the loaded save's records are kept in memory and the records from `path` loaded; off, the
// kept records are put back. They are put back only if the records still hold what was loaded (level and weapon
// of each), since another save loaded in between has its own. False when switching on failed.
bool setPvpCharacters(bool on, const std::string& path);
bool pvpCharactersOn();

// The item table: 2 bytes per item id (count, then a byte not understood yet), found by using
// Apple Gels between snapshots (ids 1 Apple Gel, 2 Orange Gel, 7 Life Bottle). It moves a little between runs and
// is found near kItemTableOffset from the party block by its header (begin and end pointers, then 0x3970); past about
// id 0xc00 the block holds other data.
inline constexpr std::uint32_t kItemTableOffset = 0xd9140u;
inline constexpr std::uint32_t kItemIds = 0xc00u;
// The count of `id`, or nothing when the table is not there.
std::optional<std::uint32_t> itemCount(std::uint32_t id);
// Sets the count of `id`; the first change keeps a copy of the table and blocks saving until restoreItems().
bool setItemCount(std::uint32_t id, std::uint32_t count);
// Item id blocks found so far: 0x0xx consumables, 0x1xx weapons (0x148 First Love), 0x2xx armor (0x20c Leather
// Coat), 0x100-0x3ff all gear, 0x4xx fashion, 0x5xx valuables, 0x7xx materials; empty ids show nowhere in the menus.
bool restoreItems();
// The All Gear switch: nine of every weapon, headgear, armor and accessory (ids 0x100-0x3ff) for custom builds. It
// does not block saving. removeAllGear() empties every gear id holding exactly nine, so it also clears the gear from
// a save made with it; pieces already equipped stay on.
int giveAllGear();
int removeAllGear();
bool allGearGiven();
// The Vanilla trainer's All Items: every consumable (ids 0x001-0x0ff) raised to kItemStackMax. There is no undo,
// because a player's own stacks look the same afterwards; not saving keeps the old bag. It does not block saving.
inline constexpr std::uint8_t kItemStackMax = 15u;
int giveAllItems();
// Round revives use the game's Life Bottle command, which needs a bottle in the bag. lendLifeBottle() puts one there
// when the bag has none; returnLifeBottle() takes it back if the revive did not use it.
bool lendLifeBottle();
void returnLifeBottle();
bool itemsChanged();
// Research toward fair PvP levels: the status screen's NEXT value is worked out by the game from the level field,
// so setting the field shows the EXP total of any level; giving that much EXP then lets the game's own level-up
// set the stats after the next battle. Either change blocks saving until a save is loaded.
struct CharacterProgress {
    std::uint32_t level = 0;
    std::uint32_t exp = 0;
};
std::optional<CharacterProgress> characterProgress(std::uint32_t character);
bool setCharacterLevelField(std::uint32_t character, std::uint32_t level);
// Only raises EXP: the game adds growth for each level crossed and never removes it.
bool setCharacterExp(std::uint32_t character, std::uint32_t exp);
// Reads `count` big-endian words from `character`'s record starting at `offset`. Empty when the record is not there
// or the range leaves the record.
std::optional<std::vector<std::uint32_t>> readCharacterWords(std::uint32_t character, std::uint32_t offset,
                                                             std::uint32_t count);
// One big-endian word at a guest address; empty when that memory is not committed.
std::optional<std::uint32_t> readGuestWord(std::uint32_t address);
// Balanced Ludger's L1 lock: on from a Local VS pick until a save is loaded. While on, the overlay empties any arte a
// player assigns to Ludger with L1 held (arte button or right stick).
void setLudgerL1Lock(bool on);
bool ludgerL1Lock();
// Writes big-endian words into `character`'s record at the given offsets (each below kCharacterRecordBytes - 4),
// for the picks of a Versus fight: level, stats, gear. Blocks saving until a save is loaded, like the other record
// changes. False when the record is not there or an offset is out of range.
// `blocks_saving` false: the values are ones a save may keep (arte use counts), so the write alone does not block
// saving; anything else that blocks it still does.
bool writeCharacterFields(std::uint32_t character, std::span<const std::pair<std::uint32_t, std::uint32_t>> fields,
                          bool blocks_saving = true);
// Writes the name in `character`'s record (UTF-8, up to 63 bytes), which the game's own menus show; the battle screen
// takes its names from the text tables. Blocks saving until a save is loaded, like the other record changes. False when
// the record is not there or the name does not fit.
bool writeCharacterName(std::uint32_t character, std::string_view name);
// The name in the record; empty when the record is not there.
std::string readCharacterName(std::uint32_t character);
// Makes weapon item `item` (a full id, 0x01xxxxxx) use the model of `look` from the next battle on. Only the model name
// in the game's loaded item list changes: stats, sound and the item itself stay. False when either item or the list is
// not there. resetWeaponLooks() puts every changed weapon back to its own model.
bool setWeaponLook(std::uint32_t item, std::uint32_t look);
// The same with a model by its name, for one that no item of the game has. The name must be as long as the item's own.
bool setWeaponModel(std::uint32_t item, std::string_view model);
// Makes weapon item `item` the same as `from`, so that two fighters with the same weapon can have a look each. False
// when one of them is not there or their model names differ in length. resetWeaponLooks() undoes it.
bool copyWeapon(std::uint32_t from, std::uint32_t item);
void resetWeaponLooks();
// Raises the EXP of every character on the party list below `level` to that level's start, so the game's own level-up
// gives them the real stats after the next battle. Characters at or above it are left alone. Returns how many were
// raised.
int levelCharactersTo(std::uint32_t level);
// The AC limit changes the max AC in the players' records during 1v1: saving is blocked while it does. A save loaded or
// a Versus build applied meanwhile means the old values are not put back (takeMaxAcForgotten() reports that once).
void setMaxAcChanged(bool changed);
bool takeMaxAcForgotten();
// The Versus build: the nine character records (without their trailing heap container) and the whole item table, so two
// players start a match from identical characters whatever save each loaded. Layout: "X2VB", a version word, then the
// records and the table as they sit in guest memory.
// The one of this PC, made from the loaded save's records with core/versus_fighters.h: the same for every save. `artes`
// are each character's. Nothing (with a log line) when the records or the item table are not there.
std::optional<std::vector<std::uint8_t>> makeVersusBuild(
        const std::array<std::span<const std::uint16_t>, 9>& artes);
// Writes a build into memory (not to disk) and blocks saving until a save is loaded. `from` says in the log where it
// comes from. A character that has no name in it keeps the one in memory. False (with a log line) when the records or
// the item table are not there or the build does not check out.
bool applyVersusBuild(std::span<const std::uint8_t> file, std::string_view from);
// The bytes of every build.
std::size_t versusBuildSize();
// True while memory holds characters or items the loaded save does not have, so the game must not save.
bool savingBlocked();

// The nine characters, the bag and the party of the loaded save. A match overwrites all three. Kept before the first
// change after a load and put back when Versus is left, so that the story goes on with its own and can be saved.
// Renderer's thread, outside a battle.
// False when they are not in memory yet. Does nothing when they are kept already.
bool keepStory();
// True when all of it is the save's again, or nothing was kept. Otherwise saving stays blocked.
bool putStoryBack();
// Only what the characters wear. Right after a match, because the game loads the field then, and whoever walks there
// has the outfit that Ludger's record holds at that moment. A guest is one of his outfits.
void putStoryLooksBack();
// Called when the game has read a save. Its characters and items come into memory a moment later; until then the
// records hold those of a new game.
void saveLoaded();
// Called when the party arrives on a map: a save that was read before is in memory now.
void mapReached();
// How many saves the game has loaded in this run.
std::uint32_t saveLoadCount();

}  // namespace tox2
