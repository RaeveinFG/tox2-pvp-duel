// The online part of the Versus screens: the pages in front of the connection (online_menu.h), and the lobby
// (online_lobby.h) around the fighter and arte select that Local VS uses too. Everything here runs on the renderer's
// thread; the list of players and the connection have threads of their own (net/player_finder.h, net/online_match.h).

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <format>
#include <fstream>
#include <memory>
#include <random>
#include <string_view>
#include <utility>
#include <vector>

#include "core/fatal.h"
#include "core/guest_dump.h"
#include "core/log.h"
#include "core/match_rounds.h"
#include "core/online_fight.h"
#include "core/packed_bytes.h"
#include "core/training_options.h"
#include "hle/select_pads.h"
#include "input/pad_buttons.h"
#include "net/match_maker.h"
#include "net/online_match.h"
#include "net/player_finder.h"
#include "net/player_list.h"
#include "net/relay_client.h"
#include "net/udp_socket.h"
#include "net/web_socket.h"
#include "net/windows_firewall.h"
#include "overlay/debug_overlay.h"
#include "overlay/overlay_panels.h"

namespace tox2 {

namespace {

using namespace std::chrono_literals;
using Phase = net::MatchSession::Phase;
using Role = net::MatchSession::Role;

constexpr std::uint32_t kThisPc = 0x7f000001;  // 127.0.0.1

// TOX2_NET_LOCAL=1, to try both sides on one PC: no other computer gets in, and the Windows firewall does not ask.
bool thisPcOnly() {
    return std::getenv("TOX2_NET_LOCAL") != nullptr;  // NOLINT(concurrency-mt-unsafe): only read, never set
}

// Where this PC hears of other players, and where it tells them about its own. Not 47800, which earlier test builds use
// for something else.
constexpr std::uint16_t kPlayerPort = 47801;
struct PlayerPorts {
    std::uint16_t own = kPlayerPort;
    std::uint16_t others = kPlayerPort;
};

// TOX2_NET_PORT=OWN,OTHER takes other ones: two games on one PC cannot use the same port.
PlayerPorts playerPorts() {
    const char* text = std::getenv("TOX2_NET_PORT");  // NOLINT(concurrency-mt-unsafe): only read, never set
    if (text == nullptr) return {};
    const auto port = [](std::string_view number) {
        return static_cast<std::uint16_t>(std::clamp(std::atoi(std::string(number).c_str()), 1, 65535));
    };
    const std::string_view both = text;
    const std::size_t comma = both.find(',');
    const std::uint16_t own = port(both.substr(0, comma));
    return {.own = own, .others = comma == std::string_view::npos ? own : port(both.substr(comma + 1))};
}

// The relay that leads to players on the internet (relay/README.md). A line in kRelayFile beside the program takes
// another one as "wss://HOST", and so does TOX2_RELAY for a test; with nothing in it this copy only finds players on
// its own networks.
constexpr std::string_view kRelay = "wss://x2-versus-relay.raeveinfg.workers.dev";
constexpr const char* kRelayFile = "localvs-relay.txt";

std::shared_ptr<net::Relay> openRelay() {
    std::string text;
    if (const char* wanted = std::getenv("TOX2_RELAY")) {  // NOLINT(concurrency-mt-unsafe): only read, never set
        text = wanted;
    } else if (thisPcOnly()) {
        return nullptr;
    } else if (std::ifstream in(executableDirectory() / kRelayFile, std::ios::binary); in) {
        std::getline(in, text);
        while (!text.empty() && text.back() <= ' ') text.pop_back();
    } else {
        text = kRelay;
    }
    if (text.empty()) return nullptr;
    const std::optional<net::WebAddress> address = net::parseWebAddress(text);
    // Without encryption only to a stand-in on this PC.
    if (!address || (!address->secure && address->host != "127.0.0.1")) {
        logWarn("ONLINE: the relay's address is not one, so only players on this PC's networks show up");
        return nullptr;
    }
    return std::make_shared<net::RelayClient>(*address);
}

// The name this PC's player shows to others is kept beside the program. Before the player picks one it is a made-up
// one: the names Windows has for the account and for the PC are often somebody's real name.
constexpr const char* kNameFile = "localvs-name.txt";

void saveOnlineName(const std::string& name) {
    std::ofstream out(executableDirectory() / kNameFile, std::ios::binary | std::ios::trunc);
    out << name << '\n';
    if (!out) logWarn("ONLINE: {} could not be written", kNameFile);
}

std::string loadOnlineName() {
    std::ifstream in(executableDirectory() / kNameFile, std::ios::binary);
    std::string name;
    if (in && std::getline(in, name) && !name.empty()) return net::cleanName(name);
    name = std::format("Player {:04}", std::random_device{}() % 10000);
    saveOnlineName(name);
    return name;
}

bool onANetwork() {
    return std::ranges::any_of(net::ownAddresses(), [](const net::OwnAddress& address) {
        // An address the PC gave itself also belongs to a cable from one PC to the other, but far more often to a
        // network that does not work.
        return !net::isSelfAssigned(address.host);
    });
}

// Online is always the best of 5 (RaeveinFG, 2026-12-20), with the rules a fresh Local VS starts on.
LocalVsRuleValues onlineRules() {
    LocalVsRuleValues rules;
    // TOX2_ONLINE_HP=PERCENT on the host, for tests: short rounds.
    if (const char* text = std::getenv("TOX2_ONLINE_HP")) {  // NOLINT(concurrency-mt-unsafe): only read, never set
        rules.hp_percent = static_cast<std::uint32_t>(std::clamp(std::atoi(text), 1, 100));
    }
    // TOX2_ONLINE_TP=infinite on the host, for tests: made-up players rarely save up enough for a mystic arte.
    if (const char* text = std::getenv("TOX2_ONLINE_TP")) {  // NOLINT(concurrency-mt-unsafe): only read, never set
        rules.infinite_tp = std::string_view(text) == "infinite";
    }
    return rules;
}

}  // namespace

void DebugOverlay::openOnline() {
    // The rules are fixed, so nobody is asked for the rounds.
    rounds_prompt_.reset();
    local_vs_rounds_to_win_ = onlineRules().rounds_to_win;
    if (online_lobby_) {
        enterOnlineLobby();
        return;
    }
    if (online_menu_) return;  // back from the training that filled the wait
    online_identity_loading_ = std::async(std::launch::async, readOnlineIdentity, loadLocalVsCostumes(),
                                          ownVersusBuild().value_or(std::vector<std::uint8_t>{}));
    online_menu_.emplace(loadOnlineName(), online_wish_);
    online_network_ = {};
    online_network_read_ = {};
    logInfo("ONLINE: menu open");
}

void DebugOverlay::appearOnline() {
    if (online_finder_ || !online_identity_loading_.valid() ||
        online_identity_loading_.wait_for(0s) != std::future_status::ready) {
        return;
    }
    online_identity_ = online_identity_loading_.get();
    const bool can_host = !online_identity_.content.build.packed.empty();
    if (!can_host) logWarn("ONLINE: no Versus build could be made from this save, so this PC can only be player 2");
    const PlayerPorts ports = playerPorts();
    net::PlayerFinder::Options options;
    options.own = {.host = thisPcOnly() ? kThisPc : 0, .port = ports.own};
    options.everybody = [ports] {
        return thisPcOnly() ? std::vector<net::NetAddress>{{.host = kThisPc, .port = ports.others}}
                            : net::everybodyAt(ports.others);
    };
    options.card = {.name = online_menu_->name(),
                    .wish = online_menu_->wish(),
                    .line = net::ownLineKind(),
                    .can_host = can_host,
                    .program = online_identity_.program};
    options.relay = openRelay();
    std::string error;
    online_finder_ = net::PlayerFinder::start(options, error);
    if (!online_finder_) {
        logError("ONLINE: this PC cannot look for players: {}", error);
        online_menu_->showMessage("This PC cannot look for other players: " + error);
        return;
    }
    online_maker_ = std::make_unique<net::MatchMaker>(*online_finder_, openOnlineMatch, options.own.host);
    online_since_ = std::chrono::steady_clock::now();
    online_seen_.clear();
    online_network_.ready = true;
    online_network_.shares_port = online_finder_->sharesPort();
    logInfo("ONLINE: other players can see this one now{}{}",
            online_finder_->sharesPort() ? "" : ", but another program has the port of the game",
            options.relay ? "" : ", without the relay");
}

void DebugOverlay::enterOnlineLobby() {
    online_lobby_->setTraining(online_training_ ? std::optional(online_training_rules_) : std::nullopt);
    online_lobby_->open();
    online_lobby_->limitChoices(*local_vs_);
    if (online_pick_) {
        PlayerPick pick = *online_pick_;
        pick.ready = false;
        pick.row = SelectRow::Character;
        local_vs_->setPick(online_lobby_->self(), pick);
    }
    local_vs_inputs_ = {};  // the button that led here acts only after a new press
    logInfo("ONLINE: lobby open, this PC is player {}", online_lobby_->self() + 1);
}

void DebugOverlay::closeOnline() {
    online_lobby_.reset();
    online_menu_.reset();
    online_maker_.reset();
    online_finder_.reset();
    closeOnlineMatch();
    if (online_waiting_) endWaiting();
    online_ = false;
    logInfo("ONLINE: closed");
}

void DebugOverlay::leaveOnlineLobby(const std::optional<std::string>& why) {
    online_lobby_.reset();
    online_maker_->stop();
    closeOnlineMatch();
    arte_select_.reset();
    local_vs_status_.clear();
    if (local_vs_) local_vs_->unready();
    local_vs_inputs_ = {};
    online_menu_->showPlayers();
    if (why) online_menu_->showMessage(*why);
    logInfo("ONLINE: back in the menu{}{}", why ? ": " : "", why.value_or(""));
}

std::string DebugOverlay::onlineLineText() const {
    const std::shared_ptr<net::OnlineMatch> match = onlineMatch();
    if (!match) return {};
    const net::MatchSession::Line line = match->status().line;
    return line.measured ? std::format("Ping {:.0f} ms", line.round_trip_ms) : std::string("Connected");
}

bool DebugOverlay::updateCover() {
    const bool returns = online_duel_ || online_waiting_ || forfeit_return_ || after_duel_ != After::Field;
    const bool on_the_way = versus_duel_ ? matchView().phase == MatchPhase::Leaving : !local_vs_;
    const auto now = std::chrono::steady_clock::now();
    if (!returns || !on_the_way) {
        cover_since_.reset();
        covered_.store(false, std::memory_order_relaxed);
        return false;
    }
    if (!cover_since_) cover_since_ = now;
    const auto shown_for = now - *cover_since_;
    // Longer than any way out of a battle takes. Should the game be stuck, the player has to see it.
    const bool covered = shown_for < 40s;
    covered_.store(covered, std::memory_order_relaxed);
    if (covered) {
        drawCover(coverText(), std::chrono::duration<float>(shown_for) / std::chrono::duration<float>(250ms),
                  local_vs_fonts_);
    }
    return covered;
}

std::string DebugOverlay::coverText() const {
    if (online_waiting_ && online_maker_ && after_duel_ != After::Training) {
        const bool next = online_maker_->state() != net::MatchMaker::State::Idle;
        return next ? std::format("{} is next.", online_maker_->partner().card.name) : "Back to the players...";
    }
    if (online_lobby_) {
        const std::shared_ptr<net::OnlineMatch> match = onlineMatch();
        if (const auto status = match ? match->status() : net::OnlineMatch::Status{}; status.phase == Phase::Ended) {
            return endReasonText(status.end_reason);
        }
    }
    return "Back to the fighters...";
}

std::array<std::string, 2> DebugOverlay::onlineNames() const {
    std::array<std::string, 2> names;
    names[static_cast<std::size_t>(online_lobby_->self())] = online_menu_->name();
    names[static_cast<std::size_t>(online_lobby_->other())] = online_maker_->partner().card.name;
    return names;
}

bool DebugOverlay::updateOnline() {
    if (!online_) return false;
    if (!online_lobby_) return updateOnlineMenu();
    const std::shared_ptr<net::OnlineMatch> match = onlineMatch();
    const net::OnlineMatch::Status status = match ? match->status() : net::OnlineMatch::Status{};
    if (!match || status.phase == Phase::Ended) {
        leaveOnlineLobby(endReasonText(status.end_reason));
        return true;
    }
    OnlineLobby& lobby = *online_lobby_;
    bool fits = true;
    while (const auto message = match->takeMessage()) fits = lobby.receive(*message) && fits;
    if (lobby.host() && lobby.page() == LobbyPage::Rules && lobby.compared() && lobby.differentFile().empty()) {
        if (const std::optional<OnlineFightSetup> recorded = setupFromText(recordedSetup())) {
            lobby.startAgain(*recorded);
        } else {
            lobby.setRules(onlineRules());
            lobby.setPage(LobbyPage::Fighters);
        }
    }
    fits = lobby.sync(*local_vs_, LocalVsModel::Clock::now()) && fits;
    while (auto message = lobby.nextMessage()) match->sendMessage(message->kind, std::move(message->bytes));
    if (!fits) {
        match->close(net::EndReason::GameDiffers);
        leaveOnlineLobby(endReasonText(net::EndReason::GameDiffers));
        return true;
    }
    if (const std::optional<OnlineFightSetup> setup = lobby.takeStart()) {
        startOnlineDuel(*setup);
        return true;
    }

    if (lobby.compared() && lobby.differentFile().empty() && !fighters_compared_) {
        // The connection and the other player's choices go on behind this page; no fight starts before both are ready.
        if (lobby.fighterDifferences().empty()) {
            fighters_compared_ = true;
        } else {
            const DialogButtons buttons = dialogButtons();
            for (const SelectAction action :
                 local_vs_inputs_[0].update(sampleSelectPads()[0], SelectInput::Clock::now())) {
                if (action == SelectAction::Back) {
                    leaveOnlineLobby(std::nullopt);
                    return true;
                }
                if (action != SelectAction::Accept) continue;
                fighters_compared_ = true;
                local_vs_inputs_ = {};  // this press is not one for the fighters behind the page
            }
            drawFighterDifferences(lobby.fighterDifferences(), {lobby.roster(), lobby.otherRoster()},
                                   online_maker_->partner().card.name, padButtonName(buttons.enter),
                                   padButtonName(buttons.back), local_vs_fonts_);
            return true;
        }
    }

    std::string wait;
    std::string_view note;
    if (!lobby.differentFile().empty()) {
        // Both sides find this out by themselves, so the connection stays until one of them has read it and leaves.
        wait = std::format("Not the same on both PCs: {}", lobby.differentFile());
        note = "Both PCs need the same version of the game, without mods that change its fights.";
    } else if (lobby.page() == LobbyPage::Rules) {
        wait = std::format("Connected. Waiting for {}...", online_maker_->partner().card.name);
        // Usually this page is gone at once.
        if (std::chrono::steady_clock::now() - online_lobby_since_ > 2s) note = "They may be leaving their training.";
    } else if (lobby.page() == LobbyPage::Fighters) {
        if (arte_select_) {
            arte_select_.reset();
            local_vs_inputs_ = {};
        }
        local_vs_status_ = lobby.otherPick() ? "" : "Waiting for the other player...";
        return false;
    } else {
        if (arte_select_ || openArteSelect(*local_vs_)) return false;
        wait = "Reading the artes from the game...";
    }
    const DialogButtons buttons = dialogButtons();
    for (const SelectAction action : local_vs_inputs_[0].update(sampleSelectPads()[0], SelectInput::Clock::now())) {
        if (action != SelectAction::Back) continue;
        leaveOnlineLobby(std::nullopt);
        return true;
    }
    drawOnlineWait(wait, note, padButtonName(buttons.back), local_vs_fonts_);
    return true;
}

void DebugOverlay::updateOnlineList() {
    const auto now = std::chrono::steady_clock::now();
    const auto [players, own, question] = online_finder_->withList(
            [](const net::PlayerList& list) { return std::tuple(list.players(), list.card(), list.question()); });
    online_menu_->setRows(onlineRows(players, own));
    // While this player waits for somebody's answer, the others have to wait too.
    const bool free = online_maker_->state() == net::MatchMaker::State::Idle;
    std::string asker;
    if (question) {
        const auto at = std::ranges::find(players, question->player, &net::PlayerList::Player::id);
        if (at != players.end()) asker = at->card.name;
    }
    const auto shown_before = online_menu_->question();
    online_menu_->setQuestion(free ? question : std::nullopt, asker, now);
    const auto& shown = online_menu_->question();
    if (shown && shown != shown_before) logInfo("ONLINE: {} asks this player ({})", asker, wishText(shown->wish));
    if (online_waiting_ && shown_before && !shown) {
        noteTraining(std::format("{} is not waiting for you any more", online_menu_->otherName()));
    }

    for (const net::PlayerList::Player& player : players) {
        const auto seen = std::ranges::find(online_seen_, player.id, &std::pair<std::uint64_t, std::string>::first);
        if (seen != online_seen_.end() && seen->second == player.card.name) continue;
        logInfo("ONLINE: {} is here ({})", player.card.name, wishText(player.card.wish));
        if (online_waiting_ && player.card.wish == own.wish) {
            noteTraining(std::format("{} is online now", player.card.name));
        }
        if (seen != online_seen_.end()) {
            seen->second = player.card.name;
        } else {
            online_seen_.emplace_back(player.id, player.card.name);
        }
    }
    std::erase_if(online_seen_, [&players](const std::pair<std::uint64_t, std::string>& seen) {
        const bool gone = std::ranges::find(players, seen.first, &net::PlayerList::Player::id) == players.end();
        if (gone) logInfo("ONLINE: {} left", seen.second);
        return gone;
    });

    if (const net::Relay* const relay = online_finder_->relay()) {
        using State = OnlineNetworkView::Relay;
        const net::Relay::View view = relay->view();
        const State state = view.connected ? State::Connected : view.tried ? State::OutOfReach : State::Connecting;
        if (state != online_network_.relay && state != State::Connecting) {
            logInfo("ONLINE: the relay is {}", view.connected ? "connected" : "out of reach");
        }
        online_network_.relay = state;
        online_network_.relay_opens_in = view.opens_in;
    }
    // Again and again, because the player may answer Windows' question or turn on the Wi-Fi while this page is open.
    if (players.empty() && !online_waiting_ && now - online_network_read_ > 1s) {
        online_network_read_ = now;
        const std::string hint = emptyListHint(online_network_);
        online_network_.time = std::chrono::duration_cast<std::chrono::seconds>(now - online_since_);
        if (!thisPcOnly()) {
            online_network_.firewall = net::firewallRule();
            online_network_.on_a_network = onANetwork();
        }
        if (const std::string next = emptyListHint(online_network_); next != hint) logInfo("ONLINE: {}", next);
    }
}

bool DebugOverlay::updateOnlineMaker() {
    using State = net::MatchMaker::State;
    const std::optional<net::MatchMaker::Failure> failure = online_maker_->update(std::chrono::steady_clock::now());
    const std::string& name = online_maker_->partner().card.name;
    if (failure) {
        closeOnlineMatch();
        const std::string text = failureText(*failure, name, online_maker_->error(), online_network_);
        logInfo("ONLINE: {}", text);
        online_menu_->showMessage(text);
        return false;
    }
    if (online_maker_->state() == State::Connecting && !online_menu_->connecting()) {
        online_menu_->waitForConnection(name);
        logInfo("ONLINE: connecting to {}", name);
    }
    // A player who still trains opens the lobby once that is over.
    if (online_maker_->state() != State::Connected || online_waiting_) return false;
    const std::shared_ptr<net::OnlineMatch> match = onlineMatch();
    logInfo("ONLINE: connected to {}", name);
    online_training_ = online_maker_->wish() == net::Wish::Training;
    online_training_rules_ = togetherTrainingRules();
    online_lobby_.emplace(match->status().role == Role::Host, online_identity_.content);
    online_lobby_since_ = std::chrono::steady_clock::now();
    fighters_compared_ = false;
    enterOnlineLobby();
    return true;
}

bool DebugOverlay::updateOnlineMenu() {
    if (!online_menu_) return false;
    appearOnline();
    if (online_maker_) {
        if (updateOnlineMaker()) return true;
        updateOnlineList();
    }
    // Either pad drives these pages.
    const auto now = SelectInput::Clock::now();
    const std::array<SelectSample, 2> samples = sampleSelectPads();
    for (std::uint32_t port = 0; port < 2; ++port) {
        for (const SelectAction action : local_vs_inputs_[port].update(samples[port], now)) {
            const std::optional<OnlineRequest> request = online_menu_->apply(action, now);
            if (request) doOnlineRequest(*request);
            if (!online_) return true;
        }
    }
    const DialogButtons buttons = dialogButtons();
    drawOnlineMenu(*online_menu_, online_network_, now, padButtonName(buttons.enter), padButtonName(buttons.back),
                   local_vs_fonts_);
    return true;
}

void DebugOverlay::trainWhileWaiting() {
    logInfo("ONLINE: training alone meanwhile");
    online_ = false;
    online_waiting_ = true;
    training_ = true;
    openLocalVsSelect();
}

void DebugOverlay::endWaiting() {
    online_waiting_ = false;
    online_question_open_ = false;
    training_ = false;
    online_ = true;
}

void DebugOverlay::updateOnlineWaiting() {
    if (!online_waiting_) return;
    appearOnline();
    if (!online_maker_) return;
    updateOnlineMaker();
    updateOnlineList();
}

bool DebugOverlay::updateQuestionPage(bool wanted) {
    const bool show = wanted && online_waiting_ && online_menu_ && online_menu_->question();
    if (show != online_question_open_) {
        logInfo("ONLINE: the question is {}", show ? "shown" : "put away");
        online_question_open_ = show;
        local_vs_inputs_ = {};  // what is held now belongs to the page before
    }
    if (!show) return false;
    const auto now = SelectInput::Clock::now();
    const std::array<SelectSample, 2> samples = sampleSelectPads();
    for (std::uint32_t port = 0; port < 2; ++port) {
        for (const SelectAction action : local_vs_inputs_[port].update(samples[port], now)) {
            const std::optional<OnlineRequest> request = online_menu_->apply(action, now);
            if (!request) continue;
            doOnlineRequest(*request);
            online_question_open_ = false;
            local_vs_inputs_ = {};
            if (request->kind == OnlineRequest::Kind::Yes) {
                // The other player waits, so the training ends here.
                if (local_vs_) {
                    closeLocalVs();
                    endWaiting();
                    openLocalVsSelect();
                } else {
                    cutMatchShort();
                }
            }
            return true;
        }
    }
    const DialogButtons buttons = dialogButtons();
    drawOnlineMenu(*online_menu_, online_network_, now, padButtonName(buttons.enter), padButtonName(buttons.back),
                   local_vs_fonts_);
    return true;
}

void DebugOverlay::doOnlineRequest(const OnlineRequest& request) {
    using Kind = OnlineRequest::Kind;
    const auto now = std::chrono::steady_clock::now();
    if (request.kind == Kind::Leave) {
        closeOnline();
        closeLocalVs();
        return;
    }
    if (request.kind == Kind::Train) {
        trainWhileWaiting();
        return;
    }
    if (request.kind == Kind::SetName) saveOnlineName(online_menu_->name());
    online_wish_ = online_menu_->wish();
    if (!online_maker_) return;  // the player's card is made from the menu later
    switch (request.kind) {
        case Kind::Ask:
            online_maker_->ask(request.player, now);
            logInfo("ONLINE: asking {} ({})", online_menu_->otherName(), wishText(online_wish_));
            break;
        case Kind::Stop:
            online_maker_->stop();
            closeOnlineMatch();
            logInfo("ONLINE: taken back");
            break;
        case Kind::Yes:
            online_maker_->sayYes(request.question, now);
            logInfo("ONLINE: yes, connecting to {}", online_menu_->otherName());
            break;
        case Kind::No:
            online_maker_->sayNo(request.question);
            logInfo("ONLINE: no to {}", online_menu_->otherName());
            break;
        case Kind::SetWish:
        case Kind::SetName:
            online_finder_->withList([this](net::PlayerList& list) {
                net::PlayerCard card = list.card();
                card.name = online_menu_->name();
                card.wish = online_menu_->wish();
                list.setCard(std::move(card));
            });
            break;
        case Kind::Train:
        case Kind::Leave: break;  // done above
    }
}

void DebugOverlay::startOnlineDuel(const OnlineFightSetup& setup) {
    rememberLoadouts();
    const TrainingRules own_rules = trainingRules();
    applyLocalVsRules(setup.rules);
    std::array<ArtePick, 2> artes{};
    for (std::size_t player = 0; player < artes.size(); ++player) {
        artes[player].character = setup.picks[player].character;
        artes[player].yuri = setup.picks[player].yuri;
        artes[player].guest = setup.picks[player].guest;
        artes[player].inputs = setup.picks[player].inputs;
        artes[player].slots = setup.artes[player];
    }
    std::optional<std::string> error;
    // The host's Versus build on both sides, from the same bytes.
    const std::vector<std::uint8_t>& packed =
            online_lobby_->hostBuild().empty() ? online_identity_.content.build.packed : online_lobby_->hostBuild();
    const std::optional<std::vector<std::uint8_t>> build = unpackBytes(packed, versusBuildSize());
    if (!versusMode() || !build || !local_vs_->setPicks(setup.picks) ||
        (setup.training && !trainingRulesFit(*setup.training))) {
        error = endReasonText(net::EndReason::GameDiffers);
    } else {
        error = applyLocalVsPicks(*local_vs_, *build);
    }
    if (error) {
        leaveOnlineLobby(error);
        return;
    }
    online_pick_ = setup.picks[static_cast<std::size_t>(online_lobby_->self())];
    artes_chosen_ = artes;
    writeChosenArtes();
    if (setup.training) {
        own_training_rules_ = own_rules;
        setTrainingRules(*setup.training);
    }
    // The F2 window's rules would hold on this PC only.
    pvp_visible_.store(false, std::memory_order_relaxed);
    const char* kind = setup.training ? "training" : "fight";
    logInfo("ONLINE: both sides start the {}: {} against {}", kind, pickName(setup.picks[0]), pickName(setup.picks[1]));
    describeFight(std::format("{} {} against {}\nseed 0x{:016x}\nbuild 0x{:016x}\nsetup {}", kind,
                              pickName(setup.picks[0]), pickName(setup.picks[1]), setup.seed,
                              online_lobby_->buildHash(), setupText(setup)));
    if (const std::shared_ptr<net::OnlineMatch> match = onlineMatch()) match->measure();
    startVersusDuel(setup.seed);
    closeLocalVs();
}

}  // namespace tox2
