// Tests for the online match (net/match_session.h): two of them play over a made-up line, with a clock that only the
// test moves.

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "core/fight_record.h"
#include "net/frame_offset.h"
#include "net/line_simulator.h"
#include "net/match_session.h"
#include "net/net_packet.h"

namespace {

using namespace std::chrono_literals;
using tox2::FightRecord;
using tox2::FightValue;
using tox2::lineOfRecord;
using tox2::padsOfRecord;
using tox2::RecordedPads;
using tox2::net::DataBody;
using tox2::net::EndReason;
using tox2::net::LineSimulator;
using tox2::net::MatchSession;
using tox2::net::NetPad;
using tox2::net::Packet;
using tox2::net::PacketType;
using Role = MatchSession::Role;
using Phase = MatchSession::Phase;
using TimePoint = MatchSession::TimePoint;

int g_passed = 0;
int g_failed = 0;
#define CHECK(condition)                                                    \
    do {                                                                    \
        if (condition) {                                                    \
            ++g_passed;                                                     \
        } else {                                                            \
            ++g_failed;                                                     \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #condition); \
        }                                                                   \
    } while (0)

constexpr MatchSession::Identity kSame{.build = 7, .game = 9};
constexpr std::uint64_t kHostSecret = 0x1122334455667788ull;
constexpr std::uint64_t kGuestSecret = 0x99aabbccddeeff00ull;

NetPad padFor(std::uint32_t player, std::uint32_t number) {
    std::mt19937 random(player * 1000003u + number);
    NetPad pad;
    pad.buttons = static_cast<std::uint16_t>(random());
    pad.left_x = static_cast<std::uint8_t>(random());
    pad.left_y = static_cast<std::uint8_t>(random());
    pad.right_x = static_cast<std::uint8_t>(random());
    pad.right_y = static_cast<std::uint8_t>(random());
    pad.command = static_cast<std::uint16_t>(random());
    return pad;
}

// Whether a game that draws 60 frames a second starts one in this millisecond.
bool frameDue(int ms) { return ms * 60 / 1000 != (ms - 1) * 60 / 1000 || ms == 0; }

// A game that only remembers what it was given: its state is a hash of all pads so far.
struct Game {
    std::uint32_t tick = 0;
    std::uint32_t pads_read = 0;
    std::uint64_t state = 0;
    bool pad_read_for_tick = false;
    int waits = 0;
    std::vector<std::array<NetPad, 2>> seen;

    void step(MatchSession& session, std::uint32_t player, std::uint32_t ticks) {
        if (!session.runStarted() || tick >= ticks) return;
        if (!pad_read_for_tick) {
            session.addHash(tick, state);
            session.addLocalPad(padFor(player, pads_read++));
            pad_read_for_tick = true;
        }
        if (!session.tickReady(tick)) {
            ++waits;
            return;
        }
        const std::array<NetPad, 2> pads = session.pads(tick);
        seen.push_back(pads);
        for (const NetPad& pad : pads) state = (state ^ (pad.buttons + pad.left_x * 65536ull)) * 0x100000001b3ull + 1;
        ++tick;
        pad_read_for_tick = false;
    }
};

struct Pair {
    TimePoint now{};
    MatchSession host;
    MatchSession guest;
    LineSimulator to_host;
    LineSimulator to_guest;
    std::size_t largest_packet = 0;
    std::uint64_t packets = 0;

    explicit Pair(const LineSimulator::Settings& line, MatchSession::Identity host_identity = kSame,
                  MatchSession::Identity guest_identity = kSame)
        : host(Role::Host, host_identity, kHostSecret, now),
          guest(Role::Guest, guest_identity, kGuestSecret, now),
          to_host(line, 1),
          to_guest(line, 2) {}

    void exchange() {
        while (auto packet = to_host.take(now)) {
            host.receive(*packet, now);
            // Only the guest talks to the host here, so a refusal is for the guest.
            if (auto refusal = host.takeRefusal(now)) send(to_guest, std::move(*refusal));
        }
        while (auto packet = to_guest.take(now)) guest.receive(*packet, now);
        host.update(now);
        guest.update(now);
        while (auto packet = host.nextPacket(now)) send(to_guest, std::move(*packet));
        while (auto packet = guest.nextPacket(now)) send(to_host, std::move(*packet));
    }
    void send(LineSimulator& line, std::vector<std::uint8_t> packet) {
        largest_packet = std::max(largest_packet, packet.size());
        ++packets;
        line.put(std::move(packet), now);
    }
    void run(std::chrono::milliseconds time) {
        for (const TimePoint end = now + time; now < end; now += 1ms) exchange();
    }
};

void testPackets() {
    Packet packet;
    packet.header = {.type = PacketType::Data, .token = 0xfedcba9876543210ull, .sent = 5, .echo = 6, .echo_age = 7};
    packet.data.messages_received = 3;
    packet.data.message_number = 4;
    packet.data.message_kind = 17;
    packet.data.message = {1, 2, 3, 250};
    packet.data.run = 2;
    packet.data.pads_received = 1000;
    packet.data.first_tick = 998;
    packet.data.pads = {padFor(0, 1), padFor(0, 2)};
    packet.data.hashes = {{.tick = 999, .hash = 0x123456789abcdef0ull}};
    const std::vector<std::uint8_t> bytes = encodePacket(packet);
    const std::optional<Packet> back = tox2::net::decodePacket(bytes);
    CHECK(back.has_value());
    if (back) {
        CHECK(back->header.token == packet.header.token && back->header.sent == 5 && back->header.echo == 6 &&
              back->header.echo_age == 7);
        CHECK(back->data.messages_received == 3 && back->data.message_number == 4 && back->data.message_kind == 17);
        CHECK(back->data.message == packet.data.message);
        CHECK(back->data.run == 2 && back->data.pads_received == 1000 && back->data.first_tick == 998);
        CHECK(back->data.pads == packet.data.pads);
        CHECK(back->data.hashes == packet.data.hashes);
    }
    // Cut short, or with something behind it, it is no packet at all.
    bool any_short_accepted = false;
    for (std::size_t size = 0; size < bytes.size(); ++size) {
        any_short_accepted |= tox2::net::decodePacket(std::span(bytes).first(size)).has_value();
    }
    CHECK(!any_short_accepted);
    std::vector<std::uint8_t> longer = bytes;
    longer.push_back(0);
    CHECK(!tox2::net::decodePacket(longer));
    // The largest packet stays below what every line carries in one piece.
    packet.data.message.assign(5000, 1);
    packet.data.pads.assign(300, NetPad{});
    packet.data.hashes.assign(90, {});
    const std::vector<std::uint8_t> largest = encodePacket(packet);
    CHECK(largest.size() <= tox2::net::kMaxPacketBytes);
    CHECK(tox2::net::decodePacket(largest).has_value());
    // Random bytes and damaged packets must never do harm; most are refused.
    std::mt19937 random(5);
    for (int i = 0; i < 20000; ++i) {
        std::vector<std::uint8_t> junk = bytes;
        const std::size_t changes = 1 + random() % 8;
        for (std::size_t c = 0; c < changes; ++c) junk[random() % junk.size()] = static_cast<std::uint8_t>(random());
        junk.resize(random() % (junk.size() + 1));
        (void)tox2::net::decodePacket(junk);
    }
    CHECK(true);
}

void testMatch(const char* name, const LineSimulator::Settings& line, std::uint32_t ticks, std::uint32_t delay) {
    Pair pair(line);
    std::array<Game, 2> games;
    pair.run(1500ms);
    CHECK(pair.host.phase() == Phase::Connected);
    CHECK(pair.guest.phase() == Phase::Connected);
    pair.host.beginRun(42, delay);
    CHECK(!pair.host.runStarted());
    pair.run(300ms);  // the guest loads longer
    pair.guest.beginRun(42, 1);
    // Both games draw 60 frames a second, not in the same moment.
    int ms = 0;
    int stalled = 0;
    const int limit = static_cast<int>(ticks) * 17 * 6 + 20000;
    for (; ms < limit && (games[0].tick < ticks || games[1].tick < ticks); ++ms) {
        pair.exchange();
        const std::uint32_t before = games[0].tick;
        if (frameDue(ms) || games[0].pad_read_for_tick) games[0].step(pair.host, 0, ticks);
        if (frameDue(ms + 6) || games[1].pad_read_for_tick) games[1].step(pair.guest, 1, ticks);
        if (games[0].pad_read_for_tick && games[0].tick == before) ++stalled;
        pair.now += 1ms;
    }
    CHECK(games[0].tick == ticks && games[1].tick == ticks);
    CHECK(games[0].seen == games[1].seen);
    CHECK(games[0].state == games[1].state);
    // Each player's own pads arrive in their order, `delay` ticks later.
    const std::uint32_t used = pair.host.delay();
    CHECK(used == pair.guest.delay() && used >= delay);
    bool in_order = true;
    for (std::uint32_t t = 0; t < games[0].seen.size(); ++t) {
        const NetPad none{};
        in_order &= games[0].seen[t][0] == (t < used ? none : padFor(0, t - used));
        in_order &= games[0].seen[t][1] == (t < used ? none : padFor(1, t - used));
    }
    CHECK(in_order);
    CHECK(!pair.host.desyncTick() && !pair.guest.desyncTick());
    // Each side compares nearly every tick itself, also the side that always has the other's hash before its own.
    for (const MatchSession* side : {&pair.host, &pair.guest}) CHECK(side->hashesCompared() > ticks * 9 / 10);
    CHECK(pair.largest_packet <= tox2::net::kMaxPacketBytes);
    std::printf(
            "  %-28s delay %u: %u ticks in %.1f s (%.1f per second), waited %d ms, ping %.0f ms, %llu packets, "
            "%u and %u of %u hashes compared\n",
            name, used, ticks, ms / 1000.0, ticks * 1000.0 / ms, stalled, pair.host.line().round_trip_ms,
            static_cast<unsigned long long>(pair.packets), pair.host.hashesCompared(), pair.guest.hashesCompared(),
            ticks);
}

void testTwoFights() {
    Pair pair({.delay_ms = 20, .jitter_ms = 10, .loss_percent = 20});
    pair.run(1500ms);
    std::uint64_t last_state = 0;
    for (int fight = 0; fight < 3; ++fight) {
        std::array<Game, 2> games;
        // Each side hears how far the other one's game was when it had loaded this fight, not the one before.
        CHECK(!pair.host.peerLoaded() && !pair.guest.peerLoaded());
        pair.host.noteLoaded(240u + fight);
        pair.run(500ms);
        CHECK(!pair.host.peerLoaded() && pair.guest.peerLoaded() == 240u + fight);
        pair.guest.noteLoaded(260u + fight);
        pair.run(500ms);
        CHECK(pair.host.peerLoaded() == 260u + fight);
        pair.host.beginRun(100 + fight, 2);
        pair.run(50ms);
        pair.guest.beginRun(100 + fight, 2);
        // The host starts its next fight at once, while the guest may still miss the last pads of this one.
        for (int ms = 0; ms < 60000 && (games[0].tick < 200 || games[1].tick < 200); ++ms) {
            pair.exchange();
            if (frameDue(ms) || games[0].pad_read_for_tick) games[0].step(pair.host, 0, 200);
            if (frameDue(ms + 9) || games[1].pad_read_for_tick) games[1].step(pair.guest, 1, 200);
            pair.now += 1ms;
        }
        CHECK(games[0].tick == 200 && games[1].tick == 200);
        CHECK(games[0].state == games[1].state);
        CHECK(pair.host.run() == fight + 1 && pair.guest.run() == fight + 1);
        last_state = games[0].state;
    }
    CHECK(last_state != 0);
    CHECK(!pair.host.desyncTick() && !pair.guest.desyncTick());
}

// One side is done with a fight and begins the next while the other still waits for a lost pad of the last one.
void testLastPadsArriveLate() {
    Pair pair({});
    pair.run(300ms);
    pair.host.beginRun(1, 1);
    pair.guest.beginRun(1, 1);
    pair.run(50ms);
    std::array<Game, 2> games;
    for (int i = 0; i < 200 && games[0].tick < 10; ++i) {
        games[0].step(pair.host, 0, 10);
        games[1].step(pair.guest, 1, 9);
        pair.run(1ms);
    }
    CHECK(games[0].tick == 10 && games[1].tick == 9);
    // The guest cannot run tick 9 yet when the host's packets stop arriving for a moment.
    pair.host.beginRun(2, 1);
    pair.run(100ms);
    games[1].step(pair.guest, 1, 10);
    pair.run(100ms);
    games[1].step(pair.guest, 1, 10);
    CHECK(games[1].tick == 10);
    pair.guest.beginRun(2, 1);
    pair.run(100ms);
    CHECK(pair.host.runStarted() && pair.guest.runStarted());
}

void testDesync() {
    Pair pair({.delay_ms = 10});
    pair.run(500ms);
    pair.host.beginRun(1, 1);
    pair.guest.beginRun(1, 1);
    std::array<Game, 2> games;
    for (int ms = 0; ms < 20000 && games[0].tick < 100; ++ms) {
        pair.exchange();
        if (frameDue(ms) || games[0].pad_read_for_tick) games[0].step(pair.host, 0, 100);
        if (frameDue(ms + 5) || games[1].pad_read_for_tick) {
            if (games[1].tick == 60 && !games[1].pad_read_for_tick) games[1].state ^= 1;  // something differs here
            games[1].step(pair.guest, 1, 100);
        }
        pair.now += 1ms;
    }
    pair.run(200ms);
    CHECK(pair.host.desyncTick() == 60u);
    CHECK(pair.guest.desyncTick() == 60u);
    CHECK(pair.host.lastEqualTick() == 59u);
}

void testStartDiffers() {
    Pair pair({.delay_ms = 10});
    pair.run(500ms);
    pair.host.beginRun(1, 1);
    pair.guest.beginRun(2, 1);
    pair.run(200ms);
    CHECK(!pair.host.runStarted() && !pair.guest.runStarted());
    CHECK(pair.host.desyncTick() == 0u && pair.guest.desyncTick() == 0u);
}

void testRefusals() {
    Pair other_build({}, kSame, {.build = 8, .game = 9});
    other_build.run(500ms);
    CHECK(other_build.guest.phase() == Phase::Ended && other_build.guest.endReason() == EndReason::VersionDiffers);
    CHECK(other_build.host.phase() == Phase::Connecting);  // still waits for someone else
    Pair other_game({}, kSame, {.build = 7, .game = 1});
    other_game.run(500ms);
    CHECK(other_game.guest.endReason() == EndReason::GameDiffers);

    // A third player asks while a match is on.
    Pair pair({});
    pair.run(500ms);
    MatchSession third(Role::Guest, kSame, 555, pair.now);
    for (int i = 0; i < 100 && third.phase() == Phase::Connecting; ++i) {
        while (auto packet = third.nextPacket(pair.now)) {
            CHECK(!pair.host.receive(*packet, pair.now));
            if (auto refusal = pair.host.takeRefusal(pair.now)) third.receive(*refusal, pair.now);
        }
        while (auto packet = pair.host.nextPacket(pair.now)) pair.guest.receive(*packet, pair.now);
        pair.now += 1ms;
    }
    CHECK(third.phase() == Phase::Ended && third.endReason() == EndReason::Busy);
    pair.run(500ms);
    CHECK(pair.host.phase() == Phase::Connected && pair.guest.phase() == Phase::Connected);

    // Another version of the packets: both sides say so.
    Pair versions({});
    std::vector<std::uint8_t> old_hello = *versions.guest.nextPacket(versions.now);
    old_hello[4] = tox2::net::kPacketVersion + 1;
    CHECK(!versions.host.receive(old_hello, versions.now));
    CHECK(!versions.host.nextPacket(versions.now));  // the host has no opponent yet
    const auto answer = versions.host.takeRefusal(versions.now);
    CHECK(answer.has_value());
    if (answer) versions.guest.receive(*answer, versions.now);
    CHECK(versions.guest.endReason() == EndReason::VersionDiffers);
}

void testEnds() {
    Pair pair({.delay_ms = 20, .loss_percent = 30});
    pair.run(2000ms);
    CHECK(pair.guest.phase() == Phase::Connected);
    pair.guest.close(EndReason::Left, pair.now);
    pair.run(500ms);
    CHECK(pair.guest.finished());
    CHECK(pair.host.phase() == Phase::Ended && pair.host.endReason() == EndReason::Left);

    // The line dies: both notice on their own.
    Pair dead({});
    dead.run(500ms);
    for (int i = 0; i < 9000; ++i) {
        dead.now += 1ms;
        dead.host.update(dead.now);
        (void)dead.host.nextPacket(dead.now);
    }
    CHECK(dead.host.phase() == Phase::Connected);
    CHECK(dead.host.silence(dead.now) >= 9000ms);
    dead.now += 1100ms;
    dead.host.update(dead.now);
    CHECK(dead.host.phase() == Phase::Ended && dead.host.endReason() == EndReason::Lost);
}

void testForeignPackets() {
    Pair pair({});
    pair.run(500ms);
    // Someone who does not know the match's number cannot send into it, not even a goodbye.
    Packet bye;
    bye.header = {.type = PacketType::Bye, .token = kHostSecret + 1};
    bye.end.reason = EndReason::Left;
    CHECK(!pair.host.receive(encodePacket(bye), pair.now));
    CHECK(pair.host.phase() == Phase::Connected);
    // The right number with wrong contents does no harm either.
    pair.host.beginRun(1, 1);
    pair.guest.beginRun(1, 1);
    pair.run(100ms);
    Packet odd;
    odd.header = {.type = PacketType::Data, .token = kHostSecret};
    odd.data.run = 1;
    odd.data.pads_received = 4000000000u;
    odd.data.first_tick = 4000000000u;
    odd.data.pads = {NetPad{}};
    odd.data.messages_received = 4000000000u;
    CHECK(pair.host.receive(encodePacket(odd), pair.now));
    CHECK(pair.host.padsKnown(1) == pair.host.delay());
    pair.run(100ms);
    CHECK(pair.host.phase() == Phase::Connected);
}

// Everything a stranger or a broken game can send: noise, and real packets with some bytes changed, cut or repeated.
void testNoise() {
    std::mt19937 random(20261223);
    Pair pair({});
    pair.run(500ms);
    pair.host.beginRun(1, 2);
    pair.guest.beginRun(1, 2);
    pair.run(100ms);
    for (int round = 0; round < 200000; ++round) {
        MatchSession& session = random() % 2 != 0 ? pair.host : pair.guest;
        std::vector<std::uint8_t> bytes;
        if (random() % 4 == 0) {
            bytes.resize(random() % 1400);
            for (std::uint8_t& byte : bytes) byte = static_cast<std::uint8_t>(random());
            // Past the first check, the rest is noise.
            const std::vector<std::uint8_t> start = encodePacket(Packet{});
            for (std::size_t i = 0; i < std::min(bytes.size(), random() % 40 + std::size_t{1}); ++i)
                bytes[i] = start[i];
        } else {
            Packet packet;
            packet.header = {.type = static_cast<PacketType>(random() % 5 + 1), .token = kHostSecret, .sent = 1};
            // A goodbye with the match's number ends it, as it should.
            if (packet.header.type == PacketType::Bye) packet.header.token = random();
            packet.data.run = static_cast<std::uint16_t>(random() % 3);
            packet.data.message_number = random() % 8;
            packet.data.message_kind = static_cast<std::uint8_t>(random() % 40);
            packet.data.message.resize(random() % 20);
            packet.data.first_tick = random() % 8;
            packet.data.pads.resize(random() % 48);
            packet.data.hashes.resize(random() % 4);
            for (auto& entry : packet.data.hashes) entry = {.tick = static_cast<std::uint32_t>(random()), .hash = 5};
            bytes = encodePacket(packet);
            // The first 14 bytes name the game, the version, the kind of packet and the match.
            for (std::uint32_t changes = random() % 4; changes > 0 && bytes.size() > 14; --changes) {
                bytes[14 + random() % (bytes.size() - 14)] = static_cast<std::uint8_t>(random());
            }
            if (random() % 8 == 0) bytes.resize(random() % (bytes.size() + 1));
        }
        session.receive(bytes, pair.now);
        while (session.nextPacket(pair.now)) {
        }
    }
    CHECK(pair.host.phase() == Phase::Connected && pair.guest.phase() == Phase::Connected);
}

// One side sends without end while the other's game does not look, as during a fight.
void testFlood() {
    Pair pair({});
    pair.run(500ms);
    pair.host.beginRun(1, 2);
    pair.guest.beginRun(1, 2);
    pair.run(100ms);
    constexpr std::uint32_t kPackets = 5000;
    constexpr std::size_t kWaiting = 1024;
    const std::uint32_t first = pair.host.padsKnown(1);
    for (std::uint32_t i = 0; i < kPackets; ++i) {
        Packet packet;
        packet.header = {.type = PacketType::Data, .token = kHostSecret};
        packet.data.run = 1;
        packet.data.first_tick = pair.host.padsKnown(1);
        packet.data.pads.resize(48);
        packet.data.message_number = i + 2;  // the first one was the beginning of the fight
        packet.data.message_kind = MatchSession::kFirstFreeMessage;
        packet.data.message.resize(700);
        pair.host.receive(encodePacket(packet), pair.now);
    }
    CHECK(pair.host.padsKnown(1) > first && pair.host.padsKnown(1) < 5000);
    std::size_t taken = 0;
    while (pair.host.takeMessage()) ++taken;
    CHECK(taken == kWaiting);
    CHECK(pair.host.phase() == Phase::Connected);
}

void testMessages() {
    Pair pair({.delay_ms = 15, .jitter_ms = 30, .loss_percent = 30, .double_percent = 20});
    pair.run(2000ms);
    for (std::uint8_t i = 0; i < 50; ++i) pair.host.sendMessage(20, std::vector<std::uint8_t>(i, i));
    pair.guest.sendMessage(21, {9, 8, 7});
    pair.run(20000ms);
    bool all = true;
    for (std::uint8_t i = 0; i < 50; ++i) {
        const auto message = pair.guest.takeMessage();
        all &= message && message->kind == 20 && message->bytes == std::vector<std::uint8_t>(i, i);
    }
    CHECK(all);
    CHECK(!pair.guest.takeMessage());
    const auto back = pair.host.takeMessage();
    CHECK(back && back->kind == 21 && back->bytes == (std::vector<std::uint8_t>{9, 8, 7}));
}

void testDelay() {
    CHECK(tox2::net::delayForLine(0.0f, 0.0f) == 1);
    CHECK(tox2::net::delayForLine(6.0f, 2.0f) == 1);
    CHECK(tox2::net::delayForLine(20.0f, 3.0f) == 2);
    CHECK(tox2::net::delayForLine(60.0f, 4.0f) == 3);
    CHECK(tox2::net::delayForLine(120.0f, 10.0f) == 6);
    CHECK(tox2::net::delayForLine(5000.0f, 10.0f) == tox2::net::kMaxDelay);
}

// A fight keeps the delay that the lobby's measurements ask for at its start. Returns the longest one asked for at any
// moment of half a minute in the lobby, after three seconds of getting to know the line.
std::uint32_t longestLobbyDelay(const LineSimulator::Settings& line) {
    Pair pair(line);
    pair.run(3s);
    CHECK(pair.host.phase() == Phase::Connected && pair.guest.phase() == Phase::Connected);
    std::uint32_t longest = 0;
    float slowest = 0.0f;
    for (int i = 0; i < 300; ++i) {
        pair.run(100ms);
        for (const MatchSession* side : {&pair.host, &pair.guest}) {
            const MatchSession::Line measured = side->line();
            longest = std::max(longest, tox2::net::delayForLine(measured.round_trip_ms, measured.jitter_ms));
            slowest = std::max(slowest, measured.round_trip_ms);
        }
    }
    std::printf("lobby: longest delay %u frames, slowest ping %.0f ms\n", longest, slowest);
    return longest;
}

void testLobbyDelay() {
    CHECK(longestLobbyDelay({.delay_ms = 1, .jitter_ms = 2}) == 1);
    CHECK(longestLobbyDelay({.delay_ms = 3, .jitter_ms = 6, .loss_percent = 1}) <= 2);
    CHECK(longestLobbyDelay({.delay_ms = 25, .jitter_ms = 5, .loss_percent = 1}) <= 3);
    // A Wi-Fi radio that saves power answers late after every pause. In a fight there are none, so the lobby must not
    // leave any either.
    CHECK(longestLobbyDelay({.delay_ms = 1, .jitter_ms = 2, .doze_ms = 100}) == 1);
}

// Two sides that read their pads at their own pace, the second one `behind_ms` later. Returns how far apart they are
// after `frames`, and what each side added.
struct Apart {
    float now_ms = 0.0f;
    std::array<float, 2> added_ms{};
};

Apart runApart(float behind_ms, float travel_ms, float jitter_ms, int lost_percent, std::uint32_t frames) {
    using Milliseconds = std::chrono::duration<float, std::milli>;
    using TimePoint = tox2::net::FrameOffset::TimePoint;
    struct Arrival {
        TimePoint at;
        std::uint32_t count;
    };
    struct Side {
        tox2::net::FrameOffset offset;
        TimePoint next;
        std::uint32_t count = 0;
        std::uint32_t peer_known = 0;
        std::vector<Arrival> arriving;
    };
    const TimePoint start = TimePoint{} + std::chrono::hours(1);
    const auto after = [](TimePoint from, float ms) {
        return from + std::chrono::duration_cast<TimePoint::duration>(Milliseconds(ms));
    };
    std::array<Side, 2> sides;
    sides[0].next = start;
    sides[1].next = after(start, behind_ms);
    std::mt19937 random(7);
    std::array<TimePoint, 2> last{};
    while (sides[0].count < frames || sides[1].count < frames) {
        const std::size_t me = sides[0].next <= sides[1].next ? 0 : 1;
        Side& side = sides[me];
        const TimePoint now = side.next;
        last[me] = now;
        std::ranges::sort(side.arriving, {}, &Arrival::at);
        while (!side.arriving.empty() && side.arriving.front().at <= now) {
            const Arrival arrival = side.arriving.front();
            side.arriving.erase(side.arriving.begin());
            if (arrival.count <= side.peer_known) continue;
            side.peer_known = arrival.count;
            side.offset.notePeerPad(arrival.count, arrival.at, travel_ms + jitter_ms * 0.5f);
        }
        side.offset.noteOwnPad(++side.count, now);
        if (random() % 100 >= static_cast<unsigned>(lost_percent)) {
            const float late = jitter_ms * static_cast<float>(random() % 1000) / 1000.0f;
            sides[1 - me].arriving.push_back({after(now, travel_ms + late), side.count});
        }
        side.next = after(now, tox2::net::kTickMs + Milliseconds(side.offset.nextFrameExtra()).count());
    }
    const float frames_apart = static_cast<float>(sides[1].count) - static_cast<float>(sides[0].count);
    return {.now_ms = Milliseconds(last[1] - last[0]).count() - frames_apart * tox2::net::kTickMs,
            .added_ms = {sides[0].offset.addedMs(), sides[1].offset.addedMs()}};
}

void testFrameOffset() {
    // Nobody moves while both are in step.
    Apart apart = runApart(0.0f, 5.0f, 0.0f, 0, 600);
    CHECK(std::abs(apart.now_ms) < 0.1f && apart.added_ms[0] == 0.0f && apart.added_ms[1] == 0.0f);
    // The one in front waits for the other one, however long the line is.
    for (const float travel : {0.0f, 12.0f, 60.0f, 150.0f}) {
        apart = runApart(25.0f, travel, 0.0f, 0, 600);
        CHECK(std::abs(apart.now_ms) < 2.5f);
        CHECK(apart.added_ms[0] > 20.0f && apart.added_ms[1] == 0.0f);
        apart = runApart(-40.0f, travel, 0.0f, 0, 600);
        CHECK(std::abs(apart.now_ms) < 2.5f);
        CHECK(apart.added_ms[0] == 0.0f && apart.added_ms[1] > 35.0f);
    }
    // After a hitch of the other side both are close again within a quarter of a second.
    for (const float travel : {3.0f, 40.0f}) {
        apart = runApart(20.0f, travel, 0.0f, 0, 16);
        CHECK(std::abs(apart.now_ms) < 6.0f);
        apart = runApart(-55.0f, travel, 0.0f, 0, 24);
        CHECK(std::abs(apart.now_ms) < 6.0f);
    }
    // More than a whole second apart is made up for as well, only not at once.
    apart = runApart(900.0f, 20.0f, 0.0f, 0, 2400);
    CHECK(std::abs(apart.now_ms) < 2.5f);
    // A line that loses pads and holds them up: still together, and the two do not slow each other down.
    apart = runApart(20.0f, 20.0f, 12.0f, 5, 6000);
    CHECK(std::abs(apart.now_ms) < 6.0f);
    CHECK(apart.added_ms[0] < 60.0f && apart.added_ms[1] < 40.0f);
    std::printf("bad line: %.1f ms apart, added %.1f and %.1f ms\n", apart.now_ms, apart.added_ms[0],
                apart.added_ms[1]);
}

// Pads that a Wi-Fi radio held up and then sent all at once say nothing about the frames of the other side.
void testHeldUpPads() {
    using TimePoint = tox2::net::FrameOffset::TimePoint;
    using Milliseconds = std::chrono::duration<float, std::milli>;
    tox2::net::FrameOffset offset;
    const TimePoint start = TimePoint{} + std::chrono::hours(1);
    const auto at = [start](std::uint32_t frame, float ms) {
        const Milliseconds since_start(static_cast<float>(frame) * tox2::net::kTickMs + ms);
        return start + std::chrono::duration_cast<TimePoint::duration>(since_start);
    };
    constexpr float kTravel = 3.0f;
    for (std::uint32_t frame = 1; frame <= 400; ++frame) {
        offset.noteOwnPad(frame, at(frame, 0.0f));
        const std::uint32_t in_hundred = frame % 100;
        if (in_hundred == 70) {
            for (std::uint32_t late = 7; late > 0; --late) {
                offset.notePeerPad(frame + 1 - late, at(frame, kTravel + 0.1f * static_cast<float>(7 - late)), kTravel);
            }
        } else if (in_hundred < 64 || in_hundred > 70) {
            offset.notePeerPad(frame, at(frame, kTravel), kTravel);
        }
        CHECK(offset.nextFrameExtra().count() == 0);
    }
    CHECK(offset.addedMs() == 0.0f);
}

void testLineSettings() {
    const auto line = tox2::net::parseLineSettings("delay=40,jitter=10,loss=5,double=1");
    CHECK(line && line->delay_ms == 40 && line->jitter_ms == 10 && line->loss_percent == 5 &&
          line->double_percent == 1);
    CHECK(tox2::net::parseLineSettings("doze=100")->doze_ms == 100);
    CHECK(tox2::net::parseLineSettings("")->any() == false);
    CHECK(!tox2::net::parseLineSettings("delay"));
    CHECK(!tox2::net::parseLineSettings("delay=x"));
    CHECK(!tox2::net::parseLineSettings("speed=4"));
    CHECK(!tox2::net::parseLineSettings("loss=-4"));
}

// The pads of a report have to come back as they were in every tick, or a fight cannot be played again.
void testFightRecord() {
    std::mt19937 random(5);
    RecordedPads held;
    FightRecord record;
    record.begin("fight Jude against Rowen\nsetup 00ff");
    CHECK(record.empty());
    std::array<NetPad, 2> pads{};
    for (int tick = 0; tick < 3000; ++tick) {
        for (NetPad& pad : pads) {
            if (random() % 9 == 0) {
                pad = {.buttons = static_cast<std::uint16_t>(random()),
                       .left_x = static_cast<std::uint8_t>(random()),
                       .left_y = static_cast<std::uint8_t>(random()),
                       .right_x = static_cast<std::uint8_t>(random()),
                       .right_y = static_cast<std::uint8_t>(random())};
            }
        }
        // A command counts for one tick, also when the pad itself stays as it is.
        for (NetPad& pad : pads) pad.command = random() % 50 == 0 ? static_cast<std::uint16_t>(1 + random() % 999) : 0;
        record.notePads(pads);
        for (std::size_t player = 0; player < pads.size(); ++player) held[player].push_back(pads[player]);
        const FightValue value{.part = FightValue::Part::Status, .slot = 1, .offset = 0x10, .value = 0xabcu + tick};
        record.noteFrame({.number = tick + 1u, .hash = 7u, .draws = {3, 0}, .values = {value}}, tick);
    }
    CHECK(!record.empty());
    const std::string text = record.text();
    CHECK(padsOfRecord(text) == held);
    CHECK(text.find("\nf 3000 2999 0000000000000007 3 0\n") != std::string::npos);
    // Every value of the last frames only.
    CHECK(text.find("\nv 2911 1:status+10=161a\n") != std::string::npos);
    CHECK(text.find("\nv 2910 ") == std::string::npos);
    CHECK(lineOfRecord(text, "setup") == "00ff" && lineOfRecord(text, "fight") == "Jude against Rowen");
    CHECK(lineOfRecord(text, "set").empty() && lineOfRecord(text, "p").empty());
    CHECK(!padsOfRecord("something else"));
    CHECK(!padsOfRecord("tox2 fight report 1\nticks 5\np 2 0000 80 80 80\n"));
    const std::string session = "tox2 fight report 1\nticks 5\np 0 0000 80 80 80 80 0000 80 80 80 80\n";
    const auto read = padsOfRecord(session + "c 3 2 e000\n");
    CHECK(read && (*read)[1][3].command == 0xe000 && (*read)[1][4].command == 0 && (*read)[0][3].command == 0);
    CHECK(!padsOfRecord(session + "c 5 1 e000\n") && !padsOfRecord(session + "c 3 0 e000\n"));
    CHECK(!padsOfRecord(session + "c 3 3 e000\n") && !padsOfRecord(session + "c 3 1\n"));
    record.begin("the next fight");
    CHECK(record.empty());
    record.notePads({});
    CHECK(record.text().find("\nc ") == std::string::npos);
}

}  // namespace

int main() {
    testPackets();
    testDelay();
    testLobbyDelay();
    testFrameOffset();
    testHeldUpPads();
    testLineSettings();
    testMatch("perfect line", {}, 1000, 1);
    testMatch("same house, Wi-Fi", {.delay_ms = 3, .jitter_ms = 6, .loss_percent = 1}, 6000, 1);
    testMatch("same house, delay 2", {.delay_ms = 3, .jitter_ms = 6, .loss_percent = 1}, 6000, 2);
    testMatch("60 ms ping", {.delay_ms = 30, .jitter_ms = 5, .loss_percent = 1}, 6000, 3);
    testMatch("120 ms ping, 5 % lost", {.delay_ms = 60, .jitter_ms = 10, .loss_percent = 5, .double_percent = 2}, 6000,
              6);
    testMatch("bad: 30 % lost, 40 ms jitter",
              {.delay_ms = 50, .jitter_ms = 40, .loss_percent = 30, .double_percent = 10}, 4000, 8);
    testTwoFights();
    testLastPadsArriveLate();
    testDesync();
    testStartDiffers();
    testRefusals();
    testEnds();
    testForeignPackets();
    testNoise();
    testFlood();
    testMessages();
    testFightRecord();
    std::printf("match session tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
