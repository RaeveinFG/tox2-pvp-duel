#pragma once

// The way from the list of players to a connected match: one player asks, the other one says yes, and both open their
// end of the match and wait for each other.
//
// Whoever asks is player 1 and hosts, unless only the other one can. On a network that both PCs are on, both ends tell
// each other their port through the list and send to it at once, so that a firewall that lets only answers in opens on
// both sides. Players who see each other over the relay meet in a room there, which both enter after the yes.

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "net/online_match.h"
#include "net/player_finder.h"
#include "net/player_list.h"

namespace tox2::net {

class MatchMaker {
public:
    using TimePoint = PlayerList::TimePoint;
    // Opens this PC's end of a match. Nothing when that fails; `error` says why.
    using Open = std::function<std::shared_ptr<OnlineMatch>(const OnlineMatch::Options& options, std::string& error)>;

    enum class State : std::uint8_t {
        Idle,
        Asking,      // the other player has not answered yet
        Connecting,  // they said yes, or this player did
        Connected,   // the match is on, until stop()
    };
    // Why nothing came of it.
    enum class Failure : std::uint8_t {
        No,
        Busy,
        NoAnswer,
        Gone,          // the other player left
        TakenBack,     // they no longer want to
        NoConnection,  // the two PCs do not reach each other
        NoRoom,        // they did not find each other at the relay
        UsedUp,        // the relay takes no new matches today
        NoSocket,      // this PC cannot open its end; error() says why
    };

    // `own_host` is the address this PC's end listens on; 0 takes all.
    MatchMaker(PlayerFinder& finder, Open open, std::uint32_t own_host = 0);
    // Takes back what is open.
    ~MatchMaker();
    MatchMaker(const MatchMaker&) = delete;
    MatchMaker& operator=(const MatchMaker&) = delete;

    State state() const { return state_; }
    // The other player, and what the two are about to play. As they were when it began.
    const PlayerList::Player& partner() const { return partner_; }
    Wish wish() const { return wish_; }
    const std::string& error() const { return error_; }

    // Asks a player for what this one is online for.
    void ask(std::uint64_t player, TimePoint now);
    void sayYes(const PlayerList::Question& question, TimePoint now);
    void sayNo(const PlayerList::Question& question);
    // Takes everything back, or the match is over: this player is free again.
    void stop();

    // Goes on. To be called many times a second. Says once when nothing comes of it.
    std::optional<Failure> update(TimePoint now);

private:
    // In a room of the relay when the partner has a number there.
    bool openEnd(const std::optional<NetAddress>& partner = std::nullopt);
    std::optional<Failure> fail(Failure failure);
    void setBusy(bool busy);

    PlayerFinder& finder_;
    const Open open_;
    const std::uint32_t own_host_;

    State state_ = State::Idle;
    PlayerList::Player partner_;
    Wish wish_ = Wish::Match;
    std::uint64_t number_ = 0;
    bool host_ = true;
    bool relayed_ = false;
    bool asked_them_ = false;  // this player asked, not the other one
    TimePoint give_up_{};      // on the connection
    std::shared_ptr<OnlineMatch> match_;
    std::string error_;
    std::optional<Failure> failure_;  // for the next update()
};

}  // namespace tox2::net
