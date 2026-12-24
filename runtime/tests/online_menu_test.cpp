// Tests of the pages in front of an online match (overlay/online_menu.h).

#include "overlay/online_menu.h"

#include <chrono>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace tox2;
using namespace std::chrono_literals;
using net::MatchMaker;
using net::PlayerCard;
using net::PlayerList;
using net::Wish;
using Kind = OnlineRequest::Kind;
using TimePoint = OnlineMenu::TimePoint;

namespace {

int g_passed = 0;
int g_failed = 0;

void check(bool ok, const char* what, int line) {
    if (ok) {
        ++g_passed;
    } else {
        ++g_failed;
        std::printf("FAILED line %d: %s\n", line, what);
    }
}
#define CHECK(condition) check((condition), #condition, __LINE__)

const TimePoint kNow{100s};

PlayerList::Player player(std::uint64_t id, const std::string& name, Wish wish = Wish::Match, bool busy = false,
                          std::uint64_t program = 7) {
    return {.id = id, .card = {.name = name, .wish = wish, .busy = busy, .program = program}, .ping_ms = 5.0f};
}

std::vector<std::uint64_t> ids(const std::vector<OnlineRow>& rows) {
    std::vector<std::uint64_t> out;
    for (const OnlineRow& row : rows) out.push_back(row.id);
    return out;
}

bool isKind(const std::optional<OnlineRequest>& request, Kind kind) { return request && request->kind == kind; }

void testRows() {
    const std::vector<PlayerList::Player> players = {
            player(1, "Old", Wish::Match, false, 6),
            player(2, "Plays", Wish::Match, true),
            player(3, "Trains", Wish::Training),
            player(4, "Free"),
            player(5, "Free too"),
            player(6, "Plays too", Wish::Training, true),
    };
    const PlayerCard own{.name = "Me", .program = 7};
    const std::vector<OnlineRow> rows = onlineRows(players, own);
    CHECK(ids(rows) == (std::vector<std::uint64_t>{4, 5, 3, 2, 6, 1}));
    CHECK(rows[0].note.empty() && rows[0].state.empty() && rows[0].name == "Free" && rows[0].ping_ms == 5.0f);
    CHECK(rows[2].state == "for training" && rows[2].note.find("Left/right") != std::string::npos);
    CHECK(rows[3].state == "in a match" && rows[4].state == "in training" && !rows[3].note.empty());
    CHECK(rows[5].state == "other version" && !rows[5].note.empty());

    PlayerCard trains = own;
    trains.wish = Wish::Training;
    CHECK(ids(onlineRows(players, trains)) == (std::vector<std::uint64_t>{3, 4, 5, 2, 6, 1}));
    // One of the two has to host.
    PlayerCard guest = own;
    guest.can_host = false;
    CHECK(onlineRows(players, guest)[0].note.empty());
    std::vector<PlayerList::Player> guests = {player(8, "Guest")};
    guests[0].card.can_host = false;
    CHECK(onlineRows(guests, own)[0].note.empty() && !onlineRows(guests, guest)[0].note.empty());
}

OnlineMenu menuWith(const std::vector<PlayerList::Player>& players, Wish wish = Wish::Match) {
    OnlineMenu menu("Me", wish);
    menu.setRows(onlineRows(players, {.name = "Me", .wish = wish, .program = 7}));
    return menu;
}

void testCursor() {
    const PlayerCard own{.name = "Me", .program = 7};
    OnlineMenu menu = menuWith({});
    CHECK(menu.page() == OnlinePage::Players && menu.row() == 0);  // nobody is there yet
    CHECK(isKind(menu.apply(SelectAction::Accept, kNow), Kind::Train) && menu.page() == OnlinePage::Players);
    // The first player who comes gets the cursor, and keeps it when others come before them.
    menu.setRows(onlineRows({player(5, "E")}, own));
    CHECK(menu.row() == 0 && menu.rows().size() == 1);
    menu.setRows(onlineRows({player(4, "D"), player(5, "E"), player(6, "F")}, own));
    CHECK(menu.row() == 1);
    CHECK(!menu.apply(SelectAction::Down, kNow) && menu.row() == 2);
    // The selected player leaves: whoever is in that place now.
    menu.setRows(onlineRows({player(4, "D"), player(5, "E")}, own));
    CHECK(menu.row() == 1);
    menu.setRows(onlineRows({player(4, "D")}, own));
    CHECK(menu.row() == 0);
    menu.setRows({});
    CHECK(menu.row() == 0);
    menu.setRows(onlineRows({player(9, "I")}, own));
    CHECK(isKind(menu.apply(SelectAction::Accept, kNow), Kind::Ask));

    // Down to the fixed rows and around. A cursor that was put there stays there when somebody comes.
    menu = menuWith({player(1, "A"), player(2, "B")});
    menu.apply(SelectAction::Up, kNow);
    CHECK(menu.row() == 4);
    menu.setRows(onlineRows({player(1, "A"), player(2, "B"), player(3, "C")}, own));
    CHECK(menu.row() == 5);
    CHECK(isKind(menu.apply(SelectAction::Accept, kNow), Kind::Leave));
    menu.apply(SelectAction::Down, kNow);
    CHECK(menu.row() == 0);
    CHECK(isKind(menu.apply(SelectAction::Back, kNow), Kind::Leave));
}

void testAsk() {
    OnlineMenu menu = menuWith({player(1, "A"), player(2, "B", Wish::Match, true)});
    const auto asked = menu.apply(SelectAction::Accept, kNow);
    CHECK(isKind(asked, Kind::Ask) && asked->player == 1);
    CHECK(menu.page() == OnlinePage::Waiting && menu.otherName() == "A" && !menu.connecting());
    CHECK(menu.waitingSince() == kNow);
    // Only the way back does anything while the question waits, and nobody else's question gets in between.
    CHECK(!menu.apply(SelectAction::Accept, kNow) && !menu.apply(SelectAction::Down, kNow));
    menu.setQuestion(PlayerList::Question{.player = 2, .number = 9}, "B", kNow);
    CHECK(menu.page() == OnlinePage::Waiting && menu.otherName() == "A");
    menu.waitForConnection("A");
    CHECK(menu.connecting() && menu.page() == OnlinePage::Waiting);
    CHECK(isKind(menu.apply(SelectAction::Back, kNow), Kind::Stop) && menu.page() == OnlinePage::Players);
    // Somebody who plays cannot be asked.
    menu.apply(SelectAction::Down, kNow);
    CHECK(menu.row() == 1 && !menu.apply(SelectAction::Accept, kNow) && menu.page() == OnlinePage::Players);
}

void testWish() {
    const std::vector<PlayerList::Player> players = {player(1, "A"), player(2, "B", Wish::Training)};
    OnlineMenu menu = menuWith(players);
    menu.apply(SelectAction::Down, kNow);
    menu.apply(SelectAction::Down, kNow);
    CHECK(isKind(menu.apply(SelectAction::Right, kNow), Kind::SetWish) && menu.wish() == Wish::Training);
    menu.setRows(onlineRows(players, {.name = "Me", .wish = Wish::Training, .program = 7}));
    CHECK(menu.row() == 0 && menu.rows()[0].id == 2);  // the first one who wants the same
    CHECK(isKind(menu.apply(SelectAction::Left, kNow), Kind::SetWish) && menu.wish() == Wish::Match);
}

void testQuestion() {
    OnlineMenu menu = menuWith({player(1, "A")});
    const PlayerList::Question question{.player = 1, .number = 50, .wish = Wish::Match};
    menu.setQuestion(question, "A", kNow);
    CHECK(menu.page() == OnlinePage::Question && menu.row() == 0 && menu.otherName() == "A");
    // A button that was meant for the page before.
    CHECK(!menu.apply(SelectAction::Accept, kNow + 100ms) && menu.page() == OnlinePage::Question);
    CHECK(!menu.apply(SelectAction::Back, kNow + 100ms) && menu.page() == OnlinePage::Question);
    menu.setQuestion(question, "A", kNow + 400ms);  // the same one, every frame
    CHECK(menu.questionSince() == kNow);
    const auto yes = menu.apply(SelectAction::Accept, kNow + 600ms);
    CHECK(isKind(yes, Kind::Yes) && yes->question == question);
    CHECK(menu.page() == OnlinePage::Waiting && menu.connecting());

    menu.showPlayers();
    menu.setQuestion(question, "A", kNow);
    CHECK(!menu.apply(SelectAction::Down, kNow + 1s) && menu.row() == 1);
    const auto no = menu.apply(SelectAction::Accept, kNow + 1s);
    CHECK(isKind(no, Kind::No) && no->question.number == 50 && menu.page() == OnlinePage::Players);
    menu.setQuestion(question, "A", kNow);
    CHECK(isKind(menu.apply(SelectAction::Back, kNow + 1s), Kind::No));
    // Taken back before the answer.
    menu.setQuestion(question, "A", kNow);
    menu.setQuestion(std::nullopt, "", kNow + 1s);
    CHECK(menu.page() == OnlinePage::Players);

    // It comes up while the player enters a name, and the letters are still there afterwards.
    menu.apply(SelectAction::Down, kNow);
    menu.apply(SelectAction::Down, kNow);
    menu.apply(SelectAction::Accept, kNow);
    CHECK(menu.page() == OnlinePage::Name);
    menu.apply(SelectAction::Accept, kNow);
    menu.setQuestion(question, "A", kNow);
    CHECK(menu.page() == OnlinePage::Question);
    CHECK(isKind(menu.apply(SelectAction::Back, kNow + 1s), Kind::No));
    CHECK(menu.page() == OnlinePage::Name && menu.nameEntry() && menu.nameEntry()->name() == "MeA");
    // A yes gives the name up.
    menu.setQuestion(question, "A", kNow);
    CHECK(isKind(menu.apply(SelectAction::Accept, kNow + 1s), Kind::Yes));
    CHECK(menu.page() == OnlinePage::Waiting && !menu.nameEntry() && menu.name() == "Me");
}

void testMessage() {
    OnlineMenu menu = menuWith({player(1, "A")});
    menu.apply(SelectAction::Accept, kNow);
    menu.showMessage("left");
    CHECK(menu.page() == OnlinePage::Message && menu.message() == "left");
    CHECK(!menu.apply(SelectAction::Down, kNow) && menu.page() == OnlinePage::Message);
    CHECK(!menu.apply(SelectAction::Accept, kNow) && menu.page() == OnlinePage::Players);
    menu.showMessage("lost");
    CHECK(!menu.apply(SelectAction::Back, kNow) && menu.page() == OnlinePage::Players && menu.message() == "lost");
}

void press(NameEntry& entry, std::string_view keys) {
    for (const char key : keys) {
        const SelectAction action = key == 'u'   ? SelectAction::Up
                                    : key == 'd' ? SelectAction::Down
                                    : key == 'l' ? SelectAction::Left
                                    : key == 'r' ? SelectAction::Right
                                                 : SelectAction::Accept;
        CHECK(!entry.apply(action));
    }
}

void testNameEntry() {
    NameEntry entry("");
    press(entry,
          "x"
          "rx"
          "dx"
          "ddx"
          "dllx");
    CHECK(entry.name().size() == 5 && entry.name().substr(0, 4) == "ABOo");
    // Around the edges.
    entry = NameEntry("x");
    press(entry, "l");
    CHECK(entry.row() == 0 && entry.column() == NameEntry::kColumns - 1);
    press(entry, "u");
    CHECK(entry.row() == NameEntry::kKeyRow && entry.column() == static_cast<int>(NameEntry::Key::Done));
    CHECK(entry.apply(SelectAction::Accept) == NameEntry::Result::Done && entry.name() == "x");
    press(entry, "l");
    CHECK(entry.column() == static_cast<int>(NameEntry::Key::Delete));
    press(entry, "x");
    CHECK(entry.name().empty());
    press(entry, "x");  // nothing left to take away
    press(entry, "r");
    CHECK(!entry.apply(SelectAction::Accept) && entry.name().empty());  // a name needs at least one letter
    press(entry, "r");
    CHECK(entry.column() == static_cast<int>(NameEntry::Key::Space));
    press(entry, "x");
    CHECK(entry.name().empty());  // no space in front
    press(entry, "ddxux");
    CHECK(entry.name().size() == 2);
    // No more letters than fit.
    entry = NameEntry("0123456789abcde");
    press(entry, "xxx");
    CHECK(entry.name() == "0123456789abcdeA");
    CHECK(entry.apply(SelectAction::Back) == NameEntry::Result::Cancelled);
}

void testName() {
    OnlineMenu menu = menuWith({});
    CHECK(isKind(menu.apply(SelectAction::Accept, kNow), Kind::Train) && menu.page() == OnlinePage::Players);
    menu.apply(SelectAction::Down, kNow);
    menu.apply(SelectAction::Accept, kNow);
    CHECK(menu.page() == OnlinePage::Name && menu.nameEntry() && menu.nameEntry()->name() == "Me");
    menu.apply(SelectAction::Accept, kNow);
    CHECK(!menu.apply(SelectAction::Back, kNow) && menu.name() == "Me" && menu.page() == OnlinePage::Players);
    menu.apply(SelectAction::Accept, kNow);
    menu.apply(SelectAction::Accept, kNow);
    menu.apply(SelectAction::Up, kNow);  // to the keys
    menu.apply(SelectAction::Left, kNow);
    CHECK(isKind(menu.apply(SelectAction::Accept, kNow), Kind::SetName));
    CHECK(menu.name() == "MeA" && menu.page() == OnlinePage::Players && !menu.nameEntry());
    // The same name again changes nothing.
    menu.apply(SelectAction::Accept, kNow);
    menu.apply(SelectAction::Up, kNow);
    menu.apply(SelectAction::Left, kNow);
    CHECK(!menu.apply(SelectAction::Accept, kNow) && menu.page() == OnlinePage::Players);
}

void testTexts() {
    const auto has = [](const OnlineNetworkView& network, const char* text) {
        return emptyListHint(network).find(text) != std::string::npos;
    };
    using Relay = OnlineNetworkView::Relay;
    OnlineNetworkView network;
    CHECK(has(network, "Reading"));
    network.ready = true;
    CHECK(has(network, "appears here"));
    network.time = 60s;
    CHECK(has(network, "Tailscale"));
    network.relay = Relay::OutOfReach;
    CHECK(has(network, "cannot be reached"));
    network.relay = Relay::Connecting;
    network.time = 1s;
    CHECK(has(network, "Connecting"));
    network.relay = Relay::None;
    network.time = 60s;
    network.shares_port = false;
    CHECK(has(network, "port"));
    network.firewall = net::FirewallRule::Blocked;
    CHECK(has(network, "Windows blocks"));
    network.firewall = net::FirewallRule::None;
    CHECK(has(network, "Allow"));
    // Over the relay everybody shows up, whatever Windows says.
    network.relay = Relay::Connected;
    CHECK(has(network, "Nobody else is online"));
    network.time = 1s;
    CHECK(has(network, "appears here"));
    network.relay_opens_in = 3h + 1min;
    CHECK(has(network, "used up for today") && has(network, "in 4 h"));
    network.relay_opens_in = 90s;
    CHECK(has(network, "in 2 min"));
    CHECK(failureText(MatchMaker::Failure::UsedUp, "x", "", network) == emptyListHint(network));
    network.on_a_network = false;
    CHECK(has(network, "not connected"));
    for (int failure = 0; failure <= static_cast<int>(MatchMaker::Failure::NoRoom); ++failure) {
        CHECK(failureText(static_cast<MatchMaker::Failure>(failure), "Raevein", "", network).find("Raevein") !=
              std::string::npos);
    }
    CHECK(failureText(MatchMaker::Failure::NoSocket, "x", "why", network).find("why") != std::string::npos);
}

}  // namespace

int main() {
    testRows();
    testCursor();
    testAsk();
    testWish();
    testQuestion();
    testMessage();
    testNameEntry();
    testName();
    testTexts();
    std::printf("online menu tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
