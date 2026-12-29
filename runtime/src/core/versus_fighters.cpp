#include "core/versus_fighters.h"

#include <algorithm>
#include <array>
#include <bit>

namespace tox2 {

namespace {

struct Range {
    std::size_t first;
    std::size_t end;
};

// Everything a story changes that is zero in a new character. Found by comparing the nine characters of four saves:
// two from the first minutes, one from the middle and one from the end of the game (2026-12-23).
constexpr std::array<Range, 10> kStoryFields = {{
        {0x0010, 0x002c},  // HP, TP, AC, EXP
        {0x0034, 0x004c},  // the six stats
        {0x00a8, 0x00cc},  // boosts from herbs
        {0x00f0, 0x0314},  // gear, orb, learned artes
        {0x0514, 0x479c},  // arte uses, skills, arte slots, tactics, ailments
        {0x47e0, 0x47ec},  // costume, hair, attachment
        {0x490c, 0x4940},  // place in the formation, counters
        {0x4960, 0x5348},  // Ludger's weapons, the computer's arte switches, what the menus have shown
        {0x53b0, 0x53d4},
        {0x6ef4, 0x6f20},  // what the game works out of the fields above
}};

constexpr std::size_t kCharacter = 0x08;
constexpr std::size_t kLevel = 0x0c;
constexpr std::size_t kBaseSp = 0x30;
constexpr std::size_t kLuck = 0x4c;
constexpr std::size_t kArtesLearned = 0x114;
constexpr std::size_t kSkillsLearned = 0x4514;
constexpr std::size_t kSkillsOn = 0x4594;
constexpr std::size_t kActiveArtes = 0x4618;
constexpr std::size_t kTactics = 0x4678;
constexpr std::size_t kPlace = 0x490c;
constexpr std::size_t kLudgerSets = 0x4960;
constexpr std::size_t kLudgerSetBytes = 0x68;
// Which artes the computer may use, once for each of the four strategies a player can store.
constexpr std::size_t kComputerArtes = 0x4b20;
constexpr std::size_t kComputerArtesBytes = 0x200;
constexpr std::size_t kMaxAcNow = 0x6efc;
constexpr std::size_t kMaxSpNow = 0x6f00;
constexpr std::size_t kLuckNow = 0x6f1c;
constexpr Range kNinePercentages = {0x00cc, 0x00f0};  // 100.0 in a new character; one was lower early in the story
constexpr Range kElementResists = {0x6f28, 0x6f4c};   // nine factors, 1.0 for neutral
constexpr Range kAttackAndDefence = {0x6f4c, 0x6f5c};

// A skill works in a fight when its bit is set both among the learned ones and among those that are on (fn_00244878).
// Everyone has these (RaeveinFG, 2026-12-18): 0x31 Combo Siphon, 0x48 Cross Counter, 0x49 Step Guard, 0x4b Long Step,
// 0x54 Quick Recover, 0x90 Recall (the rounds' revive), 0xd2 Sprinter, 0xd8 Guard Plus. Nobody has 0x11a, Damage
// Control: its 30 % chance not to be knocked back makes combos random. 0x26, 0x27 and 0x10f were on for all nine
// characters of the save below.
constexpr std::array<std::uint16_t, 11> kSkillsForEveryone = {0x26, 0x27, 0x31, 0x48, 0x49, 0x4b,
                                                              0x54, 0x90, 0xd2, 0xd8, 0x10f};
// The rest are the skills of the save that RaeveinFG tested the Versus balance with until 2026-12-23. Alvin's Charge
// Plus skills are not here: they go by the level. 0x4e is Dash, which makes a fighter faster all the time: Ludger,
// Jude, Milla and Leia have it, and Yuri with Ludger's skills. The others make up for being slow with their reach or
// their weight (Raven and RaeveinFG, 2026-12-24).
constexpr std::array<std::uint16_t, 11> kSkillsJude = {0x22, 0x28, 0x29, 0x2d, 0x32, 0x33,
                                                       0x45, 0x47, 0x4e, 0xc8, 0xc9};
constexpr std::array<std::uint16_t, 15> kSkillsMilla = {0x1c, 0x29, 0x2d, 0x4e, 0x5b, 0x5c, 0x5d, 0x65,
                                                        0x66, 0x68, 0x6a, 0xac, 0xc3, 0xd3, 0xf7};
constexpr std::array<std::uint16_t, 11> kSkillsAlvin = {0x21, 0x28, 0x29, 0x2d, 0x45, 0x70,
                                                        0x71, 0x73, 0x78, 0x79, 0xd5};
constexpr std::array<std::uint16_t, 7> kSkillsElize = {0x28, 0x29, 0x2d, 0x89, 0x8b, 0x8e, 0x8f};
constexpr std::array<std::uint16_t, 5> kSkillsRowen = {0x28, 0x29, 0x32, 0x33, 0x46};
constexpr std::array<std::uint16_t, 14> kSkillsLeia = {0x1c, 0x1f, 0x28, 0x29, 0x2d, 0x32, 0x33,
                                                       0x4e, 0xad, 0xb5, 0xb6, 0xbc, 0xc8, 0xc9};
// Not in this list although the save had it: 0xe1, Damage Reflect. It sent part of every hit back to the attacker for
// nothing, about a quarter of the damage dealt to him in a test (RaeveinFG, 2026-12-24).
constexpr std::array<std::uint16_t, 21> kSkillsGaius = {0x1c, 0x23, 0x28, 0x2d,  0x32,  0x45,  0x68,
                                                        0x73, 0x8a, 0xc4, 0xc8,  0xd1,  0xd7,  0xdc,
                                                        0xdd, 0xde, 0xe0, 0x12a, 0x12b, 0x12c, 0x12d};
// Not in this list although the save had it: 0xeb, Spell Boost. It makes her artes up to twice as strong the fewer TP
// she has, and since 2026-12-27 a match starts with none.
constexpr std::array<std::uint16_t, 16> kSkillsMuzet = {0x24, 0x29, 0x33, 0x5b, 0x5d, 0x68, 0xa3, 0xad,
                                                        0xc3, 0xd3, 0xe3, 0xe4, 0xe5, 0xe6, 0xea, 0x1f8};
// Ludger's Second Artes are not from that save (RaeveinFG, 2026-12-24): with the button held, 0x100 gives Double Swift
// Strike and Reverse Falling Snow, 0x101 Double Demon Fang, 0x102 Tiger Rage, 0x108 Ultra Rapid Burst and 0x10c
// Outlander Plus. They do nothing else.
constexpr std::array<std::uint16_t, 35> kSkillsLudger = {
        0x1c, 0x1f, 0x20, 0x21, 0x22, 0x23, 0x24, 0x28, 0x29, 0x2d, 0x32, 0x33,  0x47,  0x4e,  0x70,  0x71,  0xad, 0xc8,
        0xc9, 0xe4, 0xee, 0xef, 0xf1, 0xf2, 0xf3, 0xfc, 0xfd, 0xfe, 0xff, 0x100, 0x101, 0x102, 0x108, 0x10c, 0x114};

// What the computer goes by when it plays a fighter, the choices of the game's Strategy menu: the nearest enemy, as it
// sees fit, without concern for HP and for TP, no links and no linked artes, items as they are set. The same for
// everybody (RaeveinFG, 2026-12-27). In the save the fighters come from only Ludger had these. The others were set
// never to use an arte (23), and Milla, Gaius and Muzet to guard (14) and to keep their distance from 75 % HP down
// (18).
constexpr std::array<std::uint8_t, 8> kStrategy = {1, 9, 15, 19, 28, 31, 35, 37};

struct Fighter {
    std::span<const std::uint16_t> skills;
    std::array<std::uint8_t, 2> place;
    // On the arte button (neutral, up, side, down) until the player picks others. Ludger has them for each weapon.
    std::array<std::uint16_t, 4> artes;
};

constexpr std::array<Fighter, 9> kFighters = {{
        {kSkillsJude, {2, 1}, {0xd, 0xf, 0xe, 0xf}},
        {kSkillsMilla, {2, 3}, {0x3b, 0x30, 0x3f, 0x30}},
        {kSkillsAlvin, {3, 0}, {0x54, 0x54, 0x53, 0x57}},
        {kSkillsElize, {0, 1}, {0x6e, 0x5e1, 0x6f, 0x77}},
        {kSkillsRowen, {0, 3}, {0x8a, 0x93, 0x8f, 0x5e3}},
        {kSkillsLeia, {1, 0}, {0x537, 0xb6, 0xae, 0xb2}},
        {kSkillsGaius, {3, 4}, {0x3f8, 0x3ff, 0x406, 0x69a}},
        {kSkillsMuzet, {1, 4}, {0x417, 0x426, 0x6a3, 0x663}},
        {kSkillsLudger, {3, 2}, {0x505, 0x4d1, 0x4d1, 0x505}},
}};
// Ludger's sets in the order of his record: dual swords, hammer, guns, Chromatus. The first three weapons come with the
// pick; the last is the one the story gives him.
constexpr std::uint32_t kChromatusWeapon = 0x0100008d;
constexpr std::array<std::array<std::uint16_t, 4>, 4> kLudgerArtes = {{
        {0x505, 0x4d1, 0x4d1, 0x505},
        {0x4fb, 0x5e9, 0x5e9, 0x5e6},
        {0x5c8, 0x4fe, 0x681, 0x4fe},
        {0x66b, 0x691, 0x692, 0x693},
}};

constexpr std::uint32_t kLudger = 9;

const Fighter* find(std::uint32_t character) {
    return character >= 1 && character <= kFighters.size() ? &kFighters[character - 1] : nullptr;
}

std::uint32_t word(std::span<const std::uint8_t> record, std::size_t at) {
    return std::uint32_t{record[at]} << 24 | std::uint32_t{record[at + 1]} << 16 | std::uint32_t{record[at + 2]} << 8 |
           record[at + 3];
}

void setWord(std::span<std::uint8_t> record, std::size_t at, std::uint32_t value) {
    for (std::size_t i = 0; i < 4; ++i) record[at + i] = static_cast<std::uint8_t>(value >> (24 - i * 8));
}

void setBit(std::span<std::uint8_t> record, std::size_t first, std::uint32_t bit) {
    const std::size_t at = first + bit / 32 * 4;
    setWord(record, at, word(record, at) | 1u << (bit % 32));
}

void setArtes(std::span<std::uint8_t> record, std::size_t first, const std::array<std::uint16_t, 4>& artes) {
    for (std::size_t i = 0; i < artes.size(); ++i) setWord(record, first + i * 4, artes[i]);
}

}  // namespace

std::array<std::uint16_t, 4> firstArtes(std::uint32_t character, std::size_t weapon) {
    if (character == kLudger) return weapon < kLudgerArtes.size() ? kLudgerArtes[weapon] : kLudgerArtes[0];
    const Fighter* fighter = find(character);
    return fighter != nullptr ? fighter->artes : std::array<std::uint16_t, 4>{};
}

void makeVersusFighter(std::span<std::uint8_t> record, std::span<const std::uint16_t> artes) {
    if (record.size() < kFighterRecordBytes) return;
    const Fighter* fighter = find(word(record, kCharacter));
    if (fighter == nullptr) return;
    for (const Range& range : kStoryFields) {
        std::ranges::fill(record.subspan(range.first, range.end - range.first), std::uint8_t{0});
    }
    for (std::size_t at = kNinePercentages.first; at < kNinePercentages.end; at += 4) {
        setWord(record, at, std::bit_cast<std::uint32_t>(100.0F));
    }
    for (std::size_t at = kElementResists.first; at < kElementResists.end; at += 4) {
        setWord(record, at, std::bit_cast<std::uint32_t>(1.0F));
    }
    std::ranges::fill(record.subspan(kAttackAndDefence.first, kAttackAndDefence.end - kAttackAndDefence.first),
                      std::uint8_t{0});
    setWord(record, kLevel, 1);
    // A new character's base AC and SP. Versus sets its own AC limit during a fight, and SP only counts in the menu.
    constexpr std::uint32_t kNewCharacter = 3;
    setWord(record, kBaseSp, kNewCharacter);
    setWord(record, kMaxAcNow, kNewCharacter);
    setWord(record, kMaxSpNow, kNewCharacter);
    // The game rolls it from 1 to 100 when it makes a character.
    constexpr std::uint32_t kSameLuck = 50;
    setWord(record, kLuck, kSameLuck);
    setWord(record, kLuckNow, kSameLuck);

    for (const std::uint16_t arte : artes) {
        setBit(record, kArtesLearned, arte);
        for (std::size_t set = 0; set < 4; ++set) setBit(record, kComputerArtes + set * kComputerArtesBytes, arte);
    }
    for (const auto skills : {std::span<const std::uint16_t>(kSkillsForEveryone), fighter->skills}) {
        for (const std::uint16_t skill : skills) {
            setBit(record, kSkillsLearned, skill);
            setBit(record, kSkillsOn, skill);
        }
    }
    for (std::size_t i = 0; i < kStrategy.size(); ++i) setWord(record, kTactics + i * 4, kStrategy[i]);
    for (std::size_t i = 0; i < fighter->place.size(); ++i) setWord(record, kPlace + i * 4, fighter->place[i]);
    setArtes(record, kActiveArtes, fighter->artes);
    if (word(record, kCharacter) != kLudger) return;
    for (std::size_t set = 0; set < kLudgerArtes.size(); ++set) {
        setArtes(record, kLudgerSets + set * kLudgerSetBytes + 4, kLudgerArtes[set]);
    }
    setWord(record, kLudgerSets + 3 * kLudgerSetBytes, kChromatusWeapon);
}

}  // namespace tox2
