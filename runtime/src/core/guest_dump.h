#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tox2 {

// A guest range written to a host file when the process stops.
struct GuestDumpSpec {
    std::uint32_t addr;
    std::uint32_t size;
    std::string file;
};

// Parses "ADDR:SIZE:FILE". ADDR and SIZE are decimal or 0x-prefixed hex, SIZE is at least 1 and the range
// must lie inside the 32-bit guest space. FILE is everything after the second colon, so it may hold a
// drive letter. On failure returns nullopt and sets `error`.
std::optional<GuestDumpSpec> parseGuestDumpSpec(std::string_view text, std::string& error);

// Adds a dump. The first call installs the stop hook that writes every dump, in the order added, before the
// census. A range that is not fully committed at the stop is logged as such and writes no file.
bool addGuestDump(GuestDumpSpec spec);

// Queues a snapshot of guest memory on a worker thread and returns at once; false when one is already
// running. The committed pages of the main, user1m and user64k regions are written to
// snapshots/snap<N>_<region>.bin (N counting up from 1), with a snapshots/snap<N>.txt index that maps
// each run in a file back to its guest address, so two snapshots taken around a change can be diffed
// offline by guest address. The caller is the window thread, which must not block, and the guest keeps
// running while the copy is made.
bool requestGuestSnapshot();

// The game's party list: big-endian u32 character ids (1 Jude .. 9 Ludger, 0 empty), the four battle members
// first. The game keeps two copies 0xb4 bytes apart in the user64k heap; both follow the party menu's Swap
// Members. Found by searching memory on the user's save; the addresses are checked before use. A battle builds
// its fighters from the list when it starts, so a change mid-battle shows only on the HUD.
inline constexpr std::uint32_t kPartyListSlots = 9;
// The ids in the first copy, or nothing when either copy is not committed or holds anything but 0-9.
std::optional<std::vector<std::uint32_t>> readPartyList();
// Writes `character` (0-9) at `position` in both copies; false when the list is not there.
bool writePartyMember(std::uint32_t position, std::uint32_t character);

}  // namespace tox2
