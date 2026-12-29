#include "overlay/online_identity.h"

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string_view>
#include <system_error>

#include "core/fighter_packages.h"
#include "core/game_archive.h"
#include "core/game_faces.h"
#include "core/guest_dump.h"
#include "core/guest_fighter.h"
#include "core/host_file.h"
#include "core/load_list.h"
#include "core/log.h"
#include "core/packed_bytes.h"
#include "overlay/source_number.h"

namespace tox2 {

namespace {

// FNV-1a, 64 bits.
class Hash {
public:
    void add(std::span<const char> bytes) {
        for (const char byte : bytes) value_ = (value_ ^ static_cast<std::uint8_t>(byte)) * 0x100000001b3ull;
    }
    void add(std::uint64_t number) {
        std::array<char, 8> bytes{};
        for (std::size_t i = 0; i < bytes.size(); ++i) bytes[i] = static_cast<char>(number >> (8 * i));
        add(bytes);
    }
    // With its length, so that "ab", "c" is not the same as "a", "bc".
    void addText(std::string_view text) {
        add(text.size());
        add(std::span<const char>(text));
    }
    std::uint64_t value() const { return value_; }

private:
    std::uint64_t value_ = 0xcbf29ce484222325ull;
};

void addFile(Hash& hash, const std::filesystem::path& path, std::string_view name) {
    hash.addText(name);
    auto file = host::File::open(path, true, false, host::OpenMode::OpenExisting);
    if (!file) {
        hash.add(std::uint64_t{0});
        return;
    }
    hash.add(std::uint64_t{1});
    // Git and editors change the line ends of a text file, which changes nothing for the game.
    const bool is_text = path.extension() == ".txt";
    constexpr std::size_t kBlock = 1 << 20;
    std::vector<char> buffer;
    std::uint64_t size = 0;
    for (bool more = true; more;) {
        buffer.resize(kBlock);
        const auto got = file->read(reinterpret_cast<std::uint8_t*>(buffer.data()), buffer.size());
        more = got && *got == buffer.size();
        buffer.resize(static_cast<std::size_t>(got.value_or(0)));
        if (is_text) std::erase(buffer, '\r');
        hash.add(std::span<const char>(buffer));
        size += buffer.size();
    }
    hash.add(size);
}

std::string nameOf(const std::filesystem::path& path) {
    const std::u8string name = path.generic_u8string();
    return {name.begin(), name.end()};
}

// The files in `folder` and the folders in it, by their paths below it. A fighter file has folders too (host_file.h).
void listFiles(const std::filesystem::path& folder, const std::string& inside, std::vector<std::string>& names) {
    const auto entries = host::listDirectory(folder);
    if (!entries) return;
    for (const host::DirectoryEntry& entry : *entries) {
        const std::filesystem::path name(std::u8string(entry.name.begin(), entry.name.end()));
        if (entry.is_dir)
            listFiles(folder / name, inside + entry.name + '/', names);
        else
            names.push_back(inside + entry.name);
    }
}

// The tables the game works a fight out from: fighters, artes and their hits, items, growth. A game with other ones
// comes to other results. They are read as the game stores them, so a patch that only changes texts makes no
// difference.
std::uint64_t readBattleTables() {
    Hash hash;
    GameArchive archive;
    const std::optional<std::filesystem::path> usrdir = gameUsrdir();
    if (!usrdir || !archive.openInstall(*usrdir)) return hash.value();
    for (const std::string_view kind : {"BTLDB", "DAT", "ITMDB"}) {
        for (const std::vector<std::uint8_t>& file : archive.readAll(kind)) {
            hash.add(file.size());
            hash.add(std::span(reinterpret_cast<const char*>(file.data()), file.size()));
        }
    }
    return hash.value();
}

// Reading them takes half a second, and they do not change while the game runs.
std::uint64_t battleTables() {
    static const std::uint64_t number = readBattleTables();
    return number;
}

// Every player builds a copy of their own, and two builds of the same sources are never the same file. So the sources
// stand for the program, not the file.
std::uint64_t programNumber() {
    Hash hash;
    hash.add(kSourceNumber);
    // Whether another kind of processor comes to the same results in every fight has never been tried.
#if defined(__x86_64__) || defined(_M_X64)
    hash.addText("x86-64");
#else
    hash.addText("not x86-64");
#endif
    return hash.value();
}

}  // namespace

std::uint64_t hashPaths(const std::vector<std::filesystem::path>& paths) {
    Hash hash;
    for (const std::filesystem::path& path : paths) {
        if (host::pathKind(path) != host::PathKind::Directory) {
            addFile(hash, path, nameOf(path.filename()));
            continue;
        }
        // Every system lists a folder in its own order.
        std::vector<std::string> names;
        listFiles(path, {}, names);
        // It decides when a picture is there and nothing in the fight, and a fighter's older folder has none.
        std::erase(names, kLoadList);
        std::ranges::sort(names);
        for (const std::string& name : names)
            addFile(hash, path / std::filesystem::path(std::u8string(name.begin(), name.end())), name);
        hash.add(names.size());
    }
    return hash.value();
}

OnlineIdentity readOnlineIdentity(const CostumeCatalog& costumes, std::vector<std::uint8_t> build) {
    OnlineIdentity identity{.program = programNumber(), .content = {}};
    logInfo("ONLINE: this program is {:016x}", identity.program);
    constexpr const char* kPadSites = "pvp-pad-sites.txt";
    identity.content.files.push_back({.name = kPadSites, .hash = hashPaths({kPadSites})});
    identity.content.files.push_back({.name = "the game's battle tables", .hash = battleTables()});
    for (const OnlineContent::File& file : identity.content.files) {
        logInfo("ONLINE: {}: {:016x}", file.name, file.hash);
    }
    Hash hash;
    for (const std::uint8_t byte : build) hash.add(std::array{static_cast<char>(byte)});
    identity.content.build = {.hash = hash.value(), .packed = packBytes(build)};
    logInfo("ONLINE: the Versus build is {:016x}, {} bytes packed", hash.value(), identity.content.build.packed.size());
    identity.content.costumes = costumes;
    // Only Yuri is offered online: another guest is on one PC alone, and so is what they can wear.
    for (std::size_t guest = 1; guest < kMostGuests; ++guest)
        identity.content.costumes[guestCostumeList(guest)].clear();
    if (yuriAvailable() && guestFighter().isYuri()) identity.content.yuri = hashPaths({guestFighter().folder()});
    logInfo("ONLINE: Yuri's files are {:016x}", identity.content.yuri);
    // Those of this run from a folder, and every fighter file, also one that is not in this run.
    std::vector<OnlineContent::Fighter>& fighters = identity.content.fighters;
    const auto add = [&fighters](const std::string& id, const std::string& name, const std::filesystem::path& files) {
        fighters.push_back({.id = archiveNameHash(id), .name = name, .hash = hashPaths({files})});
        logInfo("ONLINE: {}: {:016x}", name, fighters.back().hash);
    };
    for (const FighterPackage& fighter : fighterPackages().ready) add(fighter.id, fighter.name, fighter.files());
    for (const GuestFighter& guest : loadedGuests()) {
        if (yuriAvailable() && guest.packaged.empty()) add(guest.id, guest.name, guest.folder());
    }
    identity.content.roster = fighterPackages().roster;
    return identity;
}

}  // namespace tox2
