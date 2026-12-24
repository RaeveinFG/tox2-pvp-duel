#pragma once

// The relay (relay.h) over WebSockets.

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>

#include "net/relay.h"
#include "net/web_socket.h"

namespace tox2::net {

class RelayClient final : public Relay {
public:
    using Connect = std::function<std::unique_ptr<WebSocket>(WebSocket::Options)>;

    // `server` without a path. `connect` is openWebSocket(), or something else in tests.
    explicit RelayClient(WebAddress server, Connect connect = openWebSocket);

    void update(TimePoint now) override;
    std::optional<Event> receive() override;
    void tellEverybody(std::span<const std::uint8_t> bytes) override;
    void send(std::uint32_t number, std::span<const std::uint8_t> bytes) override;
    View view() const override;
    std::shared_ptr<PacketLine> openRoom(std::uint64_t match, std::uint32_t partner) override;

    // Who this player is to the relay. The rooms let nobody in without it, and with the key the number stays the same
    // when the connection breaks.
    struct Pass {
        std::uint32_t number = 0;  // 0: none yet
        std::array<std::uint8_t, 16> key{};
    };
    // The rooms look it up whenever they connect, also after this object is gone.
    struct SharedPass {
        std::mutex mutex;
        Pass pass;
    };

private:
    void connect(TimePoint now);
    void lose(TimePoint now);
    void read(const WebSocket::Message& message, TimePoint now);

    const WebAddress server_;
    const Connect connect_;
    const std::shared_ptr<SharedPass> pass_ = std::make_shared<SharedPass>();

    mutable std::mutex mutex_;  // everything below
    std::unique_ptr<WebSocket> socket_;
    bool in_lobby_ = false;  // the relay has told this player's number
    bool tried_ = false;
    TimePoint now_{};
    TimePoint connecting_since_{};
    std::optional<TimePoint> connect_at_;
    std::size_t failures_ = 0;  // since the last time in the lobby
    std::deque<Event> events_;

    std::optional<TimePoint> pinged_;  // nothing: no answer is due
    TimePoint next_ping_{};
    std::array<float, 4> round_trips_{};  // the last ones, in a ring
    std::size_t round_trip_count_ = 0;
    std::optional<TimePoint> opens_at_;
};

}  // namespace tox2::net
