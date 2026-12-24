// The way to other players over the relay: the client (net/relay_client.h), the list of players with a second way to
// each of them (net/player_list.h), and whole matches in a room, all against a made-up relay in this program.

#include "net/relay.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "net/byte_packing.h"
#include "net/match_maker.h"
#include "net/online_match.h"
#include "net/player_finder.h"
#include "net/player_list.h"
#include "net/relay_client.h"
#include "net/web_socket.h"

namespace {

using namespace std::chrono_literals;
using namespace tox2::net;
using Clock = std::chrono::steady_clock;
using TimePoint = Clock::time_point;
using Kind = Relay::Event::Kind;

int g_passed = 0;
int g_failed = 0;

void check(bool ok, const char* what, int line) {
    if (ok) {
        ++g_passed;
    } else {
        ++g_failed;
        std::printf("FAILED line %d: %s\n", line, what);
    }
}
#define CHECK(condition) check((condition), #condition, __LINE__)

// Does what relay/relay.js does, at once and without a network.
class FakeServer : public std::enable_shared_from_this<FakeServer> {
public:
    using News = std::vector<std::function<void()>>;

    RelayClient::Connect connector() {
        return [server = shared_from_this()](WebSocket::Options options) {
            return server->connect(std::move(options));
        };
    }

    // Changes how it behaves. Everything below may be called from several threads.
    template <typename Change>
    void set(const Change& change) {
        const std::lock_guard<std::mutex> lock(mutex_);
        change(*this);
    }
    bool reachable = true;
    bool answers = true;  // false: a line that is dead without anybody noticing
    int refuses_rooms = 0;
    std::chrono::seconds opens_in{};
    std::function<TimePoint()> clock = [] { return Clock::now(); };

    // Breaks all connections, or those of one player. `notices` is false when the relay itself does not notice.
    void cut(std::optional<std::uint32_t> number = std::nullopt, bool notices = true) {
        News news;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            std::vector<std::shared_ptr<End>> ends;
            for (const auto& end : ends_) {
                if (number && end->number != *number) continue;
                end->state = WebSocket::State::Closed;
                end->unnoticed = !notices;
                news.push_back(end->news);
                if (notices) ends.push_back(end);
            }
            for (const auto& end : ends) drop(end, news);
        }
        tell(news);
    }
    // Everybody learns when new matches are taken again.
    void tellTime() {
        News news;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            for (const auto& end : ends_) {
                if (end->room.empty()) deliver(*end, passOf(*end), news);
            }
        }
        tell(news);
    }

    std::uint64_t lobby_messages = 0;
    std::uint64_t room_messages = 0;
    int connections = 0;

private:
    struct End {
        std::string room;  // empty: in the lobby
        std::uint32_t number = 0;
        std::string key;
        std::vector<std::uint8_t> card;
        WebSocket::State state = WebSocket::State::Open;
        bool unnoticed = false;  // the line is broken, and the relay does not know it yet
        int refusal = 0;
        std::deque<WebSocket::Message> inbox;
        std::function<void()> news;
    };

    class Socket final : public WebSocket {
    public:
        Socket(std::shared_ptr<FakeServer> server, std::shared_ptr<End> end)
            : server_(std::move(server)), end_(std::move(end)) {}
        ~Socket() override { server_->leave(end_); }
        State state() const override {
            const std::lock_guard<std::mutex> lock(server_->mutex_);
            return end_->state;
        }
        int refusal() const override {
            const std::lock_guard<std::mutex> lock(server_->mutex_);
            return end_->refusal;
        }
        void send(Message message) override { server_->take(end_, std::move(message)); }
        std::optional<Message> receive() override {
            const std::lock_guard<std::mutex> lock(server_->mutex_);
            if (end_->inbox.empty()) return std::nullopt;
            Message message = std::move(end_->inbox.front());
            end_->inbox.pop_front();
            return message;
        }

    private:
        std::shared_ptr<FakeServer> server_;
        std::shared_ptr<End> end_;
    };

    static void tell(const News& news) {
        for (const auto& each : news) {
            if (each) each();
        }
    }

    void deliver(End& end, std::vector<std::uint8_t> bytes, News& news, bool text = false) {
        if (end.state != WebSocket::State::Open) return;
        end.inbox.push_back({.text = text, .bytes = std::move(bytes), .arrived = clock()});
        news.push_back(end.news);
    }

    std::vector<std::uint8_t> passOf(const End& end) const {
        ByteWriter out;
        out.number(std::uint8_t{3});
        out.number(end.number);
        for (std::size_t i = 0; i < 16; ++i) {
            out.number(static_cast<std::uint8_t>(std::stoi(end.key.substr(2 * i, 2), nullptr, 16)));
        }
        out.number(static_cast<std::uint32_t>(opens_in.count()));
        return out.take();
    }
    static std::vector<std::uint8_t> from(std::uint8_t kind, std::uint32_t number, std::span<const std::uint8_t> rest) {
        ByteWriter out;
        out.number(kind);
        out.number(number);
        out.raw(rest);
        return out.take();
    }

    static std::string keyFor(std::uint32_t number) { return std::format("{:032x}", number * 0x9e3779b9ull); }

    std::unique_ptr<WebSocket> connect(WebSocket::Options options) {
        News news;
        auto end = std::make_shared<End>();
        end->news = options.news;
        std::string number;
        for (const auto& [name, value] : options.headers) {
            if (name == "X-Number") number = value;
            if (name == "X-Key") end->key = value;
        }
        end->number = number.empty() ? 0 : static_cast<std::uint32_t>(std::stoul(number));
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            ++connections;
            const std::string& path = options.address.path;
            const auto refuse = [&](int status) {
                end->state = WebSocket::State::Closed;
                end->refusal = status;
            };
            const bool same = end->number != 0 && end->key == keyFor(end->number);
            if (!reachable) {
                refuse(0);
            } else if (path == "/v1/lobby") {
                if (same) {
                    std::erase_if(ends_, [&](const auto& other) {
                        return other->room.empty() && other->number == end->number;
                    });
                } else {
                    end->number = ++last_number_;
                    end->key = keyFor(end->number);
                }
                deliver(*end, passOf(*end), news);
                for (const auto& other : ends_) {
                    if (other->room.empty() && !other->card.empty()) {
                        deliver(*end, from(1, other->number, other->card), news);
                    }
                }
                ends_.push_back(end);
            } else {
                std::set<std::uint32_t>& players = players_[path];
                if (refuses_rooms != 0) {
                    refuse(refuses_rooms);
                } else if (!same) {
                    refuse(403);
                } else if (players.size() >= 2 && !players.contains(end->number)) {
                    refuse(409);
                } else {
                    std::erase_if(ends_, [&](const auto& other) {
                        return other->room == path && other->number == end->number;
                    });
                    players.insert(end->number);
                    end->room = path;
                    ends_.push_back(end);
                }
            }
        }
        tell(news);
        return std::make_unique<Socket>(shared_from_this(), end);
    }

    void drop(const std::shared_ptr<End>& end, News& news) {
        end->state = WebSocket::State::Closed;
        if (std::erase(ends_, end) == 0 || !end->room.empty()) return;
        for (const auto& other : ends_) {
            if (other->room.empty()) deliver(*other, from(2, end->number, {}), news);
        }
    }
    void leave(const std::shared_ptr<End>& end) {
        News news;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            end->news = nullptr;
            if (!end->unnoticed) drop(end, news);
        }
        tell(news);
    }

    void take(const std::shared_ptr<End>& end, WebSocket::Message message) {
        News news;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (end->state != WebSocket::State::Open || !answers) return;
            if (message.text) {
                deliver(*end, {'p', 'o', 'n', 'g'}, news, true);
            } else if (!end->room.empty()) {
                ++room_messages;
                CHECK(message.bytes.size() <= 1280);
                for (const auto& other : ends_) {
                    if (other != end && other->room == end->room) deliver(*other, message.bytes, news);
                }
            } else {
                ++lobby_messages;
                ByteReader in(message.bytes);
                const auto kind = in.number<std::uint8_t>();
                CHECK(message.bytes.size() > (kind == 2 ? 5 : 1) && message.bytes.size() <= 512);
                const std::uint32_t to = kind == 2 ? in.number<std::uint32_t>() : 0;
                const std::vector<std::uint8_t> rest(message.bytes.begin() + (kind == 2 ? 5 : 1), message.bytes.end());
                if (kind == 1) end->card = rest;
                for (const auto& other : ends_) {
                    if (other == end || !other->room.empty() || (kind == 2 && other->number != to)) continue;
                    deliver(*other, from(1, end->number, rest), news);
                }
            }
        }
        tell(news);
    }

    std::mutex mutex_;
    std::vector<std::shared_ptr<End>> ends_;
    std::map<std::string, std::set<std::uint32_t>> players_;  // of each room, also while their line is broken
    std::uint32_t last_number_ = 100;
};

const WebAddress kServer{.host = "relay.test", .path = "/"};

void testWebAddress() {
    const auto address = parseWebAddress("wss://relay.example.org");
    CHECK(address && address->secure && address->host == "relay.example.org" && address->port == 443);
    CHECK(address && address->path == "/");
    const auto here = parseWebAddress("ws://127.0.0.1:8787/v1/lobby");
    CHECK(here && !here->secure && here->host == "127.0.0.1" && here->port == 8787 && here->path == "/v1/lobby");
    for (const char* text : {"", "https://a.b", "wss://", "wss:///x", "wss://a:0", "wss://a:70000", "wss://a:1x",
                             "wss://a b", "wss://a/\r\nX: y"}) {
        CHECK(!parseWebAddress(text));
    }
}

// A client with a clock of its own.
struct Client {
    explicit Client(FakeServer& server) : relay(kServer, server.connector()) {}

    // What happened up to `now`.
    std::vector<Relay::Event> events(TimePoint now) {
        relay.update(now);
        std::vector<Relay::Event> events;
        while (auto event = relay.receive()) events.push_back(std::move(*event));
        return events;
    }
    RelayClient relay;
};

void testLobby() {
    const auto server = std::make_shared<FakeServer>();
    TimePoint now{1h};
    server->clock = [&now] { return now; };
    Client first(*server);
    CHECK(!first.relay.view().connected && !first.relay.view().tried);
    CHECK(!first.relay.openRoom(5, 1));  // without a number yet
    auto news = first.events(now);
    CHECK(news.size() == 1 && news[0].kind == Kind::Connected);
    CHECK(first.relay.view().connected);
    const std::array<std::uint8_t, 3> card = {7, 8, 9};
    first.relay.tellEverybody(card);

    // Whoever comes later sees what was told before, and both see each other's messages.
    Client second(*server);
    news = second.events(now);
    CHECK(news.size() == 2 && news[0].kind == Kind::Connected && news[1].kind == Kind::Message);
    if (news.size() != 2) return;
    CHECK(std::ranges::equal(news[1].bytes, card));
    const std::uint32_t first_number = news[1].number;
    second.relay.tellEverybody(std::array<std::uint8_t, 1>{1});
    news = first.events(now);
    CHECK(news.size() == 1 && news[0].kind == Kind::Message && news[0].bytes == std::vector<std::uint8_t>{1});
    if (news.size() != 1) return;
    const std::uint32_t second_number = news[0].number;
    CHECK(first_number != second_number);
    Client third(*server);
    third.events(now);
    second.relay.send(first_number, std::array<std::uint8_t, 2>{4, 4});
    news = first.events(now);
    CHECK(news.size() == 1 && news[0].number == second_number && news[0].bytes.size() == 2);
    CHECK(third.events(now).empty());

    // The one who leaves.
    {
        const Client gone(*server);
    }
    {
        Client fourth(*server);
        fourth.events(now);
        fourth.relay.tellEverybody(card);
        CHECK(first.events(now).size() == 1);
    }
    news = first.events(now);
    CHECK(news.size() == 1 && news[0].kind == Kind::Left && news[0].number != second_number);
}

void testPing() {
    const auto server = std::make_shared<FakeServer>();
    TimePoint now{1h};
    TimePoint answer = now;
    server->clock = [&answer] { return answer; };
    Client client(*server);
    // The answer counts from when it arrived, however late it is looked at.
    for (int i = 0; i < 4; ++i) {
        answer = now + 40ms + i * 1ms;
        client.events(now);
        CHECK(client.relay.view().round_trip_ms.has_value() == (i != 0));
        now += 60ms;
        client.events(now);
        CHECK(client.relay.view().round_trip_ms == 40.0f);
        now += 1s;
    }
    // Then only now and then: these keep the line open and say when it is gone.
    const auto pings = [&](std::chrono::seconds time) {
        int count = 0;
        for (const TimePoint end = now + time; now < end; now += 20ms) {
            answer = now + 30ms;
            const float before = client.relay.view().round_trip_ms.value_or(0.0f);
            client.events(now);
            count += client.relay.view().round_trip_ms != before ? 1 : 0;
        }
        return count;
    };
    pings(300s);
    CHECK(client.relay.view().round_trip_ms == 30.0f && client.relay.view().connected);
    CHECK(server->connections == 1);
    server->set([](FakeServer& it) { it.answers = false; });
    for (const TimePoint end = now + 41s; now < end; now += 20ms) client.events(now);
    CHECK(server->connections >= 2);  // no answer: the line is dead, so there is a new one
}

void testReconnect() {
    const auto server = std::make_shared<FakeServer>();
    TimePoint now{1h};
    server->clock = [&now] { return now; };
    server->set([](FakeServer& it) { it.reachable = false; });
    Client client(*server);
    const auto run = [&](std::chrono::milliseconds time) {
        std::vector<Relay::Event> all;
        for (const TimePoint end = now + time; now < end; now += 20ms) {
            for (auto& event : client.events(now)) all.push_back(std::move(event));
        }
        return all;
    };
    CHECK(run(100ms).empty() && client.relay.view().tried && !client.relay.view().connected);
    // Again after 1, 2, 5, 10 and 30 seconds, and then every 30.
    run(600s);
    CHECK(server->connections >= 22 && server->connections <= 26);
    server->set([](FakeServer& it) { it.reachable = true; });
    auto news = run(31s);
    CHECK(news.size() == 1 && news[0].kind == Kind::Connected);

    Client other(*server);
    other.events(now);
    client.relay.tellEverybody(std::array<std::uint8_t, 1>{1});
    news = other.events(now);
    CHECK(news.size() == 1);
    if (news.size() != 1) return;
    const std::uint32_t number = news[0].number;
    // The relay has not noticed that the line broke: the player keeps the number, and nobody sees them leave.
    server->cut(number, false);
    news = run(1500ms);
    CHECK(news.size() == 2 && news[0].kind == Kind::Lost && news[1].kind == Kind::Connected);
    client.relay.tellEverybody(std::array<std::uint8_t, 1>{2});
    news = other.events(now);
    CHECK(news.size() == 1 && news[0].kind == Kind::Message && news[0].number == number);
    // It has noticed. The number is still the same.
    server->cut(number);
    run(1500ms);
    client.relay.tellEverybody(std::array<std::uint8_t, 1>{3});
    news = other.events(now);
    CHECK(news.size() == 2 && news[0].kind == Kind::Left && news[0].number == number);
    CHECK(news.size() == 2 && news[1].kind == Kind::Message && news[1].number == number);
}

void testUsedUp() {
    const auto server = std::make_shared<FakeServer>();
    TimePoint now{1h};
    server->clock = [&now] { return now; };
    Client client(*server);
    client.events(now);
    CHECK(client.relay.view().opens_in == 0s);
    server->set([](FakeServer& it) { it.opens_in = 2h; });
    server->tellTime();
    CHECK(client.events(now).empty());
    CHECK(client.relay.view().opens_in == 2h);
    now += 30min;
    client.events(now);
    CHECK(client.relay.view().opens_in == 90min);
    now += 91min;
    client.events(now);
    CHECK(client.relay.view().opens_in == 0s);
}

// Players with a home network and the relay, each as net/player_finder.h serves them.
class World {
public:
    struct Pc {
        std::uint64_t id = 0;
        NetAddress address;
        bool at_home = true;
        bool firewall = false;  // lets in only what others send to everybody
        std::unique_ptr<RelayClient> relay;
        std::unique_ptr<PlayerList> list;
    };

    World() {
        server->clock = [this] { return now; };
    }

    Pc& add(const std::string& name, bool at_home, bool relay = true) {
        Pc& pc = pcs_.emplace_back();
        pc.id = 1000 + pcs_.size();
        pc.address = {.host = 0xc0a80100u + static_cast<std::uint32_t>(pcs_.size()), .port = 47801};
        pc.at_home = at_home;
        if (relay) pc.relay = std::make_unique<RelayClient>(kServer, server->connector());
        pc.list = std::make_unique<PlayerList>(pc.id, PlayerCard{.name = name, .program = 7}, now);
        return pc;
    }
    void run(std::chrono::milliseconds time) {
        for (const TimePoint end = now + time; now < end; now += 10ms) {
            for (Pc& pc : pcs_) {
                if (pc.list) step(pc);
            }
        }
    }

    std::shared_ptr<FakeServer> server = std::make_shared<FakeServer>();
    TimePoint now{1h};

private:
    void step(Pc& pc) {
        if (pc.relay) {
            pc.relay->update(now);
            while (const auto event = pc.relay->receive()) {
                switch (event->kind) {
                    case Kind::Connected: pc.list->relayConnected(now); break;
                    case Kind::Lost: pc.list->relayLost(now); break;
                    case Kind::Message: pc.list->receive(event->bytes, relayAddress(event->number), now); break;
                    case Kind::Left: pc.list->relayLeft(event->number); break;
                }
            }
            const std::optional<float> round_trip = pc.relay->view().round_trip_ms;
            pc.list->setRelayRoundTrip(round_trip ? std::optional(*round_trip + 20.0f) : std::nullopt);
        }
        pc.list->update(now);
        while (const auto packet = pc.list->nextPacket(now)) {
            if (packet->to == PlayerList::kEverybodyAtRelay) {
                pc.relay->tellEverybody(packet->bytes);
            } else if (packet->to && isRelayed(*packet->to)) {
                pc.relay->send(relayNumber(*packet->to), packet->bytes);
            } else if (pc.at_home) {
                for (Pc& to : pcs_) {
                    const bool reaches = packet->to ? *packet->to == to.address && !to.firewall : true;
                    if (to.list && to.at_home && reaches) to.list->receive(packet->bytes, pc.address, now);
                }
            }
        }
    }

    std::deque<Pc> pcs_;
};

std::optional<PlayerList::Player> seen(const World::Pc& pc, const World::Pc& other) {
    return pc.list->player(other.id);
}

void testTwoWays() {
    World world;
    World::Pc& home = world.add("Home", true);
    World::Pc& near = world.add("Near", true);
    World::Pc& far = world.add("Far", false);
    World::Pc& old = world.add("Old", true, false);  // without the relay
    world.run(2s);
    CHECK(seen(home, near) && !seen(home, near)->relayed && seen(home, near)->ping_ms.value_or(99.0f) < 25.0f);
    CHECK(seen(home, old) && !seen(home, old)->relayed && !seen(far, old));
    // From both PCs to the relay.
    CHECK(seen(home, far) && seen(home, far)->relayed && seen(home, far)->ping_ms.value_or(0.0f) == 40.0f);
    CHECK(seen(far, home) && seen(far, home)->relayed && seen(far, home)->card.name == "Home");
    CHECK(home.list->players().size() == 3 && far.list->players().size() == 2);

    // Nobody plays for an hour: that must cost next to nothing.
    const std::uint64_t before = world.server->lobby_messages;
    world.run(1h);
    CHECK(world.server->lobby_messages - before <= 3);
    CHECK(home.list->players().size() == 3);

    // The home network goes away, and the relay stays.
    near.at_home = false;
    world.run(8s);
    CHECK(seen(home, near) && seen(home, near)->relayed && seen(near, home) && seen(near, home)->relayed);
    CHECK(!seen(near, old));
    near.at_home = true;
    world.run(2s);
    CHECK(seen(home, near) && !seen(home, near)->relayed);

    // A new name goes out once.
    PlayerCard card = far.list->card();
    card.name = "Farther";
    const std::uint64_t named = world.server->lobby_messages;
    far.list->setCard(card);
    world.run(1s);
    CHECK(seen(home, far)->card.name == "Farther" && world.server->lobby_messages - named == 1);

    // Out of the relay, and then away altogether.
    far.relay.reset();
    far.list.reset();
    near.relay.reset();
    near.list->relayLost(world.now);
    world.run(100ms);
    CHECK(!seen(home, far) && seen(home, near) && !seen(home, near)->relayed);
}

void testRelayGoesAway() {
    World world;
    World::Pc& one = world.add("One", false);
    World::Pc& two = world.add("Two", false);
    world.run(2s);
    CHECK(seen(one, two) && seen(two, one));
    // A moment without it: nobody disappears.
    world.server->cut();
    bool always = true;
    for (int i = 0; i < 500; ++i) {
        world.run(10ms);
        always = always && seen(one, two) && seen(two, one);
    }
    CHECK(always);
    CHECK(seen(one, two)->ping_ms.has_value());
    // For good.
    world.server->set([](FakeServer& it) { it.reachable = false; });
    world.server->cut();
    world.run(7s);
    CHECK(seen(one, two).has_value());
    world.run(2s);
    CHECK(!seen(one, two) && !seen(two, one));
    world.server->set([](FakeServer& it) { it.reachable = true; });
    world.run(31s);
    CHECK(seen(one, two) && seen(two, one));
    // One of them left in the moment without it.
    world.server->cut();
    two.relay.reset();
    two.list.reset();
    world.run(6s);
    CHECK(!seen(one, two));
}

void testQuestionOverRelay() {
    using Asked = PlayerList::Asked;
    using Answer = PlayerList::Answer;
    World world;
    World::Pc& one = world.add("One", false);
    World::Pc& two = world.add("Two", false);
    world.run(2s);
    const auto quiet = [&world](std::chrono::seconds time) {
        const std::uint64_t before = world.server->lobby_messages;
        world.run(time);
        return world.server->lobby_messages == before;
    };
    // Yes.
    CHECK(one.list->ask({.player = two.id, .number = 77, .wish = Wish::Training}, 0, world.now));
    world.run(100ms);
    const auto question = two.list->question();
    CHECK(question && question->player == one.id && question->number == 77 && question->wish == Wish::Training &&
          question->relayed && !question->agreed);
    CHECK(!one.list->partner() && !two.list->partner());
    two.list->answer(77, Answer::Yes, 0);
    world.run(100ms);
    CHECK(one.list->asked() == Asked::Yes && two.list->stands(77));
    CHECK(one.list->partner() && isRelayed(*one.list->partner()));
    CHECK(two.list->partner() && isRelayed(*two.list->partner()) && *one.list->partner() != *two.list->partner());
    one.list->takeBack();
    world.run(100ms);
    CHECK(!two.list->stands(77) && !two.list->question() && !two.list->partner() && quiet(20s));

    // No, and the answer gets lost with the connection. It is said again.
    CHECK(one.list->ask({.player = two.id, .number = 78}, 0, world.now));
    world.run(100ms);
    world.server->cut(std::nullopt, false);
    two.list->answer(78, Answer::No);
    world.run(5s);
    CHECK(one.list->asked() == Asked::No);
    one.list->takeBack();
    world.run(100ms);
    CHECK(quiet(20s));

    // Both at once: the lower number counts.
    CHECK(one.list->ask({.player = two.id, .number = 90}, 0, world.now));
    CHECK(two.list->ask({.player = one.id, .number = 80}, 0, world.now));
    world.run(100ms);
    const auto agreed = one.list->question();
    CHECK(agreed && agreed->agreed && agreed->number == 80 && agreed->relayed && !two.list->question());
    one.list->answer(80, Answer::Yes, 0);
    world.run(100ms);
    CHECK(two.list->asked() == Asked::Yes && one.list->partner() && two.list->partner());
    two.list->takeBack();
    world.run(100ms);

    // Nobody answers, and the line of the one who asked breaks for good: the question does not stay.
    CHECK(one.list->ask({.player = two.id, .number = 91}, 0, world.now));
    world.run(100ms);
    CHECK(two.list->question().has_value());
    world.run(31s);
    CHECK(one.list->asked() == Asked::NoAnswer && !two.list->question());
}

// At home the two reach each other only in one direction, which is no way for a match.
void testFirewallAtHome() {
    World world;
    World::Pc& one = world.add("One", true);
    World::Pc& two = world.add("Two", true);
    two.firewall = true;
    one.firewall = true;
    world.run(3s);
    CHECK(seen(one, two) && seen(one, two)->relayed && seen(two, one) && seen(two, one)->relayed);
    one.firewall = two.firewall = false;
    world.run(3s);
    CHECK(!seen(one, two)->relayed && !seen(two, one)->relayed);
}

// Somebody else says to be a player who is there.
void testStolenId() {
    World world;
    World::Pc& one = world.add("One", false);
    World::Pc& two = world.add("Two", false);
    World::Pc& thief = world.add("Thief", false);
    world.run(2s);
    thief.list = std::make_unique<PlayerList>(two.id, PlayerCard{.name = "Thief", .program = 7}, world.now - 1h);
    thief.list->relayConnected(world.now);
    world.run(3s);
    CHECK(seen(one, two) && seen(one, two)->card.name == "Two");
}

// The real thing: threads, sessions and rooms, only the relay is made up.
struct Someone {
    std::unique_ptr<PlayerFinder> finder;
    std::shared_ptr<OnlineMatch> match;
    std::unique_ptr<MatchMaker> maker;
    std::optional<MatchMaker::Failure> failure;

    void update() {
        if (const auto why = maker->update(Clock::now())) failure = why;
    }
    std::optional<PlayerList::Player> find(const std::string& name) const {
        return finder->withList([&name](const PlayerList& list) -> std::optional<PlayerList::Player> {
            for (const PlayerList::Player& player : list.players()) {
                if (player.card.name == name) return player;
            }
            return std::nullopt;
        });
    }
    std::optional<PlayerList::Question> question() const {
        return finder->withList([](const PlayerList& list) { return list.question(); });
    }
    bool connected() const { return maker->state() == MatchMaker::State::Connected; }
};

constexpr std::uint32_t kThisPc = 0x7f000001;

class Internet {
public:
    Someone& add(const std::string& name, bool can_host = true) {
        Someone& someone = players_.emplace_back();
        std::string error;
        someone.finder = PlayerFinder::start({.own = {.host = kThisPc, .port = 0},
                                              .everybody = [] { return std::vector<NetAddress>(); },
                                              .card = {.name = name, .can_host = can_host, .program = 7},
                                              .relay = std::make_shared<RelayClient>(kServer, server->connector())},
                                             error);
        CHECK(someone.finder != nullptr);
        const auto open = [&someone](const OnlineMatch::Options& options, std::string& why) {
            someone.match = OnlineMatch::start(options, why);
            return someone.match;
        };
        someone.maker = std::make_unique<MatchMaker>(*someone.finder, open, kThisPc);
        return someone;
    }
    template <class Done>
    bool run(std::chrono::milliseconds limit, Done done) {
        for (const auto end = Clock::now() + limit; Clock::now() < end; std::this_thread::sleep_for(2ms)) {
            for (Someone& someone : players_) someone.update();
            if (done()) return true;
        }
        return done();
    }

    std::shared_ptr<FakeServer> server = std::make_shared<FakeServer>();

private:
    std::deque<Someone> players_;
};

constexpr std::chrono::seconds kSoon{5};

bool askAndSayYes(Internet& net, Someone& asker, Someone& other, const std::string& name) {
    CHECK(net.run(kSoon, [&] { return asker.find(name).has_value(); }));
    const auto player = asker.find(name);
    if (!player) return false;
    CHECK(player->relayed);
    asker.maker->ask(player->id, Clock::now());
    CHECK(asker.maker->state() == MatchMaker::State::Asking && !asker.match);
    CHECK(net.run(kSoon, [&] { return other.question().has_value(); }));
    const auto question = other.question();
    if (!question) return false;
    CHECK(question->relayed);
    other.maker->sayYes(*question, Clock::now());
    CHECK(net.run(kSoon, [&] { return asker.connected() && other.connected(); }));
    return asker.match && other.match && asker.connected() && other.connected();
}

void testMatchOverRelay() {
    Internet net;
    Someone& first = net.add("First");
    Someone& second = net.add("Second");
    Someone& third = net.add("Third");
    if (!askAndSayYes(net, first, second, "Second")) return;
    CHECK(first.match->status().role == MatchSession::Role::Host);
    CHECK(second.match->status().role == MatchSession::Role::Guest);
    first.match->sendMessage(MatchSession::kFirstFreeMessage, {1, 2, 3});
    CHECK(net.run(kSoon, [&] { return second.match->takeMessage().has_value(); }));
    CHECK(net.run(kSoon, [&] { return first.match->status().line.measured; }));
    CHECK(net.run(kSoon, [&] {
        const auto one = third.find("First");
        return one && one->card.busy;
    }));

    // In the lobby of a match nothing happens most of the time: about ten packets a second keep the line measured.
    std::uint64_t before = 0;
    net.server->set([&before](FakeServer& it) { before = it.room_messages; });
    net.run(2s, [] { return false; });
    std::uint64_t after = 0;
    net.server->set([&after](FakeServer& it) { after = it.room_messages; });
    std::printf("  %.0f packets a second while nothing happens\n", static_cast<double>(after - before) / 2.0);
    CHECK(after - before <= 60 && after - before >= 20);

    // The lines break in the middle of the match, both of them. It goes on.
    net.server->cut();
    first.match->sendMessage(MatchSession::kFirstFreeMessage, {4});
    CHECK(net.run(kSoon, [&] { return second.match->takeMessage().has_value(); }));
    CHECK(first.connected() && second.connected() && !first.failure && !second.failure);

    first.maker->stop();
    CHECK(net.run(kSoon, [&] { return second.match->status().phase == MatchSession::Phase::Ended; }));
    CHECK(second.match->status().end_reason == EndReason::Left);
    second.maker->stop();
    first.match.reset();
    second.match.reset();
    // And the other way round.
    CHECK(net.run(kSoon, [&] {
        const auto one = second.find("First");
        return one && !one->card.busy;
    }));
    if (askAndSayYes(net, second, first, "First")) {
        CHECK(second.match->status().role == MatchSession::Role::Host);
    }
}

void testNoRoom() {
    using Failure = MatchMaker::Failure;
    Internet net;
    Someone& first = net.add("First", false);
    Someone& second = net.add("Second");
    CHECK(net.run(kSoon, [&] { return first.find("Second") && second.find("First"); }));
    const auto player = first.find("Second");
    if (!player) return;
    // Whoever can only be player 2 is, also here.
    if (askAndSayYes(net, first, second, "Second")) {
        CHECK(first.match->status().role == MatchSession::Role::Guest);
    }
    first.maker->stop();
    second.maker->stop();
    first.match.reset();
    second.match.reset();
    first.failure.reset();
    second.failure.reset();
    CHECK(net.run(kSoon, [&] {
        const auto there = first.find("Second");
        return there && !there->card.busy;
    }));

    // No answer from the other player.
    first.maker->ask(player->id, Clock::now());
    CHECK(net.run(kSoon, [&] { return second.question().has_value(); }));
    second.maker->sayNo(*second.question());
    CHECK(net.run(kSoon, [&] { return first.failure.has_value(); }));
    CHECK(first.failure == Failure::No);
    first.failure.reset();

    // The day's share is used up: nobody is asked at all.
    net.server->set([](FakeServer& it) { it.opens_in = 1h; });
    net.server->tellTime();
    CHECK(net.run(kSoon, [&] { return first.finder->relay()->view().opens_in > 0s; }));
    first.maker->ask(player->id, Clock::now());
    CHECK(net.run(kSoon, [&] { return first.failure.has_value(); }));
    CHECK(first.failure == Failure::UsedUp && !second.question());
    first.failure.reset();
    net.server->set([](FakeServer& it) { it.opens_in = 0s; });
    net.server->tellTime();
    CHECK(net.run(kSoon, [&] { return first.finder->relay()->view().opens_in == 0s; }));

    // The relay lets nobody into the room.
    net.server->set([](FakeServer& it) { it.refuses_rooms = 429; });
    first.maker->ask(player->id, Clock::now());
    CHECK(net.run(kSoon, [&] { return second.question().has_value(); }));
    if (const auto question = second.question()) second.maker->sayYes(*question, Clock::now());
    CHECK(net.run(20s, [&] { return first.failure.has_value() && second.failure.has_value(); }));
    // Both are told the same, whichever of them gave up first.
    CHECK(first.failure == Failure::NoRoom && second.failure == Failure::NoRoom);
}

}  // namespace

int main() {
    testWebAddress();
    testLobby();
    testPing();
    testReconnect();
    testUsedUp();
    testTwoWays();
    testRelayGoesAway();
    testQuestionOverRelay();
    testFirewallAtHome();
    testStolenId();
    testMatchOverRelay();
    testNoRoom();
    std::printf("relay tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
