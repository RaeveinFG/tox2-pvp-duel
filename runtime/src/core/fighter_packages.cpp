#include "core/fighter_packages.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <expected>
#include <format>
#include <map>
#include <memory>
#include <set>
#include <system_error>
#include <utility>

#include <yyjson.h>

#include "core/disc_image.h"
#include "core/load_list.h"
#include "core/log.h"
#include "core/zip_file.h"
#include "crypto/host_crypto.h"

namespace tox2 {
namespace {

constexpr std::string_view kManifest = "manifest.json";
constexpr std::string_view kFiles = "bin/";
constexpr std::string_view kPacks = "hdd/";
constexpr std::int64_t kFormat = 1;
// Whose place a guest takes: Ludger's, by his number in the game (core/guest_fighter.h).
constexpr std::int64_t kLudger = 9;
// The numbers under which the game looks for costume packs.
constexpr std::uint32_t kFirstPack = 101;
constexpr std::uint32_t kLastPack = 200;
constexpr std::size_t kLongestId = 32;

FighterPackages g_packages;
std::string g_game_id;

char lowerAscii(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
std::string lower(std::string_view text) {
    std::string small(text);
    std::ranges::transform(small, small.begin(), lowerAscii);
    return small;
}

// The releases that Versus runs from, as players call them.
std::string copyName(std::string_view game_id) {
    if (game_id == "BLJS10188") return "the Japanese copy";
    if (game_id == "BLUS31397") return "the American copy";
    return std::string(game_id);
}

std::string hexText(std::span<const std::uint8_t> bytes) {
    std::string text;
    for (const std::uint8_t byte : bytes) text += std::format("{:02x}", byte);
    return text;
}

struct Manifest {
    std::string id;
    std::string name;
    std::string version;
    std::string game_id;
    std::string content;
};

std::expected<Manifest, std::string> readManifest(const std::vector<std::uint8_t>& bytes) {
    const std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> document(
            yyjson_read(reinterpret_cast<const char*>(bytes.data()), bytes.size(), 0), &yyjson_doc_free);
    const yyjson_val* const root = yyjson_doc_get_root(document.get());
    if (!yyjson_is_obj(root)) return std::unexpected("its manifest cannot be read");
    const auto text = [root](const char* key) {
        const yyjson_val* const value = yyjson_obj_get(root, key);
        return yyjson_is_str(value) ? std::string(yyjson_get_str(value), yyjson_get_len(value)) : std::string();
    };
    const auto number = [root](const char* key) {
        const yyjson_val* const value = yyjson_obj_get(root, key);
        return yyjson_is_int(value) ? yyjson_get_sint(value) : std::int64_t{-1};
    };
    if (number("format") != kFormat) return std::unexpected("it was made for another version of the game");
    if (number("base_slot_id") != kLudger) return std::unexpected("it takes a place this version does not have");
    Manifest manifest{.id = text("fighter_id"),
                      .name = text("display_name"),
                      .version = text("version"),
                      .game_id = text("game_id"),
                      .content = lower(text("content_sha256"))};
    // The id becomes a part of paths.
    const auto fits = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; };
    if (manifest.id.empty() || manifest.id.size() > kLongestId || !std::ranges::all_of(manifest.id, fits) ||
        manifest.name.empty())
        return std::unexpected("its manifest does not say who it is");
    return manifest;
}

// The number of the pack for "hdd/191/TLFILE.EDAT", 0 for a file of the fighter's own ("bin/artes.txt"). Nothing for
// any other name.
std::optional<std::uint32_t> packOf(std::string_view name) {
    const auto plain = [](std::string_view file) {
        return !file.empty() && !file.contains('/') && !file.contains(':') && !file.contains("..");
    };
    if (name.starts_with(kFiles)) return plain(name.substr(kFiles.size())) ? std::optional(0u) : std::nullopt;
    if (!name.starts_with(kPacks)) return std::nullopt;
    const std::string_view rest = name.substr(kPacks.size());
    const std::size_t slash = rest.find('/');
    if (slash == std::string_view::npos || !plain(rest.substr(slash + 1))) return std::nullopt;
    std::uint32_t number = 0;
    const char* const end = rest.data() + slash;
    const auto read = std::from_chars(rest.data(), end, number);
    if (read.ec != std::errc{} || read.ptr != end || number < kFirstPack || number > kLastPack) return std::nullopt;
    return number;
}

// The files and folders of a package on their way to core/disc_image.h.
class Tree {
public:
    Tree() { nodes_[std::string()].is_dir = true; }

    void add(std::string_view path, host::detail::ImageNode file) {
        std::size_t at = 0;
        for (std::size_t slash = path.find('/'); slash != std::string_view::npos; slash = path.find('/', at)) {
            if (!nodes_.contains(lower(path.substr(0, slash)))) {
                child(path, at, slash, true);
                nodes_[lower(path.substr(0, slash))].is_dir = true;
            }
            at = slash + 1;
        }
        child(path, at, path.size(), false);
        nodes_[lower(path)] = std::move(file);
    }
    host::detail::ImageNodes take() { return std::move(nodes_); }

private:
    void child(std::string_view path, std::size_t from, std::size_t to, bool is_dir) {
        const std::string folder = from == 0 ? std::string() : lower(path.substr(0, from - 1));
        nodes_[folder].children.emplace_back(path.substr(from, to - from), is_dir);
    }

    host::detail::ImageNodes nodes_;
};

// A package that is whole, and its files, not mounted yet.
struct Opened {
    FighterPackage package;
    host::detail::ImageNodes files;
};

std::expected<Opened, std::string> open(const std::filesystem::path& path, std::string_view game_id) {
    auto zip = ZipFile::open(path);
    if (!zip) return std::unexpected(zip.error());
    // By their names, which is the order the number over them goes by.
    std::map<std::string, const ZipEntry*, std::less<>> entries;
    std::set<std::string> names;  // letter case aside, as on the systems where the files are made
    for (const ZipEntry& entry : zip->entries()) {
        if (!names.insert(lower(entry.name)).second) return std::unexpected("it has a file twice");
        entries.emplace(entry.name, &entry);
    }
    const auto listed = entries.find(kManifest);
    if (listed == entries.end()) return std::unexpected("it is no fighter file, manifest.json is missing");
    const auto text = zip->read(*listed->second);
    if (!text) return std::unexpected(text.error());
    const std::expected<Manifest, std::string> manifest = readManifest(*text);
    if (!manifest) return std::unexpected(manifest.error());
    // The tables in it hold everything the tables of one release hold; another release has other ones.
    if (!game_id.empty() && manifest->game_id != game_id)
        return std::unexpected(std::format("it was made from {}, and this game is from {}", copyName(manifest->game_id),
                                           copyName(game_id)));
    entries.erase(listed);

    FighterPackage package{.file = path,
                           .id = manifest->id,
                           .name = manifest->name,
                           .version = manifest->version,
                           .content = {},
                           .own = {},
                           .packs = {}};
    Tree tree;
    std::vector<std::uint8_t> whole;
    std::vector<std::uint8_t> own;
    const auto digest = [](std::span<const std::uint8_t> bytes) {
        crypto::Sha256Digest sum{};
        return crypto::sha256(bytes, sum) ? std::optional(sum) : std::nullopt;
    };
    bool own_files = false;
    for (const auto& [name, entry] : entries) {
        const std::optional<std::uint32_t> pack = packOf(name);
        if (!pack) return std::unexpected(std::format("a file in it does not belong there: {}", name));
        own_files = own_files || *pack == 0;
        if (*pack != 0 && !std::ranges::contains(package.packs, *pack)) package.packs.push_back(*pack);
        auto bytes = zip->read(*entry);
        if (!bytes) return std::unexpected(bytes.error());
        const auto sum = digest(*bytes);
        if (!sum) return std::unexpected("it cannot be checked");
        std::vector<std::uint8_t> line(name.begin(), name.end());
        line.push_back(0);
        for (int shift = 0; shift < 64; shift += 8) line.push_back(static_cast<std::uint8_t>(entry->size >> shift));
        line.insert(line.end(), sum->begin(), sum->end());
        whole.insert(whole.end(), line.begin(), line.end());
        if (*pack == 0 && name.substr(kFiles.size()) != kLoadList) own.insert(own.end(), line.begin(), line.end());
        host::detail::ImageNode node{.is_dir = false, .size = entry->size, .extents = {}, .children = {}, .bytes = {}};
        if (entry->deflated)
            node.bytes = std::make_shared<const std::vector<std::uint8_t>>(std::move(*bytes));
        else
            node.extents.push_back({.offset = entry->offset, .size = entry->size});
        tree.add(name, std::move(node));
    }
    if (!own_files) return std::unexpected("it has no files of a fighter");
    const auto sum = digest(whole);
    const auto own_sum = digest(own);
    if (!sum || !own_sum) return std::unexpected("it cannot be checked");
    package.content = hexText(*sum);
    package.own = hexText(*own_sum);
    if (package.content != manifest->content) return std::unexpected("it is damaged, please make it again");
    std::ranges::sort(package.packs);
    return Opened{.package = std::move(package), .files = tree.take()};
}

std::string fileName(const std::filesystem::path& path) {
    const std::u8string name = path.filename().u8string();
    return {name.begin(), name.end()};
}

}  // namespace

void loadFighterPackages(const std::filesystem::path& folder, std::string_view game_id) {
    host::detail::removeImages();
    g_packages = {};
    g_game_id = game_id;
    std::vector<std::filesystem::path> files;
    std::error_code ec;
    for (const auto& item : std::filesystem::directory_iterator(folder, ec)) {
        const std::string extension = lower(fileName(item.path().extension()));
        if (item.is_regular_file(ec) && (extension == ".fighter" || extension == ".zip")) files.push_back(item.path());
    }
    // Every system lists a folder in its own order.
    std::ranges::sort(files, {}, fileName);
    for (const std::filesystem::path& file : files) {
        const auto refuse = [&file](std::string why) {
            logWarn("VERSUS: {} is left out: {}", fileName(file), why);
            g_packages.refused.push_back({.file = fileName(file), .why = std::move(why)});
        };
        std::expected<Opened, std::string> opened = open(file, game_id);
        if (!opened) {
            refuse(opened.error());
            continue;
        }
        FighterPackage& package = opened->package;
        const auto taken = std::ranges::find_if(g_packages.ready, [&package](const FighterPackage& other) {
            return other.id == package.id || std::ranges::any_of(other.packs, [&package](std::uint32_t pack) {
                       return std::ranges::contains(package.packs, pack);
                   });
        });
        if (taken != g_packages.ready.end()) {
            refuse(taken->id == package.id
                           ? std::format("{} is in {} already", package.name, fileName(taken->file))
                           : std::format("{} has a costume pack with the same number", fileName(taken->file)));
            continue;
        }
        logInfo("VERSUS: {}: {} {}, {} costume packs, content {}", fileName(file), package.name, package.version,
                package.packs.size(), package.content);
        host::detail::addImage(file, std::move(opened->files));
        g_packages.ready.push_back(std::move(package));
    }
    std::ranges::sort(g_packages.ready, {}, &FighterPackage::id);
    g_packages.roster = rosterId(g_packages.ready);
    if (!g_packages.roster.empty()) logInfo("VERSUS: {}", rosterText(g_packages.roster));
}

const FighterPackages& fighterPackages() { return g_packages; }

std::vector<std::string> fighterLines(const FighterPackages& packages) {
    constexpr std::size_t kMostRefused = 3;
    std::vector<std::string> lines;
    if (!packages.ready.empty()) {
        std::string names;
        for (const FighterPackage& package : packages.ready) names += (names.empty() ? "" : ", ") + package.name;
        lines.push_back(std::format("Your fighters: {}. {}", names, rosterText(rosterId(packages.ready))));
    }
    for (const RefusedPackage& refused : packages.refused) {
        if (lines.size() == kMostRefused) break;
        lines.push_back(std::format("Left out: {}, {}", refused.file, refused.why));
    }
    return lines;
}

bool fighterPacksBelongTo(std::string_view folder) {
    return !g_game_id.empty() && folder == g_game_id &&
           std::ranges::any_of(g_packages.ready, [](const FighterPackage& package) { return !package.packs.empty(); });
}

std::string rosterId(std::span<const FighterPackage> fighters) {
    if (fighters.empty()) return {};
    std::set<std::string> lines;
    for (const FighterPackage& fighter : fighters) lines.insert(fighter.id + ' ' + fighter.own + '\n');
    std::vector<std::uint8_t> text;
    for (const std::string& line : lines) text.insert(text.end(), line.begin(), line.end());
    crypto::Sha256Digest sum{};
    if (!crypto::sha256(text, sum)) return {};
    std::string digits = hexText(std::span(sum).first(4));
    std::ranges::transform(digits, digits.begin(),
                           [](char c) { return c >= 'a' ? static_cast<char>(c - 'a' + 'A') : c; });
    return digits;
}

std::string rosterText(std::string_view roster, std::optional<std::string_view> theirs) {
    const auto shown = [](std::string_view digits) { return digits.empty() ? std::string_view("none") : digits; };
    std::string text = std::format("Roster Sync ID: {}", shown(roster));
    if (theirs) text += std::format(", theirs: {}", shown(*theirs));
    return text;
}

}  // namespace tox2
