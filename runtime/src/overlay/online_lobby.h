#pragma once

// What the two players of an online match settle before each fight: the rules, their fighters and their artes.
//
// Each player picks on their own PC and sees the other one's choices as they are made. The host is player 1 and leads:
// it sets the rules, says which page both are on, and starts the fight with everything both games have to use. So both
// games start from the same choices, whatever message was still on its way.
//
// There is no socket and no screen here: net/online_match.h carries the messages, the overlay draws the pages.

#include <array>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/training_options.h"
#include "net/match_session.h"
#include "overlay/local_vs_model.h"

namespace tox2 {

enum class LobbyPage : std::uint8_t { Rules, Fighters, Artes };
inline constexpr std::size_t kLobbyPageCount = 3;

// What this PC has beside the program. Both sides list the same files in the same order.
struct OnlineContent {
    struct File {
        std::string name;
        std::uint64_t hash = 0;  // a number that stands for its contents
    };
    // The Versus build (makeVersusBuild()), packed. The same program makes the same one on every PC; should they
    // differ all the same, both play with the host's.
    struct Build {
        std::uint64_t hash = 0;
        std::vector<std::uint8_t> packed;
    };
    std::vector<File> files;  // the ones a fight depends on: both PCs need the same
    Build build;
    CostumeCatalog costumes;  // only those both have are offered: the game quits when a costume's DLC is missing
    std::uint64_t yuri = 0;   // his files, 0 without them; he is offered when both have the same
    // Everybody this PC has beside the game's own fighters.
    struct Fighter {
        std::uint32_t id = 0;  // a number that stands for their id
        std::string name;
        std::uint64_t hash = 0;  // their files
    };
    std::vector<Fighter> fighters;
    std::string roster;  // the Roster Sync ID, empty without fighter files
};

// Somebody who is not the same on both PCs, and so cannot be picked.
struct FighterDifference {
    enum class Kind : std::uint8_t { Other, OnlyHere, OnlyThere };  // Other: both have them, from different files
    std::string name;
    Kind kind = Kind::Other;
    bool operator==(const FighterDifference&) const = default;
};

// Everything a fight is started with, the same on both sides.
struct OnlineFightSetup {
    LocalVsRuleValues rules;
    std::array<PlayerPick, 2> picks;
    std::array<ArteSets, 2> artes{};
    std::uint64_t seed = 0;  // the fight's random numbers follow from it; the host draws a new one for every fight
    std::optional<TrainingRules> training{};  // the two train together, with these settings to begin with
};

// The setup in one line of hexadecimal digits, for the report about the fight.
std::string setupText(const OnlineFightSetup& setup);
// The setup such a line stands for; nothing when it is not one.
std::optional<OnlineFightSetup> setupFromText(std::string_view text);

class OnlineLobby {
public:
    using Message = net::MatchSession::Message;

    explicit OnlineLobby(bool host, OnlineContent content = {}) : host_(host), content_(std::move(content)) {}

    bool host() const { return host_; }
    // This PC's player and the other one: 0 or 1.
    int self() const { return host_ ? 0 : 1; }
    int other() const { return host_ ? 1 : 0; }

    // Opens the lobby for the next fight: nothing the other side said about the last one counts any more. Both sides
    // call it once per fight. The one that comes back first keeps the page to itself until the other one is there too.
    void open();

    // The host says these, the guest follows them. Nothing is sent when nothing changed.
    void setPage(LobbyPage page);
    void setRules(const LocalVsRuleValues& rules);
    // Makes the next fight a training session (nothing: a match). Both players know that before they connect, and the
    // host's settings count.
    void setTraining(const std::optional<TrainingRules>& training) { training_ = training; }
    // This PC's player has chosen their artes, or chooses again (nothing).
    void setArtes(const std::optional<ArteSets>& artes);

    // Keeps the fighter select this PC shows in step with the other side's; called every frame. The host's also leads
    // from page to page and starts the fight once both have chosen everything. False when the other side picked
    // something this PC does not have.
    bool sync(LocalVsModel& select, LocalVsModel::Clock::time_point now);
    // A player went back from the artes: both return to the fighters, nobody is ready.
    void backToFighters(LocalVsModel& select);
    // Starts a fight with a setup from before, without asking the players. The host's, once compared().
    void startAgain(const OnlineFightSetup& setup);

    // Takes in what the other side sent. False when it makes no sense, which means that the two games do not fit
    // together.
    bool receive(const Message& message);
    // The next message for the other side.
    std::optional<Message> nextMessage();

    // Whether the other side has said what it has. The host leaves the first page only after that.
    bool compared() const { return compared_; }
    // The first file that is not the same on both PCs; empty when all are.
    const std::string& differentFile() const { return different_file_; }
    // The fighters that are not the same on both PCs, once compared(); empty when all are.
    const std::vector<FighterDifference>& fighterDifferences() const { return fighter_differences_; }
    const std::string& roster() const { return content_.roster; }
    const std::string& otherRoster() const { return other_roster_; }
    // The host's Versus build, packed, when this PC has another one; empty when it plays with its own.
    const std::vector<std::uint8_t>& hostBuild() const { return host_build_; }
    // The one both play with.
    std::uint64_t buildHash() const { return build_hash_; }
    // Offers in `select` only what both PCs have.
    void limitChoices(LocalVsModel& select) const;

    LobbyPage page() const { return page_; }
    const LocalVsRuleValues& rules() const { return rules_; }
    // Nothing until the other player has opened the lobby for this fight.
    const std::optional<PlayerPick>& otherPick() const { return other_pick_; }
    const std::optional<ArteSets>& otherArtes() const { return other_artes_; }
    // The setup of the fight both games start now, once.
    std::optional<OnlineFightSetup> takeStart();

private:
    void send(std::uint8_t kind, const std::vector<std::uint8_t>& content);
    bool take(const Message& message);
    void sendFighters();
    void sendContent();
    void compareFighters(const std::vector<OnlineContent::Fighter>& others);
    void sendBuild();
    void compareContent(const std::vector<std::uint64_t>& hashes, std::uint64_t yuri,
                        const std::vector<std::vector<std::uint32_t>>& costumes);
    void setPick(const PlayerPick& pick);
    void start(const OnlineFightSetup& setup);

    bool host_;
    OnlineContent content_;  // after compared(): only what both have
    bool compared_ = false;
    bool compared_new_ = false;  // this PC's fighter select does not know it yet
    std::string different_file_;
    std::vector<FighterDifference> fighter_differences_;
    std::string other_roster_;
    std::uint64_t build_hash_ = 0;
    // Comes in pieces, before the host leaves the first page.
    std::vector<std::uint8_t> host_build_;
    std::uint16_t fight_ = 0;  // which fight the lobby is open for; travels with every message
    LobbyPage page_ = LobbyPage::Rules;
    LocalVsRuleValues rules_;
    std::optional<TrainingRules> training_;
    std::optional<PlayerPick> own_pick_;
    std::optional<ArteSets> own_artes_;
    std::optional<PlayerPick> other_pick_;
    bool other_pick_new_ = false;              // not on this PC's fighter select yet
    LobbyPage shown_page_ = LobbyPage::Rules;  // the page of the last sync()
    std::optional<ArteSets> other_artes_;
    bool started_ = false;
    std::optional<OnlineFightSetup> start_;
    std::deque<Message> outgoing_;
    std::deque<Message> early_;  // about the next fight, which this side has not opened yet
};

}  // namespace tox2
