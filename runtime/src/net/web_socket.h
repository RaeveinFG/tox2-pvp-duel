#pragma once

// A WebSocket to a server on the internet: a connection that carries messages both ways, in order. The system's own web
// functions do the work, so it uses the certificates and the proxy this PC is set up with.
//
// Nothing here waits for the network, not even the destructor.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace tox2::net {

struct WebAddress {
    bool secure = true;
    std::string host;
    std::uint16_t port = 443;
    std::string path;
    bool operator==(const WebAddress&) const = default;
};
// "wss://HOST/PATH", with ":PORT" after the host where it is another one than usual; "ws://" without encryption, for
// tests on one PC. Nothing when it is not such an address.
std::optional<WebAddress> parseWebAddress(std::string_view text);

class WebSocket {
public:
    struct Options {
        WebAddress address;
        std::vector<std::pair<std::string, std::string>> headers;
        // More than this many messages that wait for the line push out the oldest ones. 0: all wait.
        std::size_t most_unsent = 0;
        // Called whenever something arrived or the state changed, from a thread of the system. It must not call the
        // socket, only wake up somebody who does.
        std::function<void()> news;
    };
    enum class State : std::uint8_t { Connecting, Open, Closed };

    struct Message {
        bool text = false;
        std::vector<std::uint8_t> bytes;
        std::chrono::steady_clock::time_point arrived{};  // only for one that was received
    };

    WebSocket() = default;
    WebSocket(const WebSocket&) = delete;
    WebSocket& operator=(const WebSocket&) = delete;
    // What was sent before still goes out.
    virtual ~WebSocket() = default;

    // Stays Closed once it is. What arrived before can still be received.
    virtual State state() const = 0;
    // The HTTP status with which the server refused the connection, 0 when there was no answer.
    virtual int refusal() const = 0;
    // Goes out as soon as the connection is open. Does nothing on a closed one.
    virtual void send(Message message) = 0;
    virtual std::optional<Message> receive() = 0;
};

// Starts to connect. On systems this is not written for yet the socket is closed from the start.
std::unique_ptr<WebSocket> openWebSocket(WebSocket::Options options);

}  // namespace tox2::net
