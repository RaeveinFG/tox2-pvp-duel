#include "net/online_match.h"

#include <algorithm>
#include <random>
#include <utility>

#include "net/udp_socket.h"

namespace tox2::net {

namespace {

// How long the service thread sleeps at most. Its work beside packets that arrive is repeating pads and noticing that
// the other side is gone, both of which can wait this long.
constexpr std::chrono::milliseconds kServiceInterval{4};
// The made-up line hands packets over by the clock, so it needs a closer look.
constexpr std::chrono::milliseconds kSimulatedServiceInterval{1};
// A leaving side repeats its goodbye for this long at most.
constexpr std::chrono::milliseconds kFarewell{300};
constexpr std::chrono::milliseconds kKnockEvery{200};

std::uint64_t randomNumber() {
    std::random_device device;
    return (static_cast<std::uint64_t>(device()) << 32) | device();
}

}  // namespace

std::unique_ptr<OnlineMatch> OnlineMatch::start(const Options& options, std::string& error) {
    std::shared_ptr<PacketLine> packets = options.line_to_other;
    if (!packets) {
        std::optional<UdpSocket> socket = UdpSocket::open(options.own, error);
        if (!socket) return nullptr;
        packets = std::make_shared<UdpSocket>(std::move(*socket));
    }
    std::unique_ptr<OnlineMatch> match(new OnlineMatch(options, std::move(packets)));
    match->thread_ = std::thread([raw = match.get()] { raw->serve(); });
    return match;
}

OnlineMatch::OnlineMatch(const Options& options, std::shared_ptr<PacketLine> packets)
    : options_(options),
      packets_(std::move(packets)),
      local_(packets_->local()),
      session_(options.role, options.identity, randomNumber(), Clock::now()),
      line_(options.line, static_cast<std::uint32_t>(randomNumber())) {
    session_.setSparing(isRelayed(local_));
    if (options.opponent) setOpponent(*options.opponent);
}

OnlineMatch::~OnlineMatch() {
    close(EndReason::Left);
    stop_.store(true);
    if (thread_.joinable()) thread_.join();
}

void OnlineMatch::serve() {
    const auto interval = options_.line.any() ? kSimulatedServiceInterval : kServiceInterval;
    std::optional<Clock::time_point> stopping_since;
    for (;;) {
        packets_->wait(interval);
        const auto now = Clock::now();
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            receivePackets(now);
            session_.update(now);
            sendPackets(now);
            if (stop_.load()) {
                if (!stopping_since) stopping_since = now;
                if (session_.finished() || now - *stopping_since > kFarewell) return;
            }
        }
        arrived_.notify_all();
    }
}

void OnlineMatch::receivePackets(Clock::time_point now) {
    while (const auto received = packets_->receive()) {
        ++packets_received_;
        // The host takes the address from the packet, so a guest whose router gives it a new port stays in the match.
        // A guest only ever talks to the address it was told.
        if (options_.role == MatchSession::Role::Guest && opponent_ && opponent_ != received->from) continue;
        if (session_.receive(received->bytes, now)) {
            opponent_ = received->from;
            if (const std::uint32_t known = session_.padsKnown(peerPlayer());
                session_.runStarted() && known > peer_pads_) {
                peer_pads_ = known;
                // A line that has just become slower holds up the pads of both sides. Taken from the usual round trip
                // alone, both would believe to be in front of the other one and slow down.
                const MatchSession::Line line = session_.line();
                offset_.notePeerPad(known, now, std::max(line.round_trip_ms, line.latest_ms) * 0.5f);
            }
        } else if (const auto refusal = session_.takeRefusal(now)) {
            packets_->send(received->from, *refusal);
        }
    }
}

void OnlineMatch::sendPackets(Clock::time_point now) {
    if (!opponent_) {
        // Any bytes do: the guest drops what it does not understand.
        constexpr std::array<std::uint8_t, 1> kKnock = {0};
        if (knock_at_ && (!knocked_ || now - *knocked_ >= kKnockEvery)) {
            knocked_ = now;
            packets_->send(*knock_at_, kKnock);
        }
        return;
    }
    while (auto packet = session_.nextPacket(now)) {
        ++packets_sent_;
        if (options_.line.any()) {
            line_.put(std::move(*packet), now);
        } else {
            packets_->send(*opponent_, *packet);
        }
    }
    while (const auto packet = line_.take(now)) packets_->send(*opponent_, *packet);
}

OnlineMatch::Status OnlineMatch::status() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    return {.role = session_.role(),
            .phase = session_.phase(),
            .end_reason = session_.endReason(),
            .opponent = opponent_,
            .answered = session_.answered(),
            .line = session_.line(),
            .silence = session_.silence(Clock::now()),
            .run_started = session_.runStarted(),
            .delay = session_.delay(),
            .delay_from = delay_from_,
            .next_tick = next_tick_,
            .lead_ms = offset_.leadMs(),
            .added_ms = offset_.addedMs(),
            .hashes_compared = session_.hashesCompared(),
            .last_equal_tick = session_.lastEqualTick(),
            .desync_tick = session_.desyncTick(),
            .packets_sent = packets_sent_,
            .packets_received = packets_received_};
}

void OnlineMatch::close(EndReason reason) {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (session_.phase() != MatchSession::Phase::Ended) session_.close(reason, Clock::now());
}

void OnlineMatch::setOpponent(const NetAddress& address) {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (session_.answered()) return;
    if (options_.role == MatchSession::Role::Guest) {
        opponent_ = address;
    } else if (!isRelayed(address)) {  // in a room of the relay nothing keeps the guest's packets out
        knock_at_ = address;
    }
}

void OnlineMatch::measure() {
    const std::lock_guard<std::mutex> lock(mutex_);
    session_.measure();
}

void OnlineMatch::sendMessage(std::uint8_t kind, std::vector<std::uint8_t> bytes) {
    const std::lock_guard<std::mutex> lock(mutex_);
    session_.sendMessage(kind, std::move(bytes));
}

std::optional<MatchSession::Message> OnlineMatch::takeMessage() {
    const std::lock_guard<std::mutex> lock(mutex_);
    return session_.takeMessage();
}

void OnlineMatch::noteLoaded(std::uint32_t updates) {
    const std::lock_guard<std::mutex> lock(mutex_);
    session_.noteLoaded(updates);
    sendPackets(Clock::now());
}

bool OnlineMatch::loadedReady() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    return session_.peerLoaded() || session_.phase() == MatchSession::Phase::Ended;
}

std::optional<std::uint32_t> OnlineMatch::peerLoaded() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    return session_.peerLoaded();
}

void OnlineMatch::beginRun(std::uint64_t start_hash) {
    const std::lock_guard<std::mutex> lock(mutex_);
    const MatchSession::Line line = session_.line();
    // Enough for a player in the same country, in case the fight starts before the line was measured.
    constexpr std::uint32_t kUnmeasuredDelay = 4;
    std::uint32_t wanted = options_.delay;
    if (wanted == 0) wanted = line.measured ? delayForLine(line.round_trip_ms, line.jitter_ms) : kUnmeasuredDelay;
    delay_from_ = line;
    next_tick_ = 0;
    offset_.reset();
    peer_pads_ = 0;
    session_.beginRun(start_hash, wanted);
    sendPackets(Clock::now());
}

void OnlineMatch::addLocalPad(const NetPad& pad) {
    const std::lock_guard<std::mutex> lock(mutex_);
    session_.addLocalPad(pad);
    // Sent from here instead of from the service thread: the other side may be waiting for exactly this pad.
    const auto now = Clock::now();
    if (session_.runStarted()) offset_.noteOwnPad(session_.padsKnown(1 - peerPlayer()), now);
    sendPackets(now);
}

bool OnlineMatch::runReady() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    return session_.runStarted() || session_.desyncTick() || session_.phase() == MatchSession::Phase::Ended;
}

bool OnlineMatch::padsReady() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    return session_.tickReady(next_tick_) || session_.phase() == MatchSession::Phase::Ended;
}

std::optional<std::array<NetPad, 2>> OnlineMatch::takePads() {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (!session_.tickReady(next_tick_)) return std::nullopt;
    return session_.pads(next_tick_++);
}

void OnlineMatch::addHash(std::uint32_t tick, std::uint64_t hash) {
    const std::lock_guard<std::mutex> lock(mutex_);
    session_.addHash(tick, hash);
}

std::chrono::microseconds OnlineMatch::nextFrameExtra() {
    const std::lock_guard<std::mutex> lock(mutex_);
    return offset_.nextFrameExtra();
}

}  // namespace tox2::net
