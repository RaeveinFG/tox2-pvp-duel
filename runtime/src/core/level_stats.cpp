#include "core/level_stats.h"

#include "core/game_archive.h"
#include "core/guest_dump.h"
#include "core/guest_memory.h"

namespace tox2 {

namespace {

// The offset of the first row, from its own field, and the number of rows. Row n - 1 belongs to level n.
constexpr std::size_t kFirstRowField = 0;
constexpr std::size_t kRowCountField = 4;
constexpr std::size_t kRowBytes = 0x2c;
// The words of a row. Words 3 and 4 are AC, which no level changes.
enum RowWord : std::size_t { kExp = 0, kHp = 1, kTp = 2, kStr = 5, kVit = 6, kInt = 7, kPsy = 8, kAgi = 9, kDex = 10 };

}  // namespace

std::optional<LevelStats> levelStats(std::span<const std::uint8_t> table, std::uint32_t level) {
    const std::size_t rows = kFirstRowField + readBe32(table, kFirstRowField);
    if (level == 0 || level > readBe32(table, kRowCountField) || rows + level * kRowBytes > table.size()) {
        return std::nullopt;
    }
    LevelStats stats;
    for (std::size_t row = 0; row < level; ++row) {
        const auto word = [&](std::size_t index) { return readBe32(table, rows + row * kRowBytes + index * 4); };
        stats.exp = word(kExp);  // a total already
        stats.hp += word(kHp);
        stats.tp += word(kTp);
        stats.str += word(kStr);
        stats.intel += word(kInt);
        stats.vit += word(kVit);
        stats.dex += word(kDex);
        stats.agi += word(kAgi);
        stats.psy += word(kPsy);
    }
    return stats;
}

std::span<const std::uint8_t> growthTable(std::uint32_t character) {
    if (character < 1 || character > 9) return {};
    // The way fn_00504f70 and its neighbours go for each value a level adds.
    constexpr std::uint32_t kHolder = 0x010bc2fc;
    constexpr std::uint32_t kTables = 0x4c;
    constexpr std::uint32_t kPerCharacter = 0x54;
    std::uint32_t at = kHolder;
    for (const std::uint32_t next : {0u, 0u, kTables + character * kPerCharacter, 0u}) {
        const std::optional<std::uint32_t> found = readGuestWord(at);
        if (!found || *found == 0) return {};
        at = *found + next;
    }
    const std::optional<std::uint32_t> rows = readGuestWord(at + kFirstRowField);
    const std::optional<std::uint32_t> count = readGuestWord(at + kRowCountField);
    constexpr std::uint32_t kHighestLevel = 200;
    if (!rows || !count || *rows > 0x100 || *count > kHighestLevel) return {};
    const std::uint32_t size = *rows + *count * static_cast<std::uint32_t>(kRowBytes);
    const GuestMemory& memory = process().memory;
    if (!memory.isCommitted(at, size)) return {};
    return {memory.base() + at, size};
}

}  // namespace tox2
