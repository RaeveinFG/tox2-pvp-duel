#include "net/udp_socket.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <format>
#include <utility>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
// After the socket headers it builds on.
#include <iphlpapi.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cerrno>
#endif

namespace tox2::net {
namespace {

#if defined(_WIN32)
using NativeSocket = SOCKET;
constexpr std::uintptr_t kNoSocket = static_cast<std::uintptr_t>(INVALID_SOCKET);
int lastError() { return WSAGetLastError(); }
// SIO_UDP_CONNRESET, which the SDK's headers leave out.
constexpr DWORD kReportUnreachable = _WSAIOW(IOC_VENDOR, 12);
#else
using NativeSocket = int;
constexpr std::uintptr_t kNoSocket = static_cast<std::uintptr_t>(-1);
int lastError() { return errno; }
#endif

NativeSocket native(std::uintptr_t handle) { return static_cast<NativeSocket>(handle); }

// Windows wants its socket library started once per program; it is never shut down again.
bool startSockets() {
#if defined(_WIN32)
    static const bool started = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    return started;
#else
    return true;
#endif
}

sockaddr_in toSystem(const NetAddress& address) {
    sockaddr_in out{};
    out.sin_family = AF_INET;
    out.sin_port = htons(address.port);
    out.sin_addr.s_addr = htonl(address.host);
    return out;
}

NetAddress fromSystem(const sockaddr_in& address) {
    return {.host = ntohl(address.sin_addr.s_addr), .port = ntohs(address.sin_port)};
}

#if defined(_WIN32)
// Calls `use` with every network adapter that is connected.
void forEachAdapter(const auto& use) {
    constexpr ULONG kFlags =
            GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_INCLUDE_GATEWAYS;
    std::vector<std::uint8_t> buffer(16 * 1024);
    for (int attempt = 0; attempt < 3; ++attempt) {
        auto size = static_cast<ULONG>(buffer.size());
        auto* adapters = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        const ULONG result = GetAdaptersAddresses(AF_INET, kFlags, nullptr, adapters, &size);
        if (result == ERROR_BUFFER_OVERFLOW) {
            buffer.resize(size);
            continue;
        }
        if (result != NO_ERROR) return;
        for (const auto* adapter = adapters; adapter != nullptr; adapter = adapter->Next) {
            if (adapter->OperStatus == IfOperStatusUp) use(*adapter);
        }
        return;
    }
}
#endif

}  // namespace

std::optional<NetAddress> parseAddress(std::string_view text, std::uint32_t default_host) {
    NetAddress address{.host = default_host};
    const std::size_t colon = text.rfind(':');
    const std::string_view port = colon == std::string_view::npos ? text : text.substr(colon + 1);
    const auto [end, error] = std::from_chars(port.data(), port.data() + port.size(), address.port);
    if (error != std::errc{} || end != port.data() + port.size() || address.port == 0) return std::nullopt;
    if (colon == std::string_view::npos) return address;
    const std::string host(text.substr(0, colon));
    if (host.empty() || !startSockets()) return std::nullopt;
    addrinfo wanted{};
    wanted.ai_family = AF_INET;
    wanted.ai_socktype = SOCK_DGRAM;
    addrinfo* found = nullptr;
    if (getaddrinfo(host.c_str(), nullptr, &wanted, &found) != 0 || found == nullptr) return std::nullopt;
    sockaddr_in first{};
    std::memcpy(&first, found->ai_addr, sizeof first);
    freeaddrinfo(found);
    address.host = ntohl(first.sin_addr.s_addr);
    return address;
}

std::vector<OwnAddress> ownAddresses() {
    std::vector<OwnAddress> found;
    const auto add = [&found](std::uint32_t host, std::uint32_t mask) {
        if (host != 0 && (host >> 24) != 127) found.push_back({.host = host, .everyone = host | ~mask});
    };
#if defined(_WIN32)
    forEachAdapter([&add](const IP_ADAPTER_ADDRESSES& adapter) {
        for (const auto* entry = adapter.FirstUnicastAddress; entry != nullptr; entry = entry->Next) {
            sockaddr_in address{};
            std::memcpy(&address, entry->Address.lpSockaddr, sizeof address);
            const unsigned bits = entry->OnLinkPrefixLength;
            add(ntohl(address.sin_addr.s_addr), bits == 0 ? 0u : ~std::uint32_t{0} << (32u - std::min(bits, 32u)));
        }
    });
#else
    ifaddrs* entries = nullptr;
    if (::getifaddrs(&entries) != 0) return found;
    for (const ifaddrs* entry = entries; entry != nullptr; entry = entry->ifa_next) {
        if (entry->ifa_addr == nullptr || entry->ifa_netmask == nullptr || (entry->ifa_flags & IFF_UP) == 0) continue;
        if (entry->ifa_addr->sa_family != AF_INET) continue;
        sockaddr_in address{};
        sockaddr_in mask{};
        std::memcpy(&address, entry->ifa_addr, sizeof address);
        std::memcpy(&mask, entry->ifa_netmask, sizeof mask);
        add(ntohl(address.sin_addr.s_addr), ntohl(mask.sin_addr.s_addr));
    }
    ::freeifaddrs(entries);
#endif
    return found;
}

std::vector<std::uint32_t> tailscalePeers() {
    std::vector<std::uint32_t> found;
#if defined(_WIN32)
    MIB_IPFORWARD_TABLE2* routes = nullptr;
    if (GetIpForwardTable2(AF_INET, &routes) != NO_ERROR) return found;
    const std::vector<OwnAddress> own = ownAddresses();
    for (const MIB_IPFORWARD_ROW2& route : std::span(&routes->Table[0], routes->NumEntries)) {
        const std::uint32_t host = ntohl(route.DestinationPrefix.Prefix.Ipv4.sin_addr.s_addr);
        // This PC's own address has a route like that too.
        if (isTailscalePeer(host, route.DestinationPrefix.PrefixLength) && !std::ranges::contains(found, host) &&
            std::ranges::find(own, host, &OwnAddress::host) == own.end()) {
            found.push_back(host);
        }
    }
    FreeMibTable(routes);
#endif
    return found;
}

LineKind ownLineKind() {
    LineKind kind = LineKind::Unknown;
#if defined(_WIN32)
    ULONG lowest_metric = ~ULONG{0};
    forEachAdapter([&](const IP_ADAPTER_ADDRESSES& adapter) {
        const bool cable = adapter.IfType == IF_TYPE_ETHERNET_CSMACD;
        if (adapter.FirstGatewayAddress == nullptr || (!cable && adapter.IfType != IF_TYPE_IEEE80211)) return;
        // A VPN can look like a cable and even be preferred, but the line underneath is what counts.
        MIB_IF_ROW2 row{};
        row.InterfaceLuid = adapter.Luid;
        if (GetIfEntry2(&row) != NO_ERROR || !row.InterfaceAndOperStatusFlags.HardwareInterface) return;
        if (adapter.Ipv4Metric >= lowest_metric) return;
        lowest_metric = adapter.Ipv4Metric;
        kind = cable ? LineKind::Cable : LineKind::WiFi;
    });
#endif
    return kind;
}

std::optional<UdpSocket> UdpSocket::open(const NetAddress& address, std::string& error) {
    if (!startSockets()) {
        error = "the socket library does not start";
        return std::nullopt;
    }
    const NativeSocket handle = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (static_cast<std::uintptr_t>(handle) == kNoSocket) {
        error = std::format("no socket (error {})", lastError());
        return std::nullopt;
    }
    UdpSocket socket(static_cast<std::uintptr_t>(handle));
#if defined(_WIN32)
    u_long on = 1;
    const bool never_blocks = ioctlsocket(handle, FIONBIO, &on) == 0;
    // Without this, a packet to a PC whose game is not running yet makes the next receive fail.
    BOOL report = FALSE;
    DWORD returned = 0;
    (void)WSAIoctl(handle, kReportUnreachable, &report, sizeof report, nullptr, 0, &returned, nullptr, nullptr);
#else
    const bool never_blocks = ::fcntl(handle, F_SETFL, ::fcntl(handle, F_GETFL, 0) | O_NONBLOCK) == 0;
#endif
    if (!never_blocks) {
        error = std::format("the socket cannot be set up (error {})", lastError());
        return std::nullopt;
    }
    // Without this, the system refuses packets to a whole network. Everything else works without it.
    const int broadcast = 1;
    (void)::setsockopt(handle, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&broadcast), sizeof broadcast);
    // Room for what arrives while this program stands still. The usual 64 KiB hold a few seconds of a match; what comes
    // after that is lost, and the other side's goodbye comes last.
    const int room = 4 * 1024 * 1024;
    (void)::setsockopt(handle, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&room), sizeof room);
    const sockaddr_in own = toSystem(address);
    if (::bind(handle, reinterpret_cast<const sockaddr*>(&own), sizeof own) != 0) {
        error = std::format("port {} is taken or not allowed (error {})", address.port, lastError());
        return std::nullopt;
    }
    return socket;
}

UdpSocket::UdpSocket(UdpSocket&& other) noexcept : handle_(std::exchange(other.handle_, kNoSocket)) {}

UdpSocket& UdpSocket::operator=(UdpSocket&& other) noexcept {
    if (this != &other) {
        closeSocket();
        handle_ = std::exchange(other.handle_, kNoSocket);
    }
    return *this;
}

UdpSocket::~UdpSocket() { closeSocket(); }

void UdpSocket::closeSocket() {
    if (handle_ == kNoSocket) return;
#if defined(_WIN32)
    ::closesocket(native(handle_));
#else
    ::close(native(handle_));
#endif
    handle_ = kNoSocket;
}

NetAddress UdpSocket::local() const {
    sockaddr_in own{};
    socklen_t size = sizeof own;
    if (::getsockname(native(handle_), reinterpret_cast<sockaddr*>(&own), &size) != 0) return {};
    return fromSystem(own);
}

bool UdpSocket::send(const NetAddress& to, std::span<const std::uint8_t> bytes) {
    const sockaddr_in target = toSystem(to);
    const auto sent =
            ::sendto(native(handle_), reinterpret_cast<const char*>(bytes.data()), static_cast<int>(bytes.size()), 0,
                     reinterpret_cast<const sockaddr*>(&target), sizeof target);
    return sent >= 0 && static_cast<std::size_t>(sent) == bytes.size();
}

std::optional<UdpSocket::Received> UdpSocket::receive() {
    std::array<std::uint8_t, 2048> buffer;
    sockaddr_in from{};
    socklen_t from_size = sizeof from;
    const auto size = ::recvfrom(native(handle_), reinterpret_cast<char*>(buffer.data()),
                                 static_cast<int>(buffer.size()), 0, reinterpret_cast<sockaddr*>(&from), &from_size);
    if (size < 0) return std::nullopt;
    return Received{.from = fromSystem(from), .bytes = {buffer.begin(), buffer.begin() + size}};
}

void UdpSocket::wait(std::chrono::milliseconds timeout) {
#if defined(_WIN32)
    WSAPOLLFD entry{.fd = native(handle_), .events = POLLRDNORM, .revents = 0};
    (void)WSAPoll(&entry, 1, static_cast<int>(timeout.count()));
#else
    pollfd entry{.fd = native(handle_), .events = POLLIN, .revents = 0};
    (void)::poll(&entry, 1, static_cast<int>(timeout.count()));
#endif
}

}  // namespace tox2::net
