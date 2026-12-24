#include "net/player_list.h"

#include <algorithm>
#include <cmath>
#include <ratio>
#include <utility>

#include "net/byte_packing.h"

namespace tox2::net {
namespace {

using std::chrono::milliseconds;

constexpr std::uint32_t kMagic = 0x50563254u;  // "T2VP"
constexpr std::uint8_t kVersion = 1;

constexpr milliseconds kTellEvery{1000};
// While a question is open, and for a new player, whose ping should show soon.
constexpr milliseconds kTalkEvery{150};
constexpr milliseconds kNewFor{1500};
constexpr milliseconds kForgetAfter{5000};
// A player this silent on one network is taken from the other one they also reach this PC by.
constexpr milliseconds kOtherWayAfter{2500};
// What strangers may leave here at most.
constexpr std::size_t kMostPlayers = 200;

// The relay loses nothing, but a connection that breaks can take a message with it. So what is said about an open
// question is said again.
constexpr milliseconds kTalkAtRelayEvery{2000};
// A name that is being changed goes out once, not letter by letter.
constexpr milliseconds kCardToRelayEvery{300};
constexpr milliseconds kKeepWithoutRelay{8000};
constexpr milliseconds kBackAtRelayWithin{3000};
// The first card waits this long for the round trip, which would need a second one otherwise.
constexpr milliseconds kMeasureRelayFirst{500};
// A question whose end was lost on the way does not stay for ever.
constexpr std::chrono::seconds kForgetQuestionAfter = PlayerList::kAnswerWithin + std::chrono::seconds{5};

enum class Kind : std::uint8_t { Here = 1, Bye = 2 };

struct PlayerPacket {
    // These come first in every version of this packet, so that a player with another version can still be shown.
    Kind kind = Kind::Here;
    std::uint64_t id = 0;
    std::uint64_t program = 0;
    std::string name;
    bool same_version = true;

    Wish wish = Wish::Match;
    LineKind line = LineKind::Unknown;
    bool busy = false;
    bool can_host = true;
    std::uint64_t to = 0;  // whom the packet is for; 0: everybody, and then nothing below means anything
    // Times in tenths of a millisecond, as in a match's packets (net_packet.h).
    std::uint32_t sent = 0;
    std::uint32_t echo = 0;
    std::uint32_t echo_age = 0;
    std::uint64_t asks = 0;
    Wish asks_for = Wish::Match;
    std::uint64_t answers = 0;
    PlayerList::Answer answer = PlayerList::Answer::None;
    std::uint16_t port = 0;
    std::uint16_t relay_round_trip = 0;  // see PlayerList::Relayed
};

std::vector<std::uint8_t> encode(const PlayerPacket& packet) {
    ByteWriter out;
    out.number(kMagic);
    out.number(kVersion);
    out.number(static_cast<std::uint8_t>(packet.kind));
    out.number(packet.id);
    out.number(packet.program);
    out.number(static_cast<std::uint8_t>(packet.name.size()));
    out.raw({reinterpret_cast<const std::uint8_t*>(packet.name.data()), packet.name.size()});
    out.number(static_cast<std::uint8_t>(packet.wish));
    out.number(static_cast<std::uint8_t>(packet.line));
    out.number(static_cast<std::uint8_t>((packet.busy ? 1 : 0) | (packet.can_host ? 2 : 0)));
    out.number(packet.to);
    out.number(packet.sent);
    out.number(packet.echo);
    out.number(packet.echo_age);
    out.number(packet.asks);
    out.number(static_cast<std::uint8_t>(packet.asks_for));
    out.number(packet.answers);
    out.number(static_cast<std::uint8_t>(packet.answer));
    out.number(packet.port);
    out.number(packet.relay_round_trip);
    return out.take();
}

std::optional<PlayerPacket> decode(std::span<const std::uint8_t> bytes) {
    ByteReader in(bytes);
    if (in.number<std::uint32_t>() != kMagic) return std::nullopt;
    const auto version = in.number<std::uint8_t>();
    const auto kind = in.number<std::uint8_t>();
    PlayerPacket packet;
    packet.id = in.number<std::uint64_t>();
    packet.program = in.number<std::uint64_t>();
    const std::size_t name_size = in.number<std::uint8_t>();
    if (name_size > kMaxNameBytes) return std::nullopt;
    const std::vector<std::uint8_t> name = in.raw(name_size);
    if (in.failed() || packet.id == 0) return std::nullopt;
    if (kind != static_cast<std::uint8_t>(Kind::Here) && kind != static_cast<std::uint8_t>(Kind::Bye)) {
        return std::nullopt;
    }
    packet.kind = static_cast<Kind>(kind);
    packet.name = cleanName({reinterpret_cast<const char*>(name.data()), name.size()});
    packet.same_version = version == kVersion;
    if (!packet.same_version) return packet;

    const auto wish = in.number<std::uint8_t>();
    const auto line = in.number<std::uint8_t>();
    const auto flags = in.number<std::uint8_t>();
    packet.to = in.number<std::uint64_t>();
    packet.sent = in.number<std::uint32_t>();
    packet.echo = in.number<std::uint32_t>();
    packet.echo_age = in.number<std::uint32_t>();
    packet.asks = in.number<std::uint64_t>();
    const auto asks_for = in.number<std::uint8_t>();
    packet.answers = in.number<std::uint64_t>();
    const auto answer = in.number<std::uint8_t>();
    packet.port = in.number<std::uint16_t>();
    packet.relay_round_trip = in.number<std::uint16_t>();
    if (!in.complete() || wish > static_cast<std::uint8_t>(Wish::Training) ||
        line > static_cast<std::uint8_t>(LineKind::WiFi) || asks_for > static_cast<std::uint8_t>(Wish::Training) ||
        answer > static_cast<std::uint8_t>(PlayerList::Answer::Busy)) {
        return std::nullopt;
    }
    packet.wish = static_cast<Wish>(wish);
    packet.line = static_cast<LineKind>(line);
    packet.busy = (flags & 1) != 0;
    packet.can_host = (flags & 2) != 0;
    packet.asks_for = static_cast<Wish>(asks_for);
    packet.answer = static_cast<PlayerList::Answer>(answer);
    return packet;
}

PlayerCard cardOf(const PlayerPacket& packet) {
    return {.name = packet.name,
            .wish = packet.wish,
            .line = packet.line,
            .busy = packet.busy,
            .can_host = packet.can_host,
            .program = packet.program};
}

// The player with this number, or nothing.
auto* findById(auto& players, std::uint64_t id) {
    const auto at = std::ranges::find(players, id, [](const auto& player) { return player.id; });
    return at == players.end() ? nullptr : &*at;
}

}  // namespace

std::string cleanName(std::string_view name) {
    std::string clean;
    for (const char sign : name) {
        if (sign < ' ' || sign > '~') continue;
        if (sign == ' ' && clean.empty()) continue;
        if (clean.size() < kMaxNameBytes) clean.push_back(sign);
    }
    while (!clean.empty() && clean.back() == ' ') clean.pop_back();
    return clean.empty() ? "Player" : clean;
}

PlayerList::PlayerList(std::uint64_t id, PlayerCard card, TimePoint now) : id_(id), created_(now) {
    setCard(std::move(card));
}

void PlayerList::setCard(PlayerCard card) {
    card.name = cleanName(card.name);
    if (card == card_) return;
    card_ = std::move(card);
    told_everybody_.reset();
    relay_due_ = true;
    for (Known& known : known_) {
        if (known.near) known.near->told.reset();
        if (card_.busy && known.asks != 0 && known.answer == Answer::None) {
            known.answer = Answer::Busy;
            tellSoon(known);
        }
    }
}

void PlayerList::tellSoon(Known& known) {
    if (known.near) known.near->told.reset();
    if (known.relayed) known.relayed->due = true;
}

std::vector<PlayerList::Player> PlayerList::players() const {
    std::vector<Player> players;
    players.reserve(known_.size());
    for (const Known& known : known_) players.push_back(*player(known.id));
    return players;
}

std::optional<PlayerList::Player> PlayerList::player(std::uint64_t id) const {
    const Known* known = findById(known_, id);
    if (known == nullptr) return std::nullopt;
    Player player{.id = known->id, .card = known->card, .ping_ms = std::nullopt, .relayed = overRelay(*known)};
    if (player.relayed) {
        const std::uint16_t theirs = known->relayed->round_trip;
        if (relay_round_trip_ && theirs != 0) player.ping_ms = *relay_round_trip_ + static_cast<float>(theirs);
    } else if (const Near& near = *known->near; near.round_trip_count != 0) {
        // The fastest of the last few: a Wi-Fi radio that sends once a second sleeps in between and answers late.
        const std::size_t count = std::min(near.round_trip_count, near.round_trips.size());
        player.ping_ms = *std::ranges::min_element(std::span(near.round_trips).first(count));
    }
    return player;
}

bool PlayerList::asksThem(const Known& known) const {
    return own_ && own_->question.player == known.id && !own_->late &&
           (own_->answer == Answer::None || own_->answer == Answer::Yes);
}

bool PlayerList::agreedWith(const Known& known) const {
    return (asksThem(known) && own_->answer == Answer::Yes) || (known.asks != 0 && known.answer == Answer::Yes);
}

bool PlayerList::taken() const {
    return std::ranges::any_of(known_, [this](const Known& known) { return agreedWith(known); });
}

bool PlayerList::ask(const Question& question, std::uint16_t port, TimePoint now) {
    takeBack();
    Known* known = findById(known_, question.player);
    if (known == nullptr) return false;
    own_ = Own{.question = question, .since = now};
    own_port_ = port;
    tellSoon(*known);
    return true;
}

void PlayerList::takeBack() {
    if (!own_) return;
    if (Known* known = findById(known_, own_->question.player)) tellSoon(*known);
    own_.reset();
}

PlayerList::Asked PlayerList::asked() const {
    if (!own_) return Asked::Nobody;
    switch (own_->answer) {
        case Answer::No: return Asked::No;
        case Answer::Busy: return Asked::Busy;
        case Answer::None:
        case Answer::Yes: break;
    }
    if (findById(known_, own_->question.player) == nullptr) return Asked::Gone;
    if (own_->answer == Answer::Yes) return Asked::Yes;
    return own_->late ? Asked::NoAnswer : Asked::Waiting;
}

std::optional<PlayerList::Question> PlayerList::question() const {
    const auto from = [](const Known& known, bool agreed) {
        return Question{.player = known.id,
                        .number = known.asks,
                        .wish = known.asks_for,
                        .agreed = agreed,
                        .relayed = known.port == 0};
    };
    const Known* oldest = nullptr;
    for (const Known& known : known_) {
        if (known.asks == 0 || known.answer != Answer::None) continue;
        if (asksThem(known)) {
            // Both sides see both questions, and the one with the lower number counts on both.
            if (known.asks > own_->question.number) continue;
            return from(known, true);
        }
        if (oldest == nullptr || known.asks_since < oldest->asks_since) oldest = &known;
    }
    if (oldest == nullptr) return std::nullopt;
    return from(*oldest, false);
}

void PlayerList::answer(std::uint64_t number, Answer answer, std::uint16_t port) {
    const auto at = std::ranges::find(known_, number, &Known::asks);
    if (number == 0 || at == known_.end()) return;
    at->answer = answer;
    tellSoon(*at);
    if (answer != Answer::Yes) return;
    own_port_ = port;
    takeBack();
    for (Known& known : known_) {
        if (known.id == at->id || known.asks == 0 || known.answer != Answer::None) continue;
        known.answer = Answer::Busy;
        tellSoon(known);
    }
}

bool PlayerList::stands(std::uint64_t number) const {
    return number != 0 && std::ranges::any_of(known_, [number](const Known& known) {
               return known.asks == number && known.answer == Answer::Yes;
           });
}

std::optional<NetAddress> PlayerList::partner() const {
    const auto at = std::ranges::find_if(known_, [this](const Known& known) { return agreedWith(known); });
    if (at == known_.end()) return std::nullopt;
    if (at->port != 0 && at->near) return NetAddress{.host = at->near->address.host, .port = at->port};
    if (at->port == 0 && at->relayed) return relayAddress(at->relayed->number);
    return std::nullopt;
}

std::uint32_t PlayerList::stamp(TimePoint now) const {
    // Counted from the list's start plus one, so that 0 can mean "none".
    using Tenths = std::chrono::duration<std::int64_t, std::ratio<1, 10000>>;
    return static_cast<std::uint32_t>(std::chrono::duration_cast<Tenths>(now - created_).count() + 1);
}

void PlayerList::receive(std::span<const std::uint8_t> bytes, const NetAddress& from, TimePoint now) {
    const std::optional<PlayerPacket> packet = decode(bytes);
    if (!packet || packet->id == id_) return;
    Known* known = findById(known_, packet->id);
    if (packet->kind == Kind::Bye) {
        if (known != nullptr && known->near && known->near->address == from) {
            known_.erase(known_.begin() + (known - known_.data()));
        }
        return;
    }
    if (known == nullptr) {
        if (known_.size() >= kMostPlayers) return;
        known = &known_.emplace_back();
        known->id = packet->id;
        known->arrived = now;
    }
    Near* near = nullptr;  // the way it came, unless that is the relay
    if (isRelayed(from)) {
        const std::uint32_t number = relayNumber(from);
        if (!known->relayed) {
            known->relayed = Relayed{.number = number, .told = now};
        } else if (known->relayed->number != number) {
            // They have a new connection. As long as the old one stands, somebody else says to be them.
            if (relay_since_ && known->relayed->heard >= *relay_since_) return;
            known->relayed->number = number;
        }
        known->relayed->heard = now;
        known->relayed->round_trip = packet->relay_round_trip;
    } else {
        if (!known->near) {
            known->near = Near{.address = from, .heard = now};
        } else if (known->near->address != from) {
            // Over a second network. The one at home is faster than the way through Tailscale.
            const bool faster = isTailscale(known->near->address.host) && !isTailscale(from.host);
            if (!faster && now - known->near->heard < kOtherWayAfter) return;
            known->near->address = from;
            known->near->round_trip_count = 0;
        }
        near = &*known->near;
        near->heard = now;
    }
    // Unsigned arithmetic, so a wrapped counter still gives the right difference.
    const bool old = packet->same_version && static_cast<std::int32_t>(packet->sent - known->newest) < 0;
    if (old && near == nullptr) return;
    if (!old) known->newest = packet->sent;
    if (!old) known->card = cardOf(*packet);
    if (!packet->same_version) return;
    if (near != nullptr) {
        near->their_stamp = packet->sent;
        near->their_stamp_at = now;
    }
    if (packet->to != id_) return;

    const std::uint32_t tenths = stamp(now) - packet->echo - packet->echo_age;
    constexpr std::uint32_t kLongest = 100000;  // 10 s: anything above is a wrong number, not a slow line
    if (near != nullptr && packet->echo != 0 && tenths <= kLongest) {
        near->round_trips[near->round_trip_count++ % near->round_trips.size()] = static_cast<float>(tenths) / 10.0f;
    }
    if (old) return;

    if (packet->asks != known->asks) {
        known->asks = packet->asks;
        known->asks_since = now;
        known->answer = Answer::None;
        if (known->asks != 0 && (card_.busy || taken())) known->answer = Answer::Busy;
        tellSoon(*known);
    }
    known->asks_for = packet->asks_for;
    known->port = packet->port;
    if (own_ && own_->question.player == known->id && packet->answers == own_->question.number &&
        packet->answer != Answer::None && !own_->late) {
        own_->answer = packet->answer;
    }
}

void PlayerList::update(TimePoint now) {
    const bool without_relay = relay_lost_ && now - *relay_lost_ >= kKeepWithoutRelay;
    const bool all_are_back = relay_since_ && now - *relay_since_ >= kBackAtRelayWithin;
    std::erase_if(known_, [&](Known& known) {
        if (known.near && now - known.near->heard >= kForgetAfter) known.near.reset();
        if (known.relayed && (without_relay || (all_are_back && known.relayed->heard < *relay_since_))) {
            known.relayed.reset();
        }
        if (known.answer == Answer::None && now - known.asks_since >= kForgetQuestionAfter) known.asks = 0;
        return !known.near && !known.relayed;
    });
    if (own_ && own_->answer == Answer::None && !own_->late && now - own_->since >= kAnswerWithin) {
        own_->late = true;
        if (Known* known = findById(known_, own_->question.player)) tellSoon(*known);
    }
}

void PlayerList::relayConnected(TimePoint now) {
    relay_since_ = now;
    relay_lost_.reset();
    relay_due_ = true;
    for (Known& known : known_) {
        if (known.relayed && (asksThem(known) || known.asks != 0)) known.relayed->due = true;
    }
}

void PlayerList::relayLost(TimePoint now) {
    relay_since_.reset();
    if (!relay_lost_) relay_lost_ = now;
}

void PlayerList::relayLeft(std::uint32_t number) {
    std::erase_if(known_, [number](Known& known) {
        if (!known.relayed || known.relayed->number != number) return false;
        known.relayed.reset();
        return !known.near;
    });
}

void PlayerList::setRelayRoundTrip(std::optional<float> ms) { relay_round_trip_ = ms; }

std::uint16_t PlayerList::relayRoundTrip() const {
    if (!relay_since_ || !relay_round_trip_) return 0;
    return static_cast<std::uint16_t>(std::clamp(std::lround(*relay_round_trip_), 1l, 9999l));
}

std::vector<std::uint8_t> PlayerList::packet(const Known* to, TimePoint now) const {
    PlayerPacket packet;
    packet.id = id_;
    packet.program = card_.program;
    packet.name = card_.name;
    packet.wish = card_.wish;
    packet.line = card_.line;
    packet.busy = card_.busy;
    packet.can_host = card_.can_host;
    packet.sent = stamp(now);
    packet.relay_round_trip = relayRoundTrip();
    if (to != nullptr) {
        packet.to = to->id;
        if (to->near && to->near->their_stamp != 0) {
            packet.echo = to->near->their_stamp;
            packet.echo_age = stamp(now) - stamp(to->near->their_stamp_at);
        }
        if (asksThem(*to)) {
            packet.asks = own_->question.number;
            packet.asks_for = own_->question.wish;
        }
        if (to->asks != 0 && to->answer != Answer::None) {
            packet.answers = to->asks;
            packet.answer = to->answer;
        }
        if (asksThem(*to) || agreedWith(*to)) packet.port = own_port_;
    }
    return encode(packet);
}

std::optional<PlayerList::Outgoing> PlayerList::nextPacket(TimePoint now) {
    if (!told_everybody_ || now - *told_everybody_ >= kTellEvery) {
        told_everybody_ = now;
        return Outgoing{.to = std::nullopt, .bytes = packet(nullptr, now)};
    }
    if (relay_since_) {
        // The round trip is worth a message of its own only when the ping the others see would be wrong without it.
        const int round_trip = relayRoundTrip();
        const int told = relay_told_round_trip_;
        const bool differs = told == 0 ? round_trip != 0 : std::abs(round_trip - told) > std::max(10, told / 4);
        const bool ready = round_trip != 0 || now - *relay_since_ >= kMeasureRelayFirst;
        if (ready && (relay_due_ || differs) && (!relay_told_ || now - *relay_told_ >= kCardToRelayEvery)) {
            relay_due_ = false;
            relay_told_ = now;
            relay_told_round_trip_ = static_cast<std::uint16_t>(round_trip);
            return Outgoing{.to = kEverybodyAtRelay, .bytes = packet(nullptr, now)};
        }
    }
    for (Known& known : known_) {
        const bool open = !card_.busy && (asksThem(known) || known.asks != 0);
        const bool talks = open || now - known.arrived < kNewFor;
        if (known.near && (!known.near->told || now - *known.near->told >= (talks ? kTalkEvery : kTellEvery))) {
            known.near->told = now;
            return Outgoing{.to = known.near->address, .bytes = packet(&known, now)};
        }
        if (!known.relayed || !relay_since_) continue;
        const bool again = open && overRelay(known) && now - known.relayed->told >= kTalkAtRelayEvery;
        if (!known.relayed->due && !again) continue;
        known.relayed->due = false;
        known.relayed->told = now;
        return Outgoing{.to = relayAddress(known.relayed->number), .bytes = packet(&known, now)};
    }
    return std::nullopt;
}

std::vector<PlayerList::Outgoing> PlayerList::farewell(TimePoint now) const {
    PlayerPacket packet;
    packet.kind = Kind::Bye;
    packet.id = id_;
    packet.program = card_.program;
    packet.name = card_.name;
    packet.sent = stamp(now);
    const std::vector<std::uint8_t> bytes = encode(packet);
    // The relay notices by itself that the connection has ended.
    std::vector<Outgoing> out = {{.to = std::nullopt, .bytes = bytes}};
    for (const Known& known : known_) {
        if (known.near) out.push_back({.to = known.near->address, .bytes = bytes});
    }
    return out;
}

}  // namespace tox2::net
