#pragma once

// Packets of an online match between two copies of the game.
//
// Numbers are little-endian. Every packet starts with the same header, whose first six bytes never change, so that two
// versions can still tell each other apart. This is the one part of the program that reads data from other computers:
// a reader checks every length before it uses it, and a packet that does not fit exactly is dropped as a whole.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace tox2::net {

inline constexpr std::uint32_t kPacketMagic = 0x4e563254u;  // "T2VN"
inline constexpr std::uint8_t kPacketVersion = 2;

// Stays below the 1280 bytes that every IPv6 link and VPNs such as Tailscale carry in one piece.
inline constexpr std::size_t kMaxPacketBytes = 1200;
inline constexpr std::size_t kMaxMessageBytes = 700;
inline constexpr std::size_t kMaxPadsInPacket = 48;
inline constexpr std::size_t kMaxHashesInPacket = 4;

// What one player holds in one frame. The pressures of a real pad are left out: the game is given full pressure for a
// held button, on both sides alike.
struct NetPad {
    std::uint16_t buttons = 0;  // the pad's first digital word in the low byte, its second in the high byte
    std::uint8_t left_x = 0x80;
    std::uint8_t left_y = 0x80;
    std::uint8_t right_x = 0x80;
    std::uint8_t right_y = 0x80;
    // Not a part of the pad: what the player changes about a training session (core/training_options.h), 0 for nothing.
    std::uint16_t command = 0;
    bool operator==(const NetPad&) const = default;
};

enum class PacketType : std::uint8_t {
    Hello = 1,    // guest to host until it is answered
    Welcome = 2,  // host to guest: the match is on
    Refuse = 3,   // host to guest: why there is no match
    Data = 4,     // everything after that, in both directions
    Bye = 5,      // the sender leaves
};

enum class EndReason : std::uint8_t {
    None = 0,
    Left = 1,            // the other player left
    Lost = 2,            // nothing arrived for too long
    VersionDiffers = 3,  // two builds of the game
    GameDiffers = 4,     // same build, other game data or rules
    Busy = 5,            // the host already has an opponent
    Desync = 6,          // the two games no longer show the same fight
};

struct PacketHeader {
    PacketType type = PacketType::Data;
    std::uint64_t token = 0;  // names the match; made up by the host
    // Times in tenths of a millisecond on the sender's clock: when this packet was sent, the newest time it has from
    // the receiver, and how long ago that one arrived. The receiver gets the round trip from them.
    std::uint32_t sent = 0;
    std::uint32_t echo = 0;
    std::uint32_t echo_age = 0;
};

struct HelloBody {
    std::uint64_t nonce = 0;  // tells one attempt of a guest from the next
    std::uint64_t build = 0;
    std::uint64_t game = 0;
};

struct WelcomeBody {
    std::uint64_t nonce = 0;  // of the hello it answers
};

struct EndBody {
    std::uint64_t nonce = 0;  // of the hello it answers, for a refusal
    EndReason reason = EndReason::None;
};

struct HashEntry {
    std::uint32_t tick = 0;
    std::uint64_t hash = 0;
    bool operator==(const HashEntry&) const = default;
};

struct DataBody {
    std::uint32_t messages_received = 0;  // how many of the other side's messages arrived, in order
    std::uint32_t message_number = 0;     // counted from 1; 0 when the packet carries no message
    std::uint8_t message_kind = 0;
    std::vector<std::uint8_t> message;
    std::uint16_t run = 0;            // which fight the pads and hashes belong to
    std::uint32_t pads_received = 0;  // how many of the other side's pads arrived without a gap
    std::uint32_t first_tick = 0;     // of the pads below
    std::vector<NetPad> pads;
    std::vector<HashEntry> hashes;
};

struct Packet {
    PacketHeader header;
    HelloBody hello;
    WelcomeBody welcome;
    EndBody end;
    DataBody data;
};

// Lists that are too long for a packet are cut at their limit.
std::vector<std::uint8_t> encodePacket(const Packet& packet);

// Nothing for anything that is not a complete packet of this version.
std::optional<Packet> decodePacket(std::span<const std::uint8_t> bytes);

// The version of a packet of this game, also of one that decodePacket does not understand.
std::optional<std::uint8_t> packetVersion(std::span<const std::uint8_t> bytes);

}  // namespace tox2::net
