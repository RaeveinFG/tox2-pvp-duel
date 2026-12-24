#pragma once

// The online match of this copy of the game: a MatchSession on a UDP socket or in a room of the relay, served by a
// thread of its own, so that the other side gets its answers while this game loads, waits or draws.
//
// This part knows nothing about the game. core/online_fight.h connects it to the battle.

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "net/frame_offset.h"
#include "net/line_simulator.h"
#include "net/match_session.h"
#include "net/packet_line.h"

namespace tox2::net {

class OnlineMatch {
public:
    struct Options {
        MatchSession::Role role = MatchSession::Role::Host;
        std::shared_ptr<PacketLine> line_to_other{};  // a room of the relay; nothing: a UDP socket at `own`
        NetAddress own{};                             // where this side listens; port 0 lets the system choose
        std::optional<NetAddress> opponent{};         // see setOpponent()
        std::uint32_t delay = 0;         // ticks between reading a pad and using it; 0 takes what the line needs
        LineSimulator::Settings line{};  // makes this side's packets late or lose them, to try a bad line at home
        MatchSession::Identity identity{};
    };

    struct Status {
        MatchSession::Role role = MatchSession::Role::Host;
        MatchSession::Phase phase = MatchSession::Phase::Connecting;
        EndReason end_reason = EndReason::None;
        std::optional<NetAddress> opponent;
        bool answered = false;  // see MatchSession::answered()
        MatchSession::Line line;
        std::chrono::milliseconds silence{};
        bool run_started = false;
        std::uint32_t delay = 0;
        MatchSession::Line delay_from;  // what this side had measured when it asked for a delay
        std::uint32_t next_tick = 0;
        std::optional<float> lead_ms;  // how much earlier than the other side this one runs its frames
        float added_ms = 0.0f;         // what this side has waited to let the other one catch up
        std::uint32_t hashes_compared = 0;
        std::uint32_t last_equal_tick = 0;
        std::optional<std::uint32_t> desync_tick;
        std::uint64_t packets_sent = 0;
        std::uint64_t packets_received = 0;
    };

    // Nothing when the socket cannot be opened; `error` says why.
    static std::unique_ptr<OnlineMatch> start(const Options& options, std::string& error);

    OnlineMatch(const OnlineMatch&) = delete;
    OnlineMatch& operator=(const OnlineMatch&) = delete;
    // Tells the other side that this one leaves.
    ~OnlineMatch();

    NetAddress local() const { return local_; }
    Status status() const;
    void close(EndReason reason);
    // Where the other end of the match is, once that is known. A guest starts to ask there. A host learns the address
    // from the guest's packets, but a firewall may keep them out until this PC has sent something to that address, so
    // it knocks there until the guest is in.
    void setOpponent(const NetAddress& address);

    // The next fight is about to be loaded, see MatchSession::measure().
    void measure();

    void sendMessage(std::uint8_t kind, std::vector<std::uint8_t> bytes);
    std::optional<MatchSession::Message> takeMessage();

    // The calls below belong to the thread that runs the fight.

    // Says that this game has loaded the next fight, after `updates` updates of its fighters.
    void noteLoaded(std::uint32_t updates);
    // Whether the other game has loaded it too, or the match is over.
    bool loadedReady() const;
    // After how many updates the other game had loaded it.
    std::optional<std::uint32_t> peerLoaded() const;

    // Starts a fight whose state both sides have to share; `start_hash` stands for it.
    void beginRun(std::uint64_t start_hash);
    // Hands in this side's pad once per tick. Does nothing before the other side began the fight too.
    void addLocalPad(const NetPad& pad);
    // Whether the other side began the fight too, or the match is over.
    bool runReady() const;
    // Whether the pads for the next tick are there, or the match is over.
    bool padsReady() const;
    // The pads of both players for the next tick, which counts as run then. Nothing when they are missing.
    std::optional<std::array<NetPad, 2>> takePads();
    void addHash(std::uint32_t tick, std::uint64_t hash);
    // By how much this side's next frame has to be longer, so that both run their frames at the same moment. To be
    // called once per frame.
    std::chrono::microseconds nextFrameExtra();

    // Signalled whenever something arrived. A signal can come just before a thread starts to wait for it, so the wait
    // needs a short time limit.
    std::condition_variable_any& arrived() { return arrived_; }

private:
    using Clock = MatchSession::Clock;

    OnlineMatch(const Options& options, std::shared_ptr<PacketLine> packets);
    void serve();
    // These need mutex_.
    void receivePackets(Clock::time_point now);
    std::size_t peerPlayer() const { return options_.role == MatchSession::Role::Host ? 1 : 0; }
    void sendPackets(Clock::time_point now);

    const Options options_;
    const std::shared_ptr<PacketLine> packets_;
    const NetAddress local_;

    mutable std::mutex mutex_;  // everything below, up to the condition variable
    MatchSession session_;
    LineSimulator line_;
    MatchSession::Line delay_from_;
    std::optional<NetAddress> opponent_;
    std::optional<NetAddress> knock_at_;  // a host's guest that is not in yet
    std::optional<Clock::time_point> knocked_;
    std::uint32_t next_tick_ = 0;
    FrameOffset offset_;
    std::uint32_t peer_pads_ = 0;  // of this fight that offset_ knows about
    std::uint64_t packets_sent_ = 0;
    std::uint64_t packets_received_ = 0;

    std::condition_variable_any arrived_;
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

}  // namespace tox2::net
