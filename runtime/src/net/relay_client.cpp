#include "net/relay_client.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <format>
#include <string_view>
#include <utility>

#include "net/byte_packing.h"

namespace tox2::net {
namespace {

using std::chrono::milliseconds;
using std::chrono::seconds;

// How long the next attempt waits after so many failures. The last one stays: somebody may leave the page open all day.
constexpr std::array<seconds, 5> kTryAgainAfter = {seconds{1}, seconds{2}, seconds{5}, seconds{10}, seconds{30}};
// In a match every second counts: ten without a packet end it.
constexpr milliseconds kRoomAgainAfter{500};
constexpr seconds kConnectWithin{15};
constexpr seconds kRoomConnectWithin{5};

// The relay answers these without waking up, so they cost nothing.
constexpr std::string_view kPing = "ping";
constexpr std::string_view kPong = "pong";
constexpr seconds kPingEvery{25};
constexpr seconds kFirstPingsEvery{1};  // until the round trip is known well enough
constexpr seconds kPongWithin{15};

// The first byte of a message from the lobby, and of one to it.
constexpr std::uint8_t kFromPlayer = 1;
constexpr std::uint8_t kPlayerLeft = 2;
constexpr std::uint8_t kYourPass = 3;
constexpr std::uint8_t kToEverybody = 1;
constexpr std::uint8_t kToPlayer = 2;

// A match packet repeats everything the one before it had, so on a line that stalls only the last few are worth
// sending.
constexpr std::size_t kMostUnsentInRoom = 4;

WebSocket::Message textMessage(std::string_view text) { return {.text = true, .bytes = {text.begin(), text.end()}}; }

bool isPong(const WebSocket::Message& message) {
    return message.text &&
           std::ranges::equal(message.bytes, kPong, {}, {}, [](char sign) { return static_cast<std::uint8_t>(sign); });
}

std::vector<std::pair<std::string, std::string>> headersFor(const RelayClient::Pass& pass) {
    if (pass.number == 0) return {};
    std::string key;
    for (const std::uint8_t byte : pass.key) key += std::format("{:02x}", byte);
    return {{"X-Number", std::format("{}", pass.number)}, {"X-Key", key}};
}

RelayClient::Pass passIn(RelayClient::SharedPass& shared) {
    const std::lock_guard<std::mutex> lock(shared.mutex);
    return shared.pass;
}

// One end of a match in a room of the relay. The thread that serves the match calls it every few milliseconds, which
// also keeps the connection.
class RelayRoom final : public PacketLine {
public:
    RelayRoom(WebAddress address, RelayClient::Connect connect, std::shared_ptr<RelayClient::SharedPass> pass,
              std::uint32_t partner)
        : address_(std::move(address)),
          connect_(std::move(connect)),
          pass_(std::move(pass)),
          own_(relayAddress(passIn(*pass_).number)),
          partner_(relayAddress(partner)) {}

    NetAddress local() const override { return own_; }

    bool send(const NetAddress& to, std::span<const std::uint8_t> bytes) override {
        if (to != partner_) return false;
        const std::lock_guard<std::mutex> lock(mutex_);
        if (!socket_ || socket_->state() != WebSocket::State::Open) return false;
        socket_->send({.text = false, .bytes = {bytes.begin(), bytes.end()}});
        return true;
    }

    std::optional<Received> receive() override {
        const std::lock_guard<std::mutex> lock(mutex_);
        while (socket_) {
            std::optional<WebSocket::Message> message = socket_->receive();
            if (!message) break;
            if (!message->text) return Received{.from = partner_, .bytes = std::move(message->bytes)};
        }
        return std::nullopt;
    }

    void wait(milliseconds timeout) override {
        keepConnected(Relay::Clock::now());
        std::unique_lock<std::mutex> lock(news_->mutex);
        news_->there.wait_for(lock, timeout, [this] { return news_->any; });
        news_->any = false;
    }

private:
    struct News {
        std::mutex mutex;
        std::condition_variable there;
        bool any = false;
    };

    void keepConnected(Relay::TimePoint now) {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (socket_) {
            const WebSocket::State state = socket_->state();
            if (state == WebSocket::State::Open) return;
            if (state == WebSocket::State::Connecting && now - tried_at_ < kRoomConnectWithin) return;
        }
        if (now < tried_at_ + kRoomAgainAfter) return;
        tried_at_ = now;
        socket_ = connect_({.address = address_,
                            .headers = headersFor(passIn(*pass_)),
                            .most_unsent = kMostUnsentInRoom,
                            .news = [news = news_] {
                                {
                                    const std::lock_guard<std::mutex> lock(news->mutex);
                                    news->any = true;
                                }
                                news->there.notify_all();
                            }});
    }

    const WebAddress address_;
    const RelayClient::Connect connect_;
    const std::shared_ptr<RelayClient::SharedPass> pass_;
    const NetAddress own_;
    const NetAddress partner_;
    const std::shared_ptr<News> news_ = std::make_shared<News>();  // the system may still tell it after this object

    std::mutex mutex_;  // everything below
    std::unique_ptr<WebSocket> socket_;
    Relay::TimePoint tried_at_{};
};

}  // namespace

RelayClient::RelayClient(WebAddress server, Connect connect)
    : server_(std::move(server)), connect_(std::move(connect)) {}

void RelayClient::connect(TimePoint now) {
    WebAddress lobby = server_;
    lobby.path = "/v1/lobby";
    connect_at_.reset();
    connecting_since_ = now;
    socket_ = connect_({.address = std::move(lobby), .headers = headersFor(passIn(*pass_)), .news = nullptr});
}

void RelayClient::lose(TimePoint now) {
    socket_.reset();
    tried_ = true;
    if (std::exchange(in_lobby_, false)) events_.push_back({.kind = Event::Kind::Lost});
    connect_at_ = now + kTryAgainAfter[std::min(failures_, kTryAgainAfter.size() - 1)];
    ++failures_;
}

void RelayClient::update(TimePoint now) {
    const std::lock_guard<std::mutex> lock(mutex_);
    now_ = now;
    if (!socket_) {
        if (connect_at_ && now < *connect_at_) return;
        connect(now);
    }
    while (socket_) {
        const std::optional<WebSocket::Message> message = socket_->receive();
        if (!message) break;
        read(*message, now);
    }
    if (!socket_) return;  // it sent something that is no message of the relay
    if (socket_->state() == WebSocket::State::Closed || (!in_lobby_ && now - connecting_since_ >= kConnectWithin) ||
        (pinged_ && now - *pinged_ >= kPongWithin)) {
        lose(now);
        return;
    }
    if (in_lobby_ && !pinged_ && now >= next_ping_) {
        pinged_ = now;
        socket_->send(textMessage(kPing));
    }
}

void RelayClient::read(const WebSocket::Message& message, TimePoint now) {
    if (isPong(message)) {
        if (!pinged_) return;
        round_trips_[round_trip_count_++ % round_trips_.size()] =
                std::max(std::chrono::duration<float, std::milli>(message.arrived - *pinged_).count(), 0.0f);
        pinged_.reset();
        next_ping_ = now + (round_trip_count_ < round_trips_.size() ? kFirstPingsEvery : kPingEvery);
        return;
    }
    if (message.text) return;
    ByteReader in(message.bytes);
    const auto kind = in.number<std::uint8_t>();
    const auto number = in.number<std::uint32_t>();
    if (in.failed() || number == 0 || number > kMostRelayNumber) {
        lose(now);
        return;
    }
    switch (kind) {
        case kFromPlayer:
            events_.push_back({.kind = Event::Kind::Message,
                               .number = number,
                               .bytes = {message.bytes.begin() + 5, message.bytes.end()}});
            break;
        case kPlayerLeft: events_.push_back({.kind = Event::Kind::Left, .number = number}); break;
        case kYourPass: {
            Pass pass{.number = number};
            const std::vector<std::uint8_t> key = in.raw(pass.key.size());
            const auto opens_in = seconds{in.number<std::uint32_t>()};
            if (in.failed()) {
                lose(now);
                return;
            }
            std::ranges::copy(key, pass.key.begin());
            {
                const std::lock_guard<std::mutex> lock(pass_->mutex);
                pass_->pass = pass;
            }
            opens_at_.reset();
            if (opens_in > seconds{0}) opens_at_ = now + opens_in;
            if (in_lobby_) break;  // only the time has changed
            in_lobby_ = tried_ = true;
            failures_ = 0;
            pinged_.reset();
            next_ping_ = now;
            round_trip_count_ = 0;
            events_.push_back({.kind = Event::Kind::Connected});
            break;
        }
        default: break;  // from a newer relay
    }
}

std::optional<Relay::Event> RelayClient::receive() {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (events_.empty()) return std::nullopt;
    Event event = std::move(events_.front());
    events_.pop_front();
    return event;
}

void RelayClient::tellEverybody(std::span<const std::uint8_t> bytes) {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (!in_lobby_) return;
    ByteWriter out;
    out.number(kToEverybody);
    out.raw(bytes);
    socket_->send({.text = false, .bytes = out.take()});
}

void RelayClient::send(std::uint32_t number, std::span<const std::uint8_t> bytes) {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (!in_lobby_) return;
    ByteWriter out;
    out.number(kToPlayer);
    out.number(number);
    out.raw(bytes);
    socket_->send({.text = false, .bytes = out.take()});
}

Relay::View RelayClient::view() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    View view{.connected = in_lobby_, .tried = tried_, .round_trip_ms = std::nullopt};
    if (const std::size_t count = std::min(round_trip_count_, round_trips_.size()); count != 0) {
        view.round_trip_ms = *std::ranges::min_element(std::span(round_trips_).first(count));
    }
    if (opens_at_ && *opens_at_ > now_) {
        view.opens_in = std::chrono::ceil<seconds>(*opens_at_ - now_);
    }
    return view;
}

std::shared_ptr<PacketLine> RelayClient::openRoom(std::uint64_t match, std::uint32_t partner) {
    if (passIn(*pass_).number == 0) return nullptr;
    WebAddress room = server_;
    room.path = std::format("/v1/room/{:016x}", match);
    return std::make_shared<RelayRoom>(std::move(room), connect_, pass_, partner);
}

}  // namespace tox2::net
