#pragma once

// The players who are online as this PC sees them, and what they ask each other.
//
// There are two ways to another player. On its own networks every PC says once a second who its player is: to everybody
// at once, and directly to each player it already knows. The direct packets carry times, which give the ping, and the
// question "do you want to play?" with its answer. Both travel in every packet until the two sides are done with them,
// so a lost packet costs nothing. The other way is the relay on the internet (net/relay.h). It says by itself who comes
// and leaves and loses nothing, and every message costs a little of its day's share, so there a player only speaks when
// there is something new. The list goes the shorter way wherever both work.
//
// There is no socket and no clock here, so that several of these can be tested against each other. net/player_finder.h
// has both. Everything that arrives was written by another computer: lengths are checked, and cleanName() leaves only
// what can be shown.

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "net/udp_socket.h"

namespace tox2::net {

inline constexpr std::size_t kMaxNameBytes = 16;

// What can be shown of a name: at most kMaxNameBytes signs of plain ASCII, which all fonts of the overlay have, without
// spaces at its ends. "Player" when nothing is left.
std::string cleanName(std::string_view name);

// What a player is online for. Those who want the same can ask each other.
enum class Wish : std::uint8_t { Match = 0, Training = 1 };

// What a player tells all others.
struct PlayerCard {
    std::string name;
    Wish wish = Wish::Match;
    LineKind line = LineKind::Unknown;
    bool busy = false;          // plays with somebody
    bool can_host = true;       // has a Versus build, which player 1 brings
    std::uint64_t program = 0;  // stands for the version of the game; both need the same
    bool operator==(const PlayerCard&) const = default;
};

class PlayerList {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;

    struct Player {
        std::uint64_t id = 0;
        PlayerCard card;
        std::optional<float> ping_ms;  // there and back; nothing until it was measured
        // The way to them is the relay. The ping is an estimate then: from both PCs to the relay's lobby.
        bool relayed = false;
    };

    struct Question {
        std::uint64_t player = 0;  // who is asked, or who asks
        std::uint64_t number = 0;  // made up by the one who asks; also names the match that may follow
        Wish wish = Wish::Match;
        // Both asked each other at the same moment. This question counts, the other one is void, and the answer is yes.
        bool agreed = false;
        bool relayed = false;  // the match would be in a room of the relay. Whoever asks decides that
        bool operator==(const Question&) const = default;
    };
    enum class Answer : std::uint8_t { None = 0, Yes = 1, No = 2, Busy = 3 };

    // What came of this player's own question.
    enum class Asked : std::uint8_t { Nobody, Waiting, Yes, No, Busy, NoAnswer, Gone };

    // For how long a question waits for its answer.
    static constexpr std::chrono::seconds kAnswerWithin{30};

    // `id` is a random number that stands for this player until they leave.
    PlayerList(std::uint64_t id, PlayerCard card, TimePoint now);

    const PlayerCard& card() const { return card_; }
    void setCard(PlayerCard card);

    // In the order they came.
    std::vector<Player> players() const;
    std::optional<Player> player(std::uint64_t id) const;

    // Asks somebody to play. `port` is where this PC's end of the match waits, 0 for a room of the relay. An earlier
    // question is taken back. False when that player is gone.
    bool ask(const Question& question, std::uint16_t port, TimePoint now);
    void takeBack();
    Asked asked() const;

    // The oldest question to this player without an answer.
    std::optional<Question> question() const;
    // `port` as for ask(), with a yes. Whoever else asks learns that this player is taken. An answer can change as long
    // as the question stands.
    void answer(std::uint64_t number, Answer answer, std::uint16_t port = 0);
    // Whether a question that got a yes has not been taken back.
    bool stands(std::uint64_t number) const;

    // Where the other end of the match waits, once both agreed. Their number at the relay when it will be in a room
    // there.
    std::optional<NetAddress> partner() const;

    // `from` is an address, or for what came over the relay relayAddress() of the player's number.
    void receive(std::span<const std::uint8_t> bytes, const NetAddress& from, TimePoint now);
    // Forgets players nothing was heard of for a while.
    void update(TimePoint now);

    // What happens at the relay. A lost connection keeps its players for a few seconds, and a new one has a few seconds
    // to bring them again.
    void relayConnected(TimePoint now);
    void relayLost(TimePoint now);
    void relayLeft(std::uint32_t number);
    // From this PC to the relay and back. The others see it as a part of their ping to this player.
    void setRelayRoundTrip(std::optional<float> ms);

    struct Outgoing {
        // Nothing: to everybody on this PC's networks. kEverybodyAtRelay, or relayAddress() of one player: over the
        // relay.
        std::optional<NetAddress> to;
        std::vector<std::uint8_t> bytes;
    };
    static constexpr NetAddress kEverybodyAtRelay = relayAddress(0);
    // The next packet that is due; the caller asks until there is none.
    std::optional<Outgoing> nextPacket(TimePoint now);
    // Tells everybody that this player leaves.
    std::vector<Outgoing> farewell(TimePoint now) const;

private:
    // The way over a network that both PCs are on.
    struct Near {
        NetAddress address;
        TimePoint heard{};
        std::optional<TimePoint> told;  // when the last direct packet went there; nothing: the next one is due now
        std::uint32_t their_stamp = 0;
        TimePoint their_stamp_at{};
        std::array<float, 8> round_trips{};  // the last ones, in a ring
        std::size_t round_trip_count = 0;
    };
    // The way over the relay.
    struct Relayed {
        std::uint32_t number = 0;
        TimePoint heard{};
        TimePoint told{};
        bool due = false;              // there is something new to say
        std::uint16_t round_trip = 0;  // between them and the relay, in ms; 0: they do not know it yet
    };
    struct Known {
        std::uint64_t id = 0;
        PlayerCard card;
        TimePoint arrived{};
        std::optional<Near> near;  // at least one of the two is there
        std::optional<Relayed> relayed;
        // Their question to this player, 0 without one, and what this player said.
        std::uint64_t asks = 0;
        Wish asks_for = Wish::Match;
        TimePoint asks_since{};
        Answer answer = Answer::None;
        std::uint16_t port = 0;  // where their end of a match with this player waits; 0: at the relay
        // Their stamp on the newest packet. One that took the longer way can come after it and changes nothing.
        std::uint32_t newest = 0;
    };
    struct Own {
        Question question;
        TimePoint since{};
        Answer answer = Answer::None;
        bool late = false;
    };

    // Whether the relay is the way to them. The other one counts once a packet has gone there and back on it: a
    // firewall can let through what others send to everybody and still keep them from this PC.
    static bool overRelay(const Known& known) {
        return known.relayed && (!known.near || known.near->round_trip_count == 0);
    }
    static void tellSoon(Known& known);
    bool asksThem(const Known& known) const;  // this player's question to them still waits, or got a yes
    bool agreedWith(const Known& known) const;
    bool taken() const;  // agreed with somebody
    std::uint16_t relayRoundTrip() const;
    std::uint32_t stamp(TimePoint now) const;
    std::vector<std::uint8_t> packet(const Known* to, TimePoint now) const;

    std::uint64_t id_;
    PlayerCard card_;
    TimePoint created_;
    std::vector<Known> known_;
    std::optional<Own> own_;
    std::uint16_t own_port_ = 0;
    std::optional<TimePoint> told_everybody_;

    std::optional<TimePoint> relay_since_;  // nothing: not connected to it
    std::optional<TimePoint> relay_lost_;
    std::optional<float> relay_round_trip_;
    bool relay_due_ = false;  // the relay does not have the present card yet
    std::uint16_t relay_told_round_trip_ = 0;
    std::optional<TimePoint> relay_told_;
};

}  // namespace tox2::net
