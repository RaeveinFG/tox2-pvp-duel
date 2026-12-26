#include "core/fight_music.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <format>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "core/log.h"
#include "core/threads.h"
#include "tox2/fight_music.h"

namespace tox2 {
namespace {

// The battle songs of Xillia 2 and of the first Xillia, all in the game's one music bank and all with a loop. Left out:
// the fanfares after a battle, the short piece for a transformation, the game over, and second versions of a song.
constexpr std::array<FightSong, 27> kSongs{{
        {"MUS_TOX2_BTL_NOR_000"},    {"MUS_TOX2_BTL_NOR_001"},    {"MUS_TOX2_BTL_NOR_002"},
        {"MUS_TOX2_BTL_ANT_000"},    {"MUS_TOX2_BTL_BOS_000"},    {"MUS_TOX2_BTL_BOS_001"},
        {"MUS_TOX2_BTL_BOS_JLS"},    {"MUS_TOX2_BTL_BOS_KRO"},    {"MUS_TOX2_BTL_BOS_VIK"},
        {"MUS_TOX2_BTL_BOS_BIS"},    {"MUS_TOX2_BTL_BOS_GST"},    {"MUS_TO11_BTL_JUD_000"},
        {"MUS_TO11_BTL_JUD_001"},    {"MUS_TO11_BTL_JUD_002"},    {"MUS_TO11_BTL_MIR_000"},
        {"MUS_TO11_BTL_MIR_001"},    {"MUS_TO11_BTL_MIR_002"},    {"MUS_TO11_BTL_GRG_000"},
        {"MUS_TO11_BTL_BOS_000"},    {"MUS_TO11_BTL_BOS_001"},    {"MUS_TO11_BTL_BOS_002"},
        {"MUS_TO11_BTL_BOS_003"},    {"DLCMUS_BTL_BATTLE", 107u}, {"DLCMUS_BTL_BATTLE", 109u},
        {"DLCMUS_BTL_BATTLE", 110u}, {"DLCMUS_BTL_BATTLE", 111u}, {"DLCMUS_BTL_BATTLE", 112u},
}};
constexpr std::size_t kNoSong = kSongs.size();

// The game's list of names for the music of a battle, 0x30 bytes each. fn_0072b608 writes the same name into the first
// and the third place: the music of the battle, and the one it goes back to.
constexpr std::uint32_t kNames = 0x010fb90cu;
constexpr std::size_t kNameSize = 0x30;
constexpr std::uint32_t kBattleName = kNames;
constexpr std::uint32_t kBackToName = kNames + 0x60u;

// The answer of fn_00728bcc: two texts, each with its length in the byte behind it.
constexpr std::uint32_t kBankLength = 0x30;
constexpr std::uint32_t kSongText = 0x31;
constexpr std::uint32_t kSongLength = 0x71;

std::atomic<std::size_t> g_song{kNoSong};

// TOX2_FIGHT_SONG=N (tests): the song with this index for every duel.
std::optional<std::size_t> testSong() {
    const char* const wanted = std::getenv("TOX2_FIGHT_SONG");  // NOLINT(concurrency-mt-unsafe): only read
    if (wanted == nullptr) return std::nullopt;
    return std::min<std::size_t>(std::strtoul(wanted, nullptr, 10), kSongs.size() - 1);
}

void writeName(std::uint8_t* base, std::uint32_t address, std::string_view name) {
    std::array<char, kNameSize> text{};
    std::ranges::copy(name, text.begin());
    std::memcpy(base + address, text.data(), text.size());
}

void writeText(std::uint8_t* base, std::uint32_t text, std::uint32_t length, std::string_view value) {
    std::memcpy(base + text, value.data(), value.size());
    base[length] = static_cast<std::uint8_t>(value.size());
}

}  // namespace

std::span<const FightSong> fightSongs() { return kSongs; }

std::size_t drawFightSong(std::span<const std::uint32_t> packs, std::uint64_t number, std::size_t last) {
    std::vector<std::size_t> choice;
    for (std::size_t i = 0; i < kSongs.size(); ++i) {
        const bool here = kSongs[i].pack == 0u || std::ranges::find(packs, kSongs[i].pack) != packs.end();
        if (here && i != last) choice.push_back(i);
    }
    // The numbers of a fight are a pattern of their own in the low bits, so all bits take part (splitmix64's mixing).
    number = (number ^ (number >> 30)) * 0xbf58476d1ce4e5b9ull;
    number = (number ^ (number >> 27)) * 0x94d049bb133111ebull;
    number ^= number >> 31;
    return choice[number % choice.size()];
}

void chooseFightSong(std::span<const std::uint32_t> packs, std::uint64_t number) {
    g_song.store(testSong().value_or(drawFightSong(packs, number, kNoSong)));
}

void chooseFightSong(std::span<const std::uint32_t> packs) {
    std::random_device random;
    const std::uint64_t number = (std::uint64_t{random()} << 32) | random();
    g_song.store(testSong().value_or(drawFightSong(packs, number, g_song.load())));
}

}  // namespace tox2

void tox2NameFightSong(std::uint8_t* base) {
    const std::size_t index = tox2::g_song.load();
    if (!tox2::pvpLocalVsDuel() || index >= tox2::kSongs.size() || tox2::kSongs[index].pack != 0u) return;
    tox2::writeName(base, tox2::kBattleName, tox2::kSongs[index].name);
    tox2::writeName(base, tox2::kBackToName, tox2::kSongs[index].name);
}

int tox2AnswerFightSong(std::uint8_t* base, std::uint32_t answer) {
    const std::size_t index = tox2::g_song.load();
    if (!tox2::pvpLocalVsDuel() || index >= tox2::kSongs.size()) return kTox2SongByGame;
    const tox2::FightSong& song = tox2::kSongs[index];
    tox2::logInfo("MUSIC: this fight gets {} {}", song.name, song.pack);
    if (song.pack == 0u) {
        tox2NameFightSong(base);
        return kTox2SongOfGame;
    }
    // As in the costume's own item: the bank's name, and "#B" for the music of the battle before the song's.
    tox2::writeText(base, answer, answer + tox2::kBankLength, std::format("BSA_MUS_DLC_{:03}", song.pack));
    tox2::writeText(base, answer + tox2::kSongText, answer + tox2::kSongLength, std::format("#B{}", song.name));
    return kTox2SongOfCostume;
}
