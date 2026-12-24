#include "core/online_fight.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include "core/call_order_trace.h"
#include "core/log.h"
#include "core/match_rounds.h"
#include "core/state_hash.h"
#include "core/threads.h"
#include "core/training_options.h"
#include "input/pad_buttons.h"
#include "net/udp_socket.h"
#include "rsx/rsx_state.h"
#include "rsx/rsx_thread.h"

namespace tox2 {

namespace {

using net::EndReason;
using net::MatchSession;
using net::NetPad;
using net::OnlineMatch;
using Clock = std::chrono::steady_clock;

// Plays at random: walks, attacks, uses artes, guards and jumps. The same seed always plays the same, and 0 stands
// still.
class TestPlayer {
public:
    explicit TestPlayer(std::uint32_t seed) : random_(seed), stands_still_(seed == 0) {}

    NetPad next() {
        if (stands_still_) return {};
        if (ticks_left_ == 0) choose();
        --ticks_left_;
        return held_;
    }

private:
    std::uint32_t below(std::uint32_t limit) { return static_cast<std::uint32_t>(random_() % limit); }

    void push(std::uint32_t direction) {
        // Eight directions, clockwise from up. The game takes these as full pushes.
        constexpr std::array<std::array<std::uint8_t, 2>, 8> kDirections = {{{0x80, 0x00},
                                                                             {0xff, 0x00},
                                                                             {0xff, 0x80},
                                                                             {0xff, 0xff},
                                                                             {0x80, 0xff},
                                                                             {0x00, 0xff},
                                                                             {0x00, 0x80},
                                                                             {0x00, 0x00}}};
        held_.left_x = kDirections[direction][0];
        held_.left_y = kDirections[direction][1];
    }

    void choose() {
        const bool was_pressing = held_.buttons != 0;
        held_ = {};
        // A button has to come up before the next press counts.
        if (was_pressing) {
            ticks_left_ = 2 + below(8);
            return;
        }
        const std::uint32_t kind = below(100);
        if (kind < 40) {  // a normal attack, half of them with a direction
            held_.buttons = padButtonBit(PadButton::Circle);
            if (below(2) == 0) push(below(4) * 2);
            ticks_left_ = 2 + below(4);
        } else if (kind < 65) {  // an arte
            held_.buttons = padButtonBit(PadButton::Cross);
            if (below(4) != 0) push(below(4) * 2);
            if (below(4) == 0) held_.buttons |= padButtonBit(PadButton::R2);
            ticks_left_ = 2 + below(4);
        } else if (kind < 75) {  // guard, some of them as a step
            held_.buttons = padButtonBit(PadButton::Square);
            if (below(2) == 0) push(below(8));
            ticks_left_ = 5 + below(40);
        } else if (kind < 95) {  // a run
            push(below(8));
            ticks_left_ = 10 + below(50);
        } else {  // nothing
            ticks_left_ = 5 + below(30);
        }
    }

    std::mt19937 random_;
    bool stands_still_;
    NetPad held_;
    std::uint32_t ticks_left_ = 0;
};

// Changes the settings of a training session at random, about every two seconds.
class TestTrainer {
public:
    explicit TestTrainer(std::uint32_t seed) : random_(~seed) {}

    std::uint16_t next() {
        if (random_() % 120 != 0) return 0;
        if (random_() % 4 == 0) return packTrainingCommand({.kind = TrainingCommand::Kind::Reset});
        const auto option = static_cast<TrainingOption>(random_() % kSharedTrainingOptions);
        const bool up = random_() % 2 == 0;
        return packTrainingCommand({.kind = TrainingCommand::Kind::Step, .option = option, .up = up});
    }

private:
    std::mt19937 random_;
};

// Answers the question for a rematch, one pad per tick.
class TestAnswer {
public:
    void agree(std::uint32_t times) { left_ = times; }

    // Nothing while the question is not on the screen.
    std::optional<NetPad> next(bool asked) {
        if (!asked) {
            if (ticks_ != 0 && left_ != 0) --left_;
            ticks_ = 0;
            return std::nullopt;
        }
        // What was held in the fight has to come up first, and the answer starts on Yes.
        constexpr std::uint32_t kChoose = 40, kConfirm = 60, kHold = 4;
        const std::uint32_t tick = ticks_++;
        NetPad pad;
        if (left_ == 0 && tick >= kChoose && tick < kChoose + kHold) pad.left_x = 0xff;
        if (tick >= kConfirm && tick < kConfirm + kHold) pad.buttons = padButtonBit(PadButton::Cross);
        return pad;
    }

private:
    std::uint32_t left_ = 0;
    std::uint32_t ticks_ = 0;
};

// The pads of a test: made-up players, or the pads of an earlier fight's report.
struct TestPads {
    std::array<TestPlayer, 2> players;
    std::array<TestTrainer, 2> trainers;
    TestAnswer answer;
    std::optional<RecordedPads> recorded;
    std::string recorded_setup;

    // What `player` holds in `tick`. To be asked once per tick, in order.
    NetPad next(std::size_t player, std::uint32_t tick) {
        if (!recorded) {
            NetPad pad = players[player].next();
            if (pvpTrainingTogether()) pad.command = trainers[player].next();
            return pad;
        }
        const std::vector<NetPad>& pads = (*recorded)[player];
        return tick < pads.size() ? pads[tick] : NetPad{};
    }

    // The same for a player who also answers the question for a rematch.
    NetPad nextOrAnswer(std::size_t player, std::uint32_t tick) {
        if (!recorded) {
            if (const auto answered = answer.next(matchView().phase == MatchPhase::Prompt)) return *answered;
        }
        return next(player, tick);
    }
};

struct Connection {
    std::mutex mutex;
    std::shared_ptr<OnlineMatch> match;
    std::string about;  // the next fight, for its report
};

Connection& connection() {
    static Connection instance;
    return instance;
}

enum class Stage : std::uint8_t {
    Off,
    Loading,  // the fighters exist, the first frame is still to come
    Running,
    Leaving,  // the match is decided or cut short
};

struct OnlineFight {
    std::uint32_t wanted_delay = 0;
    std::optional<TestPads> test_pads;
    FightRecord record;

    std::atomic<Stage> stage{Stage::Off};
    std::atomic<int> own_player{-1};  // who this PC plays in an online fight
    // What the players hold in this tick, one packed NetPad each: the overlay reads them from its own thread.
    std::array<std::atomic<std::uint64_t>, 2> pads{};
    bool online = false;      // the other PC plays this fight too; no longer true once the connection ended
    bool run_ready = false;   // the other side reached the fight's first frame too
    std::uint32_t ticks = 0;  // since the fight's first frame
    std::uint64_t frame = 0;
    int fights = 0;  // since the program started, this one included

    std::uint32_t waits = 0;  // ticks whose pads were not there in time
    Clock::duration waited{};
    Clock::duration longest_wait{};

    bool rematch_asked = false;  // the question for a rematch was there in the last frame

    std::uint64_t paced_frame = 0;  // the last frame that waited for its moment
    std::uint64_t vblank = 0;       // the vertical blank it began with

    // At the last line about the progress
    Clock::time_point logged_at{};
    std::uint64_t logged_frame = 0;
    std::uint64_t logged_flips = 0;
};

OnlineFight& fight() {
    static OnlineFight instance;
    return instance;
}

int playerOf(const OnlineMatch& match) { return match.status().role == MatchSession::Role::Host ? 0 : 1; }

std::uint64_t packPad(const NetPad& pad) {
    return pad.buttons | (std::uint64_t{pad.left_x} << 16) | (std::uint64_t{pad.left_y} << 24) |
           (std::uint64_t{pad.right_x} << 32) | (std::uint64_t{pad.right_y} << 40);
}

NetPad unpackPad(std::uint64_t packed) {
    return {.buttons = static_cast<std::uint16_t>(packed),
            .left_x = static_cast<std::uint8_t>(packed >> 16),
            .left_y = static_cast<std::uint8_t>(packed >> 24),
            .right_x = static_cast<std::uint8_t>(packed >> 32),
            .right_y = static_cast<std::uint8_t>(packed >> 40)};
}

void setPads(OnlineFight& f, const std::array<NetPad, 2>& pads) {
    for (std::size_t player = 0; player < pads.size(); ++player) f.pads[player].store(packPad(pads[player]));
}

// The commands of a training session, between the game's thread and the overlay's.
struct TrainingMail {
    std::mutex mutex;
    std::deque<std::uint16_t> wanted;  // by this PC's player, not on the way yet
    std::vector<TrainingChange> changes;
};

TrainingMail& trainingMail() {
    static TrainingMail instance;
    return instance;
}

std::uint16_t nextWantedCommand() {
    TrainingMail& mail = trainingMail();
    const std::lock_guard lock(mail.mutex);
    if (mail.wanted.empty()) return 0;
    const std::uint16_t command = mail.wanted.front();
    mail.wanted.pop_front();
    return command;
}

// When the wait for the other player began, on Clock; 0 while there is none.
std::atomic<Clock::rep> g_waiting_since{0};
std::atomic<Clock::rep> g_last_wait_from{0};
std::atomic<Clock::rep> g_last_wait_until{0};

// A frame has a few milliseconds to spare and one that comes a little late is not seen, but from about two frames on a
// wait for the other player is a visible stutter.
constexpr std::chrono::milliseconds kVisibleLag{25};
// The last wait of that length, and when it was over.
std::atomic<Clock::rep> g_last_lag{0};
std::atomic<Clock::rep> g_last_lag_end{0};

// Someone else than the game's thread wants the report about the running fight.
enum class ReportWish : std::uint8_t { None, Wanted, Written };
std::atomic<ReportWish> g_report_wish{ReportWish::None};

std::string environmentText(const char* name) {
    const char* text = std::getenv(name);  // NOLINT(concurrency-mt-unsafe): only read, never set
    return text != nullptr ? text : "";
}

std::string_view reasonText(EndReason reason) {
    switch (reason) {
        case EndReason::None: return "no reason given";
        case EndReason::Left: return "the other player left";
        case EndReason::Lost: return "the connection was lost";
        case EndReason::VersionDiffers: return "the two games are different versions";
        case EndReason::GameDiffers: return "the two games use different data or rules";
        case EndReason::Busy: return "the host already has an opponent";
        case EndReason::Desync: return "the two games no longer show the same fight";
    }
    return "unknown";
}

double milliseconds(Clock::duration time) { return std::chrono::duration<double, std::milli>(time).count(); }

// Frames of the fight and pictures shown per second since the last call.
std::string speedText(OnlineFight& f) {
    const auto now = Clock::now();
    const std::uint64_t flips = rsxFlipCount();
    const double seconds = std::chrono::duration<double>(now - f.logged_at).count();
    std::string text =
            std::format("{:.1f} frames/s, {:.1f} pictures/s", static_cast<double>(f.frame - f.logged_frame) / seconds,
                        static_cast<double>(flips - f.logged_flips) / seconds);
    f.logged_at = now;
    f.logged_frame = f.frame;
    f.logged_flips = flips;
    return text;
}

std::string pingText(const MatchSession::Line& line) {
    return std::format("{:.0f} ms +- {:.0f} (99 % within {} ms, longest {} ms)", line.round_trip_ms, line.jitter_ms,
                       line.most_ms, line.longest_ms);
}

void logProgress(OnlineFight& f, const OnlineMatch::Status& status) {
    logInfo("ONLINE: frame {} tick {}: ping {}, delay {}, {} waits ({:.0f} ms, longest {:.0f} ms), "
            "{} frames compared, equal up to {}, packets {} out {} in, {}, {:+.1f} ms ahead, {:.1f} ms added",
            f.frame, f.ticks, pingText(status.line), status.delay, f.waits, milliseconds(f.waited),
            milliseconds(f.longest_wait), status.hashes_compared, status.last_equal_tick, status.packets_sent,
            status.packets_received, speedText(f), status.lead_ms.value_or(0.0f), status.added_ms);
}

// TOX2_TEST_ALL_VALUES=1: every fight of this window leaves a report of its own, with every value of every frame.
// Played twice from the same recording, the two show what one fight leaves behind for the next.
bool testWantsAllValues() {
    static const bool wanted = std::getenv("TOX2_TEST_ALL_VALUES") != nullptr;
    return wanted;
}

// Leaves a report about the fight beside the program. The report of a fight that differed stays, that of any other one
// makes room for the next.
void writeFightReport(const OnlineFight& f, bool differed) {
    if (f.record.empty()) return;
    const std::filesystem::path folder = "online-reports";
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    const int player = f.own_player.load() + 1;
    std::string name = std::format("last-match-p{}.txt", player);
    if (testWantsAllValues()) name = std::format("fight-{}-p{}.txt", f.fights, player);
    if (differed) {
        const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
        name = std::format("differed-{:%Y-%m-%d-%H%M%S}-utc-p{}.txt", now, player);
    }
    std::ofstream file(folder / name, std::ios::binary);
    file << f.record.text();
    if (file) logInfo("ONLINE: the report about this fight is online-reports/{}", name);
}

// Does what saveFightReport() asks for. That has to be the game's own thread, which writes the record too.
void writeWantedReport(const OnlineFight& f) {
    if (g_report_wish.load() != ReportWish::Wanted) return;
    if (f.online) writeFightReport(f, false);
    g_report_wish.store(ReportWish::Written);
}

// Waits with the guest lock released until `ready` holds, and returns how long that took. The match itself gives up on
// a silent opponent, and `ready` is true for a match that is over.
template <class Ready>
Clock::duration waitForOpponent(OnlineMatch& match, Ready ready) {
    if (ready()) return {};
    // The fight's own code calls this without the kernel lock, which the wait has to hold and gives up meanwhile.
    const KernelSection kernel;
    OnlineFight& f = fight();
    const auto start = Clock::now();
    g_last_wait_from.store(start.time_since_epoch().count());
    g_waiting_since.store(start.time_since_epoch().count());
    // A signal can come between the check and the wait, so the wait looks again after a moment.
    constexpr std::chrono::milliseconds kLookAgain{2};
    while (!blockingWait(match.arrived(), ready, "online match", kLookAgain)) {
        // A player whose opponent has gone silent may close the window before the match gives up.
        writeWantedReport(f);
    }
    const auto end = Clock::now();
    g_last_wait_until.store(end.time_since_epoch().count());
    g_waiting_since.store(0);
    const auto took = end - start;
    ++f.waits;
    f.waited += took;
    f.longest_wait = std::max(f.longest_wait, took);
    return took;
}

// Remembers a wait for the line about the connection.
void noteLag(Clock::duration took) {
    if (took < kVisibleLag) return;
    g_last_lag.store(took.count());
    g_last_lag_end.store(Clock::now().time_since_epoch().count());
}

void readRecordedFight(const std::string& path, TestPads& pads) {
    std::ifstream file(path, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(file), {}};
    pads.recorded = padsOfRecord(text);
    if (!pads.recorded) {
        logError("ONLINE: {} is not a report about a fight", path);
        return;
    }
    pads.recorded_setup = lineOfRecord(text, "setup");
    logInfo("ONLINE: playing the {} ticks of {} again", (*pads.recorded)[0].size(), path);
}

// Carries out what the two players changed with their pads of this tick, player 1 first.
void carryOutCommands(const OnlineFight& f, const std::array<NetPad, 2>& pads) {
    if (!pvpTrainingTogether()) return;
    bool leave = false;
    for (std::size_t player = 0; player < pads.size(); ++player) {
        const std::optional<TrainingCommand> command = unpackTrainingCommand(pads[player].command);
        if (!command) continue;
        std::string text;
        switch (command->kind) {
            case TrainingCommand::Kind::Step:
                stepTrainingChoice(command->option, command->up);
                text = std::format("{}: {}", trainingOptionName(command->option), trainingChoiceText(command->option));
                break;
            case TrainingCommand::Kind::Reset:
                resetTraining();
                text = "Reset";
                break;
            case TrainingCommand::Kind::Leave:
                leave = true;
                text = "Change fighters";
                break;
        }
        logInfo("TRAINING: frame {}, player {}: {}", f.frame, player + 1, text);
        // Nobody reads them while nothing is drawn, and a notice is worth something only right away.
        constexpr std::size_t kMostChanges = 32;
        TrainingMail& mail = trainingMail();
        const std::lock_guard lock(mail.mutex);
        if (mail.changes.size() < kMostChanges) mail.changes.push_back({.player = player, .text = std::move(text)});
    }
    if (!leave) return;
    cutMatchShort();
    noteMatchDecided();
}

// Ends the match when the two fights differ, and notices when it has ended.
void checkMatch(OnlineFight& f, OnlineMatch& match) {
    OnlineMatch::Status status = match.status();
    if (status.desync_tick && status.phase != MatchSession::Phase::Ended) {
        if (*status.desync_tick == 0) {
            logError("ONLINE: the two games start the fight from different states");
        } else {
            logError("ONLINE: the two fights differ from battle frame {} on (equal up to {})", *status.desync_tick,
                     status.last_equal_tick);
        }
        match.close(EndReason::Desync);
        status = match.status();
    }
    if (status.phase != MatchSession::Phase::Ended) return;
    f.online = false;
    if (status.end_reason == EndReason::Desync) writeKeptCalls();
    logProgress(f, status);
    logWarn("ONLINE: match over at battle frame {}: {}", f.frame, reasonText(status.end_reason));
    writeFightReport(f, status.end_reason == EndReason::Desync);
    // Without rules of a match (test runs) this side plays on alone.
    if (matchView().phase == MatchPhase::Off) return;
    cutMatchShort();
    noteMatchDecided();
}

}  // namespace

std::shared_ptr<OnlineMatch> openOnlineMatch(OnlineMatch::Options options, std::string& error) {
    closeOnlineMatch();  // it may hold the same port
    if (const std::string line = environmentText("TOX2_NET_LINE"); !line.empty()) {
        const auto settings = net::parseLineSettings(line);
        if (!settings) {
            error = std::format("TOX2_NET_LINE={} is not understood", line);
            return nullptr;
        }
        options.line = *settings;
    }
    std::shared_ptr<OnlineMatch> match = OnlineMatch::start(options, error);
    Connection& c = connection();
    const std::lock_guard lock(c.mutex);
    c.match = match;
    return match;
}

void describeFight(std::string about) {
    Connection& c = connection();
    const std::lock_guard lock(c.mutex);
    c.about = std::move(about);
}

std::string recordedSetup() {
    const OnlineFight& f = fight();
    return f.test_pads ? f.test_pads->recorded_setup : std::string();  // set before any other thread starts
}

std::shared_ptr<OnlineMatch> onlineMatch() {
    Connection& c = connection();
    const std::lock_guard lock(c.mutex);
    return c.match;
}

void closeOnlineMatch() {
    std::shared_ptr<OnlineMatch> match;
    {
        Connection& c = connection();
        const std::lock_guard lock(c.mutex);
        match = std::exchange(c.match, nullptr);
    }
    // The game's thread may still hold it for a moment, so the other side is told here and not by the destructor.
    if (match) match->close(EndReason::Left);
}

void startOnlineFromEnvironment() {
    OnlineFight& f = fight();
    if (const std::string text = environmentText("TOX2_TEST_PADS"); !text.empty()) {
        const std::size_t comma = text.find(',');
        const auto first = static_cast<std::uint32_t>(std::strtoul(text.c_str(), nullptr, 10));
        const auto second = comma == std::string::npos
                                    ? first + 1
                                    : static_cast<std::uint32_t>(std::strtoul(text.c_str() + comma + 1, nullptr, 10));
        f.test_pads = {.players = {TestPlayer(first), TestPlayer(second)},
                       .trainers = {TestTrainer(first), TestTrainer(second)},
                       .answer = {},
                       .recorded = {},
                       .recorded_setup = {}};
        logInfo("ONLINE: made-up players {} and {}", first, second);
        const std::string rematches = environmentText("TOX2_TEST_REMATCH");
        f.test_pads->answer.agree(static_cast<std::uint32_t>(std::strtoul(rematches.c_str(), nullptr, 10)));
        if (text.front() == '@') readRecordedFight(text.substr(1), *f.test_pads);
    }
    f.wanted_delay = static_cast<std::uint32_t>(std::strtoul(environmentText("TOX2_NET_DELAY").c_str(), nullptr, 10));

    const std::string host = environmentText("TOX2_NET_HOST");
    const std::string join = environmentText("TOX2_NET_JOIN");
    if (host.empty() && join.empty()) return;
    constexpr std::uint32_t kThisPc = 0x7f000001u;  // 127.0.0.1
    OnlineMatch::Options options;
    options.delay = f.wanted_delay;
    if (!host.empty()) {
        const auto address = net::parseAddress(host, kThisPc);
        if (!address) {
            logError("ONLINE: TOX2_NET_HOST is not an address");
            return;
        }
        options.role = MatchSession::Role::Host;
        options.own = *address;
    } else {
        const auto address = net::parseAddress(join, kThisPc);
        if (!address) {
            logError("ONLINE: TOX2_NET_JOIN is not an address");
            return;
        }
        options.role = MatchSession::Role::Guest;
        options.opponent = *address;
        // A socket for this PC only cannot reach another one, and one for all networks makes the firewall ask.
        options.own = {.host = address->host == kThisPc ? kThisPc : 0u, .port = 0};
    }
    std::string error;
    const std::shared_ptr<OnlineMatch> match = openOnlineMatch(options, error);
    if (!match) {
        logError("ONLINE: no match: {}", error);
        return;
    }
    logInfo("ONLINE: {}", host.empty() ? "joining as player 2" : "waiting for player 2");
}

void noteFightLoading() {
    OnlineFight& f = fight();
    const std::shared_ptr<OnlineMatch> match = onlineMatch();
    f.online = match != nullptr;
    f.own_player.store(match ? playerOf(*match) : -1);
    f.frame = 0;
    if (!f.online && !f.test_pads) return;
    {
        Connection& c = connection();
        const std::lock_guard lock(c.mutex);
        f.record.begin(c.about);
    }
    f.record.keepAllValues(testWantsAllValues());
    ++f.fights;
    {
        TrainingMail& mail = trainingMail();
        const std::lock_guard lock(mail.mutex);
        mail.wanted.clear();
        mail.changes.clear();
    }
    setPads(f, {});
    f.stage.store(Stage::Loading);
    logInfo("ONLINE: the fight loads, both pads are released");
}

void waitForFightStart(std::uint32_t updates) {
    const std::shared_ptr<OnlineMatch> match = fight().online ? onlineMatch() : nullptr;
    if (!match) return;
    match->noteLoaded(updates);
    const auto start = Clock::now();
    waitForOpponent(*match, [&match] { return match->loadedReady(); });
    logInfo("ONLINE: loaded after {} updates, the other side after {}, waited {:.0f} ms for it", updates,
            match->peerLoaded().value_or(0), milliseconds(Clock::now() - start));
}

void noteFightFrame(FightFrame state) {
    OnlineFight& f = fight();
    if (f.stage.load() == Stage::Off || f.stage.load() == Stage::Leaving) return;
    const std::uint64_t frame = state.number;
    const std::uint64_t hash = state.hash;
    f.frame = frame;
    f.record.noteFrame(std::move(state), frame == 1 ? 0u : f.ticks);
    // The match is decided once the question for a rematch comes. Nobody has to answer it for the report: a player may
    // just as well close the window.
    const bool asked = matchView().phase == MatchPhase::Prompt;
    if (f.online && asked && !f.rematch_asked) writeFightReport(f, false);
    f.rematch_asked = asked;
    writeWantedReport(f);
    const std::shared_ptr<OnlineMatch> match = f.online ? onlineMatch() : nullptr;
    // The number of pad reads belongs to the state: a side that read once more is one press ahead.
    const std::uint64_t mixed = (hash ^ f.ticks) * 0x100000001b3ull;
    if (frame == 1) {
        f.stage.store(Stage::Running);
        f.ticks = 0;
        f.run_ready = false;
        f.waits = 0;
        f.waited = {};
        f.longest_wait = {};
        speedText(f);  // counts from here
        const std::uint64_t start_hash = hash * 0x100000001b3ull;
        logInfo("ONLINE: the fight starts, state {:016x}", start_hash);
        if (match) match->beginRun(start_hash);
        return;
    }
    if (!match) return;
    match->addHash(static_cast<std::uint32_t>(frame), mixed);
    checkMatch(f, *match);
    if (f.online && frame % 600 == 0) logProgress(f, match->status());
}

void noteMatchDecided() {
    OnlineFight& f = fight();
    if (f.stage.load() == Stage::Off || f.stage.load() == Stage::Leaving) return;
    setPads(f, {});
    f.stage.store(Stage::Leaving);
    logInfo("ONLINE: the match is over at battle frame {}, this side leaves the battle by itself", f.frame);
    const FightFiles files = fightFiles();
    logInfo("ONLINE: {} files were first needed in the fight; {} updates waited for them, {:.0f} ms together, longest "
            "{:.0f} ms, {} given up",
            files.files, files.updates, files.total_ms, files.longest_ms, files.given_up);
    if (f.online) writeFightReport(f, false);
}

void noteFightOver() { fight().stage.store(Stage::Off); }

void saveFightReport() {
    if (fight().stage.load() != Stage::Running) return;
    g_report_wish.store(ReportWish::Wanted);
    const auto start = Clock::now();
    constexpr std::chrono::milliseconds kLongest{500};
    while (g_report_wish.load() != ReportWish::Written && Clock::now() - start < kLongest) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

bool fightPadsActive() { return fight().stage.load() != Stage::Off; }

void paceFightFrame() {
    static const bool unpaced = environmentText("TOX2_FIGHT_PACE") == "off";
    if (unpaced || !fixedFight()) return;
    OnlineFight& f = fight();
    const std::uint64_t frame = stateHashBattleFrame();
    if (frame == 0 || frame == f.paced_frame) return;  // the game can read the pads more than once per frame
    f.paced_frame = frame;
    // A frame that comes late does not make the next ones shorter, so a hitch is not followed by a rush.
    const KernelSection kernel;
    constexpr std::chrono::milliseconds kLongest{50};  // the graphics thread can be busy, and the fight goes on then
    const std::uint64_t last = f.vblank;
    blockingWait(rsxVblanked(), [last] { return rsxState().vblank_count != last; }, "the fight's next frame", kLongest);
    f.vblank = rsxState().vblank_count;
}

void advanceFightPads(const NetPad& own) {
    OnlineFight& f = fight();
    if (f.stage.load() != Stage::Running) return;
    const int self = f.own_player.load();
    if (self < 0) {
        // The made-up players on one PC: the same presses in the same ticks as online with this input delay.
        const bool delayed = f.ticks < std::max(f.wanted_delay, net::kMinDelay);
        std::array<NetPad, 2> pads{};
        for (std::size_t player = 0; player < pads.size() && !delayed; ++player) {
            pads[player] = f.test_pads->next(player, f.ticks);
        }
        setPads(f, pads);
        f.record.notePads(pads);
        ++f.ticks;
        carryOutCommands(f, pads);
        return;
    }
    const std::shared_ptr<OnlineMatch> match = f.online ? onlineMatch() : nullptr;
    if (match && !f.run_ready) {
        waitForOpponent(*match, [&match] { return match->runReady(); });
        f.run_ready = true;
        checkMatch(f, *match);
        if (f.online) {
            const OnlineMatch::Status status = match->status();
            logInfo("ONLINE: both sides are ready after {:.0f} ms: ping {}, input delay {} frames",
                    milliseconds(f.waited), pingText(status.delay_from), status.delay);
            f.waits = 0;
            f.waited = {};
            f.longest_wait = {};
        }
    }
    NetPad mine = own;
    // A pad counts `delay` ticks after it was read, and a report has it in the tick in which it counted.
    if (f.test_pads) mine = f.test_pads->nextOrAnswer(self, f.ticks + (match ? match->status().delay : 0u));
    if (mine.command == 0 && pvpTrainingTogether()) mine.command = nextWantedCommand();
    if (match && f.online) {
        match->addLocalPad(mine);
        // Moves the pictures along with the frames, so that a frame still has the same time to be drawn.
        if (const auto extra = match->nextFrameExtra(); extra.count() > 0) delayRsxVblank(extra);
        noteLag(waitForOpponent(*match, [&match] { return match->padsReady(); }));
        if (const auto pads = match->takePads()) {
            setPads(f, *pads);
            f.record.notePads(*pads);
            ++f.ticks;
            carryOutCommands(f, *pads);
            return;
        }
        checkMatch(f, *match);
    }
    if (f.stage.load() != Stage::Running) return;  // the match was cut short
    std::array<NetPad, 2> alone{};
    alone[self] = mine;
    setPads(f, alone);
    ++f.ticks;
}

NetPad fightPad(std::size_t player) { return player < 2 ? unpackPad(fight().pads[player].load()) : NetPad{}; }

std::optional<std::size_t> onlinePlayer() {
    const int player = fight().own_player.load();
    if (player < 0 || !fightPadsActive()) return std::nullopt;
    return static_cast<std::size_t>(player);
}

bool onlineDuelRuns() { return pvpLocalVsDuel() && onlineMatch() != nullptr; }

void sendTrainingCommand(const TrainingCommand& command) {
    TrainingMail& mail = trainingMail();
    const std::lock_guard lock(mail.mutex);
    mail.wanted.push_back(packTrainingCommand(command));
}

std::vector<TrainingChange> takeTrainingChanges() {
    TrainingMail& mail = trainingMail();
    const std::lock_guard lock(mail.mutex);
    return std::exchange(mail.changes, {});
}

std::chrono::milliseconds waitingForOpponent() {
    const Clock::rep since = g_waiting_since.load();
    if (since == 0) return {};
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch() -
                                                                 Clock::duration(since));
}

std::optional<ConnectionView> connectionView() {
    if (!onlinePlayer()) return std::nullopt;
    const std::shared_ptr<OnlineMatch> match = onlineMatch();
    if (!match) return std::nullopt;
    const OnlineMatch::Status status = match->status();
    if (status.phase != MatchSession::Phase::Connected || !status.run_started) return std::nullopt;
    ConnectionView view{.ping_ms = std::nullopt, .delay = status.delay};
    if (status.line.measured) view.ping_ms = status.line.round_trip_ms;
    constexpr std::chrono::milliseconds kShownFor{2500};
    const Clock::time_point lag_end{Clock::duration(g_last_lag_end.load())};
    if (Clock::now() - lag_end < kShownFor) {
        view.lag = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::duration(g_last_lag.load()));
    }
    if (const std::chrono::milliseconds waiting = waitingForOpponent(); waiting >= kVisibleLag) view.lag = waiting;
    return view;
}

OpponentWait lastWaitForOpponent() {
    const auto at = [](Clock::rep count) { return Clock::time_point(Clock::duration(count)); };
    const Clock::rep since = g_waiting_since.load();
    if (since != 0) return {.from = at(since), .until = Clock::now()};
    return {.from = at(g_last_wait_from.load()), .until = at(g_last_wait_until.load())};
}

}  // namespace tox2
