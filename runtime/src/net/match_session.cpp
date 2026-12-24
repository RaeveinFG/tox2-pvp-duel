#include "net/match_session.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace tox2::net {
namespace {

using std::chrono::milliseconds;

constexpr milliseconds kHelloEvery{200};
// Pads or a message that the other side has not confirmed travel again after this time. Without news a packet goes out
// just as often: a Wi-Fi radio that gets nothing for a while goes to sleep and then answers up to 100 ms late, which
// would look like a slow line in the lobby and give the next fight an input delay that it does not need.
constexpr milliseconds kSendEvery{15};
constexpr milliseconds kSendRarely{100};  // see MatchSession::setSparing()
constexpr milliseconds kFarewellEvery{30};
constexpr int kFarewells = 4;
// A PC that loads or stalls still answers, because the line has its own thread; only a dead line is silent this long.
constexpr milliseconds kLostAfter{10000};
constexpr milliseconds kConnectFor{60000};

constexpr std::uint8_t kBeginMessage = 1;
constexpr std::uint8_t kLoadedMessage = 2;

// Hashes of ticks this far back are forgotten: the other side is never that far apart.
constexpr std::uint32_t kHashHistory = 512;
// What the other side may leave here at most, so that a broken or hostile one cannot fill the memory. The game of a
// sane one never gets further ahead than the delay, because it waits for this side's pads.
constexpr std::uint32_t kMaxPadsAhead = 4096;
// A message beyond this is not confirmed, so its sender repeats it until the game has taken some.
constexpr std::size_t kMostWaitingMessages = 1024;
constexpr std::size_t kMostWaitingRuns = 16;

void putNumber(std::vector<std::uint8_t>& out, std::uint64_t value, std::size_t size) {
    for (std::size_t i = 0; i < size; ++i) out.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
}

std::uint64_t getNumber(const std::vector<std::uint8_t>& bytes, std::size_t at, std::size_t size) {
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < size; ++i) value |= static_cast<std::uint64_t>(bytes[at + i]) << (8 * i);
    return value;
}

template <class Hashes>
void forgetOldHashes(Hashes& hashes) {
    while (hashes.size() > kHashHistory) hashes.erase(hashes.begin());
}

}  // namespace

std::uint32_t delayForLine(float round_trip_ms, float jitter_ms) {
    // Half the round trip, twice its variation, and a few milliseconds for the two programs to notice a packet.
    constexpr float kProgramMs = 5.0f;
    const float one_way = round_trip_ms * 0.5f + jitter_ms * 2.0f + kProgramMs;
    const auto ticks = static_cast<std::uint32_t>(std::ceil(std::max(one_way, 0.0f) / kTickMs));
    return std::clamp(ticks, kMinDelay, kMaxDelay);
}

MatchSession::MatchSession(Role role, const Identity& identity, std::uint64_t secret, TimePoint now)
    : role_(role), identity_(identity), secret_(secret), created_(now), last_received_(now) {
    if (role_ == Role::Host) token_ = secret_;
}

std::uint32_t MatchSession::stamp(TimePoint now) const {
    // Counted from the session's start plus one, so that 0 can mean "none".
    using Tenths = std::chrono::duration<std::int64_t, std::ratio<1, 10000>>;
    return static_cast<std::uint32_t>(std::chrono::duration_cast<Tenths>(now - created_).count() + 1);
}

milliseconds MatchSession::silence(TimePoint now) const {
    return std::chrono::duration_cast<milliseconds>(now - last_received_);
}

void MatchSession::noteArrival(const PacketHeader& header, TimePoint now) {
    last_received_ = now;
    peer_stamp_ = header.sent;
    peer_stamp_at_ = now;
    if (header.echo == 0) return;
    // Unsigned arithmetic, so a wrapped counter still gives the right difference.
    const std::uint32_t tenths = stamp(now) - header.echo - header.echo_age;
    constexpr std::uint32_t kLongest = 100000;  // 10 s: anything above is a wrong number, not a slow line
    if (tenths > kLongest) return;
    round_trips_.add(static_cast<float>(tenths) / 10.0f);
}

MatchSession::Line MatchSession::line() const {
    return {.round_trip_ms = round_trips_.average(),
            .jitter_ms = round_trips_.variation(),
            .latest_ms = round_trips_.latest(),
            .most_ms = round_trips_.within(0.99f),
            .longest_ms = round_trips_.within(1.0f),
            .measured = round_trips_.measured()};
}

bool MatchSession::receive(std::span<const std::uint8_t> bytes, TimePoint now) {
    if (phase_ == Phase::Ended) return false;
    const std::optional<std::uint8_t> version = packetVersion(bytes);
    if (!version) return false;
    if (*version != kPacketVersion) {
        if (role_ == Role::Guest && phase_ == Phase::Connecting) {
            end(EndReason::VersionDiffers);
        } else if (role_ == Role::Host && phase_ == Phase::Connecting) {
            refusal_due_ = EndBody{.nonce = 0, .reason = EndReason::VersionDiffers};
        }
        return false;
    }
    const std::optional<Packet> packet = decodePacket(bytes);
    if (!packet) return false;
    const PacketHeader& head = packet->header;
    if (head.type == PacketType::Hello) {
        if (role_ != Role::Host) return false;
        if (guest_nonce_ != 0) {
            if (packet->hello.nonce != guest_nonce_) {
                refusal_due_ = EndBody{.nonce = packet->hello.nonce, .reason = EndReason::Busy};
                return false;
            }
            welcome_due_ = true;  // the answer was lost
            noteArrival(head, now);
            return true;
        }
        if (packet->hello.build != identity_.build || packet->hello.game != identity_.game ||
            packet->hello.nonce == 0) {
            const bool build = packet->hello.build != identity_.build;
            refusal_due_ = EndBody{.nonce = packet->hello.nonce,
                                   .reason = build ? EndReason::VersionDiffers : EndReason::GameDiffers};
            return false;
        }
        guest_nonce_ = packet->hello.nonce;
        welcome_due_ = true;
        noteArrival(head, now);
        return true;
    }
    if (role_ == Role::Guest && phase_ == Phase::Connecting) {
        if (head.type == PacketType::Welcome && packet->welcome.nonce == secret_) {
            token_ = head.token;
            phase_ = Phase::Connected;
            send_now_ = true;
            noteArrival(head, now);
            return true;
        }
        if (head.type == PacketType::Refuse && (packet->end.nonce == secret_ || packet->end.nonce == 0)) {
            end(packet->end.reason == EndReason::None ? EndReason::Left : packet->end.reason);
        }
        return false;
    }
    if (head.token != token_) return false;
    if (head.type == PacketType::Bye) {
        peer_ended_ = true;
        end(packet->end.reason == EndReason::None ? EndReason::Left : packet->end.reason);
        return true;
    }
    if (head.type != PacketType::Data) return false;
    // The guest's first packet with the right token shows the host that the answer arrived.
    if (role_ == Role::Host && phase_ == Phase::Connecting) {
        if (guest_nonce_ == 0) return false;
        phase_ = Phase::Connected;
        send_now_ = true;
    }
    noteArrival(head, now);
    receiveData(packet->data, now);
    return true;
}

void MatchSession::receiveData(const DataBody& data, TimePoint now) {
    (void)now;
    while (!outgoing_.empty() && data.messages_received > messages_confirmed_) {
        outgoing_.pop_front();
        ++messages_confirmed_;
        if (!outgoing_.empty()) send_now_ = true;
    }
    if (data.message_number != 0) {
        if (data.message_number == messages_received_ + 1 && incoming_.size() < kMostWaitingMessages) {
            ++messages_received_;
            Message message{.kind = data.message_kind, .bytes = data.message};
            if (message.kind < kFirstFreeMessage) {
                takeInternalMessage(message);
            } else {
                incoming_.push_back(std::move(message));
            }
        }
        send_now_ = true;  // the sender waits for the confirmation, also of one that arrived twice
    }
    if (data.run == 0) return;
    if (data.run == current_.number && run_started_) {
        previous_ = {};  // the other side is in this run too, so it needs nothing more of the last one
        receivePads(current_, data);
        for (const HashEntry& entry : data.hashes) {
            peer_hashes_.emplace(entry.tick, entry.hash);
            compareHashes(entry.tick);
        }
        forgetOldHashes(peer_hashes_);
    } else if (data.run == previous_.number) {
        receivePads(previous_, data);
    }
}

void MatchSession::receivePads(Run& run, const DataBody& data) {
    const auto own = static_cast<std::uint32_t>(run.pads[localPlayer()].size());
    if (data.pads_received > run.confirmed && data.pads_received <= own) run.confirmed = data.pads_received;
    std::vector<NetPad>& pads = run.pads[remotePlayer()];
    const auto known = static_cast<std::uint32_t>(pads.size());
    // Pads after a gap are of no use: the missing ones come first in the next packet.
    if (data.first_tick > known || known > own + kMaxPadsAhead) return;
    for (std::size_t i = known - data.first_tick; i < data.pads.size(); ++i) pads.push_back(data.pads[i]);
}

void MatchSession::takeInternalMessage(const Message& message) {
    constexpr std::size_t kLoadedBytes = 2 + 4;
    if (peer_loaded_.size() >= kMostWaitingRuns || peer_begins_.size() >= kMostWaitingRuns) return;
    if (message.kind == kLoadedMessage && message.bytes.size() == kLoadedBytes) {
        peer_loaded_.push_back({.run = static_cast<std::uint16_t>(getNumber(message.bytes, 0, 2)),
                                .updates = static_cast<std::uint32_t>(getNumber(message.bytes, 2, 4))});
        return;
    }
    constexpr std::size_t kBeginBytes = 2 + 8 + 1;
    if (message.kind != kBeginMessage || message.bytes.size() != kBeginBytes) return;
    peer_begins_.push_back({.run = static_cast<std::uint16_t>(getNumber(message.bytes, 0, 2)),
                            .start_hash = getNumber(message.bytes, 2, 8),
                            .delay = static_cast<std::uint32_t>(getNumber(message.bytes, 10, 1))});
    startIfBothBegan();
}

void MatchSession::noteLoaded(std::uint32_t updates) {
    std::vector<std::uint8_t> bytes;
    putNumber(bytes, current_.number + 1u, 2);
    putNumber(bytes, updates, 4);
    sendMessage(kLoadedMessage, std::move(bytes));
}

std::optional<std::uint32_t> MatchSession::peerLoaded() const {
    const auto next = static_cast<std::uint16_t>(current_.number + 1);
    const auto loaded = std::ranges::find(peer_loaded_, next, &Loaded::run);
    if (loaded == peer_loaded_.end()) return std::nullopt;
    return loaded->updates;
}

void MatchSession::beginRun(std::uint64_t start_hash, std::uint32_t wanted_delay) {
    if (current_.number != 0) previous_ = std::move(current_);
    current_ = {};
    current_.number = static_cast<std::uint16_t>(previous_.number + 1);
    run_started_ = false;
    own_hashes_.clear();
    peer_hashes_.clear();
    hashes_compared_ = 0;
    last_equal_tick_ = 0;
    round_trips_.restartCount();
    std::erase_if(peer_loaded_, [this](const Loaded& loaded) { return loaded.run <= current_.number; });
    own_begin_ = Begin{
            .run = current_.number, .start_hash = start_hash, .delay = std::clamp(wanted_delay, kMinDelay, kMaxDelay)};
    std::vector<std::uint8_t> bytes;
    putNumber(bytes, own_begin_->run, 2);
    putNumber(bytes, own_begin_->start_hash, 8);
    putNumber(bytes, own_begin_->delay, 1);
    sendMessage(kBeginMessage, std::move(bytes));
    startIfBothBegan();
}

void MatchSession::startIfBothBegan() {
    if (!own_begin_ || run_started_) return;
    // Left over from a run that this side never began.
    while (!peer_begins_.empty() && peer_begins_.front().run < own_begin_->run) peer_begins_.pop_front();
    if (peer_begins_.empty() || peer_begins_.front().run != own_begin_->run) return;
    const Begin peer = peer_begins_.front();
    peer_begins_.pop_front();
    if (peer.start_hash != own_begin_->start_hash) {
        desync_tick_ = 0;
        return;
    }
    // The longer of the two wishes: the line is as slow as its slower direction.
    delay_ = std::clamp(std::max(peer.delay, own_begin_->delay), kMinDelay, kMaxDelay);
    // Nobody's pad can be there for the first ticks; both sides run them with nothing held.
    for (std::vector<NetPad>& pads : current_.pads) pads.assign(delay_, NetPad{});
    current_.confirmed = delay_;
    run_started_ = true;
    measuring_ = false;
    send_now_ = true;
}

void MatchSession::measure() {
    round_trips_ = {};
    measuring_ = true;
}

void MatchSession::addLocalPad(const NetPad& pad) {
    if (!run_started_) return;
    current_.pads[localPlayer()].push_back(pad);
    send_now_ = true;
}

std::uint32_t MatchSession::padsKnown(std::size_t player) const {
    return static_cast<std::uint32_t>(current_.pads[player].size());
}

bool MatchSession::tickReady(std::uint32_t tick) const {
    return run_started_ && tick < padsKnown(0) && tick < padsKnown(1);
}

std::array<NetPad, 2> MatchSession::pads(std::uint32_t tick) const {
    if (!tickReady(tick)) return {};
    return {current_.pads[0][tick], current_.pads[1][tick]};
}

void MatchSession::addHash(std::uint32_t tick, std::uint64_t hash) {
    own_hashes_.emplace(tick, OwnHash{.hash = hash});
    forgetOldHashes(own_hashes_);
    compareHashes(tick);
}

void MatchSession::compareHashes(std::uint32_t tick) {
    const auto own = own_hashes_.find(tick);
    const auto peer = peer_hashes_.find(tick);
    if (own == own_hashes_.end() || peer == peer_hashes_.end()) return;
    // Compared once: the other side repeats its last hashes in every packet. The own hash stays, because the other side
    // may not have it yet.
    if (std::exchange(own->second.compared, true)) return;
    if (own->second.hash == peer->second) {
        ++hashes_compared_;
        last_equal_tick_ = std::max(last_equal_tick_, tick);
    } else if (!desync_tick_ || tick < *desync_tick_) {
        desync_tick_ = tick;
    }
}

void MatchSession::sendMessage(std::uint8_t kind, std::vector<std::uint8_t> bytes) {
    if (bytes.size() > kMaxMessageBytes) bytes.resize(kMaxMessageBytes);
    outgoing_.push_back({.kind = kind, .bytes = std::move(bytes)});
    send_now_ = true;
}

std::optional<MatchSession::Message> MatchSession::takeMessage() {
    if (incoming_.empty()) return std::nullopt;
    Message message = std::move(incoming_.front());
    incoming_.pop_front();
    return message;
}

void MatchSession::end(EndReason reason) {
    if (phase_ == Phase::Ended) return;
    phase_ = Phase::Ended;
    end_reason_ = reason;
}

void MatchSession::close(EndReason reason, TimePoint now) {
    (void)now;
    if (phase_ == Phase::Ended) return;
    const bool known = answered();
    end(reason);
    farewells_left_ = known ? kFarewells : 0;
    last_sent_.reset();
}

void MatchSession::update(TimePoint now) {
    if (phase_ == Phase::Connected && now - last_received_ >= kLostAfter) {
        close(EndReason::Lost, now);
    } else if (phase_ == Phase::Connecting && role_ == Role::Guest && now - created_ >= kConnectFor) {
        end(EndReason::Lost);
    } else if (phase_ == Phase::Connecting && guest_nonce_ != 0 && now - last_received_ >= kLostAfter) {
        guest_nonce_ = 0;  // a guest that asked and never came back: the host waits for the next one
    }
}

bool MatchSession::hasUnconfirmedPads(const Run& run) const { return run.confirmed < run.pads[localPlayer()].size(); }

PacketHeader MatchSession::header(PacketType type, TimePoint now) const {
    PacketHeader head{.type = type, .token = token_, .sent = stamp(now)};
    if (peer_stamp_at_) {
        head.echo = peer_stamp_;
        using Tenths = std::chrono::duration<std::int64_t, std::ratio<1, 10000>>;
        head.echo_age = static_cast<std::uint32_t>(std::chrono::duration_cast<Tenths>(now - *peer_stamp_at_).count());
    }
    return head;
}

std::vector<std::uint8_t> MatchSession::dataPacket(const Run& run, TimePoint now) {
    Packet packet;
    packet.header = header(PacketType::Data, now);
    DataBody& data = packet.data;
    data.messages_received = messages_received_;
    if (!outgoing_.empty()) {
        data.message_number = messages_confirmed_ + 1;
        data.message_kind = outgoing_.front().kind;
        data.message = outgoing_.front().bytes;
    }
    const bool current = run.number == current_.number;
    if (run.number != 0 && (!current || run_started_)) {
        data.run = run.number;
        data.pads_received = static_cast<std::uint32_t>(run.pads[remotePlayer()].size());
        const std::vector<NetPad>& own = run.pads[localPlayer()];
        data.first_tick = run.confirmed;
        const std::size_t count = std::min(own.size() - run.confirmed, kMaxPadsInPacket);
        const auto first = own.begin() + static_cast<std::ptrdiff_t>(run.confirmed);
        data.pads.assign(first, first + static_cast<std::ptrdiff_t>(count));
        if (current) {
            for (auto it = own_hashes_.rbegin(); it != own_hashes_.rend() && data.hashes.size() < kMaxHashesInPacket;
                 ++it) {
                data.hashes.push_back({.tick = it->first, .hash = it->second.hash});
            }
        }
    }
    return encodePacket(packet);
}

std::optional<std::vector<std::uint8_t>> MatchSession::takeRefusal(TimePoint now) {
    if (!refusal_due_) return std::nullopt;
    Packet packet;
    packet.header = header(PacketType::Refuse, now);
    packet.header.token = 0;  // the asker is not part of the match
    packet.end = *refusal_due_;
    refusal_due_.reset();
    return encodePacket(packet);
}

std::optional<std::vector<std::uint8_t>> MatchSession::nextPacket(TimePoint now) {
    const auto since_last = last_sent_ ? now - *last_sent_ : TimePoint::duration::max();
    if (phase_ == Phase::Ended) {
        if (farewells_left_ == 0 || since_last < kFarewellEvery) return std::nullopt;
        --farewells_left_;
        last_sent_ = now;
        Packet packet;
        packet.header = header(PacketType::Bye, now);
        packet.end.reason = end_reason_;
        return encodePacket(packet);
    }
    if (phase_ == Phase::Connecting) {
        if (role_ == Role::Host) {
            if (!welcome_due_) return std::nullopt;
            welcome_due_ = false;
            Packet packet;
            packet.header = header(PacketType::Welcome, now);
            packet.welcome.nonce = guest_nonce_;
            return encodePacket(packet);
        }
        if (since_last < kHelloEvery) return std::nullopt;
        last_sent_ = now;
        Packet packet;
        packet.header = header(PacketType::Hello, now);
        packet.hello = {.nonce = secret_, .build = identity_.build, .game = identity_.game};
        return encodePacket(packet);
    }
    if (welcome_due_) {
        welcome_due_ = false;
        Packet packet;
        packet.header = header(PacketType::Welcome, now);
        packet.welcome.nonce = guest_nonce_;
        return encodePacket(packet);
    }
    if (!send_now_ && since_last < (sparing_ && !measuring_ ? kSendRarely : kSendEvery)) return std::nullopt;
    send_now_ = false;
    last_sent_ = now;
    // While the last run still has pads the other side needs, its packets and the new run's take turns.
    send_previous_next_ = hasUnconfirmedPads(previous_) && !send_previous_next_;
    return dataPacket(send_previous_next_ ? previous_ : current_, now);
}

}  // namespace tox2::net
