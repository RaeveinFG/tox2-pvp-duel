// Tests for the fixed Versus characters (core/versus_fighters.h), on made-up records.

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <span>
#include <vector>

#include "core/versus_fighters.h"

namespace {

int g_passed = 0;
int g_failed = 0;
#define CHECK(condition)                                                    \
    do {                                                                    \
        if (condition) {                                                    \
            ++g_passed;                                                     \
        } else {                                                            \
            ++g_failed;                                                     \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #condition); \
        }                                                                   \
    } while (0)

using Record = std::vector<std::uint8_t>;

constexpr std::array<std::uint16_t, 3> kArtes = {0x0d, 0x1f, 0x6be};
constexpr std::uint32_t kLudger = 9;

std::uint32_t word(const Record& record, std::size_t at) {
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < 4; ++i) value = value << 8 | record[at + i];
    return value;
}

void setWord(Record& record, std::size_t at, std::uint32_t value) {
    for (std::size_t i = 0; i < 4; ++i) record[at + i] = static_cast<std::uint8_t>(value >> (24 - 8 * i));
}

bool bit(const Record& record, std::size_t first, std::uint32_t number) {
    return (word(record, first + number / 32 * 4) >> (number % 32) & 1) != 0;
}

bool learned(const Record& record, std::uint32_t skill) { return bit(record, 0x4514, skill); }
bool on(const Record& record, std::uint32_t skill) { return bit(record, 0x4594, skill); }

// The parts of a record that a story changes and that Versus sets, from the notes in versus_fighters.cpp.
bool storyChanges(std::size_t at) {
    constexpr std::array<std::array<std::size_t, 2>, 10> kRanges = {{{0x000c, 0x002c},
                                                                     {0x0030, 0x0050},
                                                                     {0x00a8, 0x0314},
                                                                     {0x0514, 0x479c},
                                                                     {0x47e0, 0x47ec},
                                                                     {0x490c, 0x4940},
                                                                     {0x4960, 0x5348},
                                                                     {0x53b0, 0x53d4},
                                                                     {0x6ef4, 0x6f20},
                                                                     {0x6f28, 0x6f5c}}};
    return std::ranges::any_of(kRanges, [at](const auto& range) { return at >= range[0] && at < range[1]; });
}

// A record as some save has it: what no story changes is the same in every one, the rest goes by `story`.
Record savedRecord(std::uint32_t character, std::uint8_t story) {
    Record record(tox2::kFighterRecordBytes);
    for (std::size_t at = 0; at < record.size(); ++at) {
        const std::uint8_t fixed = static_cast<std::uint8_t>(at * 7 + 1);
        record[at] = storyChanges(at) ? static_cast<std::uint8_t>(fixed * story) : fixed;
    }
    setWord(record, 0x08, character);
    return record;
}

void everySaveGivesTheSame() {
    for (std::uint32_t character = 1; character <= 9; ++character) {
        Record first = savedRecord(character, 0);
        const Record before = first;
        tox2::makeVersusFighter(first, kArtes);
        for (const std::uint8_t story : {1, 3, 200}) {
            Record other = savedRecord(character, story);
            tox2::makeVersusFighter(other, kArtes);
            CHECK(other == first);
            // Once more changes nothing.
            tox2::makeVersusFighter(other, kArtes);
            CHECK(other == first);
        }
        bool rest_is_untouched = true;
        for (std::size_t at = 0; at < first.size(); ++at) {
            if (!storyChanges(at) && first[at] != before[at]) rest_is_untouched = false;
        }
        CHECK(rest_is_untouched);
    }
}

void artesAreLearned() {
    for (std::uint32_t character = 1; character <= 9; ++character) {
        Record record = savedRecord(character, 5);
        tox2::makeVersusFighter(record, kArtes);
        for (std::uint32_t arte = 0; arte < 0x1000; ++arte) {
            const bool wanted = std::ranges::find(kArtes, arte) != kArtes.end();
            CHECK(bit(record, 0x114, arte) == wanted);
            for (const std::size_t computer : {0x4b20u, 0x4d20u, 0x4f20u, 0x5120u}) {
                CHECK(bit(record, computer, arte) == wanted);
            }
        }
        const std::array<std::uint16_t, 4> first = tox2::firstArtes(character, 0);
        for (std::size_t slot = 0; slot < 4; ++slot) {
            CHECK(first[slot] != 0 && word(record, 0x4618 + slot * 4) == first[slot]);
        }
        // Nothing with L1 held or on the right stick.
        for (std::size_t at = 0x4628; at < 0x4678; at += 4) CHECK(word(record, at) == 0);
    }
}

void skillsAreFixed() {
    constexpr std::array<std::size_t, 9> kSkillsOn = {22, 26, 22, 18, 16, 25, 32, 27, 46};
    for (std::uint32_t character = 1; character <= 9; ++character) {
        Record record = savedRecord(character, 77);
        tox2::makeVersusFighter(record, kArtes);
        std::size_t count = 0;
        for (std::uint32_t skill = 0; skill < 0x400; ++skill) {
            CHECK(learned(record, skill) == on(record, skill));
            count += on(record, skill) ? 1 : 0;
        }
        CHECK(count == kSkillsOn[character - 1]);
        // The computer may use artes, whatever the TP, and attacks whatever the HP.
        CHECK(word(record, 0x467c) == 9 && word(record, 0x4680) == 15 && word(record, 0x4684) == 19);
        for (const std::uint32_t skill : {0x31u, 0x48u, 0x49u, 0x4bu, 0x54u, 0x90u, 0xd2u, 0xd8u}) {
            CHECK(on(record, skill));
        }
        CHECK(!on(record, 0x11a));
        CHECK(!on(record, 0xe1));  // Damage Reflect, which Gaius had until 1.5.1
        // Dash: Jude, Milla, Leia and Ludger, whose skills Yuri has too.
        CHECK(on(record, 0x4e) == (character == 1u || character == 2u || character == 6u || character == kLudger));
        // Alvin's charges go by the level, the attacks of two linked characters have no place in a duel.
        CHECK(!on(record, 0xebu));  // Spell Boost, whose strength goes by the TP
        for (const std::uint32_t skill : {0x7au, 0x7bu, 0x7cu, 0x1fbu, 0x1fcu}) CHECK(!on(record, skill));
        // The Second Artes of Ludger's three weapons.
        for (const std::uint32_t skill : {0x100u, 0x101u, 0x102u, 0x108u, 0x10cu})
            CHECK(on(record, skill) == (character == kLudger));
    }
}

void valuesOfANewCharacter() {
    Record record = savedRecord(3, 9);
    tox2::makeVersusFighter(record, kArtes);
    CHECK(word(record, 0x0c) == 1 && word(record, 0x10) == 0 && word(record, 0x24) == 0);
    CHECK(word(record, 0x30) == 3 && word(record, 0x6efc) == 3 && word(record, 0x6f00) == 3);
    CHECK(word(record, 0x4c) == 50 && word(record, 0x6f1c) == 50);
    CHECK(word(record, 0xf0) == 0 && word(record, 0xf4) == 0 && word(record, 0xfc) == 0);
    for (std::size_t at = 0x6f28; at < 0x6f4c; at += 4) CHECK(word(record, at) == 0x3f800000);
    for (std::size_t at = 0x00cc; at < 0x00f0; at += 4) CHECK(word(record, at) == 0x42c80000);
    for (std::size_t at = 0x4678; at < 0x4698; at += 4) CHECK(word(record, at) >= 1 && word(record, at) <= 40);
    // No ailment and no timer.
    for (std::size_t at = 0x4698; at < 0x479c; at += 4) CHECK(word(record, at) == 0);
}

void ludgerHasASetForEachWeapon() {
    Record record = savedRecord(kLudger, 11);
    tox2::makeVersusFighter(record, kArtes);
    for (std::size_t weapon = 0; weapon < 4; ++weapon) {
        const std::size_t set = 0x4960 + weapon * 0x68;
        const std::array<std::uint16_t, 4> first = tox2::firstArtes(kLudger, weapon);
        for (std::size_t slot = 0; slot < 4; ++slot) {
            CHECK(first[slot] != 0 && word(record, set + 4 + slot * 4) == first[slot]);
        }
        for (std::size_t at = set + 20; at < set + 0x68; at += 4) CHECK(word(record, at) == 0);
    }
    // The set of the swords is the one in use; the Chromatus has its weapon, the others come with the pick.
    for (std::size_t slot = 0; slot < 4; ++slot) {
        CHECK(word(record, 0x4964 + slot * 4) == word(record, 0x4618 + slot * 4));
    }
    CHECK(word(record, 0x4960) == 0 && word(record, 0x4a98) == 0x0100008d);
    Record jude = savedRecord(1, 11);
    tox2::makeVersusFighter(jude, kArtes);
    for (std::size_t at = 0x4960; at < 0x4b00; at += 4) CHECK(word(jude, at) == 0);
}

void otherRecordsStayAsTheyAre() {
    for (const std::uint32_t character : {0u, 10u, 0xffffffffu}) {
        Record record = savedRecord(character, 8);
        const Record before = record;
        tox2::makeVersusFighter(record, kArtes);
        CHECK(record == before);
        CHECK((tox2::firstArtes(character, 0) == std::array<std::uint16_t, 4>{}));
    }
    Record record = savedRecord(1, 8);
    const Record before = record;
    tox2::makeVersusFighter(std::span(record).first(record.size() - 1), kArtes);
    CHECK(record == before);
}

}  // namespace

int main() {
    everySaveGivesTheSame();
    artesAreLearned();
    skillsAreFixed();
    valuesOfANewCharacter();
    ludgerHasASetForEachWeapon();
    otherRecordsStayAsTheyAre();
    std::printf("versus fighters tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
