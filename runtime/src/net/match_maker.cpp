#include "net/match_maker.h"

#include <random>
#include <utility>

namespace tox2::net {
namespace {

// Both PCs heard from each other a moment ago, so this is long even for a bad line.
constexpr std::chrono::seconds kConnectWithin{10};
// Each of the two connects to the room first.
constexpr std::chrono::seconds kMeetWithin{15};
// Both sides give up after the same time, and what the other one says then can be here before this one is that far.
constexpr std::chrono::seconds kGiveUpTogether{2};

std::uint64_t randomNumber() {
    std::random_device device;
    const std::uint64_t number = (static_cast<std::uint64_t>(device()) << 32) | device();
    return number == 0 ? 1 : number;  // 0 means no question
}

}  // namespace

MatchMaker::MatchMaker(PlayerFinder& finder, Open open, std::uint32_t own_host)
    : finder_(finder), open_(std::move(open)), own_host_(own_host) {}

MatchMaker::~MatchMaker() { stop(); }

void MatchMaker::setBusy(bool busy) {
    finder_.withList([busy](PlayerList& list) {
        PlayerCard card = list.card();
        card.busy = busy;
        list.setCard(std::move(card));
    });
}

bool MatchMaker::openEnd(const std::optional<NetAddress>& partner) {
    OnlineMatch::Options options;
    options.role = host_ ? MatchSession::Role::Host : MatchSession::Role::Guest;
    options.own.host = own_host_;
    options.identity.build = finder_.withList([](const PlayerList& list) { return list.card().program; });
    // Only the two players know this number, so nobody else gets into the match.
    options.identity.game = number_;
    if (partner) {
        Relay* const relay = finder_.relay();
        options.opponent = partner;
        if (relay != nullptr) options.line_to_other = relay->openRoom(number_, relayNumber(*partner));
        if (!options.line_to_other) return false;
    }
    match_ = open_(options, error_);
    return match_ != nullptr;
}

void MatchMaker::ask(std::uint64_t player, TimePoint now) {
    stop();
    const auto [found, own] =
            finder_.withList([player](const PlayerList& list) { return std::pair(list.player(player), list.card()); });
    if (!found) {
        failure_ = Failure::Gone;
        return;
    }
    partner_ = *found;
    wish_ = own.wish;
    asked_them_ = true;
    number_ = randomNumber();
    host_ = own.can_host;
    relayed_ = partner_.relayed;
    if (relayed_ && finder_.relay()->view().opens_in > std::chrono::seconds{0}) {
        failure_ = Failure::UsedUp;
        return;
    }
    if (!relayed_ && !openEnd()) {
        failure_ = Failure::NoSocket;
        return;
    }
    const PlayerList::Question question{.player = player, .number = number_, .wish = wish_};
    const std::uint16_t port = relayed_ ? 0 : match_->local().port;
    const bool sent = finder_.withList([&](PlayerList& list) { return list.ask(question, port, now); });
    if (!sent) {
        failure_ = Failure::Gone;
        return;
    }
    state_ = State::Asking;
}

void MatchMaker::sayYes(const PlayerList::Question& question, TimePoint now) {
    const auto found = finder_.withList([&](const PlayerList& list) { return list.player(question.player); });
    if (!found) {
        stop();
        failure_ = Failure::Gone;
        return;
    }
    // This player's own question, if there is one, is taken back by the answer.
    if (match_) match_->close(EndReason::Left);
    match_.reset();
    partner_ = *found;
    wish_ = question.wish;
    asked_them_ = false;
    number_ = question.number;
    host_ = !found->card.can_host;
    relayed_ = question.relayed;
    if (!relayed_ && !openEnd()) {
        stop();
        failure_ = Failure::NoSocket;
        return;
    }
    const std::uint16_t port = relayed_ ? 0 : match_->local().port;
    finder_.withList([&](PlayerList& list) { list.answer(question.number, PlayerList::Answer::Yes, port); });
    state_ = State::Connecting;
    give_up_ = now + (relayed_ ? kMeetWithin : kConnectWithin);
}

void MatchMaker::sayNo(const PlayerList::Question& question) {
    finder_.withList([&](PlayerList& list) { list.answer(question.number, PlayerList::Answer::No); });
}

void MatchMaker::stop() {
    if (match_) match_->close(EndReason::Left);
    match_.reset();
    finder_.withList([this](PlayerList& list) {
        list.takeBack();
        if (list.stands(number_)) list.answer(number_, PlayerList::Answer::No);
    });
    if (state_ == State::Connected) setBusy(false);
    number_ = 0;
    state_ = State::Idle;
}

std::optional<MatchMaker::Failure> MatchMaker::fail(Failure failure) {
    stop();
    return failure;
}

std::optional<MatchMaker::Failure> MatchMaker::update(TimePoint now) {
    if (const auto failure = std::exchange(failure_, std::nullopt)) return fail(*failure);
    if (state_ == State::Idle || state_ == State::Connected) return std::nullopt;
    Failure not_reached = Failure::NoConnection;
    if (relayed_) {
        // The day's share can run out between the question and the yes.
        const bool closed = finder_.relay()->view().opens_in > std::chrono::seconds{0};
        not_reached = closed ? Failure::UsedUp : Failure::NoRoom;
    }
    const Failure taken_back =
            state_ == State::Connecting && now >= give_up_ - kGiveUpTogether ? not_reached : Failure::TakenBack;
    const OnlineMatch::Status status = match_ ? match_->status() : OnlineMatch::Status{};
    if (status.phase == MatchSession::Phase::Connected) {
        state_ = State::Connected;
        setBusy(true);
        return std::nullopt;
    }
    if (status.phase == MatchSession::Phase::Ended) return fail(not_reached);

    struct News {
        PlayerList::Asked asked;
        std::optional<PlayerList::Question> question;
        std::optional<NetAddress> address;
        bool stands;
        bool there;
    };
    const News news = finder_.withList([this](const PlayerList& list) {
        return News{.asked = list.asked(),
                    .question = list.question(),
                    .address = list.partner(),
                    .stands = list.stands(number_),
                    .there = list.player(partner_.id).has_value()};
    });
    if (news.address && isRelayed(*news.address)) {
        // The yes is there: both enter the room now.
        if (!match_ && !openEnd(news.address)) return fail(Failure::NoRoom);
    } else if (news.address && match_) {
        match_->setOpponent(*news.address);
    }
    if (asked_them_) {
        // They asked too, at the same moment, and theirs is the question that counts.
        if (news.question && news.question->agreed) {
            sayYes(*news.question, now);
            return std::nullopt;
        }
        switch (news.asked) {
            case PlayerList::Asked::Yes:
                if (state_ == State::Asking) give_up_ = now + (relayed_ ? kMeetWithin : kConnectWithin);
                state_ = State::Connecting;
                break;
            case PlayerList::Asked::No:
                // After a yes: they left while the two ends looked for each other.
                return fail(state_ == State::Asking ? Failure::No : taken_back);
            case PlayerList::Asked::Busy: return fail(Failure::Busy);
            case PlayerList::Asked::NoAnswer: return fail(Failure::NoAnswer);
            case PlayerList::Asked::Nobody:
            case PlayerList::Asked::Gone: return fail(Failure::Gone);
            case PlayerList::Asked::Waiting: break;
        }
    } else if (!news.stands && !status.answered) {
        return fail(news.there ? taken_back : Failure::Gone);
    }
    if (state_ == State::Connecting && now >= give_up_) return fail(not_reached);
    return std::nullopt;
}

}  // namespace tox2::net
