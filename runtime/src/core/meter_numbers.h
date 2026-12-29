#pragma once

// The numbers of the super meter, all in one place. In a duel TP is what a mystic arte is paid with, and heavy artes
// draw on it as well (RaeveinFG, 2026-12-27). In AC every arte costs the same. How it works is in core/super_meter.h;
// to change what something costs or brings, change it here and nowhere else.

#include <array>
#include <cstdint>

namespace tox2 {

// What a mystic arte needs. All TP are gone after it, also what is above this number.
inline constexpr std::uint32_t kMysticArteTp = 200;

// What both have at the start of a match: enough for one heavy arte of any price (RaeveinFG, 2026-12-27).
inline constexpr std::uint32_t kStartTp = 50;

// Whether Muzet's Soul Absorption takes TP from the opponent and gives them to her, as in the game: 4 or 5 with each of
// its hits. The only thing besides the list below that fills a bar.
inline constexpr bool kSoulAbsorptionSteals = true;

// What brings TP. The bar counts in quarters, so any multiple of 0.25 works. The same for everybody and at every level,
// because a mystic arte costs everybody the same.
struct MeterIncome {
    double hit = 4;               // each hit of a normal or strong attack
    double blocked_hit = 2;       // the same, blocked
    double arte = 6;              // a free arte that hits, once in a combo; a heavy one brings nothing
    double blocked_arte = 3;      // the same, blocked
    double hard_knockdown = 7.5;  // once in a combo, unless a heavy arte does it
    double perfect_dodge = 14;    // see isPerfectDodge()
    // For whoever is hit: the first hit of a combo, the second and so on. The last number goes for every later one.
    std::array<double, 5> being_hit = {2, 1.5, 1, 0.5, 0.25};
};
inline constexpr MeterIncome kMeterIncome;

// The heavy artes, by their numbers in the game's arte table, and what each costs in TP. Every arte that is not here is
// free. First suggestion: 25 TP for one that costs 24 to 29 TP in the game, 30 for 30 to 39, 40 for 40 to 49 and 50 for
// the rest.
//
// A guest other than Yuri has no lines here. Theirs follow that same rule from the "tp=" in their list of artes, see
// priceByOwnGame().
struct ArtePrice {
    std::uint16_t arte = 0;
    std::uint8_t tp = 0;
};
inline constexpr std::array<ArtePrice, 118> kHeavyArtes{{
        // Jude
        {0x01f, 40},  // Blunt Fang
        {0x4bf, 30},  // Muzet
        {0x013, 25},  // Talon Storm
        {0x022, 25},  // Phoenix Plunge
        {0x01c, 25},  // Raging Blast
        {0x4cd, 50},  // Shattering Demon Fist (arcane)
        {0x5d3, 50},  // Rampaging Dragon (arcane)
        {0x478, 40},  // Recumbent Wolf (arcane)
        {0x6a8, 30},  // Maxwell (arcane)
        // Milla
        {0x5d5, 50},  // Gnome II
        {0x5d4, 50},  // Efreet II
        {0x044, 50},  // Shining Prism
        {0x5d6, 50},  // Sylph II
        {0x037, 50},  // Efreet
        {0x039, 50},  // Sylph
        {0x041, 50},  // Cyclone
        {0x03d, 50},  // Sunburst
        {0x03a, 40},  // Undine II
        {0x038, 40},  // Gnome
        {0x6ff, 40},  // Elemental Shot
        {0x046, 40},  // Thunder Blade
        {0x4be, 25},  // Divine Streak
        {0x5da, 50},  // Luminous Chamber (arcane)
        {0x479, 40},  // Cloud Pierce (arcane)
        {0x4cf, 40},  // Overdrive (arcane)
        // Alvin
        {0x5dc, 40},  // Boilermaker
        {0x063, 30},  // Cross Cleave
        {0x060, 30},  // Dark Radiance
        {0x05d, 25},  // Dragon Swarm
        {0x061, 25},  // Demon Inferno
        {0x05b, 25},  // Moonlight Cleft
        {0x5dd, 25},  // Trap Shot
        {0x5de, 50},  // Legacy (arcane)
        {0x47b, 50},  // Hell Fryer (arcane)
        // Elize
        {0x075, 50},  // Dark Visitor
        {0x3bf, 40},  // Revive
        {0x076, 40},  // Dread Wings
        {0x07d, 40},  // Resurrection
        {0x079, 30},  // Nurse
        {0x074, 25},  // Negative Gate
        {0x5e0, 25},  // Teepo Barrage
        {0x5e2, 25},  // Deadly Gaze
        {0x47d, 50},  // Ignite Terror (arcane)
        // Rowen
        {0x095, 40},  // Diffusional Drive
        {0x091, 40},  // Roche Waltz
        {0x5e5, 30},  // Rage Crescendo
        {0x09a, 30},  // Tightening Chains
        {0x097, 30},  // Glacial Core
        {0x099, 25},  // Divine Streak
        {0x090, 25},  // Air Pressure
        {0x094, 25},  // Blue Sphere
        {0x5e4, 25},  // Dagger Rhapsody
        {0x47f, 50},  // Tidal Wave (arcane)
        // Leia
        {0x0b9, 40},  // Resurrection
        {0x53b, 30},  // Linked Explosion
        {0x0b0, 25},  // Staff Rain
        {0x0ad, 25},  // Crescent Flash
        {0x0b4, 25},  // Cure
        {0x481, 50},  // Soulstoke Spin (arcane)
        {0x53c, 40},  // Eagle's Rage (arcane)
        // Gaius
        {0x3fe, 50},  // Incineration Wave
        {0x409, 40},  // Resurrection
        {0x69e, 40},  // Spirit Channel
        {0x405, 30},  // Light of Ruin
        {0x404, 30},  // Divine Ascension
        {0x69d, 30},  // Demonic Wrath
        {0x3fc, 25},  // Dragon Swarm
        {0x3fd, 25},  // Swallow Fury
        {0x402, 25},  // Obliteration Cross
        {0x4c7, 50},  // Blade of Heaven (arcane)
        {0x69f, 50},  // Dragon's Maw (arcane)
        // Muzet
        {0x423, 40},  // Cyclone
        {0x425, 40},  // Dark Visitor
        {0x424, 40},  // Diffusional Drive
        {0x4cc, 40},  // Resurrection
        {0x422, 40},  // Roche Waltz
        {0x421, 30},  // Sunburst
        {0x664, 30},  // Sweet Light
        {0x41a, 25},  // Sharpened Whip
        {0x6a7, 25},  // Air Pressure
        {0x41f, 25},  // Binding Sphere
        {0x420, 25},  // Force Mine
        {0x4c0, 40},  // Elemental Hymn (arcane)
        // Ludger, swords
        {0x509, 40},  // Thousand Swords
        {0x4d3, 25},  // Twin Lotus
        {0x507, 25},  // Falling Snow
        {0x5f0, 25},  // Whirling Assault
        {0x6d6, 50},  // Endless Waltz (arcane)
        {0x506, 40},  // Moonlight Assault (arcane)
        // Ludger, hammer
        {0x67d, 30},  // Earth Spike
        {0x4fa, 30},  // Flame Tunnel
        {0x5eb, 25},  // Wave Smasher
        {0x5ed, 50},  // Freezing Eruption (arcane)
        {0x5ec, 50},  // Magical Destruction (arcane)
        // Ludger, guns
        {0x5ca, 50},  // Blaze Bloom
        {0x4fc, 30},  // Heatwave
        {0x5cc, 25},  // Deadeye
        {0x5c7, 25},  // Arc Fire
        {0x680, 25},  // Migrating Sparrows
        {0x5cd, 50},  // Requiem (arcane)
        {0x5c6, 50},  // Wings of Destruction (arcane)
        // Yuri (RaeveinFG's spec v3: his base artes and their altered forms are free, the arcane ones and theirs are
        // heavy)
        {0xaef, 30},  // Final Gale (arcane)
        {0xaed, 30},  // Frigid Blast
        {0xaf0, 25},  // Dragon Swarm (arcane)
        {0xa04, 25},  // Shining Dragon Swarm
        {0xa02, 25},  // Severing Fang (arcane)
        {0xa07, 25},  // Ghost Wolf (arcane)
        {0xa09, 25},  // Wailing Havoc (arcane)
        {0xae6, 25},  // Pyre Havoc
        {0x9d3, 25},  // Brutal Fang (arcane)
        {0xa0b, 25},  // Lone Wolf Charge (arcane)
        {0xae7, 25},  // Lone Wolf Storm
        {0xaea, 25},  // Concealed Wave (arcane)
        {0x9fb, 25},  // Shredding Palm
        {0xa08, 25},  // Azure Wolf Strike (arcane)
        {0xb7c, 25},  // Wailing Blast (arcane)
        {0xae8, 25},  // Rending Wolf Charge (arcane)
        {0xaeb, 25},  // Shining Eagle (arcane)
}};

}  // namespace tox2
