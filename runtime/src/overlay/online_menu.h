#pragma once

// The pages in front of an online match: the players who are there, the questions between them, this player's name, and
// why something did not work or ended. Pure, with no ImGui, pad or socket, so it can be tested on its own. The overlay
// draws the pages (local_vs_screen.h) and does what they ask for.
//
// No page shows an address, neither this PC's nor another one's: players stream these screens.

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "input/select_input.h"
#include "net/match_maker.h"
#include "net/net_packet.h"
#include "net/player_list.h"
#include "net/windows_firewall.h"
#include "overlay/name_entry.h"

namespace tox2 {

enum class OnlinePage : std::uint8_t {
    Players,   // who is there; pick one to ask them
    Name,      // this player enters a name
    Waiting,   // for the answer of the player who was asked, or for the connection
    Question,  // somebody asks this player
    Message,   // why it did not work, or why the match ended
};

// What the overlay has to do.
struct OnlineRequest {
    enum class Kind : std::uint8_t {
        Ask,   // the player `player` to play
        Stop,  // waiting for them
        Yes,   // to the question on the page
        No,
        SetWish,  // wish() changed
        SetName,  // name() changed
        Train,    // alone, and stay in the others' lists meanwhile
        Leave,    // out of Online
    };
    Kind kind = Kind::Leave;
    std::uint64_t player = 0;              // for Ask
    net::PlayerList::Question question{};  // for Yes and No
    bool operator==(const OnlineRequest&) const = default;
};

// One line of the list.
struct OnlineRow {
    std::uint64_t id = 0;
    std::string name;
    std::string note{};  // why this player cannot be asked; empty when they can
    std::string state{};
    net::LineKind line = net::LineKind::Unknown;
    std::optional<float> ping_ms;
    bool about = false;  // the ping is an estimate
    bool operator==(const OnlineRow&) const = default;
};
// The list as one player sees it: first those who want the same and are free, then the others, each group in the order
// the players came.
std::vector<OnlineRow> onlineRows(const std::vector<net::PlayerList::Player>& players, const net::PlayerCard& own);

class OnlineMenu {
public:
    using TimePoint = std::chrono::steady_clock::time_point;
    // The rows under the players.
    enum class Fixed : std::uint8_t { Train, Name, Back };
    static constexpr int kFixedRows = 3;

    OnlineMenu(std::string name, net::Wish wish) : name_(std::move(name)), wish_(wish) {}

    // Who is there now. The cursor stays on its player, wherever they are in the new list.
    void setRows(std::vector<OnlineRow> rows);
    // Somebody asks this player, or nobody does any more. The page opens over the list and over the name, and this
    // player sees no other question before it is answered.
    void setQuestion(const std::optional<net::PlayerList::Question>& question, const std::string& name, TimePoint now);

    std::optional<OnlineRequest> apply(SelectAction action, TimePoint now);

    OnlinePage page() const { return question_ ? OnlinePage::Question : page_; }
    const std::vector<OnlineRow>& rows() const { return rows_; }
    // The selected row of a page with rows, from 0. On the list the players come first, then the fixed rows.
    int row() const;
    const std::string& name() const { return name_; }
    net::Wish wish() const { return wish_; }
    const std::optional<NameEntry>& nameEntry() const { return entry_; }
    const std::optional<net::PlayerList::Question>& question() const { return question_; }
    TimePoint questionSince() const { return question_since_; }
    // Who asks, or who was asked.
    const std::string& otherName() const { return other_name_; }

    // Both want to play: the connection comes next.
    void waitForConnection(const std::string& name);
    bool connecting() const { return connecting_; }
    // Since when the question to the other player waits for its answer.
    TimePoint waitingSince() const { return waiting_since_; }
    // Back to the list, as after a match.
    void showPlayers() { page_ = OnlinePage::Players; }
    // Shows why something did not work or ended; from there it goes back to the list.
    void showMessage(std::string text);
    const std::string& message() const { return message_; }

private:
    std::optional<OnlineRequest> applyToList(SelectAction action, TimePoint now);
    std::optional<OnlineRequest> applyToQuestion(SelectAction action, TimePoint now);
    void select(int row);

    OnlinePage page_ = OnlinePage::Players;
    std::string name_;
    net::Wish wish_;
    std::vector<OnlineRow> rows_;
    std::uint64_t selected_ = 0;  // a player, or 0 for a fixed row
    Fixed fixed_ = Fixed::Train;
    // Until the cursor is moved it goes to the first player who comes.
    bool moved_ = false;
    std::optional<NameEntry> entry_;
    std::optional<net::PlayerList::Question> question_;
    TimePoint question_since_{};
    int answer_row_ = 0;  // 0 Yes, 1 No
    std::string other_name_;
    bool connecting_ = false;
    TimePoint waiting_since_{};
    std::string message_;
};

// What a player wants, as the pages call it.
const char* wishText(net::Wish wish);

// What helps to see other players, for a list that is empty.
struct OnlineNetworkView {
    enum class Relay : std::uint8_t { None, Connecting, Connected, OutOfReach };

    bool ready = false;  // this PC announces its player
    std::chrono::seconds time{};
    bool on_a_network = true;
    bool shares_port = true;  // false while another program has the port of the game
    net::FirewallRule firewall = net::FirewallRule::Unknown;
    Relay relay = Relay::None;              // the way to players on the internet
    std::chrono::seconds relay_opens_in{};  // it takes no new matches for this long
};
std::string emptyListHint(const OnlineNetworkView& network);

// Why nothing came of a question, in one line.
std::string failureText(net::MatchMaker::Failure failure, const std::string& name, const std::string& error,
                        const OnlineNetworkView& network);

// Why a match is over, in one line.
const char* endReasonText(net::EndReason reason);

}  // namespace tox2
