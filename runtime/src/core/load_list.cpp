#include "core/load_list.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <utility>

namespace tox2 {
namespace {

// All numbers have the high byte first, and an address is the distance from the word it stands in. The head: the kind
// of list, the packs and how many, where they were made from, the files in the packs and how many. An entry: its name,
// its kind, its parts (one address each) and how many.
constexpr std::size_t kKindWord = 0;
constexpr std::size_t kPacksWord = 1;
constexpr std::size_t kPathWord = 3;
constexpr std::size_t kFilesWord = 4;
constexpr std::size_t kHeadWords = 6;
constexpr std::size_t kEntryWords = 4;
constexpr std::size_t kWord = 4;
constexpr std::string_view kKind = "TO11FPS2";
// More than any list has; for a damaged one.
constexpr std::uint32_t kMostEntries = 0x4000;
constexpr std::uint32_t kMostParts = 64;

struct Entry {
    std::string name;
    std::string kind;
    std::vector<std::string> parts;
};
struct List {
    std::vector<Entry> packs;
    std::vector<Entry> files;
    std::string path;
};

class Reader {
public:
    explicit Reader(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}

    bool good() const { return good_; }
    std::uint32_t word(std::size_t at) {
        if (at > bytes_.size() || bytes_.size() - at < kWord) {
            good_ = false;
            return 0;
        }
        std::uint32_t value = 0;
        for (std::size_t i = 0; i < kWord; ++i) value = value << 8 | bytes_[at + i];
        return value;
    }
    std::size_t address(std::size_t at) { return at + word(at); }
    std::string text(std::size_t at) {
        const auto rest = bytes_.subspan(std::min(at, bytes_.size()));
        const auto end = std::ranges::find(rest, std::uint8_t{0});
        if (end == rest.end()) good_ = false;
        return {rest.begin(), end};
    }
    std::vector<Entry> entries(std::size_t word_at) {
        const std::size_t first = address(word_at);
        const std::uint32_t count = word(word_at + kWord);
        if (count > kMostEntries) good_ = false;
        std::vector<Entry> list;
        for (std::uint32_t i = 0; good_ && i < count; ++i) {
            const std::size_t at = first + i * kEntryWords * kWord;
            Entry entry{.name = text(address(at)), .kind = text(address(at + kWord)), .parts = {}};
            const std::size_t parts = address(at + 2 * kWord);
            const std::uint32_t part_count = word(at + 3 * kWord);
            if (part_count > kMostParts) good_ = false;
            for (std::uint32_t k = 0; good_ && k < part_count; ++k)
                entry.parts.push_back(text(address(parts + k * kWord)));
            list.push_back(std::move(entry));
        }
        return list;
    }

private:
    std::span<const std::uint8_t> bytes_;
    bool good_ = true;
};

std::optional<List> read(std::span<const std::uint8_t> bytes) {
    Reader in(bytes);
    if (in.text(in.address(kKindWord * kWord)) != kKind) return std::nullopt;
    List list{.packs = in.entries(kPacksWord * kWord),
              .files = in.entries(kFilesWord * kWord),
              .path = in.text(in.address(kPathWord * kWord))};
    return in.good() ? std::optional(std::move(list)) : std::nullopt;
}

class Writer {
public:
    std::size_t words(std::size_t count) {
        const std::size_t at = bytes_.size();
        bytes_.resize(at + count * kWord);
        return at;
    }
    void setWord(std::size_t at, std::size_t value) {
        for (std::size_t i = 0; i < kWord; ++i) bytes_[at + i] = static_cast<std::uint8_t>(value >> (24 - 8 * i));
    }
    // Makes the word at `at` lead to what is written next.
    void leadHere(std::size_t at) { setWord(at, bytes_.size() - at); }
    void text(std::string_view value) {
        bytes_.insert(bytes_.end(), value.begin(), value.end());
        bytes_.push_back(0);
    }
    void align() { bytes_.resize((bytes_.size() + kWord - 1) / kWord * kWord); }
    void entries(std::size_t word_at, const std::vector<Entry>& list) {
        align();
        leadHere(word_at);
        setWord(word_at + kWord, list.size());
        const std::size_t first = words(list.size() * kEntryWords);
        for (std::size_t i = 0; i < list.size(); ++i) {
            const std::size_t at = first + i * kEntryWords * kWord;
            leadHere(at);
            text(list[i].name);
            leadHere(at + kWord);
            text(list[i].kind);
            align();
            leadHere(at + 2 * kWord);
            setWord(at + 3 * kWord, list[i].parts.size());
            const std::size_t parts = words(list[i].parts.size());
            for (std::size_t k = 0; k < list[i].parts.size(); ++k) {
                leadHere(parts + k * kWord);
                text(list[i].parts[k]);
            }
        }
    }
    std::vector<std::uint8_t> take() { return std::move(bytes_); }

private:
    std::vector<std::uint8_t> bytes_;
};

void addMissing(std::vector<Entry>& to, std::vector<Entry> from) {
    for (Entry& entry : from) {
        const bool there = std::ranges::any_of(
                to, [&entry](const Entry& other) { return other.name == entry.name && other.kind == entry.kind; });
        if (!there) to.push_back(std::move(entry));
    }
}

}  // namespace

std::optional<std::vector<std::uint8_t>> joinLoadLists(std::span<const std::uint8_t> first,
                                                       std::span<const std::uint8_t> second) {
    std::optional<List> list = read(first);
    std::optional<List> more = read(second);
    if (!list || !more) return std::nullopt;
    addMissing(list->packs, std::move(more->packs));
    addMissing(list->files, std::move(more->files));
    // In the order in which the game's own list has its parts.
    Writer out;
    const std::size_t head = out.words(kHeadWords);
    out.leadHere(head + kKindWord * kWord);
    out.text(kKind);
    out.entries(head + kPacksWord * kWord, list->packs);
    out.leadHere(head + kPathWord * kWord);
    out.text(list->path);
    out.entries(head + kFilesWord * kWord, list->files);
    out.align();
    return out.take();
}

}  // namespace tox2
