#pragma once

// One online match between two copies of the game, without a socket and without a clock of its own: the caller hands in
// the time and the packets that arrived, and sends the packets this class asks for. The tests run two of these over a
// made-up line.
//
// Both games run the same fight. What one player holds is sent to the other side, and a frame ("tick") runs only once
// the pads of both players are known for it. A player's own pad takes effect `delay` ticks after it was read, which
// gives it the time to travel. Pads travel again and again until the other side confirms them, so a lost packet costs
// nothing as long as the next one arrives in time.

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <span>
#include <vector>

#include "net/net_packet.h"
#include "net/round_trips.h"

namespace tox2::net {

// The game's fights run 60 times a second.
inline constexpr float kTickMs = 1000.0f / 60.0f;
inline constexpr std::uint32_t kMinDelay = 1;
inline constexpr std::uint32_t kMaxDelay = 15;

// Ticks a pad needs to be there in time on a line with this round trip and this variation of it.
std::uint32_t delayForLine(float round_trip_ms, float jitter_ms);

class MatchSession {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;

    enum class Role : std::uint8_t { Host, Guest };  // the host is player 1
    enum class Phase : std::uint8_t { Connecting, Connected, Ended };

    // Both sides have to agree on these before they play.
    struct Identity {
        std::uint64_t build = 0;
        std::uint64_t game = 0;
    };
    struct Message {
        std::uint8_t kind = 0;
        std::vector<std::uint8_t> bytes;
    };
    struct Line {
        float round_trip_ms = 0.0f;
        float jitter_ms = 0.0f;
        float latest_ms = 0.0f;  // the last round trip alone
        // Since the last fight began, or in the lobby before the first one: 99 of 100 round trips took no longer than
        // most_ms, and none took longer than longest_ms.
        int most_ms = 0;
        int longest_ms = 0;
        bool measured = false;
    };

    // Message kinds from here on belong to the caller; the ones below are used by this class.
    static constexpr std::uint8_t kFirstFreeMessage = 16;

    // `secret` is a random number: it names the match, so that nobody else can send packets into it.
    MatchSession(Role role, const Identity& identity, std::uint64_t secret, TimePoint now);

    // A packet arrived. Returns true when it belongs to this match, so that the caller may take the sender's address as
    // the opponent's.
    bool receive(std::span<const std::uint8_t> bytes, TimePoint now);

    // The next packet for the opponent, if one is due; the caller asks until there is none.
    std::optional<std::vector<std::uint8_t>> nextPacket(TimePoint now);

    // The answer to the packet that was received last, if its sender cannot join. It goes to that sender, who is
    // someone else than the opponent.
    std::optional<std::vector<std::uint8_t>> takeRefusal(TimePoint now);

    // Notes the passing of time: ends a match whose other side has gone silent.
    void update(TimePoint now);

    // A relay passes on so many packets a day. A sparing side without news sends less often.
    void setSparing(bool sparing) { sparing_ = sparing; }
    // The next fight is near, and its delay will depend on the line: measures the round trips afresh, at the pace of a
    // fight until that begins. A line that rests between two packets answers more slowly than a busy one.
    void measure();

    // Ends the match and tells the other side why.
    void close(EndReason reason, TimePoint now);

    Role role() const { return role_; }
    Phase phase() const { return phase_; }
    EndReason endReason() const { return end_reason_; }
    // Whether there is an opponent, although the connection may not be complete yet.
    bool answered() const { return phase_ == Phase::Connected || guest_nonce_ != 0; }
    // An ended match has a few last packets to send.
    bool finished() const { return phase_ == Phase::Ended && farewells_left_ == 0; }
    Line line() const;
    std::chrono::milliseconds silence(TimePoint now) const;

    // Messages arrive completely and in order. They are meant for the few things around a fight, not for every frame.
    void sendMessage(std::uint8_t kind, std::vector<std::uint8_t> bytes);
    std::optional<Message> takeMessage();

    // This side has loaded the next fight, after `updates` updates of its fighters. The two games load at different
    // speeds, and everything that counts updates has to stand at the same number when the fight starts.
    void noteLoaded(std::uint32_t updates);
    // What the other side said about the same fight, once it has loaded it too.
    std::optional<std::uint32_t> peerLoaded() const;

    // Starts the next fight. Its first tick runs once the other side did the same (runStarted), with the same state of
    // the game: `start_hash` stands for everything that has to be equal.
    void beginRun(std::uint64_t start_hash, std::uint32_t wanted_delay);
    bool runStarted() const { return run_started_; }
    std::uint16_t run() const { return current_.number; }
    std::uint32_t delay() const { return delay_; }

    // The pad of this side's player for the next tick that has none yet.
    void addLocalPad(const NetPad& pad);
    // The number of ticks from the start for which a player's pad is known (0 for the host, 1 for the guest).
    std::uint32_t padsKnown(std::size_t player) const;
    bool tickReady(std::uint32_t tick) const;
    // The pads of both players; only for a tick that is ready.
    std::array<NetPad, 2> pads(std::uint32_t tick) const;

    // This side's hash of the game's state before `tick` runs. The first tick with two different hashes is the desync.
    void addHash(std::uint32_t tick, std::uint64_t hash);
    std::optional<std::uint32_t> desyncTick() const { return desync_tick_; }
    // The last tick whose hash was the same on both sides, and how many were compared.
    std::uint32_t hashesCompared() const { return hashes_compared_; }
    std::uint32_t lastEqualTick() const { return last_equal_tick_; }

private:
    struct Run {
        std::uint16_t number = 0;                 // 0: none yet
        std::array<std::vector<NetPad>, 2> pads;  // by player, from tick 0 on
        std::uint32_t confirmed = 0;              // how many of this side's pads the other side has
    };

    std::size_t localPlayer() const { return role_ == Role::Host ? 0 : 1; }
    std::size_t remotePlayer() const { return 1 - localPlayer(); }
    bool hasUnconfirmedPads(const Run& run) const;
    void noteArrival(const PacketHeader& header, TimePoint now);
    void receiveData(const DataBody& data, TimePoint now);
    void receivePads(Run& run, const DataBody& data);
    void takeInternalMessage(const Message& message);
    void startIfBothBegan();
    void compareHashes(std::uint32_t tick);
    void end(EndReason reason);
    PacketHeader header(PacketType type, TimePoint now) const;
    std::vector<std::uint8_t> dataPacket(const Run& run, TimePoint now);
    std::uint32_t stamp(TimePoint now) const;

    Role role_;
    Identity identity_;
    std::uint64_t secret_;
    std::uint64_t token_ = 0;
    std::uint64_t guest_nonce_ = 0;  // host: the attempt that was accepted
    TimePoint created_;

    Phase phase_ = Phase::Connecting;
    EndReason end_reason_ = EndReason::None;
    bool peer_ended_ = false;
    int farewells_left_ = 0;

    TimePoint last_received_;
    std::optional<TimePoint> last_sent_;
    bool send_now_ = false;
    bool sparing_ = false;
    bool measuring_ = false;
    bool welcome_due_ = false;
    std::optional<EndBody> refusal_due_;
    bool send_previous_next_ = false;

    std::uint32_t peer_stamp_ = 0;
    std::optional<TimePoint> peer_stamp_at_;
    RoundTrips round_trips_;

    std::deque<Message> outgoing_;
    std::uint32_t messages_confirmed_ = 0;
    std::uint32_t messages_received_ = 0;
    std::deque<Message> incoming_;

    struct Begin {
        std::uint16_t run = 0;
        std::uint64_t start_hash = 0;
        std::uint32_t delay = 0;
    };
    std::optional<Begin> own_begin_;
    std::deque<Begin> peer_begins_;
    struct Loaded {
        std::uint16_t run = 0;
        std::uint32_t updates = 0;
    };
    std::deque<Loaded> peer_loaded_;
    bool run_started_ = false;
    std::uint32_t delay_ = kMinDelay;
    Run current_;
    Run previous_;  // its last pads may still be missing on the other side

    struct OwnHash {
        std::uint64_t hash = 0;
        bool compared = false;
    };
    std::map<std::uint32_t, OwnHash> own_hashes_;
    std::map<std::uint32_t, std::uint64_t> peer_hashes_;
    std::optional<std::uint32_t> desync_tick_;
    std::uint32_t hashes_compared_ = 0;
    std::uint32_t last_equal_tick_ = 0;
};

}  // namespace tox2::net
