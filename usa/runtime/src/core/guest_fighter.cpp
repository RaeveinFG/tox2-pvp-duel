#include "core/guest_fighter.h"

#include <algorithm>
#include <array>
#include <bit>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <zlib.h>

#include "core/burst_camera.h"
#include "core/fighter_packages.h"
#include "core/game_archive.h"
#include "core/host_file.h"
#include "core/load_list.h"
#include "core/log.h"
#include "core/region.h"
#include "core/tc_counter.h"
#include "core/versus_rules.h"
#include "tox2/ppu.h"

namespace tox2 {
namespace {

// Past the drawn labels of core/versus_labels.cpp (0x400000000).
constexpr std::uint64_t kVirtualBase = 0x500000000ull;
// The archive aligns its files to 128 bytes; the replacements keep that.
constexpr std::uint64_t kAlign = 128;
// FILEHEADER.TOFHDB: see core/versus_labels.cpp. The hash table is sorted by hash. Each record also has the hash and,
// as text, the extension.
constexpr std::size_t kSlotArray = 40;
constexpr std::size_t kSlotBytes = 8;
constexpr std::size_t kFileRecord = 40;
constexpr std::size_t kPlaceBytes = 24;  // length, stored length, offset
constexpr std::size_t kHashAt = 24;
constexpr std::size_t kExtensionAt = 28;
constexpr std::size_t kExtensionBytes = 10;
// The endings of the texts in the languages that this release never reads.
constexpr auto kUnusedExtensions = [] {
    std::array<std::string_view, kRegion.unread_texts.size()> extensions;
    std::ranges::transform(kRegion.unread_texts, extensions.begin(), &Region::UnreadTexts::extension);
    return extensions;
}();
// How the names of Yuri's sword models start, see yuriSwordModel().
constexpr std::string_view kSwordModels = "WPN_SWO_9";
constexpr std::uint32_t kFirstSword = 900;
constexpr std::uint32_t kLastSword = 999;
// How the names of his files start that go by a name of his own in the archive.
constexpr std::array<std::string_view, 4> kOwnNames{"MTN_CHR_RUT_", "MDF_CHR_RUT_", "SLA_CHR_RUT_", "BTL_MA_PC_RUT_"};
constexpr std::string_view kLudgerTag = "_RUT_";
constexpr std::string_view kMotionNames = "MTN_CHR_RUT_";
constexpr std::string_view kMotionListExtension = "TOMDFB";
// The outfit he takes over comes in two variants: this one with its hair, and one that gets the hair of the hair slot
// on top. The folder has the pieces and the skeleton for the second one, and an empty version of Ludger's hair to go
// with it. He gets them for the first one, which takes no other hair, so that Ludger can keep his.
constexpr std::string_view kBodyWithHair = "CHR_RUT_600.";
constexpr std::string_view kBodyWithoutHair = "CHR_RUT_600A.";
constexpr std::string_view kLudgerHair = "ATT_RUT_500_HAIR.";
// The shape of the hair of that outfit, in the folder of a guest whose hair is a model of its own.
constexpr const char* kHairShape = "CHR_RUT_600_HAIR.TOSHPS";
// The files the game reads once, at its start.
constexpr std::array<std::string_view, 3> kReadAtStart{"BTLDB", kRegion.texts, "TSDSE3"};
// The pictures and the lists in a folder, which are for the runtime itself and no files of the archive.
constexpr std::array<std::string_view, 14> kNotForTheGame{
        kYuriPortrait, kYuriArtes,         kYuriAirHits,       kYuriSwords,   kYuriSwordPictures,
        kGuestAbout,   kChaseMarkPictures, kTcCounterPictures, kCutInPicture, kCutInList,
        kGuestLines,   kSceneLook,         kGuestScene,        kGuestCamera};

using Place = std::array<std::uint8_t, kPlaceBytes>;

struct Replacement {
    std::size_t guest = 0;
    std::uint32_t hash = 0;
    std::string extension;
    std::string name;
    bool at_start = false;  // see kReadAtStart
    bool added = false;     // a file the archive does not have
    bool logged = false;
    std::uint64_t offset = 0;
    std::vector<std::uint8_t> bytes;
};
// A picture the game holds in video memory from its start on.
struct Picture {
    std::size_t guest = 0;
    std::uint32_t hash = 0;
    std::string name;
    std::vector<std::uint8_t> yuri;
    std::vector<std::uint8_t> own;     // the game's, read when it is first needed
    std::optional<std::size_t> place;  // in video memory, once it was found there
};
struct Entry {
    std::uint8_t* record = nullptr;
    Place own{};
    Place yuri{};
};

std::mutex g_mutex;
bool g_loaded = false;
std::vector<Replacement> g_files;
std::vector<Picture> g_pictures;
// The kLoadList of each guest who has one, and the guest.
std::vector<std::pair<std::size_t, std::vector<std::uint8_t>>> g_load_lists;
// One list per copy of the index the game has read (it reads the disc's and the installed one).
std::vector<std::vector<Entry>> g_indexes;
std::atomic<bool> g_active{false};
std::optional<std::chrono::steady_clock::time_point> g_last_read;  // of any replacement file

// The guests' rows in the game's tables, and who fights with them.
std::atomic<std::uint32_t> g_tables_place{0};
struct Rows {
    std::atomic<std::uint32_t> fighter{0};
    std::atomic<std::uint32_t> attacks{0};
};
std::array<Rows, kMostGuests> g_rows;
std::array<std::atomic<std::uint8_t>, 2> g_positions{};  // as YuriPositions
std::atomic<std::uint8_t> g_named{0};                    // whose name Ludger's is, as in YuriPositions
// The artes in those rows, by the guests' own numbers, for the rules that ask about them. Empty for a guest who does not
// fight.
struct InTheFight {
    std::vector<YuriArte> artes;
    std::map<std::uint32_t, AirHit> air_hits;
    std::vector<VoiceLine> lines;
    SceneLookList look;
    std::shared_ptr<const GuestScene> scene;
    std::shared_ptr<const GuestCamera> camera;
};
std::array<InTheFight, kMostGuests> g_fight;
// The game's text tables that hold his names and descriptions next to Ludger's: artes, fighters, characters. The game
// stops at a key that has no text, so without them everything keeps Ludger's texts.
constexpr const std::array<const char*, 3>& kTextTables = kRegion.guest_texts;
// Ludger's name: with the fighters of a battle, and with the characters of the menus.
constexpr std::array<std::string_view, 2> kLudgerNames{"STR_BTL_UNIT_PC_RUT_NAME", "STR_CHARACTER_RUT"};

std::uint32_t be32(const std::uint8_t* p) {
    return (std::uint32_t{p[0]} << 24) | (std::uint32_t{p[1]} << 16) | (std::uint32_t{p[2]} << 8) | p[3];
}
void putBe32(std::uint8_t* p, std::uint32_t value) {
    for (int i = 3; i >= 0; --i) {
        p[i] = static_cast<std::uint8_t>(value);
        value >>= 8;
    }
}
void putBe64(std::uint8_t* p, std::uint64_t value) {
    for (int i = 7; i >= 0; --i) {
        p[i] = static_cast<std::uint8_t>(value);
        value >>= 8;
    }
}

bool startsWithOneOf(std::string_view name, std::span<const std::string_view> starts) {
    return std::ranges::any_of(starts, [name](std::string_view start) { return name.starts_with(start); });
}

// Ludger's name for something, as `guest` has it.
std::string withTag(std::string name, const GuestFighter& guest) {
    const std::size_t at = name.find(kLudgerTag);
    return at == std::string::npos ? name : name.replace(at, kLudgerTag.size(), "_" + guest.tag + "_");
}

// The motion list names a file per motion. The ones of the guest's folder go by the guest's own names, the others stay
// Ludger's.
void nameOwnMotions(std::vector<std::uint8_t>& list, const GuestFighter& guest,
                    const std::unordered_set<std::string>& motions) {
    const auto text = [](std::uint8_t c) { return c != 0; };
    for (auto at = list.begin();;) {
        at = std::search(at, list.end(), kMotionNames.begin(), kMotionNames.end());
        if (at == list.end()) return;
        const auto end = std::find_if_not(at, list.end(), text);
        const std::string own = withTag(std::string(at, end), guest);
        if (motions.contains(own)) std::ranges::copy(own, at);
        at = end;
    }
}

bool readAtStart(std::string_view extension) {
    return std::ranges::find(kReadAtStart, extension) != kReadAtStart.end();
}

// What a file of a guest's folder is called in the archive.
struct ArchiveName {
    std::string name;
    std::string extension;
    bool own_name = false;  // the guest's own in the place of Ludger's
    bool added = false;     // the archive does not have it
};
// Nothing for a file that is not for the game.
std::optional<ArchiveName> archiveName(std::string name, const GuestFighter& guest) {
    if (name.starts_with(kLudgerHair) || name.starts_with(kBodyWithHair)) return std::nullopt;
    if (name.starts_with(kBodyWithoutHair)) name.replace(0, kBodyWithoutHair.size(), kBodyWithHair);
    if (!name.contains('.') || std::ranges::contains(kNotForTheGame, name)) return std::nullopt;
    const bool own_name = startsWithOneOf(name, kOwnNames);
    if (own_name) name = withTag(std::move(name), guest);
    const bool added = own_name || name.starts_with(kSwordModels) || name.contains("_" + guest.tag + "_");
    std::string extension = name.substr(name.rfind('.') + 1);
    return ArchiveName{
            .name = std::move(name), .extension = std::move(extension), .own_name = own_name, .added = added};
}

// A picture the game holds in video memory: it changes there and keeps its place in the archive.
bool isPicture(const ArchiveName& file) { return file.name.starts_with("GUI_") && file.extension == "TOTEXP"; }

// The names of the files in a guest's folder, in the same order on every system.
std::vector<std::string> fileNames(const GuestFighter& guest) {
    std::vector<std::string> names;
    if (const auto entries = host::listDirectory(guest.folder())) {
        for (const host::DirectoryEntry& entry : *entries) {
            if (!entry.is_dir) names.push_back(entry.name);
        }
    }
    std::ranges::sort(names);
    return names;
}

// The files that a guest's folder adds to the game's list. `tables`: with those the game reads at its start.
std::vector<std::string> addedNames(const GuestFighter& guest, bool tables) {
    std::vector<std::string> names;
    for (const std::string& name : fileNames(guest)) {
        std::optional<ArchiveName> file = archiveName(name, guest);
        if (!file || !file->added || isPicture(*file) || (!tables && readAtStart(file->extension))) continue;
        names.push_back(std::move(file->name));
    }
    return names;
}

// The files of one guest's folder, from `offset` on. Caller holds g_mutex.
void loadFolder(std::size_t place, std::uint64_t& offset) {
    const GuestFighter& guest = guestFighter(place);
    // Of two guests together, the second one's tables hold the first one's as well.
    const bool tables = place + 1 == loadedGuests().size();
    const std::size_t first_file = g_files.size();
    std::unordered_set<std::string> motions;
    for (const std::string& file_name : fileNames(guest)) {
        const std::optional<ArchiveName> named = archiveName(file_name, guest);
        if (!named) continue;
        const std::string& name = named->name;
        if (name == kLoadList) {
            g_load_lists.emplace_back(place, readGuestFile(guest, file_name));
            continue;
        }
        const std::size_t dot = name.rfind('.');
        Replacement file{.guest = place, .added = named->added};
        file.bytes = readGuestFile(guest, file_name);
        if (named->own_name && name.starts_with("MTN_")) motions.insert(name.substr(0, dot));
        // A model has all its kinds of files, also the ones with nothing in them.
        if (file.bytes.empty() && !file.added) continue;
        file.hash = archiveNameHash(name);
        // "$018E21F4.BTLDB": the hash itself.
        constexpr std::size_t kHashDigits = 8;
        if (name[0] == '$' && dot == 1 + kHashDigits) {
            const char* end = name.data() + dot;
            if (std::from_chars(name.data() + 1, end, file.hash, 16).ptr != end) continue;
        }
        file.extension = named->extension;
        if (isPicture(*named)) {
            g_pictures.push_back({.guest = place, .hash = file.hash, .name = name, .yuri = std::move(file.bytes)});
            continue;
        }
        file.at_start = readAtStart(file.extension);
        if (file.at_start && !tables) continue;
        // Whoever has a costume of their own stands in for nobody.
        if (!file.at_start && !file.added && guest.outfit != 0u) continue;
        file.name = name;
        file.offset = offset;
        offset += (file.bytes.size() + kAlign - 1) / kAlign * kAlign;
        g_files.push_back(std::move(file));
    }
    for (std::size_t i = first_file; i < g_files.size(); ++i) {
        if (g_files[i].extension == kMotionListExtension) nameOwnMotions(g_files[i].bytes, guest, motions);
    }
    if (g_files.size() > first_file)
        logInfo("VERSUS: {}: {} files in {}", guest.name, g_files.size() - first_file,
                guest.packaged.empty() ? guest.folder().string() : "their fighter file");
}

// One list for all guests who are there: it stands in for the game's own while one of them is picked, also for a guest
// who stands in for nobody otherwise. A costume pack with such a list still goes first. Caller holds g_mutex.
void addLoadList(std::uint64_t offset) {
    if (g_load_lists.empty()) return;
    auto& [guest, list] = g_load_lists.front();
    for (const auto& [other, more] : std::span(g_load_lists).subspan(1)) {
        if (std::optional<std::vector<std::uint8_t>> joined = joinLoadLists(list, more))
            list = std::move(*joined);
        else
            logWarn("VERSUS: {}: their {} cannot be read, so some effects are missing the first time",
                    guestFighter(other).name, kLoadList);
    }
    g_files.push_back({.guest = guest,
                       .hash = archiveNameHash(kLoadList),
                       .extension = std::string(kLoadList.substr(kLoadList.rfind('.') + 1)),
                       .name = std::string(kLoadList),
                       .offset = offset,
                       .bytes = std::move(list)});
    g_load_lists.clear();
}

// Caller holds g_mutex.
void loadFiles() {
    if (g_loaded) return;
    g_loaded = true;
    std::uint64_t offset = kVirtualBase;
    for (std::size_t guest = 0; guest < loadedGuests().size(); ++guest) loadFolder(guest, offset);
    addLoadList(offset);
}

bool holds(const Entry& entry, const Place& place) {
    return std::memcmp(entry.record, place.data(), place.size()) == 0;
}

// Where `picture` is in video memory. The game places its textures at multiples of 128 bytes.
std::optional<std::size_t> findPicture(std::span<const std::uint8_t> video, std::span<const std::uint8_t> picture) {
    for (std::size_t at = 0; at + picture.size() <= video.size(); at += kAlign) {
        if (std::memcmp(video.data() + at, picture.data(), picture.size()) == 0) return at;
    }
    return std::nullopt;
}

// What the guest's folder says about them; nothing without a name.
std::optional<GuestFighter> readGuestAbout(const std::string& id, std::filesystem::path packaged) {
    GuestFighter guest{.id = id, .name = {}, .note = {}, .run = std::nullopt, .packaged = std::move(packaged)};
    std::istringstream file = openGuestText(guest, kGuestAbout);
    std::string line;
    std::size_t notes = 0;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::size_t equals = line.find('=');
        if (equals == std::string::npos) continue;
        const std::string_view key = std::string_view(line).substr(0, equals);
        const std::string value = line.substr(equals + 1);
        if (key == "name") guest.name = value;
        if (key == "note" && notes < guest.note.size()) guest.note[notes++] = value;
        if (key == "controls") guest.dpad_controls = !value.empty();
        if (key == "normals") guest.own_normals = !value.empty();
        if (key == "counter") guest.tc_gauge = value == "tc";
        if (key == "normals_range") {
            float range = 0.0f;
            if (std::from_chars(value.data(), value.data() + value.size(), range).ec == std::errc{} && range > 0.0f)
                guest.normals_range = range;
        }
        if (key == "landings") {
            std::array<std::uint32_t, 2> landings{};
            const char* const end = value.data() + value.size();
            const auto step = std::from_chars(value.data(), end, landings[0]);
            if (step.ec == std::errc{} && step.ptr != end && *step.ptr == ',' &&
                std::from_chars(step.ptr + 1, end, landings[1]).ec == std::errc{})
                guest.step_landings = landings;
        }
        if (key == "picture") {
            std::uint32_t height = 0;
            std::from_chars(value.data(), value.data() + value.size(), height);
            if (height > 0u && height <= kYuriSwordWidth) guest.sword_picture_height = height;
        }
        const auto hex = [&value](std::uint32_t& number) {
            std::uint32_t read = 0;
            if (std::from_chars(value.data(), value.data() + value.size(), read, 16).ec == std::errc{}) number = read;
        };
        // As long as Ludger's, whose place it takes inside of files.
        if (key == "tag" && value.size() == guest.tag.size()) guest.tag = value;
        // The label of a contact sound is written over the game's own, which leaves no room for a longer one.
        if (key == "sounds" && !value.empty() && value.size() <= guest.sounds.size()) guest.sounds = value;
        if (key == "numbers") hex(guest.numbers);
        if (key == "outfit") hex(guest.outfit);
        if (key == "with") guest.with = value;
        if (key == "with_tables") hex(guest.with_tables);
        float run = 0.0f;
        if (key == "run" && std::from_chars(value.data(), value.data() + value.size(), run).ec == std::errc{} &&
            run > 0.0f)
            guest.run = run;
    }
    return guest.name.empty() ? std::nullopt : std::optional(std::move(guest));
}

}  // namespace

std::vector<std::uint8_t> readGuestFile(const GuestFighter& guest, std::string_view name) {
    return host::readFile(guest.folder() / name).value_or(std::vector<std::uint8_t>{});
}

std::istringstream openGuestText(const GuestFighter& guest, std::string_view name) {
    const auto bytes = host::readFile(guest.folder() / name);
    std::istringstream text;
    if (!bytes) {
        text.setstate(std::ios::failbit);
        return text;
    }
    std::string lines(bytes->begin(), bytes->end());
    std::erase(lines, '\r');  // some editors end a line with it
    text.str(std::move(lines));
    return text;
}

std::vector<GuestFighter> guestFighters() {
    // Their ids, and the place in the fighter file; empty for a folder.
    std::map<std::string, std::filesystem::path> found;
    for (const FighterPackage& package : fighterPackages().ready) found.emplace(package.id, package.files());
    std::error_code ec;
    for (const auto& item : std::filesystem::directory_iterator(".", ec)) {
        const std::string name = item.path().filename().string();
        if (name.starts_with(kGuestFolders) && item.is_directory(ec))
            found.emplace(name.substr(kGuestFolders.size()), std::filesystem::path());
    }
    std::vector<GuestFighter> guests;
    if (const auto yuri = found.find(std::string(kYuriId)); yuri != found.end()) {
        guests.push_back({.packaged = yuri->second});
        found.erase(yuri);
    }
    for (const auto& [id, packaged] : found) {
        if (std::optional<GuestFighter> guest = readGuestAbout(id, packaged)) guests.push_back(std::move(*guest));
    }
    return guests;
}

std::optional<GuestFighter> chooseGuest(std::span<const GuestFighter> guests, std::string_view id) {
    if (guests.empty()) return std::nullopt;
    const auto wanted = std::ranges::find(guests, id, &GuestFighter::id);
    return wanted == guests.end() ? guests.front() : *wanted;
}

bool hasHairModel(const GuestFighter& guest) {
    return host::pathKind(guest.folder() / kHairShape) != host::PathKind::Missing;
}

std::uint32_t startTablesNumber(const GuestFighter& guest) {
    uLong number = crc32(0, nullptr, 0);
    for (const std::string& name : fileNames(guest)) {
        if (!readAtStart(std::string_view(name).substr(name.rfind('.') + 1))) continue;
        const std::vector<std::uint8_t> bytes = readGuestFile(guest, name);
        number = crc32(number, bytes.data(), static_cast<uInt>(bytes.size()));
    }
    return static_cast<std::uint32_t>(number);
}

// Why the files of two guests cannot all be in the game's list, which takes `places` of them; empty when they can.
static std::string whyNotTogether(const GuestFighter& first, const GuestFighter& second, std::size_t places) {
    std::vector<std::string> names = addedNames(first, false);
    std::ranges::move(addedNames(second, true), std::back_inserter(names));
    if (names.size() > places)
        return std::format("they add {} files to the game's list, which has room for {}", names.size(), places);
    std::ranges::sort(names, {}, archiveNameHash);
    const auto twice = std::ranges::adjacent_find(names, {}, archiveNameHash);
    return twice == names.end() ? std::string() : std::format("both of them add a file {}", *twice);
}

std::vector<GuestFighter> guestsOfRun(std::span<const GuestFighter> guests, const GuestFighter& chosen,
                                      std::size_t places) {
    for (const GuestFighter& second : guests) {
        const auto first = std::ranges::find(guests, second.with, &GuestFighter::id);
        if (second.with.empty() || first == guests.end() || first->id == second.id) continue;
        if (chosen.id != first->id && chosen.id != second.id) continue;
        if (startTablesNumber(*first) != second.with_tables) {
            logWarn("VERSUS: the tables of {} were made from other ones than {} has now, so only {} is in this run",
                    second.name, first->name, chosen.name);
            continue;
        }
        if (const std::string why = whyNotTogether(*first, second, places); !why.empty()) {
            logWarn("VERSUS: {} and {} do not fit together: {}. Only {} is in this run", first->name, second.name, why,
                    chosen.name);
            continue;
        }
        return {*first, second};
    }
    return {chosen};
}

static std::vector<GuestFighter>& guestsOfThisRun() {
    // The same ones for the whole run: the game reads some of the files only once, at its start.
    static std::vector<GuestFighter> loaded = [] {
        std::string id;
        if (const char* given = std::getenv(kGuestVariable))  // NOLINT(concurrency-mt-unsafe): only read
            id = given;
        else
            std::ifstream(kGuestChoice) >> id;
        const std::vector<GuestFighter> guests = guestFighters();
        std::vector<GuestFighter> here = guestsOfRun(guests, chooseGuest(guests, id).value_or(GuestFighter{}));
        if (guests.size() > 1) {
            logInfo("VERSUS: {} guests, this run has {}{}", guests.size(), here[0].name,
                    here.size() > 1 ? " and " + here[1].name : "");
        }
        return here;
    }();
    return loaded;
}

std::span<const GuestFighter> loadedGuests() { return guestsOfThisRun(); }

const GuestFighter& guestFighter(std::size_t guest) {
    const std::vector<GuestFighter>& loaded = guestsOfThisRun();
    return loaded[guest < loaded.size() ? guest : 0];
}

void setGuestFighters(std::vector<GuestFighter> guests) {
    if (!guests.empty() && guests.size() <= kMostGuests) guestsOfThisRun() = std::move(guests);
}

void forgetGuestFiles() {
    const std::lock_guard lock(g_mutex);
    g_loaded = false;
    g_active = false;
    g_files.clear();
    g_pictures.clear();
    g_load_lists.clear();
    g_indexes.clear();
}

bool chooseGuestForNextStart(std::string_view id) {
    std::ofstream file(kGuestChoice, std::ios::trunc);
    file << id << '\n';
    file.close();
    return !file.fail();
}

std::uint32_t archiveNameHash(std::string_view name) {
    std::uint32_t hash = 0;
    for (const char c : name) {
        const char upper = c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
        hash ^= static_cast<std::uint8_t>(upper) + 0x9e3779b9u + (hash << 6) + (hash >> 2);
    }
    return hash;
}

// Gives the files the archive does not have an entry each. The index has no room for more, so they take the entries of
// texts the game never reads. Returns how many such entries there are, or why it cannot be done; the index is as it
// was then.
static std::expected<std::size_t, std::string> addFiles(std::span<std::uint8_t> index, std::uint32_t count,
                                                       std::size_t records) {
    std::vector<const Replacement*> added;
    std::unordered_map<std::uint32_t, const Replacement*> new_hashes;
    for (const Replacement& file : g_files) {
        if (!file.added) continue;
        if (file.extension.size() > kExtensionBytes)
            return std::unexpected(std::format("the ending of {} is too long", file.name));
        if (!new_hashes.emplace(file.hash, &file).second)
            return std::unexpected(std::format("there are two files {}", file.name));
        added.push_back(&file);
    }
    struct Slot {
        std::uint32_t hash = 0;
        std::uint32_t record = 0;
    };
    std::vector<Slot> slots(count);
    std::vector<std::size_t> unused;
    const auto recordOf = [&](const Slot& slot) { return records + std::size_t{slot.record} * kFileRecord; };
    for (std::size_t i = 0; i < slots.size(); ++i) {
        const std::uint8_t* at = index.data() + kSlotArray + i * kSlotBytes;
        slots[i] = {.hash = be32(at), .record = be32(at + 4)};
        if (const auto same = new_hashes.find(slots[i].hash); same != new_hashes.end())
            return std::unexpected(std::format("the game has a file {} already", same->second->name));
        const std::size_t record = recordOf(slots[i]);
        if (record + kFileRecord > index.size()) continue;
        const std::string_view extension(reinterpret_cast<const char*>(index.data()) + record + kExtensionAt,
                                         kExtensionBytes);
        if (startsWithOneOf(extension, kUnusedExtensions)) unused.push_back(i);
    }
    if (unused.size() < added.size()) {
        return std::unexpected(
                std::format("{} files to add, and the game's list has room for {}", added.size(), unused.size()));
    }
    if (added.empty()) return unused.size();
    for (std::size_t i = 0; i < added.size(); ++i) {
        const Replacement& file = *added[i];
        Slot& slot = slots[unused[i]];
        slot.hash = file.hash;
        std::uint8_t* record = index.data() + recordOf(slot);
        putBe64(record, file.bytes.size());
        putBe64(record + 8, file.bytes.size());
        putBe64(record + 16, file.offset);
        putBe32(record + kHashAt, file.hash);
        std::memset(record + kExtensionAt, 0, kExtensionBytes);
        std::memcpy(record + kExtensionAt, file.extension.data(), file.extension.size());
    }
    std::ranges::sort(slots, {}, &Slot::hash);
    for (std::size_t i = 0; i < slots.size(); ++i) {
        std::uint8_t* at = index.data() + kSlotArray + i * kSlotBytes;
        putBe32(at, slots[i].hash);
        putBe32(at + 4, slots[i].record);
    }
    return unused.size();
}

static std::string namesOfGuests() {
    const std::span<const GuestFighter> guests = loadedGuests();
    return guests.size() == 1 ? guests[0].name : std::format("{} and {}", guests[0].name, guests[1].name);
}

void guestFighterOnHeaderRead(std::uint64_t offset, std::uint8_t* data, std::uint64_t size) {
    const std::size_t records = archiveRecordsAt({data, static_cast<std::size_t>(size)});
    if (offset != 0 || records == 0 || size < records) return;
    const std::uint32_t count = be32(data + 12);
    if (kSlotArray + std::uint64_t{count} * kSlotBytes > size) return;
    const std::lock_guard lock(g_mutex);
    loadFiles();
    if (g_files.empty()) return;
    const std::expected<std::size_t, std::string> places = addFiles({data, static_cast<std::size_t>(size)}, count, records);
    if (!places) {
        logWarn("VERSUS: {}: not to be picked: {}", namesOfGuests(), places.error());
        return;
    }
    std::unordered_map<std::uint32_t, const Replacement*> by_hash;
    for (const Replacement& file : g_files) {
        if (!file.added) by_hash.emplace(file.hash, &file);
    }
    std::vector<Entry> found;
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint8_t* slot = data + kSlotArray + std::size_t{i} * kSlotBytes;
        const auto match = by_hash.find(be32(slot));
        if (match == by_hash.end()) continue;
        const Replacement& file = *match->second;
        const std::uint64_t at = records + std::uint64_t{be32(slot + 4)} * kFileRecord;
        if (at + kFileRecord > size) continue;
        std::uint8_t* record = data + at;
        if (file.extension.size() > kExtensionBytes ||
            std::memcmp(record + kExtensionAt, file.extension.data(), file.extension.size()) != 0) {
            continue;
        }
        Entry entry;
        entry.record = record;
        std::memcpy(entry.own.data(), record, kPlaceBytes);
        putBe64(entry.yuri.data(), file.bytes.size());
        putBe64(entry.yuri.data() + 8, file.bytes.size());
        putBe64(entry.yuri.data() + 16, file.offset);
        if (file.at_start) entry.own = entry.yuri;
        found.push_back(entry);
    }
    if (found.size() != by_hash.size() || found.empty()) {
        logWarn("VERSUS: {}: {} of {} files have an index entry, not to be picked", namesOfGuests(), found.size(),
                by_hash.size());
        return;
    }
    if (g_indexes.empty()) {
        logInfo("VERSUS: {}: {} files added to the game's list, which has room for {}", namesOfGuests(),
                std::ranges::count(g_files, true, &Replacement::added), *places);
    }
    for (const Entry& entry : found) std::memcpy(entry.record, entry.own.data(), kPlaceBytes);
    // The game may read an index again into the same place.
    std::erase_if(g_indexes, [&](const std::vector<Entry>& index) { return index[0].record == found[0].record; });
    g_indexes.push_back(std::move(found));
}

std::optional<std::uint64_t> guestFighterRead(std::uint64_t offset, std::uint8_t* data, std::uint64_t size) {
    if (offset < kVirtualBase) return std::nullopt;
    const std::lock_guard lock(g_mutex);
    for (Replacement& file : g_files) {
        // The game may round a read up to the archive's alignment; the padding reads as zeros.
        const std::uint64_t padded = (file.bytes.size() + kAlign - 1) / kAlign * kAlign;
        if (offset < file.offset || offset >= file.offset + padded) continue;
        const std::uint64_t within = offset - file.offset;
        const std::uint64_t n = std::min(size, padded - within);
        const std::uint64_t real = within < file.bytes.size() ? std::min(n, file.bytes.size() - within) : 0;
        if (real != 0) std::memcpy(data, file.bytes.data() + within, static_cast<std::size_t>(real));
        std::memset(data + real, 0, static_cast<std::size_t>(n - real));
        if (!std::exchange(file.logged, true))
            logInfo("VERSUS: {}: {} served", guestFighter(file.guest).name, file.name);
        g_last_read = std::chrono::steady_clock::now();
        return n;
    }
    return std::nullopt;
}

bool yuriAvailable() {
    const std::lock_guard lock(g_mutex);
    return !g_indexes.empty();
}

bool setYuri(bool on) {
    const std::lock_guard lock(g_mutex);
    int changed = 0;
    for (const std::vector<Entry>& index : g_indexes) {
        // A copy the game has thrown away holds something else by now: leave that memory alone.
        const bool live = std::all_of(index.begin(), index.end(),
                                      [](const Entry& e) { return holds(e, e.own) || holds(e, e.yuri); });
        if (!live) continue;
        for (const Entry& e : index) std::memcpy(e.record, (on ? e.yuri : e.own).data(), kPlaceBytes);
        ++changed;
    }
    if (on && changed == 0) return false;
    if (g_active.exchange(on) != on)
        logInfo("VERSUS: {}'s files {} ({} index copies)", namesOfGuests(), on ? "in" : "out", changed);
    return true;
}

bool yuriActive() { return g_active.load(); }

bool yuriFilesIdle() {
    constexpr auto kIdle = std::chrono::seconds(3);
    const std::lock_guard lock(g_mutex);
    return !g_active.load() || !g_last_read || std::chrono::steady_clock::now() - *g_last_read >= kIdle;
}

std::size_t yuriFileSize(std::string_view name) {
    const std::lock_guard lock(g_mutex);
    const auto file = std::ranges::find(g_files, archiveNameHash(name), &Replacement::hash);
    return file == g_files.end() ? 0 : file->bytes.size();
}

bool soundBankHas(std::span<const std::uint8_t> bank, std::string_view label) {
    // At 16 "EHBP", how many labels there are, and the hash of each.
    constexpr std::string_view kLabels = "EHBP";
    constexpr std::size_t kLabelsAt = 16;
    constexpr std::size_t kFirstLabel = kLabelsAt + 8;
    if (bank.size() < kFirstLabel) return false;
    if (std::memcmp(bank.data() + kLabelsAt, kLabels.data(), kLabels.size()) != 0) return false;
    const std::uint32_t wanted = archiveNameHash(label);
    const std::size_t count = std::min<std::size_t>(be32(bank.data() + kLabelsAt + 4), (bank.size() - kFirstLabel) / 4);
    for (std::size_t i = 0; i < count; ++i) {
        if (be32(bank.data() + kFirstLabel + i * 4) == wanted) return true;
    }
    return false;
}

bool guestHasSound(std::string_view label) {
    const std::lock_guard lock(g_mutex);
    const auto file = std::ranges::find(g_files, archiveNameHash("STC_BTL.TSDSE3"), &Replacement::hash);
    return file != g_files.end() && soundBankHas(file->bytes, label);
}

// Caller holds g_mutex.
static void exchangePictures(std::span<std::uint8_t> video, bool on, const GameFileReader& read_game_file,
                             std::size_t guest) {
    for (Picture& picture : g_pictures) {
        // Never exchanged: nothing to put back.
        if (picture.guest != guest || (!on && !picture.place)) continue;
        if (picture.own.empty()) {
            picture.own = read_game_file(picture.hash).value_or(std::vector<std::uint8_t>{});
            if (picture.own.empty() || picture.own.size() != picture.yuri.size()) {
                logWarn("VERSUS: {}: {} does not have the size of the game's own ({} and {} bytes)",
                        guestFighter(guest).name, picture.name, picture.yuri.size(), picture.own.size());
                picture.own.clear();
                continue;
            }
        }
        const auto there = [&](const std::vector<std::uint8_t>& bytes) {
            return picture.place && *picture.place + bytes.size() <= video.size() &&
                   std::memcmp(video.data() + *picture.place, bytes.data(), bytes.size()) == 0;
        };
        const std::vector<std::uint8_t>& from = on ? picture.own : picture.yuri;
        const std::vector<std::uint8_t>& to = on ? picture.yuri : picture.own;
        if (there(to)) continue;
        if (!there(from)) {
            // The game may have loaded its own again, somewhere else.
            picture.place = on ? findPicture(video, from) : std::nullopt;
            if (!picture.place) {
                if (on)
                    logWarn("VERSUS: {}: the game's own {} is not in video memory", guestFighter(guest).name,
                            picture.name);
                continue;
            }
        }
        std::memcpy(video.data() + *picture.place, to.data(), to.size());
        logInfo("VERSUS: {}: {} {} (video memory {:#x})", guestFighter(guest).name, picture.name, on ? "in" : "out",
                *picture.place);
    }
}

void setYuriPictures(std::span<std::uint8_t> video, bool on, const GameFileReader& read_game_file, std::size_t guest) {
    const std::lock_guard lock(g_mutex);
    // Two guests have the same pictures of the game to stand in for, so one's go out before the other's come in.
    for (std::size_t other = 0; other < loadedGuests().size(); ++other) {
        if (other != guest) exchangePictures(video, false, read_game_file, other);
    }
    exchangePictures(video, on, read_game_file, guest);
}

static std::map<std::uint32_t, AirHit> readYuriAirHits(std::size_t guest) {
    std::map<std::uint32_t, AirHit> hits;
    std::istringstream file = openGuestText(guestFighter(guest), kYuriAirHits);
    std::string text;
    while (std::getline(file, text)) {
        std::istringstream line(text);
        std::uint32_t record = 0;
        AirHit hit;
        if (!(line >> std::hex >> record >> std::dec >> hit.push >> hit.lift)) continue;
        for (std::string word; line >> word;) {
            std::istringstream number(word);
            constexpr std::string_view kLevel = "level=";
            if (word.starts_with(kLevel)) {
                AirHit::Level level;
                char between = 0;
                std::istringstream numbers(word.substr(kLevel.size()));
                if (numbers >> level.height >> between >> level.frames && between == ':' && level.frames != 0)
                    hit.level = level;
            } else if (word == "air")
                hit.only_in_air = true;
            else if (word == "standing")
                hit.not_lying = true;
            else if (float height = 0.0f; number >> height)
                hit.draws_to = height;
        }
        hits[record] = hit;
    }
    return hits;
}

std::vector<YuriArte> readYuriArtes(std::size_t guest) {
    std::vector<YuriArte> artes;
    std::istringstream file = openGuestText(guestFighter(guest), kYuriArtes);
    std::string text;
    while (std::getline(file, text)) {
        std::istringstream line(text);
        std::uint32_t attack = 0;
        std::uint32_t slot = 0;
        if (!(line >> std::hex >> attack >> std::dec >> slot)) continue;
        if (attack == 0 || attack > 0xffff || slot > kYuriArteOnNoButton) continue;
        YuriArte arte{.attack = static_cast<std::uint16_t>(attack), .slot = static_cast<std::uint8_t>(slot)};
        std::string word;
        while (line >> word) {
            const std::size_t equals = word.find('=');
            if (equals == std::string::npos) {
                arte.name += (arte.name.empty() ? "" : " ") + word;
                continue;
            }
            std::uint32_t value = 0;
            const char* end = word.data() + word.size();
            const std::string_view key = std::string_view(word).substr(0, equals);
            if (key == "command") arte.command = commandFromText(std::string_view(word).substr(equals + 1));
            const int digits = key == "of" ? 16 : 10;
            if (std::from_chars(word.data() + equals + 1, end, value, digits).ptr != end) continue;
            if (key == "tp") arte.tp = value;
            if (key == "element") arte.element = value;
            if (key == "air") arte.air = value != 0;
            if (key == "weapon") arte.weapon = value;
            if (key == "range") arte.range = value;
            if (key == "stun") arte.stuns = value != 0;
            if (key == "chase" && value <= 3u) arte.chase = static_cast<ChaseMove>(value);
            if (key == "burst" && value >= 1u && value <= kBurstElements) arte.burst = static_cast<BurstElement>(value);
            if (key == "mystic") arte.mystic = value != 0;
            if (key == "of" && value != 0) arte.altered_from.push_back(static_cast<std::uint16_t>(value));
        }
        if (!arte.name.empty()) artes.push_back(std::move(arte));
    }
    return artes;
}

const YuriArte* alteredVersionOf(std::span<const YuriArte> artes, std::uint32_t attack) {
    const auto altered = std::ranges::find_if(
            artes, [&](const YuriArte& arte) { return std::ranges::contains(arte.altered_from, attack); });
    return altered == artes.end() ? nullptr : &*altered;
}

std::vector<YuriSword> readYuriSwords(std::size_t guest) {
    std::vector<YuriSword> swords;
    std::istringstream file = openGuestText(guestFighter(guest), kYuriSwords);
    std::string text;
    while (std::getline(file, text)) {
        std::istringstream line(text);
        YuriSword sword;
        if (!(line >> sword.number) || sword.number < kFirstSword || sword.number > kLastSword) continue;
        std::string word;
        while (line >> word) sword.name += (sword.name.empty() ? "" : " ") + word;
        if (!sword.name.empty()) swords.push_back(std::move(sword));
    }
    return swords;
}

std::string yuriSwordModel(std::uint32_t number) { return std::format("WPN_SWO_{:03}_RUT", number); }

namespace {

// The game's tables of the fighters, the artes and the attack lists: each is a list of addresses by number. The struct
// that leads to them is a variable of the program, so its address is below the heap's.
constexpr std::uint32_t kTables = 0x010cf2b4u;
constexpr std::uint32_t kFighterRows = 4u;
constexpr std::uint32_t kArteRows = 8u;
constexpr std::uint32_t kAttackLists = 12u;
constexpr std::uint32_t kLudger = 9u;

// In all of them a text or a list is given as its distance from the word that leads to it. These are those words.
constexpr std::size_t kArteRowWords = 28;
constexpr std::array<std::size_t, 6> kArteRowLinks{1, 21, 23, 25, 26, 27};
constexpr std::size_t kScriptWord = 1;      // the name of the arte's script
constexpr std::size_t kFirstTextWord = 25;  // the keys of its name, its second name and its description
constexpr std::size_t kFighterRowWords = 122;
constexpr std::array<std::size_t, 28> kFighterRowLinks{2,  4,  5,  6,  7,  9,  11, 12, 13, 14, 23,  33,  35,  37,
                                                       39, 41, 43, 45, 47, 49, 51, 71, 78, 83, 117, 119, 120, 121};
constexpr std::size_t kMotionListWord = 6;
constexpr std::size_t kSwordTrailWord = 9;
constexpr std::size_t kSpeedsWord =
        37;  // how fast the fighter runs, a float for each weapon; the word before counts them
constexpr std::size_t kFighterNameWord = 120;
constexpr std::size_t kListRowWords = 6;
constexpr std::array<std::size_t, 3> kListRowLinks{1, 2, 4};
constexpr std::size_t kListWord = 2;  // followed by the number of its entries
constexpr std::size_t kListEntryWords = 5;
constexpr std::size_t kListEntryLink = 3;
constexpr std::uint32_t kMostAttacks = 256;

bool onHeap(std::uint32_t address) { return address >= 0x30000000u && address < 0x3ff00000u; }

// A row of one of the tables with its links worked out, on its way to another place.
struct Row {
    std::vector<std::uint32_t> words;
    std::map<std::size_t, std::uint32_t> links;  // word -> the address it leads to
};

Row readRow(const std::uint8_t* base, std::uint32_t address, std::size_t words, std::span<const std::size_t> links) {
    Row row;
    for (std::size_t i = 0; i < words; ++i)
        row.words.push_back(tox2Read32(base, address + static_cast<std::uint32_t>(i) * 4u));
    for (const std::size_t link : links) {
        if (row.words[link] != 0u) row.links[link] = address + static_cast<std::uint32_t>(link) * 4u + row.words[link];
    }
    return row;
}

// Fills the memory set aside for a guest's rows, front to back. The same rows always come out the same.
class TableWriter {
public:
    TableWriter(std::uint8_t* base, std::uint32_t begin) : base_(base), next_(begin), end_(begin + kYuriTablesBytes) {}

    bool full() const { return full_; }

    std::uint32_t room(std::size_t words) {
        const auto bytes = static_cast<std::uint32_t>(words * 4u);
        if (full_ || bytes > end_ - next_) {
            full_ = true;
            return 0u;
        }
        return std::exchange(next_, next_ + bytes);
    }

    std::uint32_t text(const std::string& value) {
        const auto [known, added] = texts_.try_emplace(value, 0u);
        if (added) {
            known->second = room(value.size() / 4u + 1u);
            if (!full_) std::memcpy(base_ + known->second, value.c_str(), value.size() + 1u);
        }
        return known->second;
    }

    void write(std::uint32_t address, const Row& row) {
        if (full_) return;
        for (std::size_t i = 0; i < row.words.size(); ++i) {
            const std::uint32_t field = address + static_cast<std::uint32_t>(i) * 4u;
            const auto link = row.links.find(i);
            tox2Write32(base_, field, link == row.links.end() ? row.words[i] : link->second - field);
        }
    }

private:
    std::uint8_t* base_;
    std::uint32_t next_;
    std::uint32_t end_;
    bool full_ = false;
    std::unordered_map<std::string, std::uint32_t> texts_;
};

// What kYuriArtes says about an arte, in the arte's row.
void putArte(Row& row, const YuriArte& arte) {
    constexpr std::size_t kWeaponWord = 3;
    constexpr std::size_t kGroundWord = 5;  // with the next one: 0, 0 on the ground only; 2, 100 in the air too
    constexpr std::size_t kElementWord = 7;
    constexpr std::size_t kNoElementWord = 8;
    constexpr std::uint32_t kNoElement = 64;
    constexpr std::size_t kTpWord = 12;
    constexpr std::size_t kRangeWord = 15;  // the run-up ends at this distance (a float)
    constexpr std::size_t kNoRunWord = 16;  // set for an arte that starts where he stands
    // Some of the artes his are made from are special with Ludger: an arcane arte, a charged hammer arte, one that may
    // start while he is being hit. His are plain artes: the kind, the special kind (two words), the flags, and a factor
    // that is 2.0 for the first arte of the linked ones.
    constexpr std::array<std::pair<std::size_t, std::uint32_t>, 5> kPlainArte{
            {{2, 2u}, {9, 0u}, {10, 0u}, {11, 0u}, {14, 0x3f800000u}}};
    for (const auto& [word, value] : kPlainArte) row.words[word] = value;
    if (arte.weapon) row.words[kWeaponWord] = *arte.weapon;
    if (arte.tp) row.words[kTpWord] = *arte.tp;
    if (arte.range) {
        row.words[kRangeWord] = std::bit_cast<std::uint32_t>(static_cast<float>(*arte.range));
        row.words[kNoRunWord] = 0u;
    }
    if (arte.chase != ChaseMove::None) {
        constexpr std::size_t kKindWord = 2;
        constexpr std::uint32_t kStrongAttack = 1;
        constexpr std::uint32_t kYes = 0x01000000;
        // No arte: the game shows the name of every arte that starts, and stops at one without a name.
        row.words[kKindWord] = kStrongAttack;
        row.words[kRangeWord] = 0u;
        row.words[kNoRunWord] = kYes;
    }
    if (arte.element) {
        row.words[kElementWord] = *arte.element;
        row.words[kNoElementWord] = *arte.element == 0u ? kNoElement : 0u;
    }
    if (arte.air) {
        row.words[kGroundWord] = *arte.air ? 2u : 0u;
        row.words[kGroundWord + 1u] = *arte.air ? 100u : 0u;
    }
}

constexpr std::size_t kDirectionsWord = 1;  // of an entry in the attack list, a bit for each

// One of the normals of a guest with strings of their own, in its row and its entry in the attack list. Which of them
// comes next is up to nextOwnNormal(), so what the game itself goes by is taken out: the direction and the order within
// a pair.
void putOwnNormal(Row& row, Row& entry, OwnNormal normal, const GuestFighter& guest) {
    constexpr std::uint32_t kEveryDirection = 0xf;
    constexpr std::size_t kWeaponWord = 3;
    constexpr std::size_t kPairWord = 4;  // 1 the first, 2 the second
    constexpr std::size_t kGroundWord = 5;
    constexpr std::uint32_t kInTheAir = 1;
    constexpr std::size_t kBlowWord = 8;
    constexpr std::uint32_t kSlash = 0x40;
    constexpr std::size_t kRangeWord = 15;  // the run-up ends at this distance (a float); 0 without one
    entry.words[kDirectionsWord] = kEveryDirection;
    row.words[kWeaponWord] = 0u;
    row.words[kPairWord] = 0u;
    row.words[kBlowWord] = kSlash;
    if (isAirNormal(normal)) {
        row.words[kGroundWord] = kInTheAir;
        row.words[kRangeWord] = 0u;
    } else if (guest.normals_range) {
        row.words[kRangeWord] = std::bit_cast<std::uint32_t>(*guest.normals_range);
    }
}

void giveYuriHisSpeed(const std::uint8_t* base, TableWriter& writer, Row& fighter, const GuestFighter& guest) {
    const std::optional<float> run = guest.run;
    if (!run) return;
    constexpr std::uint32_t kMostWeapons = 16;
    const auto link = fighter.links.find(kSpeedsWord);
    const std::uint32_t weapons = fighter.words[kSpeedsWord - 1u];
    if (link == fighter.links.end() || weapons == 0u || weapons > kMostWeapons) return;
    Row speeds = readRow(base, link->second, weapons, {});
    speeds.words[0] = std::bit_cast<std::uint32_t>(*run);  // he holds only the first weapon, the swords
    link->second = writer.room(weapons);
    writer.write(link->second, speeds);
}

// Makes a guest's rows next to Ludger's and puts those of the artes under the guest's numbers. Caller holds g_mutex.
bool makeTables(std::uint8_t* base, std::size_t guest_place, const std::vector<YuriArte>& artes, bool texts) {
    const GuestFighter& guest = guestFighter(guest_place);
    const std::uint32_t tables = tox2Read32(base, kTables);
    const std::uint32_t rows = tables != 0u ? tox2Read32(base, tables + kArteRows) : 0u;
    const std::uint32_t fighters = tables != 0u ? tox2Read32(base, tables + kFighterRows) : 0u;
    const std::uint32_t lists = tables != 0u ? tox2Read32(base, tables + kAttackLists) : 0u;
    const std::uint32_t room = g_tables_place.load();
    if (!onHeap(rows) || !onHeap(fighters) || !onHeap(lists) || room == 0u) {
        logWarn("VERSUS: {}: the game's tables are not there ({:#x} {:#x} {:#x} {:#x}, room at {:#x})", guest.name,
                tables, fighters, rows, lists, room);
        return false;
    }
    const std::uint32_t place = room + static_cast<std::uint32_t>(guest_place) * kYuriTablesBytes;
    const std::uint32_t own_fighter = tox2Read32(base, fighters + kLudger * 4u);
    const std::uint32_t own_list = tox2Read32(base, lists + kLudger * 4u);
    if (!onHeap(own_fighter) || !onHeap(own_list) || tox2Read32(base, own_fighter) != kLudger ||
        tox2Read32(base, own_list) != kLudger) {
        logWarn("VERSUS: {}: Ludger's rows are not there ({:#x} {:#x})", guest.name, own_fighter, own_list);
        return false;
    }
    TableWriter writer(base, place);
    const auto textAt = [base](std::uint32_t address) {
        return std::string(reinterpret_cast<const char*>(base) + address);
    };
    const auto hasFile = [guest_place](const std::string& name) {
        return std::ranges::any_of(g_files, [&](const Replacement& file) {
            return file.guest == guest_place && file.added && file.name.size() > name.size() &&
                   file.name.starts_with(name) && file.name[name.size()] == '.';
        });
    };
    // Points the link at the guest's own text or file name, when there is one.
    const auto rename = [&](Row& row, std::size_t word, bool there) {
        const auto link = row.links.find(word);
        if (link == row.links.end()) return;
        const std::string own = withTag(textAt(link->second), guest);
        if (there || hasFile(own)) link->second = writer.text(own);
    };

    Row fighter = readRow(base, own_fighter, kFighterRowWords, kFighterRowLinks);
    rename(fighter, kMotionListWord, false);
    rename(fighter, kSwordTrailWord, false);
    rename(fighter, kFighterNameWord, texts);
    giveYuriHisSpeed(base, writer, fighter, guest);
    const std::uint32_t fighter_row = writer.room(kFighterRowWords);
    writer.write(fighter_row, fighter);

    Row list = readRow(base, own_list, kListRowWords, kListRowLinks);
    const std::uint32_t entries = list.words[kListWord + 1u];
    if (!list.links.contains(kListWord) || entries > kMostAttacks) {
        logWarn("VERSUS: {}: {} attacks in Ludger's list", guest.name, entries);
        return false;
    }
    const std::uint32_t own_entries = list.links[kListWord];
    const std::uint32_t list_row = writer.room(kListRowWords);
    const std::uint32_t new_entries = writer.room(entries * kListEntryWords);
    list.links[kListWord] = new_entries;
    writer.write(list_row, list);
    constexpr std::array<std::size_t, 1> kEntryLinks{kListEntryLink};
    constexpr auto kEntryBytes = static_cast<std::uint32_t>(kListEntryWords * 4u);
    std::vector<std::pair<std::uint32_t, std::uint32_t>> made;  // his number, its row
    for (std::uint32_t i = 0; i < entries; ++i) {
        Row entry = readRow(base, own_entries + i * kEntryBytes, kListEntryWords, kEntryLinks);
        const std::uint32_t attack = entry.words[0];
        const std::uint32_t number = yuriNumber(attack, guest.numbers);
        const std::uint32_t own_row = attack < number ? tox2Read32(base, rows + attack * 4u) : 0u;
        // The attacks every fighter has keep their numbers.
        if (onHeap(own_row) && tox2Read32(base, own_row) == attack) {
            const std::uint32_t taken = tox2Read32(base, rows + number * 4u);
            if (taken != 0u && (taken < place || taken >= place + kYuriTablesBytes)) {
                logWarn("VERSUS: {}: the game has an arte {:#x} of its own", guest.name, number);
                return false;
            }
            Row row = readRow(base, own_row, kArteRowWords, kArteRowLinks);
            row.words[0] = number;
            entry.words[0] = number;
            const auto arte = std::ranges::find(artes, attack, &YuriArte::attack);
            const bool chase_move = arte != artes.end() && arte->chase != ChaseMove::None;
            if (arte != artes.end()) putArte(row, *arte);
            if (chase_move) entry.words[kDirectionsWord] = 0u;  // no press of the attack button brings it
            if (const auto normal = guest.own_normals ? ownNormal(attack) : std::nullopt)
                putOwnNormal(row, entry, *normal, guest);
            rename(row, kScriptWord, false);
            for (std::size_t word = kFirstTextWord; word < kArteRowWords; ++word)
                rename(row, word, texts && arte != artes.end() && !chase_move);
            const std::uint32_t address = writer.room(kArteRowWords);
            writer.write(address, row);
            made.emplace_back(number, address);
        }
        writer.write(new_entries + i * kEntryBytes, entry);
    }
    if (writer.full()) {
        logWarn("VERSUS: {}: the rows do not fit in {:#x} bytes", guest.name, kYuriTablesBytes);
        return false;
    }
    for (const auto& [number, address] : made) tox2Write32(base, rows + number * 4u, address);
    g_rows[guest_place].fighter = fighter_row;
    g_rows[guest_place].attacks = list_row;
    logInfo("VERSUS: {}: {} own artes in the game's tables, {} texts", guest.name, made.size(), texts ? "own" : "no");
    return true;
}

// The guest at a party position, as in YuriPositions.
std::optional<std::size_t> guestAt(std::uint32_t position) {
    const std::uint8_t who = position < g_positions.size() ? g_positions[position].load() : std::uint8_t{0};
    return who == 0u ? std::nullopt : std::optional<std::size_t>(who - 1u);
}

// The arte with that number of one of the guests who fight; null when there is none. Caller holds g_mutex.
const YuriArte* fightingArte(std::uint32_t attack) {
    for (const InTheFight& guest : g_fight) {
        const auto arte = std::ranges::find(guest.artes, attack, &YuriArte::attack);
        if (arte != guest.artes.end()) return &*arte;
    }
    return nullptr;
}

const GuestFighter* ownerOf(std::uint32_t attack) {
    for (const GuestFighter& guest : loadedGuests()) {
        if (attack >= guest.numbers && isLudgerNumber(attack - guest.numbers)) return &guest;
    }
    return nullptr;
}

}  // namespace

bool isYuriNumber(std::uint32_t attack) { return ownerOf(attack) != nullptr; }

std::uint32_t ludgerNumber(std::uint32_t attack) {
    const GuestFighter* const owner = ownerOf(attack);
    return owner == nullptr ? attack : attack - owner->numbers;
}

bool foreignToGuest(std::size_t guest, std::uint32_t attack, std::uint32_t kind, std::uint32_t weapon) {
    constexpr std::uint32_t kStrongAttack = 1u;  // artes are above it
    constexpr std::uint32_t kSwords = 0u, kAnyWeapon = 0xffffffffu;
    if (attack == kWeaponChange || isLudgerNumber(attack)) return true;
    const GuestFighter* const owner = ownerOf(attack);
    if (owner == nullptr) return false;  // what every fighter has
    if (owner != &guestFighter(guest)) return true;
    const std::lock_guard lock(g_mutex);
    const std::vector<YuriArte>& artes = g_fight[guest < g_fight.size() ? guest : 0].artes;
    if (std::ranges::contains(artes, attack, &YuriArte::attack)) return false;
    // Without a list they have the artes of Ludger.
    return (weapon != kSwords && weapon != kAnyWeapon) || (kind > kStrongAttack && !artes.empty());
}

std::uint32_t yuriTablesRoom() {
    if (!yuriAvailable() || g_tables_place.load() != 0u) return 0u;
    return static_cast<std::uint32_t>(loadedGuests().size()) * kYuriTablesBytes;
}

void setYuriTablesPlace(std::uint32_t address) { g_tables_place = address; }

bool setYuriTables(std::uint8_t* base, const YuriPositions& positions, bool ludger_too) {
    const std::lock_guard lock(g_mutex);
    const std::span<const GuestFighter> guests = loadedGuests();
    g_fight = {};
    g_named = 0;
    for (std::atomic<std::uint8_t>& position : g_positions) position = 0;
    const bool texts = std::ranges::all_of(kTextTables, [&guests](const char* name) {
        return host::pathKind(guests.back().folder() / name) != host::PathKind::Missing;
    });
    for (std::size_t guest = 0; guest < guests.size(); ++guest) {
        if (!std::ranges::contains(positions, guest + 1u)) continue;
        std::vector<YuriArte> artes = readYuriArtes(guest);
        if (!makeTables(base, guest, artes, texts)) {
            for (InTheFight& fight : g_fight) fight.artes.clear();
            return false;
        }
        const auto own = [&](std::uint16_t attack) {
            return static_cast<std::uint16_t>(yuriNumber(attack, guests[guest].numbers));
        };
        for (YuriArte& arte : artes) {
            arte.attack = own(arte.attack);
            for (std::uint16_t& from : arte.altered_from) from = own(from);
        }
        g_fight[guest].artes = std::move(artes);
        g_fight[guest].air_hits = readYuriAirHits(guest);
        std::istringstream lines = openGuestText(guests[guest], kGuestLines);
        g_fight[guest].lines = readVoiceLines(lines);
        std::istringstream look = openGuestText(guests[guest], kSceneLook);
        g_fight[guest].look = readSceneLook(look);
        std::istringstream scene_file = openGuestText(guests[guest], kGuestScene);
        GuestScene scene = readGuestScene(scene_file);
        g_fight[guest].scene = scene.there() ? std::make_shared<const GuestScene>(std::move(scene)) : nullptr;
        std::istringstream camera = openGuestText(guests[guest], kGuestCamera);
        g_fight[guest].camera = camera ? std::make_shared<const GuestCamera>(readGuestCamera(camera)) : nullptr;
    }
    for (std::size_t i = 0; i < positions.size(); ++i) g_positions[i] = positions[i];
    if (texts && !ludger_too) g_named = positions[0] != 0u ? positions[0] : positions[1];
    return true;
}

std::uint32_t yuriFighterRow(std::uint32_t position) {
    const auto guest = guestAt(position);
    return guest ? g_rows[*guest].fighter.load() : 0u;
}

std::uint32_t yuriAttackList(std::uint32_t position) {
    const auto guest = guestAt(position);
    return guest ? g_rows[*guest].attacks.load() : 0u;
}

std::optional<std::size_t> guestOfRow(std::uint32_t row) {
    for (std::size_t guest = 0; row != 0u && guest < g_rows.size(); ++guest) {
        if (g_rows[guest].fighter.load() == row) return guest;
    }
    return std::nullopt;
}

bool isYuriFighterRow(std::uint32_t row) { return guestOfRow(row).has_value(); }

std::string yuriTextKey(std::string_view key) {
    const std::uint8_t named = g_named.load();
    if (named == 0u || std::ranges::find(kLudgerNames, key) == kLudgerNames.end()) return {};
    std::string own(key);
    return own.replace(own.find("_RUT"), 4, "_" + guestFighter(named - 1u).tag);
}

std::uint32_t yuriAlteredArte(std::uint32_t attack) {
    const std::lock_guard lock(g_mutex);
    for (const InTheFight& guest : g_fight) {
        if (const YuriArte* altered = alteredVersionOf(guest.artes, attack)) return altered->attack;
    }
    return 0u;
}

bool yuriArteAltered(std::uint32_t attack) {
    const std::lock_guard lock(g_mutex);
    const YuriArte* const arte = fightingArte(attack);
    return arte != nullptr && !arte->altered_from.empty();
}

std::optional<AirHit> yuriAirHit(std::uint32_t record) {
    const std::lock_guard lock(g_mutex);
    for (const InTheFight& guest : g_fight) {
        if (const auto hit = guest.air_hits.find(record); hit != guest.air_hits.end()) return hit->second;
    }
    return std::nullopt;
}

bool guestHasLines(std::size_t guest) {
    const std::lock_guard lock(g_mutex);
    return guest < g_fight.size() && !g_fight[guest].lines.empty();
}

std::optional<VoiceLine> guestLineNow(std::size_t guest, Speech& speech, std::uint32_t attack, std::uint32_t motion,
                                      float time, std::uint32_t draw) {
    const std::lock_guard lock(g_mutex);
    if (guest >= g_fight.size()) return std::nullopt;
    return speech.frame(g_fight[guest].lines, attack, motion, time, draw);
}

PictureLook guestLookNow(std::size_t guest, SceneLook& look, std::uint32_t motion, float time) {
    const std::lock_guard lock(g_mutex);
    return guest < g_fight.size() ? look.frame(g_fight[guest].look, motion, time) : PictureLook{};
}

std::uint32_t guestChaseMove(ChaseMove move, std::size_t guest) {
    const std::lock_guard lock(g_mutex);
    const auto numberOf = [guest](ChaseMove wanted) {
        const std::vector<YuriArte>& artes = g_fight[guest].artes;
        const auto arte = std::ranges::find(artes, wanted, &YuriArte::chase);
        return arte == artes.end() ? 0u : std::uint32_t{arte->attack};
    };
    const std::uint32_t warp = numberOf(ChaseMove::Warp), finisher = numberOf(ChaseMove::Finisher);
    if (warp == 0u || finisher == 0u) return 0u;
    return move == ChaseMove::None ? 0u : numberOf(move);
}

std::uint32_t yuriBurst(BurstElement element) {
    const std::lock_guard lock(g_mutex);
    std::uint32_t plain = 0;
    for (const InTheFight& guest : g_fight) {
        for (const YuriArte& arte : guest.artes) {
            if (arte.burst == element) return arte.attack;
            if (arte.burst == BurstElement::Plain) plain = arte.attack;
        }
    }
    return plain;
}

bool isYuriBurst(std::uint32_t attack) {
    const std::lock_guard lock(g_mutex);
    const YuriArte* const arte = fightingArte(attack);
    return arte != nullptr && arte->burst.has_value();
}

std::uint32_t guestMystic(std::size_t guest) {
    const std::lock_guard lock(g_mutex);
    if (guest >= g_fight.size()) return 0u;
    const std::vector<YuriArte>& artes = g_fight[guest].artes;
    const auto arte = std::ranges::find(artes, true, &YuriArte::mystic);
    return arte == artes.end() ? 0u : arte->attack;
}

std::shared_ptr<const GuestScene> guestScene(std::size_t guest) {
    const std::lock_guard lock(g_mutex);
    return guest < g_fight.size() ? g_fight[guest].scene : nullptr;
}

std::shared_ptr<const GuestCamera> guestCamera(std::size_t guest) {
    const std::lock_guard lock(g_mutex);
    return guest < g_fight.size() ? g_fight[guest].camera : nullptr;
}

bool isGuestMystic(std::uint32_t attack) {
    const std::lock_guard lock(g_mutex);
    const YuriArte* const arte = fightingArte(attack);
    return arte != nullptr && arte->mystic;
}

bool yuriArteStuns(std::uint32_t attack) {
    const std::lock_guard lock(g_mutex);
    const YuriArte* const arte = fightingArte(attack);
    return arte == nullptr || arte->stuns;
}

}  // namespace tox2
