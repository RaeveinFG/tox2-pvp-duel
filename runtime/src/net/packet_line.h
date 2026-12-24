#pragma once

// A way for small packets between this PC and others: a UDP socket (udp_socket.h) or a room of the relay (relay.h).
// Packets may get lost, arrive twice or in another order. Everything above expects that.

#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace tox2::net {

struct NetAddress {
    std::uint32_t host = 0;  // host byte order; 127.0.0.1 is 0x7f000001
    std::uint16_t port = 0;
    bool operator==(const NetAddress&) const = default;
};

// Players the relay leads to have a number there instead of an address: nobody learns more about them. The number
// stands in the place of a host that no network uses, without a port.
inline constexpr std::uint32_t kMostRelayNumber = 0x0ffffffeu;
constexpr NetAddress relayAddress(std::uint32_t number) { return {.host = 0xf0000000u | number, .port = 0}; }
constexpr bool isRelayed(const NetAddress& address) {
    return address.port == 0 && address.host > 0xf0000000u && address.host <= (0xf0000000u | kMostRelayNumber);
}
constexpr std::uint32_t relayNumber(const NetAddress& address) { return address.host & 0x0fffffffu; }

class PacketLine {
public:
    PacketLine() = default;
    virtual ~PacketLine() = default;

    virtual NetAddress local() const = 0;

    // False when the packet was not taken; it counts as lost then, like any other.
    virtual bool send(const NetAddress& to, std::span<const std::uint8_t> bytes) = 0;

    struct Received {
        NetAddress from;
        std::vector<std::uint8_t> bytes;
    };
    // Nothing when no packet is waiting.
    virtual std::optional<Received> receive() = 0;

    // Returns as soon as a packet is waiting, after `timeout` at the latest.
    virtual void wait(std::chrono::milliseconds timeout) = 0;

protected:
    PacketLine(const PacketLine&) = default;
    PacketLine(PacketLine&&) = default;
    PacketLine& operator=(const PacketLine&) = default;
    PacketLine& operator=(PacketLine&&) = default;
};

}  // namespace tox2::net
