#pragma once

// Keeps a PlayerList (player_list.h) up to date over a UDP socket and the relay, on a thread of its own: the others see
// this player as present while the game loads or a fight runs.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "net/player_list.h"
#include "net/relay.h"
#include "net/udp_socket.h"

namespace tox2::net {

class PlayerFinder {
public:
    struct Options {
        NetAddress own{};  // where this PC listens; everybody has to use the same port
        // Where others may listen. Asked again every few seconds, because networks come and go.
        std::function<std::vector<NetAddress>()> everybody;
        PlayerCard card;
        std::shared_ptr<Relay> relay{};  // the way to players on the internet, or nothing
    };

    // Nothing when the socket cannot be opened; `error` says why. Another program that has the port is no reason: then
    // this PC takes any port, still finds everybody else, and sharesPort() is false.
    static std::unique_ptr<PlayerFinder> start(Options options, std::string& error);

    PlayerFinder(const PlayerFinder&) = delete;
    PlayerFinder& operator=(const PlayerFinder&) = delete;
    // Tells the others that this player leaves.
    ~PlayerFinder();

    bool sharesPort() const { return shares_port_; }
    Relay* relay() const { return options_.relay.get(); }

    // Calls `use` with the list and gives back what it returns. What it changes goes out within a few milliseconds.
    template <typename Use>
    auto withList(const Use& use) {
        const std::lock_guard<std::mutex> lock(mutex_);
        return use(list_);
    }

private:
    PlayerFinder(Options options, UdpSocket socket, bool shares_port);
    void serve();
    void serveRelay(PlayerList::TimePoint now);
    void send(const PlayerList::Outgoing& packet);

    const Options options_;
    UdpSocket socket_;
    const bool shares_port_;
    std::vector<NetAddress> everybody_;  // belongs to the thread

    std::mutex mutex_;  // for the list
    PlayerList list_;

    std::atomic<bool> stop_{false};
    std::thread thread_;
};

// Everybody this PC can reach at `port`: all of its networks, and the PCs of its Tailscale network one by one, because
// nothing reaches all of those at once.
std::vector<NetAddress> everybodyAt(std::uint16_t port);

}  // namespace tox2::net
