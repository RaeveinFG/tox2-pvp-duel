#include "overlay/online_lobby.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdlib>
#include <format>
#include <iterator>
#include <random>
#include <span>
#include <utility>
#include <vector>

namespace tox2 {
namespace {

using Bytes = std::vector<std::uint8_t>;

constexpr std::size_t kMostFiles = 32;
// A message has room for 700 bytes.
constexpr std::size_t kBuildPiece = 600;
constexpr std::size_t kMostBuildBytes = 256 * 1024;
// About a fight that this side has not opened yet: the other player's picks while they wait there.
constexpr std::size_t kMostEarlyMessages = 1024;

constexpr std::uint8_t kPageMessage = net::MatchSession::kFirstFreeMessage;
constexpr std::uint8_t kRulesMessage = kPageMessage + 1;
constexpr std::uint8_t kPickMessage = kPageMessage + 2;
constexpr std::uint8_t kArtesMessage = kPageMessage + 3;
constexpr std::uint8_t kStartMessage = kPageMessage + 4;
constexpr std::uint8_t kContentMessage = kPageMessage + 5;
constexpr std::uint8_t kBuildMessage = kPageMessage + 6;
constexpr std::uint8_t kFightersMessage = kPageMessage + 7;

// So that all of them fit into one message.
constexpr std::size_t kMostFighters = 16;
constexpr std::size_t kLongestText = 25;

// Numbers travel with the low byte first, whatever PC sends them.
class Writer {
public:
    template <typename Value>
    void put(Value value, std::size_t size) {
        const auto number = static_cast<std::uint32_t>(value);
        for (std::size_t i = 0; i < size; ++i) bytes_.push_back(static_cast<std::uint8_t>(number >> (8 * i)));
    }
    void putHash(std::uint64_t hash) {
        put(hash & 0xffffffffu, 4);
        put(hash >> 32, 4);
    }
    void putText(std::string_view text) {
        text = text.substr(0, kLongestText - 1);
        put(text.size(), 1);
        bytes_.insert(bytes_.end(), text.begin(), text.end());
    }
    Bytes take() { return std::move(bytes_); }

private:
    Bytes bytes_;
};

// Reads what a Writer wrote. A message that is too short or holds a value out of range leaves good() false.
class Reader {
public:
    explicit Reader(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}

    std::uint32_t get(std::size_t size) {
        if (bytes_.size() - at_ < size) {
            good_ = false;
            return 0;
        }
        std::uint32_t value = 0;
        for (std::size_t i = 0; i < size; ++i) value |= static_cast<std::uint32_t>(bytes_[at_ + i]) << (8 * i);
        at_ += size;
        return value;
    }
    std::uint64_t getHash() {
        const std::uint64_t low = get(4);
        return low | (static_cast<std::uint64_t>(get(4)) << 32);
    }
    // A number from 0 up to `count`, not included.
    std::uint32_t getBelow(std::size_t count, std::size_t size = 1) {
        const std::uint32_t value = get(size);
        if (value < count) return value;
        good_ = false;
        return 0;
    }
    // For the screen: a letter that the fonts may not have, or that is none, becomes a question mark.
    std::string getText() {
        std::string text;
        for (std::size_t left = getBelow(kLongestText); left > 0; --left) {
            const std::uint32_t letter = get(1);
            text += letter >= 0x20 && letter < 0x7f ? static_cast<char>(letter) : '?';
        }
        return text;
    }
    // Everything that is left.
    std::span<const std::uint8_t> rest() { return bytes_.subspan(std::exchange(at_, bytes_.size())); }
    bool atEnd() const { return at_ == bytes_.size(); }
    bool good() const { return good_; }
    bool finished() const { return good_ && at_ == bytes_.size(); }

private:
    std::span<const std::uint8_t> bytes_;
    std::size_t at_ = 0;
    bool good_ = true;
};

void putRules(Writer& out, const LocalVsRuleValues& rules) {
    out.put(rules.rounds_to_win, 1);
    out.put(rules.even_stats, 1);
    out.put(rules.hp_percent, 2);
    out.put(rules.damage_percent, 2);
    out.put(rules.infinite_tp, 1);
    out.put(rules.ac_limit, 1);
}

LocalVsRuleValues getRules(Reader& in) {
    constexpr std::uint32_t kMostRounds = 100;
    constexpr std::uint32_t kMostPercent = 1001;
    LocalVsRuleValues rules;
    rules.rounds_to_win = in.getBelow(kMostRounds);
    rules.even_stats = in.getBelow(2) != 0;
    rules.hp_percent = in.getBelow(kMostPercent, 2);
    rules.damage_percent = in.getBelow(kMostPercent, 2);
    rules.infinite_tp = in.getBelow(2) != 0;
    rules.ac_limit = in.getBelow(2) != 0;
    return rules;
}

void putPick(Writer& out, const PlayerPick& pick) {
    out.put(pick.character, 1);
    out.put(pick.yuri, 1);
    out.put(pick.level_index, 1);
    out.put(pick.version, 1);
    out.put(pick.skin_index, 2);
    out.put(pick.costume_index, 2);
    out.put(pick.control, 1);
    out.put(pick.inputs, 1);
    out.put(pick.row, 1);
    out.put(pick.ready, 1);
}

PlayerPick getPick(Reader& in) {
    PlayerPick pick;
    pick.character = in.getBelow(kLastCharacter + 1);
    if (pick.character < kFirstCharacter) in.getBelow(0);  // no such fighter
    pick.yuri = in.getBelow(2) != 0;
    pick.level_index = in.getBelow(kLocalVsLevels.size());
    pick.version = static_cast<CharacterVersion>(in.getBelow(kCharacterVersionCount));
    // Whether these are on this PC's lists is for the fighter select to say.
    pick.skin_index = in.get(2);
    pick.costume_index = in.get(2);
    pick.control = static_cast<ControlMode>(in.getBelow(kControlModeCount));
    pick.inputs = static_cast<InputStyle>(in.getBelow(kInputStyleCount));
    pick.row = static_cast<SelectRow>(in.getBelow(static_cast<std::size_t>(SelectRow::Ready) + 1));
    pick.ready = in.getBelow(2) != 0;
    return pick;
}

void putArtes(Writer& out, const ArteSets& artes) {
    for (const auto& set : artes) {
        for (const std::uint16_t arte : set) out.put(arte, 2);
    }
}

std::vector<std::uint8_t> packSetup(const OnlineFightSetup& setup) {
    Writer out;
    putRules(out, setup.rules);
    for (const PlayerPick& pick : setup.picks) putPick(out, pick);
    for (const ArteSets& artes : setup.artes) putArtes(out, artes);
    out.putHash(setup.seed);
    // Only a training session has more, so the setups in older reports can still be read.
    if (setup.training) {
        for (const std::uint8_t choice : *setup.training) out.put(choice, 1);
    }
    return out.take();
}

// TOX2_ONLINE_SEED=NUMBER on the host, for tests: the same one for every fight.
std::uint64_t newFightSeed() {
    if (const char* text = std::getenv("TOX2_ONLINE_SEED")) {  // NOLINT(concurrency-mt-unsafe): only read, never set
        return std::strtoull(text, nullptr, 0);
    }
    std::random_device random;
    return (std::uint64_t{random()} << 32) | random();
}

ArteSets getArtes(Reader& in) {
    ArteSets artes{};
    for (auto& set : artes) {
        for (std::uint16_t& arte : set) arte = static_cast<std::uint16_t>(in.get(2));
    }
    return artes;
}

OnlineFightSetup getSetup(Reader& in) {
    OnlineFightSetup setup;
    setup.rules = getRules(in);
    for (PlayerPick& pick : setup.picks) pick = getPick(in);
    for (ArteSets& artes : setup.artes) artes = getArtes(in);
    setup.seed = in.getHash();
    if (in.good() && !in.atEnd()) {
        setup.training.emplace();
        // Whether these are choices is for the training settings to say.
        for (std::uint8_t& choice : *setup.training) choice = static_cast<std::uint8_t>(in.get(1));
    }
    return setup;
}

}  // namespace

std::string setupText(const OnlineFightSetup& setup) {
    std::string text;
    for (const std::uint8_t byte : packSetup(setup)) std::format_to(std::back_inserter(text), "{:02x}", byte);
    return text;
}

std::optional<OnlineFightSetup> setupFromText(std::string_view text) {
    if (text.size() % 2 != 0) return std::nullopt;
    Bytes bytes(text.size() / 2);
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        const char* const digits = text.data() + 2 * i;
        if (std::from_chars(digits, digits + 2, bytes[i], 16).ptr != digits + 2) return std::nullopt;
    }
    Reader in(bytes);
    const OnlineFightSetup setup = getSetup(in);
    return in.finished() ? std::optional(setup) : std::nullopt;
}

void OnlineLobby::send(std::uint8_t kind, const Bytes& content) {
    Writer out;
    out.put(fight_, 2);
    Bytes bytes = out.take();
    bytes.insert(bytes.end(), content.begin(), content.end());
    outgoing_.push_back({.kind = kind, .bytes = std::move(bytes)});
}

void OnlineLobby::open() {
    ++fight_;
    page_ = LobbyPage::Rules;
    own_pick_.reset();
    own_artes_.reset();
    other_pick_.reset();
    other_pick_new_ = false;
    shown_page_ = LobbyPage::Rules;
    other_artes_.reset();
    start_.reset();
    started_ = false;
    // The rules of the last fight stay, and the guest has them already.
    if (host_) {
        Writer out;
        out.put(page_, 1);
        send(kPageMessage, out.take());
    }
    if (fight_ == 1) {
        sendFighters();  // first, so that the other side knows them when it has compared the rest
        sendContent();
    }
    std::deque<Message> early = std::exchange(early_, {});
    for (const Message& message : early) take(message);
}

void OnlineLobby::sendFighters() {
    Writer out;
    out.putText(content_.roster);
    const std::size_t count = std::min(content_.fighters.size(), kMostFighters);
    out.put(count, 1);
    for (const OnlineContent::Fighter& fighter : std::span(content_.fighters).first(count)) {
        out.put(fighter.id, 4);
        out.putText(fighter.name);
        out.putHash(fighter.hash);
    }
    send(kFightersMessage, out.take());
}

void OnlineLobby::compareFighters(const std::vector<OnlineContent::Fighter>& others) {
    using Kind = FighterDifference::Kind;
    fighter_differences_.clear();
    for (const OnlineContent::Fighter& own : content_.fighters) {
        const auto same = std::ranges::find(others, own.id, &OnlineContent::Fighter::id);
        if (same == others.end())
            fighter_differences_.push_back({.name = own.name, .kind = Kind::OnlyHere});
        else if (same->hash != own.hash)
            fighter_differences_.push_back({.name = own.name, .kind = Kind::Other});
    }
    for (const OnlineContent::Fighter& other : others) {
        if (std::ranges::find(content_.fighters, other.id, &OnlineContent::Fighter::id) == content_.fighters.end())
            fighter_differences_.push_back({.name = other.name, .kind = Kind::OnlyThere});
    }
}

void OnlineLobby::sendContent() {
    Writer out;
    out.put(content_.files.size(), 1);
    for (const OnlineContent::File& file : content_.files) out.putHash(file.hash);
    out.putHash(content_.yuri);
    out.putHash(content_.build.hash);
    for (const std::vector<CostumeOption>& options : content_.costumes) {
        out.put(options.size(), 1);
        for (const CostumeOption& option : options) out.put(option.item, 4);
    }
    send(kContentMessage, out.take());
}

void OnlineLobby::sendBuild() {
    const std::span<const std::uint8_t> packed = content_.build.packed;
    for (std::size_t at = 0; at < packed.size(); at += kBuildPiece) {
        Writer out;
        out.put(packed.size(), 4);
        Bytes message = out.take();
        const auto piece = packed.subspan(at, std::min(kBuildPiece, packed.size() - at));
        message.insert(message.end(), piece.begin(), piece.end());
        send(kBuildMessage, message);
    }
}

void OnlineLobby::compareContent(const std::vector<std::uint64_t>& hashes, std::uint64_t yuri,
                                 const std::vector<std::vector<std::uint32_t>>& costumes) {
    for (std::size_t i = 0; i < content_.files.size() && different_file_.empty(); ++i) {
        if (i >= hashes.size() || hashes[i] != content_.files[i].hash) different_file_ = content_.files[i].name;
    }
    if (yuri != content_.yuri) content_.yuri = 0;
    // Both sides keep the order of the game's own list, so the same place means the same costume again.
    for (std::size_t character = 0; character < content_.costumes.size(); ++character) {
        std::erase_if(content_.costumes[character], [&](const CostumeOption& option) {
            return std::ranges::find(costumes[character], option.item) == costumes[character].end();
        });
    }
    compared_ = true;
    compared_new_ = true;
}

void OnlineLobby::limitChoices(LocalVsModel& select) const {
    if (!compared_) return;
    select.setCostumes(content_.costumes);
    select.setYuriAvailable(content_.yuri != 0);
}

void OnlineLobby::setPage(LobbyPage page) {
    if (!host_ || page == page_) return;
    page_ = page;
    Writer out;
    out.put(page, 1);
    send(kPageMessage, out.take());
}

void OnlineLobby::setRules(const LocalVsRuleValues& rules) {
    if (!host_ || rules == rules_) return;
    rules_ = rules;
    Writer out;
    putRules(out, rules);
    send(kRulesMessage, out.take());
}

void OnlineLobby::setPick(const PlayerPick& pick) {
    if (own_pick_ == pick) return;
    own_pick_ = pick;
    Writer out;
    putPick(out, pick);
    send(kPickMessage, out.take());
}

void OnlineLobby::setArtes(const std::optional<ArteSets>& artes) {
    if (own_artes_ == artes) return;
    own_artes_ = artes;
    Writer out;
    out.put(artes.has_value(), 1);
    putArtes(out, artes.value_or(ArteSets{}));
    send(kArtesMessage, out.take());
}

bool OnlineLobby::sync(LocalVsModel& select, LocalVsModel::Clock::time_point now) {
    if (started_ || !different_file_.empty()) return true;
    if (std::exchange(compared_new_, false)) limitChoices(select);
    if (std::exchange(other_pick_new_, false) && !select.setPick(other(), *other_pick_)) return false;
    if (host_ && page_ == LobbyPage::Artes && !select.bothReady()) setPage(LobbyPage::Fighters);
    if (shown_page_ == LobbyPage::Artes && page_ != LobbyPage::Artes) select.unready();
    shown_page_ = page_;
    if (page_ != LobbyPage::Artes) setArtes(std::nullopt);
    if (page_ == LobbyPage::Rules) return true;
    setPick(select.pick(self()));
    if (!other_pick_) return true;
    if (page_ == LobbyPage::Fighters) {
        select.tick(now, host_);
        if (host_ && select.started()) setPage(LobbyPage::Artes);
        return true;
    }
    if (host_ && own_artes_ && other_artes_) {
        start({.rules = rules_,
               .picks = {select.pick(0), select.pick(1)},
               .artes = {*own_artes_, *other_artes_},
               .seed = newFightSeed(),
               .training = training_});
    }
    return true;
}

void OnlineLobby::backToFighters(LocalVsModel& select) {
    setArtes(std::nullopt);
    select.unready();
    setPage(LobbyPage::Fighters);
}

void OnlineLobby::startAgain(const OnlineFightSetup& setup) {
    if (host_ && compared_ && !started_) start(setup);
}

void OnlineLobby::start(const OnlineFightSetup& setup) {
    started_ = true;
    start_ = setup;
    send(kStartMessage, packSetup(setup));
}

bool OnlineLobby::receive(const Message& message) {
    Reader in(message.bytes);
    const std::uint32_t fight = in.get(2);
    if (!in.good()) return false;
    if (fight == static_cast<std::uint16_t>(fight_ + 1)) {
        if (early_.size() >= kMostEarlyMessages) return false;
        early_.push_back(message);
        return true;
    }
    return fight != fight_ || take(message);
}

bool OnlineLobby::take(const Message& message) {
    Reader in(message.bytes);
    in.get(2);  // the fight
    // Only the host may lead.
    const bool leads = message.kind == kPageMessage || message.kind == kRulesMessage || message.kind == kStartMessage ||
                       message.kind == kBuildMessage;
    if (leads && host_) return false;
    switch (message.kind) {
        case kPageMessage: {
            const auto page = static_cast<LobbyPage>(in.getBelow(kLobbyPageCount));
            if (in.finished()) page_ = page;
            break;
        }
        case kRulesMessage: {
            const LocalVsRuleValues rules = getRules(in);
            if (in.finished()) rules_ = rules;
            break;
        }
        case kPickMessage: {
            const PlayerPick pick = getPick(in);
            if (!in.finished()) break;
            other_pick_ = pick;
            other_pick_new_ = true;
            break;
        }
        case kArtesMessage: {
            const bool chosen = in.getBelow(2) != 0;
            const ArteSets artes = getArtes(in);
            if (!in.finished()) break;
            other_artes_.reset();
            if (chosen) other_artes_ = artes;
            break;
        }
        case kContentMessage: {
            if (compared_) return false;  // each side sends it once, and the answer to it can be long
            std::vector<std::uint64_t> hashes(in.getBelow(kMostFiles));
            for (std::uint64_t& hash : hashes) hash = in.getHash();
            const std::uint64_t yuri = in.getHash();
            const std::uint64_t build = in.getHash();
            std::vector<std::vector<std::uint32_t>> costumes(content_.costumes.size());
            for (std::vector<std::uint32_t>& options : costumes) {
                options.resize(in.get(1));
                for (std::uint32_t& item : options) item = in.get(4);
            }
            if (!in.finished()) break;
            compareContent(hashes, yuri, costumes);
            build_hash_ = host_ ? content_.build.hash : build;
            if (host_ && build != content_.build.hash) sendBuild();
            break;
        }
        case kFightersMessage: {
            if (compared_) return false;
            other_roster_ = in.getText();
            std::vector<OnlineContent::Fighter> fighters(in.getBelow(kMostFighters + 1));
            for (OnlineContent::Fighter& fighter : fighters) {
                fighter.id = in.get(4);
                fighter.name = in.getText();
                fighter.hash = in.getHash();
            }
            if (!in.finished()) break;
            compareFighters(fighters);
            break;
        }
        case kBuildMessage: {
            const std::size_t size = in.getBelow(kMostBuildBytes, 4);
            const std::span<const std::uint8_t> piece = in.rest();
            if (!in.good() || host_build_.size() + piece.size() > size) return false;
            host_build_.insert(host_build_.end(), piece.begin(), piece.end());
            break;
        }
        case kStartMessage: {
            const OnlineFightSetup setup = getSetup(in);
            if (!in.finished()) break;
            if (setup.training.has_value() != training_.has_value()) return false;
            start_ = setup;
            started_ = true;
            break;
        }
        default: return false;
    }
    return in.finished();
}

std::optional<OnlineLobby::Message> OnlineLobby::nextMessage() {
    if (outgoing_.empty()) return std::nullopt;
    Message message = std::move(outgoing_.front());
    outgoing_.pop_front();
    return message;
}

std::optional<OnlineFightSetup> OnlineLobby::takeStart() { return std::exchange(start_, std::nullopt); }

}  // namespace tox2
