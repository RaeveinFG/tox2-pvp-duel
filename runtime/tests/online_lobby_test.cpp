// Self-checking tests for the online lobby (overlay/online_lobby.h). No game, network or ImGui: two lobbies pass each
// other their messages with a delay.

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "core/packed_bytes.h"
#include "overlay/local_vs_model.h"
#include "overlay/online_lobby.h"

namespace {

int g_passed = 0;
int g_failed = 0;

#define CHECK(cond)                                                       \
    do {                                                                  \
        if (cond) {                                                       \
            ++g_passed;                                                   \
        } else {                                                          \
            ++g_failed;                                                   \
            std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                 \
    } while (false)

using tox2::ArteSets;
using tox2::LobbyPage;
using tox2::LocalVsModel;
using tox2::OnlineLobby;
using tox2::SelectAction;
using tox2::SelectRow;

constexpr int kHost = 0;
constexpr int kGuest = 1;

ArteSets artesOf(int player) {
    ArteSets artes{};
    for (std::size_t set = 0; set < artes.size(); ++set) {
        for (std::size_t slot = 0; slot < artes[set].size(); ++slot) {
            artes[set][slot] = static_cast<std::uint16_t>(0x100 * (player + 1) + set * 16 + slot);
        }
    }
    return artes;
}

// Two PCs, each with its own fighter select. What one sends reaches the other `delay` frames later.
struct TwoPlayers {
    explicit TwoPlayers(int frames_of_delay = 5) : delay(frames_of_delay) {
        for (OnlineLobby& lobby : lobbies) lobby.open();
    }

    void run(int frames) {
        for (; frames > 0; --frames) {
            ++frame;
            now += std::chrono::milliseconds(16);
            for (int side : {kHost, kGuest}) {
                while (auto message = lobbies[side].nextMessage()) {
                    lines[1 - side].emplace_back(frame + delay, std::move(*message));
                }
            }
            for (int side : {kHost, kGuest}) {
                auto& line = lines[side];
                for (; !line.empty() && line.front().first <= frame; line.pop_front()) {
                    fits = lobbies[side].receive(line.front().second) && fits;
                }
                fits = lobbies[side].sync(selects[side], now) && fits;
            }
        }
    }
    void press(int side, SelectAction action, int times = 1) {
        for (; times > 0; --times) selects[side].apply(side, action);
    }
    void ready(int side) {
        press(side, SelectAction::Down, 8);
        press(side, SelectAction::Accept);
    }
    // Both screens show the same two picks.
    bool agree() const {
        return selects[kHost].pick(0) == selects[kGuest].pick(0) && selects[kHost].pick(1) == selects[kGuest].pick(1);
    }
    bool bothOn(LobbyPage page) const { return lobbies[kHost].page() == page && lobbies[kGuest].page() == page; }

    std::array<OnlineLobby, 2> lobbies{OnlineLobby(true), OnlineLobby(false)};
    std::array<LocalVsModel, 2> selects;
    std::array<std::deque<std::pair<int, OnlineLobby::Message>>, 2> lines;
    int delay;
    int frame = 0;
    LocalVsModel::Clock::time_point now{};
    bool fits = true;
};

constexpr int kCountdownFrames = 400;  // well over the select's countdown

void fightersToArtes(TwoPlayers& players) {
    players.lobbies[kHost].setPage(LobbyPage::Fighters);
    players.run(20);
    players.ready(kHost);
    players.ready(kGuest);
    players.run(kCountdownFrames);
}

tox2::OnlineContent contentOf(std::uint64_t weapons, std::uint64_t yuri, const std::vector<std::uint32_t>& outfits) {
    tox2::OnlineContent content{
            .files = {{"gear", 1}, {"weapons", weapons}, {"levels", 3}}, .build = {}, .costumes = {}, .yuri = yuri};
    for (std::vector<tox2::CostumeOption>& options : content.costumes) {
        for (const std::uint32_t item : outfits) options.push_back({.item = item, .name = "outfit"});
    }
    return content;
}

void comparesTheFiles() {
    TwoPlayers players;
    players.lobbies = {OnlineLobby(true, contentOf(2, 0, {1})), OnlineLobby(false, contentOf(5, 0, {1}))};
    for (OnlineLobby& lobby : players.lobbies) lobby.open();
    CHECK(!players.lobbies[kHost].compared() && !players.lobbies[kGuest].compared());
    players.run(20);
    CHECK(players.fits);
    CHECK(players.lobbies[kHost].compared() && players.lobbies[kHost].differentFile() == "weapons");
    CHECK(players.lobbies[kGuest].compared() && players.lobbies[kGuest].differentFile() == "weapons");
}

// The fighters that both have beside the game's own ones: the same, other files, or only on one side.
void saysWhichFightersDiffer() {
    using Kind = tox2::FighterDifference::Kind;
    tox2::OnlineContent hosts = contentOf(2, 0, {1});
    hosts.fighters = {{.id = 1, .name = "Yuri", .hash = 10}, {.id = 2, .name = "Ines", .hash = 20}};
    hosts.roster = "0123ABCD";
    tox2::OnlineContent guests = hosts;
    guests.roster = "4567EF01";
    TwoPlayers same;
    same.lobbies = {OnlineLobby(true, hosts), OnlineLobby(false, guests)};
    for (OnlineLobby& lobby : same.lobbies) lobby.open();
    same.run(20);
    CHECK(same.fits && same.lobbies[kGuest].compared() && same.lobbies[kGuest].fighterDifferences().empty());
    CHECK(same.lobbies[kHost].roster() == "0123ABCD" && same.lobbies[kHost].otherRoster() == "4567EF01");

    guests.fighters = {{.id = 1, .name = "Yuri", .hash = 11},
                       {.id = 3, .name = std::string("N\xc3\xa9w ") + std::string(60, 'x'), .hash = 30}};
    guests.roster = {};
    TwoPlayers other;
    other.lobbies = {OnlineLobby(true, hosts), OnlineLobby(false, guests)};
    for (OnlineLobby& lobby : other.lobbies) lobby.open();
    CHECK(other.lobbies[kHost].fighterDifferences().empty());
    other.run(20);
    CHECK(other.fits && other.lobbies[kHost].compared() && other.lobbies[kHost].otherRoster().empty());
    // Letters that the fonts may not have are not shown, and a long name is cut.
    const std::string cut = "N??w " + std::string(19, 'x');
    CHECK((other.lobbies[kHost].fighterDifferences() == std::vector<tox2::FighterDifference>{{"Yuri", Kind::Other},
                                                                                             {"Ines", Kind::OnlyHere},
                                                                                             {cut, Kind::OnlyThere}}));
    const std::vector<tox2::FighterDifference>& there = other.lobbies[kGuest].fighterDifferences();
    CHECK(there.size() == 3 && there[2] == (tox2::FighterDifference{"Ines", Kind::OnlyThere}));
}

// The Versus builds of two saves: the guest gets the host's, and has it before the fighters can be picked.
void hostsBuildGoesToTheGuest() {
    std::vector<std::uint8_t> build(3000);
    for (std::size_t i = 0; i < build.size(); ++i) build[i] = static_cast<std::uint8_t>(i * i >> 5);
    tox2::OnlineContent hosts = contentOf(2, 0, {1});
    hosts.build = {.hash = 7, .packed = build};
    tox2::OnlineContent guests = contentOf(2, 0, {1});
    guests.build = {.hash = 8, .packed = {1, 2, 3}};
    TwoPlayers players;
    players.lobbies = {OnlineLobby(true, hosts), OnlineLobby(false, guests)};
    for (OnlineLobby& lobby : players.lobbies) lobby.open();
    while (!players.lobbies[kHost].compared()) players.run(1);
    players.lobbies[kHost].setPage(LobbyPage::Fighters);
    while (players.lobbies[kGuest].page() != LobbyPage::Fighters) players.run(1);
    CHECK(players.fits && players.lobbies[kGuest].hostBuild() == build);
    CHECK(players.lobbies[kHost].hostBuild().empty());
    CHECK(players.lobbies[kHost].buildHash() == 7 && players.lobbies[kGuest].buildHash() == 7);

    // The same one on both sides stays where it is.
    guests.build = hosts.build;
    TwoPlayers same;
    same.lobbies = {OnlineLobby(true, hosts), OnlineLobby(false, guests)};
    for (OnlineLobby& lobby : same.lobbies) lobby.open();
    same.run(40);
    CHECK(same.fits && same.lobbies[kGuest].compared() && same.lobbies[kGuest].hostBuild().empty());
    CHECK(same.lobbies[kGuest].buildHash() == 7);
}

void packedBytesComeBack() {
    std::vector<std::uint8_t> bytes(100'000);
    for (std::size_t i = 0; i < bytes.size(); i += 100) bytes[i] = static_cast<std::uint8_t>(i / 100);
    const std::vector<std::uint8_t> packed = tox2::packBytes(bytes);
    CHECK(packed.size() < bytes.size() / 10);
    CHECK(tox2::unpackBytes(packed, bytes.size()) == bytes);
    CHECK(!tox2::unpackBytes(packed, bytes.size() - 1));  // more than wanted
    std::vector<std::uint8_t> damaged = packed;
    damaged[damaged.size() / 2] ^= 0x55;
    CHECK(tox2::unpackBytes(damaged, bytes.size()) != bytes);
    CHECK(!tox2::unpackBytes(std::span(packed).first(packed.size() - 1), bytes.size()));
    CHECK(!tox2::unpackBytes({}, bytes.size()));
}

// A costume only one of them has the DLC for is not offered, and neither is Yuri with other files.
void offersWhatBothHave() {
    TwoPlayers players;
    players.lobbies = {OnlineLobby(true, contentOf(2, 7, {1, 2, 3})), OnlineLobby(false, contentOf(2, 8, {1, 3, 4}))};
    for (LocalVsModel& select : players.selects) select.setYuriAvailable(true);
    for (OnlineLobby& lobby : players.lobbies) lobby.open();
    players.run(20);
    CHECK(players.fits && players.lobbies[kHost].differentFile().empty());
    players.lobbies[kHost].setPage(LobbyPage::Fighters);
    players.run(20);
    // The host's second costume is now the third of its own list.
    for (int step = 0; step < 8 && players.selects[kHost].pick(kHost).row != SelectRow::Costume; ++step) {
        players.press(kHost, SelectAction::Down);
    }
    CHECK(players.selects[kHost].pick(kHost).row == SelectRow::Costume);
    players.press(kHost, SelectAction::Right);
    CHECK(players.selects[kHost].pick(kHost).costume_index == 1);
    // How a guest is played goes along with the pick.
    for (LocalVsModel& select : players.selects) select.setInputChoice(true, 0);
    tox2::PlayerPick tales = players.selects[kHost].pick(kHost);
    tales.inputs = tox2::InputStyle::Tales;
    const tox2::PlayerPick before = players.selects[kHost].pick(kHost);
    CHECK(players.selects[kHost].setPick(kHost, tales));
    players.run(20);
    CHECK(players.selects[kGuest].pick(kHost).inputs == tox2::InputStyle::Tales);
    CHECK(players.selects[kHost].setPick(kHost, before));
    players.run(20);
    CHECK(players.selects[kGuest].pick(kHost).inputs == tox2::InputStyle::Command);
    CHECK(players.selects[kHost].costume(kHost) != nullptr && players.selects[kHost].costume(kHost)->item == 3);
    players.press(kHost, SelectAction::Right);
    CHECK(players.selects[kHost].pick(kHost).costume_index == 0);
    players.run(20);
    CHECK(players.fits && players.agree());
    // Ludger is the last fighter without Yuri after him.
    for (int step = 0; step < 12; ++step) {
        players.press(kGuest, SelectAction::Right);
        CHECK(!players.selects[kGuest].pick(kGuest).yuri);
    }
}

void hostSetsTheRules() {
    TwoPlayers players;
    players.run(20);
    CHECK(players.bothOn(LobbyPage::Rules));
    tox2::LocalVsRuleValues rules;
    rules.rounds_to_win = 3;
    rules.hp_percent = 200;
    rules.damage_percent = 1;
    rules.ac_limit = false;
    players.lobbies[kHost].setRules(rules);
    players.run(20);
    CHECK(players.lobbies[kGuest].rules() == rules);
    // The guest only watches.
    players.lobbies[kGuest].setRules({});
    players.lobbies[kGuest].setPage(LobbyPage::Fighters);
    players.run(20);
    CHECK(players.lobbies[kHost].rules() == rules && players.lobbies[kGuest].rules() == rules);
    CHECK(players.bothOn(LobbyPage::Rules));
    // Nobody has shown a fighter yet.
    CHECK(!players.lobbies[kHost].otherPick() && !players.lobbies[kGuest].otherPick());
    CHECK(players.fits);
}

void bothSeeThePicks() {
    TwoPlayers players;
    players.lobbies[kHost].setPage(LobbyPage::Fighters);
    players.run(20);
    CHECK(players.bothOn(LobbyPage::Fighters));
    CHECK(players.lobbies[kHost].otherPick() && players.lobbies[kGuest].otherPick());
    players.press(kGuest, SelectAction::Right, 3);
    players.press(kHost, SelectAction::Down);
    players.press(kHost, SelectAction::Right);
    CHECK(!players.agree());
    players.run(20);
    CHECK(players.agree());
    CHECK(players.selects[kHost].pick(1).character == 4 && players.selects[kGuest].pick(0).level_index == 1);
    CHECK(players.selects[kGuest].pick(0).row == SelectRow::Level);  // where the other one's cursor is
    CHECK(players.fits);
}

// Both take the same character: the fight starts with the two of them.
void bothTakeTheSameCharacter() {
    for (int delay : {1, 5, 30}) {
        TwoPlayers players(delay);
        players.lobbies[kHost].setPage(LobbyPage::Fighters);
        players.run(3 * delay + 5);
        players.press(kHost, SelectAction::Right, 5);   // Ludger, 1, 2, 3, 4, 5
        players.press(kGuest, SelectAction::Right, 4);  // 1, 2, 3, 4, 5
        players.ready(kHost);
        players.ready(kGuest);
        players.run(4 * delay + 5);
        CHECK(players.agree());
        for (int side : {kHost, kGuest}) {
            CHECK(players.selects[side].pick(0).character == 5 && players.selects[side].pick(1).character == 5);
            CHECK(players.selects[side].bothReady());
        }
        CHECK(players.fits);
    }
}

// The one takes Ludger, the other Yuri: the fight starts with the two of them.
void ludgerMeetsYuri() {
    for (int delay : {1, 5, 30}) {
        TwoPlayers players(delay);
        players.lobbies = {OnlineLobby(true, contentOf(2, 7, {1})), OnlineLobby(false, contentOf(2, 7, {1}))};
        for (OnlineLobby& lobby : players.lobbies) lobby.open();
        for (LocalVsModel& select : players.selects) select.setYuriAvailable(true);
        players.lobbies[kHost].setPage(LobbyPage::Fighters);
        players.run(3 * delay + 5);
        players.press(kHost, SelectAction::Left);
        players.run(3 * delay + 5);
        players.press(kHost, SelectAction::Right);  // back to Ludger
        players.press(kGuest, SelectAction::Left);  // 1, Yuri
        CHECK(players.selects[kHost].pick(0).character == tox2::kLudger && players.selects[kGuest].pick(1).yuri);
        players.ready(kHost);
        players.ready(kGuest);
        players.run(4 * delay + 5);
        CHECK(players.agree());
        for (int side : {kHost, kGuest}) {
            const tox2::PlayerPick& host = players.selects[side].pick(0);
            const tox2::PlayerPick& guest = players.selects[side].pick(1);
            CHECK(host.character == tox2::kLudger && !host.yuri && guest.character == tox2::kLudger && guest.yuri);
            CHECK(players.selects[side].bothReady());
        }
        CHECK(players.fits);
    }
}

void fightStartsAlikeOnBothSides() {
    TwoPlayers players;
    tox2::LocalVsRuleValues rules;
    rules.rounds_to_win = 1;
    players.lobbies[kHost].setRules(rules);
    players.lobbies[kHost].setPage(LobbyPage::Fighters);
    players.run(20);
    players.press(kGuest, SelectAction::Right);
    players.ready(kHost);
    players.run(kCountdownFrames);
    CHECK(players.bothOn(LobbyPage::Fighters));  // one is not enough
    players.ready(kGuest);
    players.run(20);
    CHECK(players.selects[kGuest].secondsLeft(players.now) > 0 && players.bothOn(LobbyPage::Fighters));
    players.run(kCountdownFrames);
    CHECK(players.bothOn(LobbyPage::Artes));

    players.lobbies[kGuest].setArtes(artesOf(kGuest));
    players.run(20);
    CHECK(players.lobbies[kHost].otherArtes() == artesOf(kGuest) && !players.lobbies[kGuest].otherArtes());
    CHECK(!players.lobbies[kHost].takeStart() && !players.lobbies[kGuest].takeStart());
    players.lobbies[kHost].setArtes(artesOf(kHost));
    players.run(20);
    const auto host = players.lobbies[kHost].takeStart();
    const auto guest = players.lobbies[kGuest].takeStart();
    CHECK(host && guest);
    if (!host || !guest) return;
    CHECK(host->rules == rules && guest->rules == rules);
    CHECK(host->picks == guest->picks && host->artes == guest->artes);
    CHECK(host->picks[0].character == tox2::kLudger && host->picks[1].character == 2);
    CHECK(host->artes[0] == artesOf(kHost) && host->artes[1] == artesOf(kGuest));
    CHECK(host->seed == guest->seed && host->seed != 0);
    CHECK(!players.lobbies[kHost].takeStart() && !players.lobbies[kGuest].takeStart());  // only once
    CHECK(players.fits);

    // The line in the report leads to the same fight again, right after the two are connected.
    const std::string line = tox2::setupText(*host);
    const auto read = tox2::setupFromText(line);
    CHECK(read && read->rules == host->rules && read->picks == host->picks && read->artes == host->artes);
    CHECK(read && read->seed == host->seed);
    CHECK(!tox2::setupFromText("") && !tox2::setupFromText(line + "00") && !tox2::setupFromText("zz" + line.substr(2)));
    CHECK(!tox2::setupFromText(line.substr(1)));
    if (!read) return;
    TwoPlayers later;
    later.lobbies[kGuest].startAgain(*read);  // only the host leads
    later.run(20);
    CHECK(!later.lobbies[kHost].takeStart() && !later.lobbies[kGuest].takeStart());
    later.lobbies[kHost].startAgain(*read);
    later.run(20);
    for (int player : {kHost, kGuest}) {
        const auto again = later.lobbies[player].takeStart();
        CHECK(again && tox2::setupText(*again) == line);
    }
}

void bothTrainWithTheHostsSettings() {
    const auto start = [](TwoPlayers& players) {
        players.lobbies[kHost].setPage(LobbyPage::Fighters);
        players.run(20);
        players.press(kGuest, SelectAction::Right);
        players.ready(kHost);
        players.ready(kGuest);
        players.run(kCountdownFrames + 20);
        for (int player : {kHost, kGuest}) players.lobbies[player].setArtes(artesOf(player));
        players.run(20);
    };
    const tox2::TrainingRules hosts = {1, 0, 1, 2, 3, 0, 1, 0, 1};
    const tox2::TrainingRules guests = {0, 1, 0, 0, 0, 1, 0, 1, 0};
    TwoPlayers players;
    players.lobbies[kHost].setTraining(hosts);
    players.lobbies[kGuest].setTraining(guests);
    start(players);
    const auto host = players.lobbies[kHost].takeStart();
    const auto guest = players.lobbies[kGuest].takeStart();
    CHECK(host && guest && players.fits);
    if (!host || !guest) return;
    CHECK(host->training == hosts && guest->training == hosts);
    // The report leads to the same session, and the settings have to be complete.
    const std::string line = tox2::setupText(*guest);
    const auto read = tox2::setupFromText(line);
    CHECK(read && read->training == hosts && read->seed == host->seed);
    CHECK(!tox2::setupFromText(line + "00") && !tox2::setupFromText(line.substr(0, line.size() - 2)));

    // Whoever agreed to a match does not get a training session, and the other way round.
    for (int trains : {kHost, kGuest}) {
        TwoPlayers different;
        different.lobbies[trains].setTraining(hosts);
        start(different);
        CHECK(!different.fits && !different.lobbies[kGuest].takeStart());
    }
}

void eitherCanGoBackFromTheArtes() {
    for (int side : {kHost, kGuest}) {
        TwoPlayers players;
        fightersToArtes(players);
        CHECK(players.bothOn(LobbyPage::Artes));
        players.lobbies[1 - side].setArtes(artesOf(1 - side));
        players.run(20);
        players.lobbies[side].backToFighters(players.selects[side]);
        players.run(30);
        CHECK(players.bothOn(LobbyPage::Fighters) && players.agree());
        CHECK(!players.selects[kHost].pick(0).ready && !players.selects[kHost].pick(1).ready);
        // The other one's artes were for the fighters of before.
        CHECK(!players.lobbies[kHost].otherArtes() && !players.lobbies[kGuest].otherArtes());
        players.run(kCountdownFrames);
        CHECK(players.bothOn(LobbyPage::Fighters));
        // And forward again.
        for (int player : {kHost, kGuest}) players.press(player, SelectAction::Accept);
        players.run(kCountdownFrames);
        CHECK(players.bothOn(LobbyPage::Artes));
        for (int player : {kHost, kGuest}) players.lobbies[player].setArtes(artesOf(player));
        players.run(20);
        CHECK(players.lobbies[kHost].takeStart() && players.lobbies[kGuest].takeStart());
        CHECK(players.fits);
    }
}

// The guest takes its "ready" back in the very moment the host's countdown ends.
void lateChangeOfMind() {
    TwoPlayers players(10);
    players.lobbies[kHost].setPage(LobbyPage::Fighters);
    players.run(40);
    players.ready(kHost);
    players.ready(kGuest);
    int waited = 0;
    while (players.lobbies[kHost].page() != LobbyPage::Artes && waited < kCountdownFrames) {
        players.run(1);
        ++waited;
    }
    CHECK(players.lobbies[kGuest].page() == LobbyPage::Fighters);
    players.press(kGuest, SelectAction::Back);
    players.run(60);
    CHECK(players.bothOn(LobbyPage::Fighters) && players.agree());
    CHECK(!players.selects[kGuest].pick(1).ready);
    CHECK(players.fits);
}

// The host already starts the fight while the guest wants to go back: the host's word counts, for both.
void startBeatsGoingBack() {
    TwoPlayers players(10);
    fightersToArtes(players);
    for (int player : {kHost, kGuest}) players.lobbies[player].setArtes(artesOf(player));
    players.run(11);
    CHECK(!players.lobbies[kGuest].takeStart());
    players.lobbies[kGuest].backToFighters(players.selects[kGuest]);
    players.run(40);
    const auto host = players.lobbies[kHost].takeStart();
    const auto guest = players.lobbies[kGuest].takeStart();
    CHECK(host && guest && host->picks == guest->picks && host->artes == guest->artes);
    CHECK(players.fits);
}

// One player is back in the lobby long before the other one.
void nextFight() {
    for (int first : {kHost, kGuest}) {
        TwoPlayers players;
        tox2::LocalVsRuleValues rules;
        rules.damage_percent = 50;
        players.lobbies[kHost].setRules(rules);
        fightersToArtes(players);
        for (int player : {kHost, kGuest}) players.lobbies[player].setArtes(artesOf(player));
        players.run(20);
        const auto last = players.lobbies[kHost].takeStart();
        CHECK(last && players.lobbies[kGuest].takeStart());

        for (int side : {first, 1 - first}) {
            players.selects[side].unready();
            players.lobbies[side].open();
            if (side == kHost) players.lobbies[kHost].setPage(LobbyPage::Fighters);
            players.run(50);
        }
        CHECK(players.bothOn(LobbyPage::Fighters) && players.agree());
        CHECK(players.lobbies[kGuest].rules() == rules);
        CHECK(!players.selects[kHost].bothReady() && !players.lobbies[kHost].otherArtes());
        for (int player : {kHost, kGuest}) players.press(player, SelectAction::Accept);
        players.run(kCountdownFrames);
        CHECK(players.bothOn(LobbyPage::Artes));
        for (int player : {kHost, kGuest}) players.lobbies[player].setArtes(artesOf(player));
        players.run(20);
        const auto host = players.lobbies[kHost].takeStart();
        const auto guest = players.lobbies[kGuest].takeStart();
        CHECK(host && guest && host->seed == guest->seed);
        CHECK(host && last && host->seed != last->seed);  // other random numbers than in the last fight
        CHECK(players.fits);
    }
}

// Yuri with one of his own swords, seen from the other PC.
void swordsGoAcrossTheLine() {
    TwoPlayers players;
    players.lobbies = {OnlineLobby(true, contentOf(2, 7, {1})), OnlineLobby(false, contentOf(2, 7, {1}))};
    for (LocalVsModel& select : players.selects) {
        select.setYuriAvailable(true);
        select.setYuriSwords({{999, "First Sword"}, {918, "Second Sword"}});
    }
    for (OnlineLobby& lobby : players.lobbies) lobby.open();
    players.run(20);
    players.lobbies[kHost].setPage(LobbyPage::Fighters);
    players.run(20);
    players.press(kHost, SelectAction::Right);  // from Ludger
    players.press(kHost, SelectAction::Down);
    players.press(kHost, SelectAction::Down);
    players.press(kHost, SelectAction::Right);
    players.run(20);
    const LocalVsModel& seen = players.selects[kGuest];
    CHECK(seen.pick(kHost).yuri && seen.skin(kHost) != nullptr && seen.skin(kHost)->name == "Second Sword");
    CHECK(players.agree() && players.fits);
}

// The other side offers something this PC does not have.
void unknownPicks() {
    tox2::CostumeCatalog costumes;
    costumes[1].resize(2);
    TwoPlayers players;
    players.lobbies[kHost].setPage(LobbyPage::Fighters);
    players.run(20);
    CHECK(players.fits);
    players.selects[kGuest].setCostumes(costumes);
    tox2::PlayerPick pick = players.selects[kGuest].pick(1);
    pick.costume_index = 1;
    CHECK(players.selects[kGuest].setPick(1, pick));
    players.run(20);
    CHECK(!players.fits);

    LocalVsModel select;
    pick = select.pick(1);
    pick.yuri = true;
    CHECK(!select.setPick(1, pick));  // only in Ludger's place
    pick.character = tox2::kLudger;
    CHECK(!select.setPick(1, pick));  // his files are missing
    select.setYuriAvailable(true);
    CHECK(select.setPick(1, pick));
}

void brokenMessages() {
    TwoPlayers players;
    players.run(20);
    OnlineLobby& guest = players.lobbies[kGuest];
    constexpr auto kFirst = tox2::net::MatchSession::kFirstFreeMessage;
    const tox2::PlayerPick before = players.selects[kGuest].pick(0);
    CHECK(!guest.receive({.kind = kFirst, .bytes = {}}));
    CHECK(!guest.receive({.kind = kFirst, .bytes = {1, 0}}));                  // no page
    CHECK(!guest.receive({.kind = kFirst, .bytes = {1, 0, 9}}));               // no such page
    CHECK(!guest.receive({.kind = kFirst, .bytes = {1, 0, 1, 1}}));            // too long
    CHECK(!guest.receive({.kind = kFirst + 40, .bytes = {1, 0, 1}}));          // no such message
    for (const std::uint8_t filler : {std::uint8_t{0}, std::uint8_t{0xff}}) {  // no such fighter
        std::vector<std::uint8_t> bytes(20, filler);
        bytes[0] = 1;
        bytes[1] = 0;
        CHECK(!guest.receive({.kind = kFirst + 2, .bytes = bytes}));
    }
    CHECK(guest.receive({.kind = kFirst, .bytes = {0, 0, 1}}));  // about an older fight: passed over
    // The guest cannot lead.
    CHECK(!players.lobbies[kHost].receive({.kind = kFirst, .bytes = {1, 0, 1}}));
    CHECK(players.bothOn(LobbyPage::Rules) && !guest.otherPick());
    CHECK(players.selects[kGuest].pick(0) == before);
}

// Messages full of noise, before and after both sides have compared their files: nothing worse than one that is not
// taken.
void noisyMessages() {
    std::mt19937 random(20261223);
    tox2::OnlineContent content = contentOf(2, 0, {1, 2, 3});
    content.build = {.hash = 7, .packed = std::vector<std::uint8_t>(3000)};
    std::size_t largest_build = 0;
    // A real start of a fight, to change some bytes in.
    const LocalVsModel fresh;
    const std::string start = tox2::setupText({.rules = {}, .picks = {fresh.pick(0), fresh.pick(1)}});
    int starts = 0;
    int playable = 0;
    for (int round = 0; round < 4000; ++round) {
        const int side = round % 2 == 0 ? kHost : kGuest;
        OnlineLobby lobby(side == kHost, content);
        lobby.open();
        LocalVsModel select;
        LocalVsModel::Clock::time_point now{};
        for (int i = 0; i < 60; ++i) {
            constexpr auto kFirst = tox2::net::MatchSession::kFirstFreeMessage;
            OnlineLobby::Message message{.kind = static_cast<std::uint8_t>(kFirst + random() % 8), .bytes = {}};
            // Mostly zeros, so that many values are in range and the later parts of a message are read too.
            message.bytes.resize(random() % 3 == 0 ? random() % 700 : random() % 60);
            for (std::uint8_t& byte : message.bytes) byte = static_cast<std::uint8_t>(random() % 8 == 0 ? random() : 0);
            if (message.bytes.size() >= 2) {
                message.bytes[0] = static_cast<std::uint8_t>(random() % 3);
                message.bytes[1] = 0;
            }
            if (random() % 8 == 0) {
                message = {.kind = kFirst + 4, .bytes = {1, 0}};
                for (std::size_t at = 0; at < start.size(); at += 2) {
                    message.bytes.push_back(static_cast<std::uint8_t>(std::stoi(start.substr(at, 2), nullptr, 16)));
                }
                for (std::uint32_t changes = random() % 3; changes > 0; --changes) {
                    message.bytes[random() % message.bytes.size()] = static_cast<std::uint8_t>(random());
                }
            }
            (void)lobby.receive(message);
            (void)lobby.sync(select, now += std::chrono::milliseconds(16));
            while (lobby.nextMessage()) {
            }
            const auto setup = lobby.takeStart();
            if (!setup) continue;
            ++starts;
            // Picks that are not on this PC's lists are refused; the others can be looked up.
            if (!select.setPicks(setup->picks)) continue;
            ++playable;
            for (int player : {0, 1}) {
                (void)select.skin(player);
                (void)select.costume(player);
            }
        }
        largest_build = std::max(largest_build, lobby.hostBuild().size());
    }
    CHECK(largest_build < 256 * 1024);
    CHECK(starts > 0 && playable > 0 && playable < starts);
}

// Messages about the next fight wait until this side opens it, but not without end.
void tooManyEarlyMessages() {
    TwoPlayers players;
    players.run(20);
    constexpr auto kFirst = tox2::net::MatchSession::kFirstFreeMessage;
    int taken = 0;
    while (taken < 5000 && players.lobbies[kGuest].receive({.kind = kFirst, .bytes = {2, 0, 1}})) ++taken;
    CHECK(taken == 1024);
}

// What both PCs have is compared once. The host answers it with its whole build, so it is not taken again.
void contentCountsOnce() {
    TwoPlayers players;
    players.run(20);
    std::vector<std::uint8_t> bytes(2 + 1 + 8 + 8 + 9 + 1, 0);
    bytes[0] = 1;
    constexpr auto kFirst = tox2::net::MatchSession::kFirstFreeMessage;
    CHECK(!players.lobbies[kHost].receive({.kind = kFirst + 5, .bytes = bytes}));
    CHECK(!players.lobbies[kHost].nextMessage());
}

}  // namespace

int main() {
    comparesTheFiles();
    saysWhichFightersDiffer();
    hostsBuildGoesToTheGuest();
    packedBytesComeBack();
    offersWhatBothHave();
    hostSetsTheRules();
    bothSeeThePicks();
    bothTakeTheSameCharacter();
    ludgerMeetsYuri();
    fightStartsAlikeOnBothSides();
    bothTrainWithTheHostsSettings();
    eitherCanGoBackFromTheArtes();
    lateChangeOfMind();
    startBeatsGoingBack();
    nextFight();
    swordsGoAcrossTheLine();
    unknownPicks();
    brokenMessages();
    noisyMessages();
    tooManyEarlyMessages();
    contentCountsOnce();
    std::printf("online lobby tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
