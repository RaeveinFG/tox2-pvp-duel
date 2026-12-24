// The list of players who are online (net/player_list.h), several of them against each other over made-up lines,
// without sockets and without a clock.

#include "net/player_list.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "net/line_simulator.h"

namespace {

using namespace std::chrono_literals;
using tox2::net::cleanName;
using tox2::net::LineKind;
using tox2::net::LineSimulator;
using tox2::net::NetAddress;
using tox2::net::PlayerCard;
using tox2::net::PlayerList;
using tox2::net::Wish;
using Answer = PlayerList::Answer;
using Asked = PlayerList::Asked;
using TimePoint = PlayerList::TimePoint;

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

constexpr std::uint32_t kHome = 0xc0a80100u;  // a made-up home network
constexpr std::uint32_t kTailscale = 0x64400000u;

struct Pc {
    std::uint64_t id;
    NetAddress address;
    std::unique_ptr<PlayerList> list;
    // A firewall that only lets answers in: nothing from a PC this one has not sent something to directly, except
    // answers to its call to everybody.
    bool firewall = false;
    std::vector<bool> spoke_to;
};

// PCs on one network. Every pair has its own line in each direction.
class World {
public:
    explicit World(const LineSimulator::Settings& line = {.delay_ms = 1}) : line_(line) {}

    Pc& add(const std::string& name, Wish wish = Wish::Match) {
        const auto number = static_cast<std::uint32_t>(pcs_.size() + 1);
        Pc pc;
        pc.id = 1000 + number;
        pc.address = {.host = kHome + number, .port = 47801};
        pc.list = std::make_unique<PlayerList>(
                pc.id, PlayerCard{.name = name, .wish = wish, .line = LineKind::Cable, .program = 7}, now);
        pcs_.push_back(std::move(pc));
        for (Pc& each : pcs_) each.spoke_to.resize(pcs_.size());
        return pcs_.back();
    }

    void remove(Pc& pc, bool says_goodbye) {
        const std::size_t from = indexOf(pc);
        if (says_goodbye) {
            for (const auto& packet : pc.list->farewell(now)) send(from, packet);
        }
        pc.list.reset();
    }

    void run(std::chrono::milliseconds time) {
        for (const TimePoint end = now + time; now < end; now += 1ms) {
            for (auto& [ends, line] : lines_) {
                while (const auto packet = line.take(now)) {
                    Pc& to = pcs_[ends.second];
                    if (!to.list || (to.firewall && !to.spoke_to[ends.first])) continue;
                    to.list->receive(*packet, pcs_[ends.first].address, now);
                }
            }
            for (std::size_t i = 0; i < pcs_.size(); ++i) {
                if (!pcs_[i].list) continue;
                pcs_[i].list->update(now);
                while (const auto packet = pcs_[i].list->nextPacket(now)) send(i, *packet);
            }
        }
    }

    TimePoint now{};
    std::uint64_t packets = 0;

private:
    std::size_t indexOf(const Pc& pc) const {
        for (std::size_t i = 0; i < pcs_.size(); ++i) {
            if (&pcs_[i] == &pc) return i;
        }
        return 0;
    }
    void send(std::size_t from, const PlayerList::Outgoing& packet) {
        for (std::size_t to = 0; to < pcs_.size(); ++to) {
            if (packet.to && *packet.to != pcs_[to].address) continue;
            ++packets;
            pcs_[from].spoke_to[to] = true;
            const auto seed = static_cast<std::uint32_t>(from * 100 + to + 1);
            lines_.try_emplace({from, to}, line_, seed).first->second.put(packet.bytes, now);
        }
    }

    LineSimulator::Settings line_;
    std::deque<Pc> pcs_;
    std::map<std::pair<std::size_t, std::size_t>, LineSimulator> lines_;
};

bool sees(const Pc& pc, const Pc& other) { return pc.list->player(other.id).has_value(); }

constexpr std::uint16_t kPortA = 5001;
constexpr std::uint16_t kPortB = 5002;

void testNames() {
    CHECK(cleanName("RaeveinFG") == "RaeveinFG");
    CHECK(cleanName("  two  words ") == "two  words");
    CHECK(cleanName("").compare("Player") == 0 && cleanName(" \t\n") == "Player");
    CHECK(cleanName("a\nb\x01\x7f\xc3\xa4z") == "abz");
    CHECK(cleanName("0123456789abcdefXYZ") == "0123456789abcdef");
    CHECK(cleanName("0123456789abcde fgh") == "0123456789abcde");
}

void testSeeEachOther() {
    struct Case {
        const char* name;
        LineSimulator::Settings line;
        std::chrono::milliseconds within;
        float least, most;
    };
    const std::array<Case, 3> cases = {{
            {"at home", {.delay_ms = 1}, 100ms, 1.0f, 5.0f},
            {"Wi-Fi with losses", {.delay_ms = 5, .jitter_ms = 25, .loss_percent = 20}, 3000ms, 10.0f, 40.0f},
            {"another continent", {.delay_ms = 120, .jitter_ms = 30, .loss_percent = 5}, 3000ms, 240.0f, 300.0f},
    }};
    for (const Case& each : cases) {
        World world(each.line);
        Pc& first = world.add("First");
        world.run(4321ms);
        Pc& second = world.add("Second", Wish::Training);
        const TimePoint start = world.now;
        while (world.now < start + 10s && !(sees(first, second) && sees(second, first))) world.run(1ms);
        const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(world.now - start);
        CHECK(took <= each.within);
        world.run(3s);
        const auto seen = first.list->player(second.id);
        const auto back = second.list->player(first.id);
        CHECK(seen && back);
        if (!seen || !back) continue;
        CHECK(seen->card.name == "Second" && seen->card.wish == Wish::Training && seen->card.line == LineKind::Cable);
        CHECK(back->card.name == "First" && back->card.wish == Wish::Match && back->card.program == 7);
        CHECK(!seen->card.busy && seen->card.can_host);
        const float ping = seen->ping_ms.value_or(-1.0f);
        CHECK(ping >= each.least && ping <= each.most);
        std::printf("  %s: seen after %d ms, ping %.1f ms\n", each.name, static_cast<int>(took.count()), ping);
        CHECK(first.list->players().size() == 1 && second.list->players().size() == 1);
    }
}

// Each PC sends about one packet a second to each other one once all of them are known.
void testQuietAfterwards() {
    World world;
    for (int i = 0; i < 6; ++i) world.add("Player " + std::to_string(i));
    world.run(3s);
    world.packets = 0;
    world.run(10s);
    // Six players tell everybody, themselves included, and five others directly, each once a second.
    CHECK(world.packets <= 6 * (6 + 5) * 11);
    CHECK(world.packets >= 6 * (6 + 5) * 9);
}

void testLeave() {
    World world;
    Pc& a = world.add("A");
    Pc& b = world.add("B");
    Pc& c = world.add("C");
    world.run(500ms);
    CHECK(a.list->players().size() == 2);
    CHECK(a.list->players()[0].card.name == "B" && a.list->players()[1].card.name == "C");  // as they came
    world.remove(b, true);
    world.run(10ms);
    CHECK(!sees(a, b) && !sees(c, b) && sees(a, c));
    world.remove(c, false);  // the plug was pulled
    world.run(4s);
    CHECK(sees(a, c));
    world.run(2s);
    CHECK(!sees(a, c) && a.list->players().empty());
}

void testCardChanges() {
    World world;
    Pc& a = world.add("A");
    Pc& b = world.add("B");
    world.run(5s);
    PlayerCard card = b.list->card();
    card.name = "  Better name\n";
    card.wish = Wish::Training;
    card.busy = true;
    card.can_host = false;
    b.list->setCard(card);
    world.run(10ms);  // at once, not with the next second
    const auto seen = a.list->player(b.id);
    CHECK(seen && seen->card.name == "Better name" && seen->card.wish == Wish::Training);
    CHECK(seen && seen->card.busy && !seen->card.can_host);
}

// A PC whose firewall lets nothing in on its own still finds the others, and they find it.
void testFirewall() {
    World world;
    Pc& a = world.add("A");
    Pc& b = world.add("B");
    b.firewall = true;
    world.run(1500ms);
    CHECK(sees(a, b) && sees(b, a));
}

void ask(World& world, Pc& from, const Pc& to, std::uint64_t number, std::uint16_t port, Wish wish = Wish::Match) {
    CHECK(from.list->ask({.player = to.id, .number = number, .wish = wish}, port, world.now));
}

// Runs until both sides are done or the time is over.
template <class Done>
bool runUntil(World& world, std::chrono::milliseconds limit, Done done) {
    for (const TimePoint end = world.now + limit; world.now < end;) {
        if (done()) return true;
        world.run(1ms);
    }
    return done();
}

void testYes() {
    for (const LineSimulator::Settings& line :
         {LineSimulator::Settings{.delay_ms = 1},
          LineSimulator::Settings{.delay_ms = 60, .jitter_ms = 50, .loss_percent = 30, .double_percent = 10}}) {
        World world(line);
        Pc& a = world.add("A", Wish::Training);
        Pc& b = world.add("B", Wish::Training);
        world.run(6s);
        CHECK(a.list->asked() == Asked::Nobody && !b.list->question() && !a.list->partner());
        ask(world, a, b, 77, kPortA, Wish::Training);
        CHECK(a.list->asked() == Asked::Waiting);
        CHECK(runUntil(world, 3s, [&] { return b.list->question().has_value(); }));
        const auto question = b.list->question();
        CHECK(question && question->player == a.id && question->number == 77 && question->wish == Wish::Training);
        CHECK(question && !question->agreed && !b.list->partner() && !b.list->stands(77));
        world.run(5s);  // the player thinks
        CHECK(a.list->asked() == Asked::Waiting && b.list->question());
        b.list->answer(77, Answer::Yes, kPortB);
        CHECK(!b.list->question() && b.list->stands(77));
        CHECK(b.list->partner() == (NetAddress{a.address.host, kPortA}));
        CHECK(runUntil(world, 3s, [&] { return a.list->asked() == Asked::Yes; }));
        CHECK(a.list->partner() == (NetAddress{b.address.host, kPortB}));
        // The agreement lasts as long as the two play.
        world.run(60s);
        CHECK(a.list->asked() == Asked::Yes && b.list->stands(77) && a.list->partner() && b.list->partner());
        a.list->takeBack();
        CHECK(a.list->asked() == Asked::Nobody && !a.list->partner());
        CHECK(runUntil(world, 3s, [&] { return !b.list->stands(77); }));
        CHECK(!b.list->question() && !b.list->partner());
        // And again.
        ask(world, b, a, 78, kPortB);
        CHECK(runUntil(world, 3s, [&] { return a.list->question().has_value(); }));
        CHECK(a.list->question()->number == 78);
    }
}

void testOtherAnswers() {
    World world;
    Pc& a = world.add("A");
    Pc& b = world.add("B");
    world.run(500ms);
    // No.
    ask(world, a, b, 1, kPortA);
    world.run(10ms);
    b.list->answer(1, Answer::No);
    CHECK(!b.list->question());
    world.run(10ms);
    CHECK(a.list->asked() == Asked::No && !a.list->partner());
    a.list->takeBack();
    // Taken back before the answer.
    ask(world, a, b, 2, kPortA);
    world.run(10ms);
    CHECK(b.list->question() && b.list->question()->number == 2);
    a.list->takeBack();
    world.run(10ms);
    CHECK(!b.list->question());
    b.list->answer(2, Answer::Yes, kPortB);  // too late
    CHECK(!b.list->stands(2) && !b.list->partner());
    // No answer at all.
    ask(world, a, b, 3, kPortA);
    world.run(PlayerList::kAnswerWithin - 100ms);
    CHECK(a.list->asked() == Asked::Waiting && b.list->question());
    world.run(200ms);
    CHECK(a.list->asked() == Asked::NoAnswer && !b.list->question());
    // A yes that comes after that does not count.
    b.list->answer(3, Answer::Yes, kPortB);
    world.run(1s);
    CHECK(a.list->asked() == Asked::NoAnswer && !a.list->partner());
    a.list->takeBack();
    // The one who said yes changes their mind.
    ask(world, a, b, 4, kPortA);
    world.run(10ms);
    b.list->answer(4, Answer::Yes, kPortB);
    world.run(10ms);
    CHECK(a.list->asked() == Asked::Yes);
    b.list->answer(4, Answer::No);
    world.run(10ms);
    CHECK(a.list->asked() == Asked::No && !a.list->partner() && !b.list->partner());
    a.list->takeBack();
    // The one who was asked leaves.
    ask(world, a, b, 5, kPortA);
    world.run(10ms);
    world.remove(b, true);
    world.run(10ms);
    CHECK(a.list->asked() == Asked::Gone);
    CHECK(!a.list->ask({.player = b.id, .number = 6}, kPortA, world.now));
    CHECK(a.list->asked() == Asked::Nobody);
}

void testBusy() {
    World world;
    Pc& a = world.add("A");
    Pc& b = world.add("B");
    Pc& c = world.add("C");
    Pc& d = world.add("D");
    world.run(500ms);
    // Two ask the same player; the first one comes first. The other one learns at once that it is too late.
    ask(world, a, b, 10, kPortA);
    world.run(5ms);
    ask(world, c, b, 9, 5003);
    world.run(10ms);
    CHECK(b.list->question() && b.list->question()->player == a.id);
    b.list->answer(10, Answer::Yes, kPortB);
    world.run(10ms);
    CHECK(a.list->asked() == Asked::Yes && c.list->asked() == Asked::Busy);
    c.list->takeBack();
    // Neither of the two can be asked now.
    ask(world, c, a, 11, 5003);
    ask(world, d, b, 12, 5004);
    world.run(10ms);
    CHECK(c.list->asked() == Asked::Busy && d.list->asked() == Asked::Busy);
    CHECK(!a.list->question() && !b.list->question());
    c.list->takeBack();
    d.list->takeBack();
    world.run(10ms);
    // A question that is open when the player gets busy.
    ask(world, c, d, 13, 5003);
    world.run(10ms);
    CHECK(d.list->question().has_value());
    PlayerCard card = d.list->card();
    card.busy = true;
    d.list->setCard(card);
    world.run(10ms);
    CHECK(c.list->asked() == Asked::Busy && !d.list->question());
}

// Two players ask each other before either has seen the other's question.
void testBothAsk() {
    for (const auto& [first, second] : {std::pair(20ull, 30ull), std::pair(30ull, 20ull)}) {
        for (const std::chrono::milliseconds later : {0ms, 20ms, 45ms}) {
            World world({.delay_ms = 50});
            Pc& a = world.add("A");
            Pc& b = world.add("B");
            world.run(1s);
            ask(world, a, b, first, kPortA);
            world.run(later);
            ask(world, b, a, second, kPortB);
            std::array<int, 2> agreed{};
            for (int i = 0; i < 2000; ++i) {
                world.run(1ms);
                const std::array<Pc*, 2> both = {&a, &b};
                for (std::size_t k = 0; k < both.size(); ++k) {
                    const auto question = both[k]->list->question();
                    if (!question) continue;
                    CHECK(question->agreed && question->number == std::min(first, second));
                    ++agreed[k];
                    both[k]->list->answer(question->number, Answer::Yes, k == 0 ? kPortA : kPortB);
                }
            }
            CHECK(agreed[0] + agreed[1] == 1);
            Pc& asker = first < second ? a : b;
            Pc& other = first < second ? b : a;
            CHECK(asker.list->asked() == Asked::Yes && other.list->asked() == Asked::Nobody);
            CHECK(other.list->stands(std::min(first, second)));
            CHECK(a.list->partner() == (NetAddress{b.address.host, kPortB}));
            CHECK(b.list->partner() == (NetAddress{a.address.host, kPortA}));
        }
    }
}

// The next packet a list has for this address, or for everybody.
std::vector<std::uint8_t> packetFor(PlayerList& list, const std::optional<NetAddress>& to, TimePoint now) {
    while (const auto packet = list.nextPacket(now)) {
        if (packet->to == to) return packet->bytes;
    }
    return {};
}

// A player who is reachable at home and through Tailscale is one player.
void testTwoNetworks() {
    TimePoint now{};
    PlayerList own(1, {.name = "Own"}, now);
    PlayerList other(2, {.name = "Other"}, now);
    const NetAddress home{kHome + 2, 47801};
    const NetAddress far{kTailscale + 2, 47801};
    const auto packet = packetFor(other, std::nullopt, now);
    own.receive(packet, far, now);
    CHECK(own.players().size() == 1);
    CHECK(!packetFor(own, far, now).empty());
    own.receive(packet, home, now + 1ms);
    own.receive(packet, far, now + 2ms);
    CHECK(own.players().size() == 1);
    now += 2s;
    CHECK(!packetFor(own, home, now).empty());
    // The cable is unplugged: the other way is taken after a moment.
    now += 1s;
    own.receive(packet, far, now);
    CHECK(own.players().size() == 1);
    now += 1s;
    CHECK(!packetFor(own, far, now).empty());
    // Somebody else cannot sign a player off.
    const auto bye = other.farewell(now).front().bytes;
    own.receive(bye, home, now);
    CHECK(own.players().size() == 1);
    own.receive(bye, far, now);
    CHECK(own.players().empty());
}

void testStrangePackets() {
    TimePoint now{};
    PlayerList own(1, {.name = "Own", .program = 7}, now);
    PlayerList other(2, {.name = "Other", .program = 9}, now);
    const NetAddress from{kHome + 2, 47801};
    std::vector<std::uint8_t> packet = packetFor(other, std::nullopt, now);
    // A later version of the packet still names its player, and that it is another version.
    std::vector<std::uint8_t> later = packet;
    later[4] = 2;
    later.push_back(1);
    own.receive(later, from, now);
    CHECK(own.players().size() == 1 && own.players()[0].card.name == "Other" && own.players()[0].card.program == 9);
    own.receive(packetFor(own, std::nullopt, now), from, now);  // this PC hears itself
    CHECK(own.players().size() == 1);

    std::mt19937 random(5);
    for (int i = 0; i < 200000; ++i) {
        std::vector<std::uint8_t> bytes = packet;
        const std::uint32_t kind = random() % 4;
        if (kind == 0) {
            bytes.resize(random() % 200);
            for (std::uint8_t& byte : bytes) byte = static_cast<std::uint8_t>(random());
        } else if (kind == 1) {
            bytes.resize(random() % (bytes.size() + 1));
        } else {
            for (std::uint32_t k = 0; k <= random() % 6; ++k) {
                bytes[random() % bytes.size()] = static_cast<std::uint8_t>(random());
            }
        }
        own.receive(bytes, {.host = kHome + random() % 250, .port = static_cast<std::uint16_t>(random())}, now);
        if (i % 50 == 0) {
            now += 5ms;
            own.update(now);
            while (own.nextPacket(now)) {
            }
        }
    }
    CHECK(own.players().size() <= 200);
    for (const PlayerList::Player& player : own.players()) {
        CHECK(!player.card.name.empty() && player.card.name.size() <= tox2::net::kMaxNameBytes);
        CHECK(std::ranges::all_of(player.card.name, [](char sign) { return sign >= ' ' && sign <= '~'; }));
    }
    now += 6s;
    own.update(now);
    CHECK(own.players().empty());
}

}  // namespace

int main() {
    testNames();
    testSeeEachOther();
    testQuietAfterwards();
    testLeave();
    testCardChanges();
    testFirewall();
    testYes();
    testOtherAnswers();
    testBusy();
    testBothAsk();
    testTwoNetworks();
    testStrangePackets();
    std::printf("player list tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
