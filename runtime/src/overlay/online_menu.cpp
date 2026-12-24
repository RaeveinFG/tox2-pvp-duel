#include "overlay/online_menu.h"

#include <algorithm>
#include <format>
#include <utility>

namespace tox2 {

namespace {

// Somebody who presses a button just as a question comes up did not mean to answer it.
constexpr std::chrono::milliseconds kReadFirst{500};

enum class Group : std::uint8_t { CanAsk, OtherWish, Busy, NotPossible };
constexpr int kGroups = 4;

Group groupOf(const net::PlayerCard& card, const net::PlayerCard& own) {
    if (card.program != own.program || (!card.can_host && !own.can_host)) return Group::NotPossible;
    if (card.busy) return Group::Busy;
    return card.wish == own.wish ? Group::CanAsk : Group::OtherWish;
}

std::string usedUpText(std::chrono::seconds opens_in) {
    const auto minutes = std::max<std::int64_t>(std::chrono::ceil<std::chrono::minutes>(opens_in).count(), 1);
    const std::string when = minutes < 120 ? std::format("{} min", minutes) : std::format("{} h", (minutes + 59) / 60);
    return std::format("Matches over the internet are used up for today. They start again in {}.", when);
}

}  // namespace

const char* wishText(net::Wish wish) { return wish == net::Wish::Training ? "Training" : "Match"; }

std::vector<OnlineRow> onlineRows(const std::vector<net::PlayerList::Player>& players, const net::PlayerCard& own) {
    std::vector<OnlineRow> rows;
    for (int group = 0; group < kGroups; ++group) {
        for (const net::PlayerList::Player& player : players) {
            const net::PlayerCard& card = player.card;
            if (static_cast<int>(groupOf(card, own)) != group) continue;
            const bool training = card.wish == net::Wish::Training;
            OnlineRow row{.id = player.id,
                          .name = card.name,
                          .line = card.line,
                          .ping_ms = player.ping_ms,
                          .about = player.relayed};
            switch (static_cast<Group>(group)) {
                case Group::CanAsk: break;
                case Group::OtherWish:
                    row.state = training ? "for training" : "for a match";
                    row.note = std::format("{} is here {}. Left/right changes what you are here for.", card.name,
                                           row.state);
                    break;
                case Group::Busy:
                    row.state = training ? "in training" : "in a match";
                    row.note = std::format("{} is {} with somebody right now.", card.name, row.state);
                    break;
                case Group::NotPossible:
                    if (card.program != own.program) {
                        row.state = "other version";
                        row.note =
                                std::format("{} has another version of the game. Both need the same one.", card.name);
                    } else {
                        row.state = "cannot play";
                        row.note = "One of the two needs a save the Versus fighters can be made from.";
                    }
                    break;
            }
            rows.push_back(std::move(row));
        }
    }
    return rows;
}

int OnlineMenu::row() const {
    if (question_) return answer_row_;
    if (selected_ == 0) return static_cast<int>(rows_.size()) + static_cast<int>(fixed_);
    return static_cast<int>(std::ranges::find(rows_, selected_, &OnlineRow::id) - rows_.begin());
}

void OnlineMenu::select(int row) {
    const int players = static_cast<int>(rows_.size());
    selected_ = row < players ? rows_[row].id : 0;
    fixed_ = row < players ? Fixed::Train : static_cast<Fixed>(row - players);
}

void OnlineMenu::setRows(std::vector<OnlineRow> rows) {
    const auto place = std::ranges::find(rows_, selected_, &OnlineRow::id) - rows_.begin();
    rows_ = std::move(rows);
    if (selected_ != 0 && std::ranges::find(rows_, selected_, &OnlineRow::id) == rows_.end()) {
        // That player left: the cursor stays where it is, on whoever is there now.
        if (rows_.empty()) moved_ = false;
        select(std::min(static_cast<int>(place), std::max(static_cast<int>(rows_.size()) - 1, 0)));
    }
    if (selected_ == 0 && !moved_ && !rows_.empty()) select(0);
}

void OnlineMenu::setQuestion(const std::optional<net::PlayerList::Question>& question, const std::string& name,
                             TimePoint now) {
    if (!question || page_ == OnlinePage::Waiting) {
        question_.reset();
        return;
    }
    if (question_ && question_->number == question->number) return;
    question_ = question;
    question_since_ = now;
    answer_row_ = 0;
    other_name_ = name;
}

std::optional<OnlineRequest> OnlineMenu::applyToQuestion(SelectAction action, TimePoint now) {
    if (action == SelectAction::Up || action == SelectAction::Down) answer_row_ = 1 - answer_row_;
    const bool accept = action == SelectAction::Accept;
    const bool back = action == SelectAction::Back;
    if ((!accept && !back) || now - question_since_ < kReadFirst) return std::nullopt;
    const bool yes = accept && answer_row_ == 0;
    const OnlineRequest request{.kind = yes ? OnlineRequest::Kind::Yes : OnlineRequest::Kind::No,
                                .question = *question_};
    question_.reset();
    if (yes) waitForConnection(other_name_);
    return request;
}

std::optional<OnlineRequest> OnlineMenu::applyToList(SelectAction action, TimePoint now) {
    const int count = static_cast<int>(rows_.size()) + kFixedRows;
    switch (action) {
        case SelectAction::Up:
        case SelectAction::Down:
            moved_ = true;
            select((row() + (action == SelectAction::Down ? 1 : count - 1)) % count);
            break;
        case SelectAction::Left:
        case SelectAction::Right:
            wish_ = wish_ == net::Wish::Match ? net::Wish::Training : net::Wish::Match;
            // The list has a new order now, and the first one in it is somebody who wants the same.
            selected_ = 0;
            fixed_ = Fixed::Train;
            moved_ = false;
            return OnlineRequest{.kind = OnlineRequest::Kind::SetWish};
        case SelectAction::Accept: {
            if (selected_ != 0) {
                const OnlineRow& row = rows_[this->row()];
                if (!row.note.empty()) break;
                page_ = OnlinePage::Waiting;
                other_name_ = row.name;
                connecting_ = false;
                waiting_since_ = now;
                return OnlineRequest{.kind = OnlineRequest::Kind::Ask, .player = row.id};
            }
            switch (fixed_) {
                case Fixed::Train: return OnlineRequest{.kind = OnlineRequest::Kind::Train};
                case Fixed::Name:
                    entry_.emplace(name_);
                    page_ = OnlinePage::Name;
                    break;
                case Fixed::Back: return OnlineRequest{.kind = OnlineRequest::Kind::Leave};
            }
            break;
        }
        case SelectAction::Back: return OnlineRequest{.kind = OnlineRequest::Kind::Leave};
    }
    return std::nullopt;
}

std::optional<OnlineRequest> OnlineMenu::apply(SelectAction action, TimePoint now) {
    if (question_) return applyToQuestion(action, now);
    switch (page_) {
        case OnlinePage::Players: return applyToList(action, now);
        case OnlinePage::Name: {
            const auto result = entry_->apply(action);
            if (!result) break;
            page_ = OnlinePage::Players;
            const bool changed = *result == NameEntry::Result::Done && entry_->name() != name_;
            if (changed) name_ = entry_->name();
            entry_.reset();
            if (changed) return OnlineRequest{.kind = OnlineRequest::Kind::SetName};
            break;
        }
        case OnlinePage::Waiting:
            if (action != SelectAction::Back) break;
            page_ = OnlinePage::Players;
            return OnlineRequest{.kind = OnlineRequest::Kind::Stop};
        case OnlinePage::Message:
            if (action == SelectAction::Accept || action == SelectAction::Back) page_ = OnlinePage::Players;
            break;
        case OnlinePage::Question: break;  // never the page itself, see page()
    }
    return std::nullopt;
}

void OnlineMenu::waitForConnection(const std::string& name) {
    page_ = OnlinePage::Waiting;
    entry_.reset();
    other_name_ = name;
    connecting_ = true;
}

void OnlineMenu::showMessage(std::string text) {
    message_ = std::move(text);
    entry_.reset();
    page_ = OnlinePage::Message;
}

std::string emptyListHint(const OnlineNetworkView& network) {
    // Players who are both there see each other within a second or two.
    constexpr std::chrono::seconds kUsuallySeen{10};
    using Relay = OnlineNetworkView::Relay;
    if (!network.ready) return "Reading the files of the game...";
    if (!network.on_a_network) return "This PC is not connected to a network.";
    if (network.relay == Relay::Connected) {
        // Everybody shows up over the relay, whatever stands in the way at home.
        if (network.relay_opens_in > std::chrono::seconds{0}) return usedUpText(network.relay_opens_in);
        return network.time < kUsuallySeen ? "Everybody who opens this page appears here."
                                           : "Nobody else is online right now. New players appear here by themselves.";
    }
    if (network.relay == Relay::Connecting && network.time < kUsuallySeen) return "Connecting to the internet list...";
    if (network.firewall == net::FirewallRule::None) {
        return "If Windows asks about the network, choose Allow. It can ask behind the game (Alt+Tab).";
    }
    if (network.firewall == net::FirewallRule::Blocked) {
        return "Windows blocks this game. Start menu: \"Allow an app through Windows Firewall\".";
    }
    if (!network.shares_port) return "Another program uses the port of this game. Is the game running twice?";
    if (network.time < kUsuallySeen) return "Everybody who opens this page appears here.";
    if (network.relay != Relay::None) {
        return "The internet list cannot be reached right now. Players in your home network still appear here.";
    }
    return "You see players in the same home network or on the same Tailscale, without another VPN.";
}

std::string failureText(net::MatchMaker::Failure failure, const std::string& name, const std::string& error,
                        const OnlineNetworkView& network) {
    using Failure = net::MatchMaker::Failure;
    switch (failure) {
        case Failure::No: return std::format("{} does not want to play right now.", name);
        case Failure::Busy: return std::format("{} is playing with somebody else now.", name);
        case Failure::NoAnswer: return std::format("{} did not answer.", name);
        case Failure::Gone: return std::format("{} is no longer online.", name);
        case Failure::TakenBack: return std::format("{} no longer wants to play.", name);
        case Failure::NoConnection:
            return std::format("No connection to {}. A firewall or a VPN may be in the way.", name);
        case Failure::NoRoom: return std::format("No connection to {} over the internet. Try it once more.", name);
        case Failure::UsedUp: return usedUpText(network.relay_opens_in);
        case Failure::NoSocket: return "This PC cannot open a connection: " + error;
    }
    return "It did not work.";
}

const char* endReasonText(net::EndReason reason) {
    switch (reason) {
        case net::EndReason::Left: return "The other player left.";
        case net::EndReason::Lost: return "The connection was lost: nothing arrived for a while.";
        case net::EndReason::VersionDiffers: return "The two PCs have different versions of the game.";
        case net::EndReason::GameDiffers:
            return "The two games did not understand each other. Do both have the same version?";
        case net::EndReason::Busy: return "The other player already has an opponent.";
        case net::EndReason::Desync: return "The two games no longer showed the same fight, so the match was stopped.";
        case net::EndReason::None: break;
    }
    return "The match is over.";
}

}  // namespace tox2
