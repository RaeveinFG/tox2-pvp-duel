#include "net/player_finder.h"

#include <optional>
#include <random>
#include <utility>

namespace tox2::net {
namespace {

using std::chrono::milliseconds;

// How long the thread sleeps at most, and with it how late a question goes out.
constexpr milliseconds kServiceInterval{20};
constexpr milliseconds kLookForNetworksEvery{5000};
// So that a flood of packets cannot keep the list from the thread that draws it.
constexpr int kMostPacketsAtOnce = 200;

std::uint64_t randomNumber() {
    std::random_device device;
    const std::uint64_t number = (static_cast<std::uint64_t>(device()) << 32) | device();
    return number == 0 ? 1 : number;  // 0 means nobody
}

}  // namespace

std::unique_ptr<PlayerFinder> PlayerFinder::start(Options options, std::string& error) {
    std::optional<UdpSocket> socket = UdpSocket::open(options.own, error);
    const bool shares_port = socket.has_value();
    if (!socket) socket = UdpSocket::open({.host = options.own.host, .port = 0}, error);
    if (!socket) return nullptr;
    std::unique_ptr<PlayerFinder> finder(new PlayerFinder(std::move(options), std::move(*socket), shares_port));
    finder->thread_ = std::thread([raw = finder.get()] { raw->serve(); });
    return finder;
}

PlayerFinder::PlayerFinder(Options options, UdpSocket socket, bool shares_port)
    : options_(std::move(options)),
      socket_(std::move(socket)),
      shares_port_(shares_port),
      list_(randomNumber(), options_.card, PlayerList::Clock::now()) {}

PlayerFinder::~PlayerFinder() {
    stop_.store(true);
    if (thread_.joinable()) thread_.join();
}

void PlayerFinder::send(const PlayerList::Outgoing& packet) {
    if (!packet.to) {
        for (const NetAddress& address : everybody_) socket_.send(address, packet.bytes);
    } else if (packet.to == PlayerList::kEverybodyAtRelay) {
        options_.relay->tellEverybody(packet.bytes);
    } else if (isRelayed(*packet.to)) {
        options_.relay->send(relayNumber(*packet.to), packet.bytes);
    } else {
        socket_.send(*packet.to, packet.bytes);
    }
}

void PlayerFinder::serveRelay(PlayerList::TimePoint now) {
    using Kind = Relay::Event::Kind;
    Relay& relay = *options_.relay;
    relay.update(now);
    const std::lock_guard<std::mutex> lock(mutex_);
    while (const std::optional<Relay::Event> event = relay.receive()) {
        switch (event->kind) {
            case Kind::Connected: list_.relayConnected(now); break;
            case Kind::Lost: list_.relayLost(now); break;
            case Kind::Message: list_.receive(event->bytes, relayAddress(event->number), now); break;
            case Kind::Left: list_.relayLeft(event->number); break;
        }
    }
    list_.setRelayRoundTrip(relay.view().round_trip_ms);
}

void PlayerFinder::serve() {
    std::optional<PlayerList::TimePoint> looked_for_networks;
    while (!stop_.load()) {
        const auto now = PlayerList::Clock::now();
        if (!looked_for_networks || now - *looked_for_networks >= kLookForNetworksEvery) {
            looked_for_networks = now;
            everybody_ = options_.everybody();
        }
        if (options_.relay) serveRelay(now);
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            for (int i = 0; i < kMostPacketsAtOnce; ++i) {
                const auto received = socket_.receive();
                if (!received) break;
                list_.receive(received->bytes, received->from, PlayerList::Clock::now());
            }
            list_.update(now);
            while (const auto packet = list_.nextPacket(now)) send(*packet);
        }
        socket_.wait(kServiceInterval);
    }
    const std::lock_guard<std::mutex> lock(mutex_);
    // Twice, because one can get lost, and nobody asks for it again.
    for (int i = 0; i < 2; ++i) {
        for (const PlayerList::Outgoing& packet : list_.farewell(PlayerList::Clock::now())) send(packet);
    }
}

std::vector<NetAddress> everybodyAt(std::uint16_t port) {
    std::vector<NetAddress> addresses;
    for (const std::uint32_t host : tailscalePeers()) addresses.push_back({.host = host, .port = port});
    for (const OwnAddress& own : ownAddresses()) {
        if (!isTailscale(own.host)) addresses.push_back({.host = own.everyone, .port = port});
    }
    return addresses;
}

}  // namespace tox2::net
