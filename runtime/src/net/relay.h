#pragma once

// The way to players on the internet. Every PC keeps one connection to the relay, a small server that hands messages
// from one player to the other (relay/relay.js). The players know each other by numbers the relay gives out, so nobody
// learns another player's address.
//
// The relay has a lobby, where everybody who is online is, and rooms for two, one for each match. Its messages are
// described in relay/relay.js.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include "net/packet_line.h"

namespace tox2::net {

class Relay {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;

    struct Event {
        enum class Kind : std::uint8_t {
            Connected,  // to the lobby. What was told there before is forgotten
            Lost,       // that connection
            Message,    // `bytes` from the player `number`
            Left,       // the player `number` did
        };
        Kind kind = Kind::Connected;
        std::uint32_t number = 0;
        std::vector<std::uint8_t> bytes{};
    };

    struct View {
        bool connected = false;
        bool tried = false;                  // the first attempt to connect is over
        std::optional<float> round_trip_ms;  // from this PC to the relay and back
        // The relay takes no new matches for this long, because its free share of the day is used up.
        std::chrono::seconds opens_in{};
    };

    Relay() = default;
    Relay(const Relay&) = delete;
    Relay& operator=(const Relay&) = delete;
    virtual ~Relay() = default;

    // Connects and keeps the connection. To be called many times a second.
    virtual void update(TimePoint now) = 0;
    virtual std::optional<Event> receive() = 0;
    // To all who are in the lobby, and to those who come later until the next call.
    virtual void tellEverybody(std::span<const std::uint8_t> bytes) = 0;
    virtual void send(std::uint32_t number, std::span<const std::uint8_t> bytes) = 0;
    virtual View view() const = 0;

    // This PC's end of a match with the player `partner`. Both name the same `match`, a number only they know. Nothing
    // before the first connection to the lobby.
    virtual std::shared_ptr<PacketLine> openRoom(std::uint64_t match, std::uint32_t partner) = 0;
};

}  // namespace tox2::net
