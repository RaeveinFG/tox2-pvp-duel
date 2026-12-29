// Which release of the game this program is built from, and what goes by it: the names of its folders and saves, and
// the files of its archive that hold the texts. CMake chooses it by the title_id of config/target.json. The guest
// addresses are not in here; each release has sources with its own.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

// 0 or 1, from the build (cmake/Runtime.cmake) for every target that links the runtime core.
#if !defined(TOX2_REGION_NORTH_AMERICA)
#error "TOX2_REGION_NORTH_AMERICA is not defined: link tox2_runtime_core or add its compile definitions"
#endif

namespace tox2 {

struct Region {
    std::string_view save_prefix;  // of the folders its save lists show; SAVE0 is the quick save, which no list shows
    std::string_view install_usrdir;  // the copy of the archive that the game makes at its first start
    std::string_view dlc_usrdir;
    bool english;  // the language of the runtime's own dialogs

    // The ending of the string tables the game reads. The archive has each of them in eight languages.
    std::string_view texts;
    // Four languages the game never reads, and how many tables the archive has of each.
    struct UnreadTexts {
        std::string_view extension;
        std::size_t files;
    };
    std::array<UnreadTexts, 4> unread_texts;

    // String tables in that language by the hash of their name.
    std::uint32_t arte_names;  // STR_BTL_MA_..._NAME and the other battle strings
    std::uint32_t weapon_names;
    std::uint32_t visual_names;  // costumes, hair and attachments
    // The tables with the names and descriptions of the artes, the fighters and the characters, by the names their
    // files have in a guest's folder.
    std::array<const char*, 3> guest_texts;

    // The pictures of the title's Download Shop entry, plain and highlighted, which the runtime draws anew.
    struct TitleLabel {
        std::uint32_t pixels;
        std::uint32_t bytes;   // of the picture as the archive has it
        std::uint32_t header;  // its size and format; 0 where that is the Japanese picture's already
    };
    std::array<TitleLabel, 2> title_labels;

    // The registers in which the function that rolls for a hit's effects keeps the effect's chance and the hit
    // (tox2HitRollHook). The compiler chose others for each release.
    std::size_t roll_chance, roll_hit;
};

inline constexpr Region kJapan{
        .save_prefix = "BLJS10188_SAVE1_",
        .install_usrdir = "/dev_hdd0/game/BLJS10188_INSTALL/USRDIR",
        .dlc_usrdir = "/dev_hdd0/game/BLJS10188/USRDIR",
        .english = false,
        .texts = "SDBJPN",
        // It does not ask the console for its language. English, French and German ones are there as well, for the day
        // these are not enough.
        .unread_texts = {{{"SDBPOR", 1013}, {"SDBNLD", 1013}, {"SDBITA", 1013}, {"SDBSPA", 1013}}},
        .arte_names = 0x009a5b1d,
        .weapon_names = 0xf06a3597,
        .visual_names = 0x8d88248b,
        .guest_texts = {"$009A5B1D.SDBJPN", "$F09228E2.SDBJPN", "$FAB9B332.SDBJPN"},
        .title_labels = {{{0xe5681653, 71680, 0}, {0x226307f2, 71680, 0}}},
        .roll_chance = 31,
        .roll_hit = 23,
};

inline constexpr Region kNorthAmerica{
        .save_prefix = "BLUS31397_SAVE1_",
        .install_usrdir = "/dev_hdd0/game/BLUS31397_INSTALL/USRDIR",
        .dlc_usrdir = "/dev_hdd0/game/BLUS31397/USRDIR",
        .english = true,
        .texts = "SDBENG",
        // It can run in English, French and Spanish. The Japanese ones are there as well.
        .unread_texts = {{{"SDBPOR", 917}, {"SDBNLD", 917}, {"SDBITA", 1015}, {"SDBDUE", 1015}}},
        .arte_names = 0x009a4c4b,
        .weapon_names = 0xf065e6eb,
        .visual_names = 0x8d89d168,
        .guest_texts = {"$009A4C4B.SDBENG", "$F090E415.SDBENG", "$FABD6D06.SDBENG"},
        // "Downloadable Content", compressed and with mip levels. The Japanese pictures are in this archive as well.
        .title_labels = {{{0x2862a560, 32256, 0x2862a556}, {0xf092bdb0, 32256, 0xf092bda2}}},
        .roll_chance = 29,
        .roll_hit = 25,
};

inline constexpr const Region& kRegion = TOX2_REGION_NORTH_AMERICA ? kNorthAmerica : kJapan;

}  // namespace tox2
