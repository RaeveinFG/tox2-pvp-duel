// Two online matches in one process, over real sockets on this PC only (127.0.0.1).

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "net/match_maker.h"
#include "net/online_match.h"
#include "net/player_finder.h"
#include "net/player_list.h"
#include "net/windows_firewall.h"

namespace {

using tox2::net::EndReason;
using tox2::net::LineSimulator;
using tox2::net::MatchMaker;
using tox2::net::MatchSession;
using tox2::net::NetAddress;
using tox2::net::NetPad;
using tox2::net::OnlineMatch;
using tox2::net::PlayerFinder;
using tox2::net::PlayerList;
using tox2::net::Wish;
using Clock = std::chrono::steady_clock;

int g_passed = 0;
int g_failed = 0;

void check(bool ok, const char* text, int line) {
    if (ok) {
        ++g_passed;
    } else {
        ++g_failed;
        std::printf("FAILED line %d: %s\n", line, text);
    }
}
#define CHECK(condition) check((condition), #condition, __LINE__)

constexpr std::uint32_t kThisPc = 0x7f000001u;

template <class Done>
bool waitUntil(std::chrono::milliseconds limit, Done done) {
    const auto end = Clock::now() + limit;
    while (!done()) {
        if (Clock::now() >= end) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

NetPad padFor(std::uint32_t player, std::uint32_t tick) {
    const std::uint32_t mixed = (tick * 2654435761u) ^ (player * 40503u);
    return {.buttons = static_cast<std::uint16_t>(mixed >> 8),
            .left_x = static_cast<std::uint8_t>(mixed),
            .left_y = static_cast<std::uint8_t>(mixed >> 24)};
}

// One player's game: takes ticks as fast as they come and remembers the pads it was given.
struct Player {
    explicit Player(OnlineMatch& online_match, std::uint32_t player_number, std::uint32_t tick_count)
        : match(online_match), number(player_number), ticks(tick_count) {}

    void play() {
        match.noteLoaded(200 + number);
        while (!match.loadedReady()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        peer_loaded = match.peerLoaded().value_or(0);
        match.beginRun(77);
        while (!match.runReady()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        std::uint64_t state = 1469598103934665603ull;
        for (std::uint32_t tick = 0; tick < ticks; ++tick) {
            match.addLocalPad(padFor(number, tick));
            while (!match.padsReady()) std::this_thread::sleep_for(std::chrono::microseconds(200));
            const auto pads = match.takePads();
            if (!pads) return;
            for (const NetPad& pad : *pads) {
                state = (state ^ pad.buttons ^ (std::uint64_t{pad.left_x} << 16)) * 1099511628211ull;
            }
            // `differ_at` lets a test make the two games drift apart.
            match.addHash(tick + 1, tick + 1 == differ_at ? state + 1 : state);
            seen.push_back(*pads);
            if (match.status().desync_tick) return;
        }
    }

    OnlineMatch& match;
    std::uint32_t number;
    std::uint32_t ticks;
    std::uint32_t differ_at = 0;
    std::uint32_t peer_loaded = 0;
    std::vector<std::array<NetPad, 2>> seen;
};

struct Pair {
    std::unique_ptr<OnlineMatch> host;
    std::unique_ptr<OnlineMatch> guest;
};

Pair connect(const LineSimulator::Settings& line, std::uint32_t delay) {
    Pair pair;
    std::string error;
    OnlineMatch::Options host{.role = MatchSession::Role::Host, .own = {kThisPc, 0}, .delay = delay, .line = line};
    pair.host = OnlineMatch::start(host, error);
    CHECK(pair.host != nullptr);
    if (!pair.host) {
        std::printf("  %s\n", error.c_str());
        return pair;
    }
    OnlineMatch::Options guest{.role = MatchSession::Role::Guest,
                               .own = {kThisPc, 0},
                               .opponent = pair.host->local(),
                               .delay = delay,
                               .line = line};
    pair.guest = OnlineMatch::start(guest, error);
    CHECK(pair.guest != nullptr);
    if (!pair.guest) return pair;
    CHECK(waitUntil(std::chrono::seconds(5), [&] {
        return pair.host->status().phase == MatchSession::Phase::Connected &&
               pair.guest->status().phase == MatchSession::Phase::Connected;
    }));
    return pair;
}

void testFight(const char* name, const LineSimulator::Settings& line, std::uint32_t delay, std::uint32_t ticks) {
    Pair pair = connect(line, delay);
    if (!pair.guest) return;
    Player first(*pair.host, 0, ticks);
    Player second(*pair.guest, 1, ticks);
    const auto start = Clock::now();
    std::thread other([&] { second.play(); });
    first.play();
    other.join();
    const double took = std::chrono::duration<double>(Clock::now() - start).count();

    CHECK(first.seen.size() == ticks);
    CHECK(first.seen == second.seen);
    CHECK(first.peer_loaded == 201 && second.peer_loaded == 200);
    const OnlineMatch::Status status = pair.host->status();
    bool own_pads_right = first.seen.size() == ticks;
    for (std::uint32_t tick = status.delay; tick < ticks && own_pads_right; ++tick) {
        own_pads_right = first.seen[tick][0] == padFor(0, tick - status.delay) &&
                         first.seen[tick][1] == padFor(1, tick - status.delay);
    }
    CHECK(own_pads_right);
    CHECK(status.delay == pair.guest->status().delay);
    CHECK(!status.desync_tick && !pair.guest->status().desync_tick);
    CHECK(status.hashes_compared > ticks / 2);
    std::printf("  %-28s delay %u: %u ticks in %.2f s, ping %.1f ms, %llu packets, %u hashes compared\n", name,
                status.delay, ticks, took, status.line.round_trip_ms,
                static_cast<unsigned long long>(status.packets_sent), status.hashes_compared);

    // One side leaves; the other hears about it at once.
    pair.guest.reset();
    CHECK(waitUntil(std::chrono::seconds(2), [&] { return pair.host->status().phase == MatchSession::Phase::Ended; }));
    CHECK(pair.host->status().end_reason == EndReason::Left);
}

void testDesync() {
    Pair pair = connect({}, 2);
    if (!pair.guest) return;
    Player first(*pair.host, 0, 400);
    Player second(*pair.guest, 1, 400);
    second.differ_at = 150;
    std::thread other([&] {
        second.play();
        if (second.match.status().desync_tick) second.match.close(EndReason::Desync);
    });
    first.play();
    if (first.match.status().desync_tick) first.match.close(EndReason::Desync);
    other.join();
    const auto host = pair.host->status();
    const auto guest = pair.guest->status();
    CHECK(host.desync_tick == 150u || guest.desync_tick == 150u);
    CHECK(waitUntil(std::chrono::seconds(2), [&] {
        return pair.host->status().phase == MatchSession::Phase::Ended &&
               pair.guest->status().phase == MatchSession::Phase::Ended;
    }));
    CHECK(pair.host->status().end_reason == EndReason::Desync);
    CHECK(pair.guest->status().end_reason == EndReason::Desync);
}

void testThirdPlayer() {
    Pair pair = connect({}, 1);
    if (!pair.guest) return;
    std::string error;
    OnlineMatch::Options options{
            .role = MatchSession::Role::Guest, .own = {kThisPc, 0}, .opponent = pair.host->local()};
    const auto third = OnlineMatch::start(options, error);
    CHECK(third != nullptr);
    CHECK(waitUntil(std::chrono::seconds(3), [&] { return third->status().phase == MatchSession::Phase::Ended; }));
    CHECK(third->status().end_reason == EndReason::Busy);
    CHECK(pair.host->status().phase == MatchSession::Phase::Connected);
    CHECK(pair.guest->status().phase == MatchSession::Phase::Connected);

    options.identity.build = 5;
    Pair waiting;
    waiting.host = OnlineMatch::start({.role = MatchSession::Role::Host, .own = {kThisPc, 0}}, error);
    CHECK(waiting.host != nullptr);
    options.opponent = waiting.host->local();
    const auto other_build = OnlineMatch::start(options, error);
    CHECK(waitUntil(std::chrono::seconds(3),
                    [&] { return other_build->status().phase == MatchSession::Phase::Ended; }));
    CHECK(other_build->status().end_reason == EndReason::VersionDiffers);
    CHECK(waiting.host->status().phase == MatchSession::Phase::Connecting);
}

void testMessages() {
    Pair pair = connect({.delay_ms = 5, .jitter_ms = 10, .loss_percent = 20}, 1);
    if (!pair.guest) return;
    constexpr std::uint8_t kKind = MatchSession::kFirstFreeMessage;
    for (std::uint8_t i = 0; i < 20; ++i) pair.host->sendMessage(kKind, {i, static_cast<std::uint8_t>(i * 3)});
    std::uint8_t next = 0;
    CHECK(waitUntil(std::chrono::seconds(10), [&] {
        while (const auto message = pair.guest->takeMessage()) {
            if (message->kind == kKind && message->bytes.size() == 2 && message->bytes[0] == next) ++next;
        }
        return next == 20;
    }));
}

// One player on the page with the list of players.
struct Someone {
    std::unique_ptr<PlayerFinder> finder;
    std::shared_ptr<OnlineMatch> match;
    std::unique_ptr<MatchMaker> maker;
    std::uint64_t build_shift = 0;  // makes this PC's end of a match another version than the list says
    bool no_socket = false;
    std::optional<MatchMaker::Failure> failure;  // the last one

    void update() {
        if (const auto news = maker->update(Clock::now())) failure = news;
    }
    bool connected() const { return maker->state() == MatchMaker::State::Connected; }
    std::vector<PlayerList::Player> players() const {
        return finder->withList([](const PlayerList& list) { return list.players(); });
    }
    std::optional<PlayerList::Player> find(const std::string& name) const {
        for (const PlayerList::Player& player : players()) {
            if (player.card.name == name) return player;
        }
        return std::nullopt;
    }
    std::optional<PlayerList::Question> question() const {
        return finder->withList([](const PlayerList& list) { return list.question(); });
    }
};

// Players on one network, whose ports stand in for the addresses of their PCs.
class Network {
public:
    Someone& add(const std::string& name, bool can_host = true, std::uint16_t port = 0) {
        if (port == 0) port = freePort();
        ports_->push_back({kThisPc, port});
        Someone& someone = players_.emplace_back();
        std::string error;
        someone.finder = PlayerFinder::start({.own = {kThisPc, port},
                                              .everybody = [ports = ports_] { return *ports; },
                                              .card = {.name = name, .can_host = can_host, .program = 7}},
                                             error);
        CHECK(someone.finder != nullptr);
        const auto open = [&someone](OnlineMatch::Options options, std::string& why) {
            options.identity.build += someone.build_shift;
            someone.match = someone.no_socket ? nullptr : std::shared_ptr(OnlineMatch::start(options, why));
            if (someone.no_socket) why = "no socket";
            return someone.match;
        };
        someone.maker = std::make_unique<MatchMaker>(*someone.finder, open, kThisPc);
        return someone;
    }
    // Everybody goes on until it is done or the time is over.
    template <class Done>
    bool run(std::chrono::milliseconds limit, Done done) {
        return waitUntil(limit, [&] {
            for (Someone& someone : players_) someone.update();
            return done();
        });
    }

private:
    static std::uint16_t freePort() {
        std::string error;
        const auto match = OnlineMatch::start({.role = MatchSession::Role::Host, .own = {kThisPc, 0}}, error);
        return match ? match->local().port : std::uint16_t{0};
    }

    // Every PC is there before the next one looks for others, so the first ones only learn of the later ones by being
    // told, as on a real network.
    std::shared_ptr<std::vector<NetAddress>> ports_ = std::make_shared<std::vector<NetAddress>>();
    std::deque<Someone> players_;  // each stays where it is, because its functions point to it
};

constexpr std::chrono::seconds kSoon{5};

void askAndSayYes(Network& network, Someone& asker, Someone& other, const char* name) {
    CHECK(network.run(kSoon, [&] { return asker.find(name).has_value(); }));
    if (const auto player = asker.find(name)) asker.maker->ask(player->id, Clock::now());
    CHECK(asker.maker->state() == MatchMaker::State::Asking && asker.maker->partner().card.name == name);
    CHECK(network.run(kSoon, [&] { return other.question().has_value(); }));
    if (const auto question = other.question()) other.maker->sayYes(*question, Clock::now());
    CHECK(other.maker->state() == MatchMaker::State::Connecting);
    const auto start = Clock::now();
    CHECK(network.run(kSoon, [&] { return asker.connected() && other.connected(); }));
    const std::chrono::duration<double, std::milli> took = Clock::now() - start;
    std::printf("  connected %.0f ms after the yes\n", took.count());
}

void testAskAndPlay() {
    Network network;
    Someone& first = network.add("First");
    Someone& second = network.add("Second");
    Someone& third = network.add("Third");
    askAndSayYes(network, first, second, "Second");
    if (!first.match || !second.match) return;
    CHECK(first.match->status().role == MatchSession::Role::Host);
    CHECK(second.match->status().role == MatchSession::Role::Guest);
    CHECK(second.maker->partner().card.name == "First" && first.maker->wish() == Wish::Match);
    // The two are in the same match.
    first.match->sendMessage(MatchSession::kFirstFreeMessage, {1, 2, 3});
    CHECK(network.run(kSoon, [&] { return second.match->takeMessage().has_value(); }));
    // Everybody else sees that they play, and learns it when asking.
    CHECK(network.run(kSoon, [&] {
        const auto one = third.find("First");
        const auto two = third.find("Second");
        return one && two && one->card.busy && two->card.busy;
    }));
    if (const auto player = third.find("First")) third.maker->ask(player->id, Clock::now());
    CHECK(network.run(kSoon, [&] { return third.failure.has_value(); }));
    CHECK(third.failure == MatchMaker::Failure::Busy && third.maker->state() == MatchMaker::State::Idle);
    CHECK(first.connected() && second.connected());

    // One of them has enough. The other end notices it by the match itself.
    first.maker->stop();
    CHECK(network.run(kSoon, [&] { return second.match->status().phase == MatchSession::Phase::Ended; }));
    CHECK(second.match->status().end_reason == EndReason::Left);
    second.maker->stop();
    CHECK(network.run(kSoon, [&] {
        const auto one = second.find("First");
        const auto two = first.find("Second");
        return one && two && !one->card.busy && !two->card.busy;
    }));
    // The other way round this time.
    askAndSayYes(network, second, first, "First");
    CHECK(second.match->status().role == MatchSession::Role::Host);
    CHECK(!first.failure && !second.failure);
}

void testWhoHosts() {
    Network network;
    Someone& first = network.add("First", false);
    Someone& second = network.add("Second");
    askAndSayYes(network, first, second, "Second");
    if (!first.match || !second.match) return;
    CHECK(first.match->status().role == MatchSession::Role::Guest);
    CHECK(second.match->status().role == MatchSession::Role::Host);
}

void testNoMatch() {
    using Failure = MatchMaker::Failure;
    Network network;
    Someone& first = network.add("First");
    Someone& second = network.add("Second");
    CHECK(network.run(kSoon, [&] { return first.find("Second") && second.find("First"); }));
    const auto found = first.find("Second");
    if (!found) return;
    const std::uint64_t id = found->id;
    const auto fails = [&](Someone& who, Failure why, std::optional<Failure> or_why = std::nullopt) {
        const bool failed = network.run(kSoon, [&] { return who.failure.has_value(); });
        const bool right = (who.failure == why || (or_why && who.failure == or_why)) &&
                           who.maker->state() == MatchMaker::State::Idle;
        who.failure.reset();
        return failed && right;
    };
    // No.
    first.maker->ask(id, Clock::now());
    CHECK(network.run(kSoon, [&] { return second.question().has_value(); }));
    second.maker->sayNo(*second.question());
    CHECK(fails(first, Failure::No));
    // Taken back while the other one still thinks: nobody has to be told.
    first.maker->ask(id, Clock::now());
    CHECK(network.run(kSoon, [&] { return second.question().has_value(); }));
    first.maker->stop();
    CHECK(network.run(kSoon, [&] { return !second.question(); }));
    CHECK(!first.failure && !second.failure);
    // The asker leaves right after the yes. Its end answers nobody.
    first.maker->ask(id, Clock::now());
    CHECK(network.run(kSoon, [&] { return second.question().has_value(); }));
    const auto question = *second.question();
    first.maker->stop();
    second.maker->sayYes(question, Clock::now());
    CHECK(fails(second, Failure::TakenBack));
    // The two ends do not fit together.
    first.build_shift = 1;
    first.maker->ask(id, Clock::now());
    CHECK(network.run(kSoon, [&] { return second.question().has_value(); }));
    second.maker->sayYes(*second.question(), Clock::now());
    CHECK(fails(second, Failure::NoConnection));
    // Without a line between them that is over so fast that the yes can be gone before the first one sees it.
    CHECK(fails(first, Failure::TakenBack, Failure::No));
    first.build_shift = 0;
    // This PC cannot open its end.
    first.no_socket = true;
    first.maker->ask(id, Clock::now());
    CHECK(fails(first, Failure::NoSocket) && first.maker->error() == "no socket");
    first.no_socket = false;
    CHECK(!second.question());
    // The other player is gone.
    second.maker->stop();
    second.finder->withList([](PlayerList& list) { list.setCard({.name = "Second", .program = 7}); });
    first.maker->ask(id + 1, Clock::now());
    CHECK(fails(first, Failure::Gone));
    // All of that leaves both free.
    askAndSayYes(network, first, second, "Second");
}

// Both press the button at the same moment, again and again.
void testBothAsk() {
    Network network;
    Someone& first = network.add("First");
    Someone& second = network.add("Second");
    CHECK(network.run(kSoon, [&] { return first.find("Second") && second.find("First"); }));
    const auto second_id = first.find("Second");
    const auto first_id = second.find("First");
    if (!first_id || !second_id) return;
    int first_hosts = 0;
    constexpr int kTimes = 12;
    for (int i = 0; i < kTimes; ++i) {
        first.maker->ask(second_id->id, Clock::now());
        std::this_thread::sleep_for(std::chrono::milliseconds(i % 4 * 7));
        second.maker->ask(first_id->id, Clock::now());
        CHECK(network.run(kSoon, [&] { return first.connected() && second.connected(); }));
        CHECK(!first.failure && !second.failure);
        if (!first.match || !second.match) return;
        CHECK(first.match->status().role != second.match->status().role);
        if (first.match->status().role == MatchSession::Role::Host) ++first_hosts;
        first.maker->stop();
        second.maker->stop();
        CHECK(network.run(kSoon, [&] {
            const auto one = second.find("First");
            const auto two = first.find("Second");
            return one && two && !one->card.busy && !two->card.busy;
        }));
    }
    std::printf("  both asked %d times, the first one hosts %d times\n", kTimes, first_hosts);
}

// A PC whose port is taken by another program still finds the others, and they find it.
void testPortTaken() {
    std::string error;
    const auto takes_port = OnlineMatch::start({.role = MatchSession::Role::Host, .own = {kThisPc, 0}}, error);
    CHECK(takes_port != nullptr);
    if (!takes_port) return;
    Network network;
    Someone& second = network.add("Second");
    Someone& first = network.add("First", true, takes_port->local().port);
    CHECK(!first.finder->sharesPort() && second.finder->sharesPort());
    askAndSayYes(network, second, first, "First");
}

// Where the calls to everybody go.
void testOwnAddresses() {
    for (const tox2::net::OwnAddress& address : tox2::net::ownAddresses()) {
        CHECK(address.host != 0 && address.host >> 24 != 127);
        CHECK((address.everyone & address.host) == address.host);
        // Only how many there are goes to the log of a test run, never the address itself.
        std::printf("  a network of this PC%s\n", tox2::net::isTailscale(address.host) ? " (Tailscale)" : "");
    }
    CHECK(tox2::net::isTailscale(0x64400001) && tox2::net::isTailscale(0x647ffffe));
    CHECK(!tox2::net::isTailscale(0x64800001) && !tox2::net::isTailscale(0xc0a80101));
    // One route per PC there; the network itself and the address where its names are looked up are no PCs.
    CHECK(tox2::net::isTailscalePeer(0x64400001, 32) && !tox2::net::isTailscalePeer(0x64400000, 10));
    CHECK(!tox2::net::isTailscalePeer(0x64646464, 32) && !tox2::net::isTailscalePeer(0xc0a80101, 32));
    std::printf("  other PCs on Tailscale: %d\n", static_cast<int>(tox2::net::tailscalePeers().size()));
    const tox2::net::LineKind line = tox2::net::ownLineKind();
    std::printf("  this PC's line: %s\n", line == tox2::net::LineKind::Cable  ? "cable"
                                          : line == tox2::net::LineKind::WiFi ? "Wi-Fi"
                                                                              : "unknown");
}

void testAddresses() {
    std::string error;
    const auto first = OnlineMatch::start({.role = MatchSession::Role::Host, .own = {kThisPc, 0}}, error);
    CHECK(first != nullptr);
    CHECK(first->local().port != 0);
    // The same port twice: the second one has to say so instead of taking the packets of the first.
    CHECK(OnlineMatch::start({.role = MatchSession::Role::Host, .own = first->local()}, error) == nullptr);
    CHECK(!error.empty());
    std::printf("  port in use: %s\n", error.c_str());
    CHECK(error.find("127.") == std::string::npos);  // no text names an address
    // A guest can wait until somebody says where the host is.
    const auto guest = OnlineMatch::start({.role = MatchSession::Role::Guest, .own = {kThisPc, 0}}, error);
    CHECK(guest != nullptr);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    CHECK(guest->status().packets_sent == 0 && !guest->status().answered);
    guest->setOpponent(first->local());
    CHECK(waitUntil(std::chrono::seconds(3), [&] { return first->status().answered && guest->status().answered; }));
}

}  // namespace

void testFirewallRules() {
    using tox2::net::FirewallRule;
    using tox2::net::firewallRuleFor;
    const std::wstring program = L"C:\\Games\\tox2_game.exe";
    const std::wstring allow_udp =
            L"v2.10|Action=Allow|Active=TRUE|Dir=In|Protocol=17|Profile=Private|Profile=Public|"
            L"App=c:\\games\\Tox2_Game.exe|Name=tox2_game|Desc=tox2_game|Defer=User|";
    const std::wstring allow_tcp =
            L"v2.10|Action=Allow|Active=TRUE|Dir=In|Protocol=6|App=C:\\Games\\tox2_game.exe|Name=tox2_game|";
    const std::wstring block_udp =
            L"v2.10|Action=Block|Active=TRUE|Dir=In|Protocol=17|App=C:\\Games\\tox2_game.exe|Name=tox2_game|";
    const std::wstring block_off =
            L"v2.10|Action=Block|Active=FALSE|Dir=In|Protocol=17|App=C:\\Games\\tox2_game.exe|Name=tox2_game|";
    const std::wstring block_outgoing =
            L"v2.10|Action=Block|Active=TRUE|Dir=Out|Protocol=17|App=C:\\Games\\tox2_game.exe|Name=tox2_game|";
    const std::wstring block_all = L"v2.10|Action=Block|Active=TRUE|Dir=In|App=C:\\Games\\tox2_game.exe|";
    const std::wstring block_other =
            L"v2.10|Action=Block|Active=TRUE|Dir=In|Protocol=17|App=C:\\Games\\bin\\tox2_game.exe|Name=tox2_game|";
    const std::wstring block_port = L"v2.10|Action=Block|Active=TRUE|Dir=In|Protocol=17|LPort=5353|Name=mdns|";
    const auto says = [&program](std::vector<std::wstring> rules) { return firewallRuleFor(rules, program); };
    CHECK(says({}) == FirewallRule::None);
    CHECK(says({L"", L"|||", L"v2.10", L"=|=="}) == FirewallRule::None);
    CHECK(says({block_other, block_port, allow_tcp}) == FirewallRule::None);
    CHECK(says({block_off, block_outgoing}) == FirewallRule::None);
    CHECK(says({allow_udp}) == FirewallRule::Allowed);
    CHECK(says({block_udp}) == FirewallRule::Blocked);
    CHECK(says({block_all}) == FirewallRule::Blocked);
    CHECK(says({allow_udp, block_udp, allow_udp}) == FirewallRule::Blocked);
    CHECK(says({allow_udp, block_off, block_other}) == FirewallRule::Allowed);

    const auto start = Clock::now();
    const FirewallRule here = tox2::net::firewallRule();
    const std::chrono::duration<double, std::milli> took = Clock::now() - start;
    // Nobody has allowed or blocked the test program; on other systems there is nothing to read.
    CHECK(here == FirewallRule::None || here == FirewallRule::Unknown);
    std::printf("firewall: %s, read in %.1f ms\n", std::string(tox2::net::firewallRuleText(here)).c_str(),
                took.count());
}

int main() {
    testAddresses();
    testFirewallRules();
    testOwnAddresses();
    testAskAndPlay();
    testWhoHosts();
    testNoMatch();
    testBothAsk();
    testPortTaken();
    testFight("this PC", {}, 0, 3000);
    testFight("this PC, delay 2", {}, 2, 3000);
    testFight("20 ms ping, some loss", {.delay_ms = 10, .jitter_ms = 5, .loss_percent = 5, .double_percent = 3}, 0,
              300);
    testDesync();
    testThirdPlayer();
    testMessages();
    std::printf("online match tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
