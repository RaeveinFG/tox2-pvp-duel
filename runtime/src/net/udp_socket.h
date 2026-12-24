#pragma once

// A UDP socket that never blocks on sending or receiving. IPv4 only: that is what home routers forward and what
// Tailscale gives every PC.
//
// Nothing here turns an address into text, and nothing should: whoever streams or sends a log would give it away.

#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "net/packet_line.h"

namespace tox2::net {

// "HOST:PORT", or only "PORT" where `default_host` stands in for the host. A name is looked up, which can take seconds
// without a network.
std::optional<NetAddress> parseAddress(std::string_view text, std::uint32_t default_host);

// An address of this PC, and the one that reaches every PC of the same network.
struct OwnAddress {
    std::uint32_t host = 0;
    std::uint32_t everyone = 0;
};
// The addresses other PCs may reach this one at. Without 127.0.0.1, which every PC has for itself.
std::vector<OwnAddress> ownAddresses();
// Whether the PC gave itself this address, as Windows does when a network has no router that gives them out.
constexpr bool isSelfAssigned(std::uint32_t host) { return (host & 0xffff0000u) == 0xa9fe0000u; }  // 169.254.0.0/16
// Whether Tailscale gave out this address. Those networks reach over the internet, but nobody can ask all their PCs at
// once.
constexpr bool isTailscale(std::uint32_t host) { return (host & 0xffc00000u) == 0x64400000u; }  // 100.64.0.0/10
// Whether a route to `host`, of which the first `bits` bits count, leads to another PC of this PC's Tailscale network.
constexpr bool isTailscalePeer(std::uint32_t host, unsigned bits) {
    constexpr std::uint32_t kTailscaleItself = 0x64646464u;  // 100.100.100.100, where every PC finds its names
    return bits == 32 && isTailscale(host) && host != kTailscaleItself;
}
// The other PCs of this PC's Tailscale network, whether they are on or not: Windows has a route to each of them.
// Empty without Tailscale, and on other systems, where one route leads to all of them.
std::vector<std::uint32_t> tailscalePeers();

// How this PC is connected to its router.
enum class LineKind : std::uint8_t { Unknown = 0, Cable = 1, WiFi = 2 };
LineKind ownLineKind();

class UdpSocket final : public PacketLine {
public:
    // Takes `address` for itself; port 0 lets the system choose one. An address of this PC only (127.0.0.1) keeps other
    // computers out and does not make the Windows firewall ask. On failure `error` says why.
    static std::optional<UdpSocket> open(const NetAddress& address, std::string& error);

    UdpSocket(UdpSocket&& other) noexcept;
    UdpSocket& operator=(UdpSocket&& other) noexcept;
    UdpSocket(const UdpSocket&) = delete;
    UdpSocket& operator=(const UdpSocket&) = delete;
    ~UdpSocket() override;

    NetAddress local() const override;
    bool send(const NetAddress& to, std::span<const std::uint8_t> bytes) override;
    std::optional<Received> receive() override;
    void wait(std::chrono::milliseconds timeout) override;

private:
    explicit UdpSocket(std::uintptr_t handle) : handle_(handle) {}
    void closeSocket();

    std::uintptr_t handle_;
};

}  // namespace tox2::net
