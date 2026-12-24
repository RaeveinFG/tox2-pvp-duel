#include "tox2/versus_combo.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <format>
#include <mutex>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/fight_state.h"
#include "core/guest_fighter.h"
#include "core/log.h"
#include "core/match_rounds.h"
#include "core/threads.h"
#include "core/training_frames.h"
#include "core/versus_rules.h"
#include "tox2/body_push.h"
#include "tox2/ppu.h"

namespace {
constexpr std::uint32_t kStatus = 0x4c;
constexpr std::uint32_t kAction = 0x14;
constexpr std::uint32_t kActionFrame = 0x20;
constexpr std::uint32_t kAttack = 0x330;
constexpr std::uint32_t kHitBlocked = 0x62;

// The playback speed of an actor's animation while Versus changes it.
struct PlaybackSpeed {
    float game = 1.0f;  // the speed the game set
    float versus = 1.0f;
    std::uint32_t frame = 0;  // the attack's frame counter on the last frame
    bool attacking = false;   // in an attack on the last frame
    bool opener = false;      // the attack running now does not follow another normal
};

// A wait in an attack's script that Versus shortens.
struct ScriptWait {
    std::uint32_t script = 0;  // 0: none found
    std::int32_t left = 0;     // as last seen or written
};

// A player turning on the spot after Yuri's hook or his strong attack to the side.
struct Spin {
    std::uint32_t frame = 0;
    std::uint32_t frames = 0;  // how long the turn takes
    float start = 0.0f;        // the facing the spin started from, in radians
    float length = 0.0f;       // how far it turns
};

// The armor of the attack a player is in.
struct Armor {
    std::uint32_t taken = 0;  // hits it took; one more than it can take once it is broken
    std::uint32_t frame = 0;  // the attack's frame when last seen
};

struct Duel {
    std::array<std::uint32_t, 2> actors{};
    std::array<tox2::VersusCombo, 2> on{};  // the combo running on each player
    std::array<std::uint32_t, 2> bonus_ac{};
    std::array<bool, 2> crit{};  // a critical hit gave its bonus, not taken yet
    std::array<PlaybackSpeed, 2> speed{};
    std::array<ScriptWait, 2> charge_wait{};
    std::array<std::uint32_t, 2> effect_hits{};  // the attack running on each player, once it has hit volumes
    std::array<float, 2> standing_hit_stun{};    // of the hit this player is taking; 0: the game's own reaction
    std::array<std::optional<std::array<float, 2>>, 2> pull_centre{};  // what an arte pulls each player to
    std::array<std::optional<Spin>, 2> spin{};                         // the turn that a hit of Yuri's gave each player
    std::array<Armor, 2> armor{};
    std::array<bool, 2> step_cancel{};  // the attack this player is in hit, and a step can cancel it
    // The last altered arte of Yuri's that was paid for as one that breaks the limits, per player; it stays until it is
    // started again, so a wave that is still on its way keeps what was paid for.
    std::array<std::uint32_t, 2> limit_break{};
    std::array<bool, 2> both_triggers{};          // L2 and R2 are held, when the game last read this player's buttons
    std::array<std::uint32_t, 2> queued_break{};  // the arte pressed with both that has not started yet
};

std::mutex g_mutex;
Duel g_duel;
[[maybe_unused]] const bool g_duel_tracked = tox2::trackFightValue(g_duel, tox2::FightScope::Fight);

std::optional<std::uint32_t> playerOf(std::uint32_t actor) {
    if (actor == 0u || !tox2::pvpLocalVsDuel()) return std::nullopt;
    if (actor == g_duel.actors[0]) return 0u;
    if (actor == g_duel.actors[1]) return 1u;
    return std::nullopt;
}

bool isYuri(const std::uint8_t* base, std::uint32_t actor) {
    constexpr std::uint32_t kLudger = 9u;
    constexpr std::uint32_t kCharacter = 8u;
    return tox2::yuriActive() && tox2Read32(base, tox2Read32(base, actor + kStatus) + kCharacter) == kLudger;
}

// Whether a fighter touches the ground, by the bit the game itself goes by when it picks the reaction to a hit.
bool standsOnGround(const std::uint8_t* base, std::uint32_t actor) {
    return (tox2Read32(base, actor + 0x194u) & 0x40u) != 0u;
}

// What an unblocked hit of Yuri's does; Plain for every other hit.
tox2::YuriHit yuriHitOf(const std::uint8_t* base, std::uint32_t hit) {
    const std::uint32_t attacker = tox2Read32(base, hit + 0x14u);
    if (tox2Read8(base, hit + kHitBlocked) != 0u || !playerOf(attacker) || !isYuri(base, attacker))
        return tox2::YuriHit::Plain;
    return tox2::yuriHit(tox2Read32(base, hit + 0x2cu));
}

// The scene node of an actor's model, which fn_00039138 turns: +0x38 is the turn about the vertical in radians, and the
// bits kNodeMoved at +0x14 make the game work out the model's place again.
constexpr std::uint32_t kNodeFlags = 0x14u;
constexpr std::uint32_t kNodeMoved = 0x18u;
constexpr std::uint32_t kNodeTurn = 0x38u;

std::uint32_t modelNode(const std::uint8_t* base, std::uint32_t actor) {
    return tox2Read32(base, tox2Read32(base, tox2Read32(base, actor + 0x50u) + 0x34u) + 0x9c4u);
}

float facing(const std::uint8_t* base, std::uint32_t actor) {
    return std::bit_cast<float>(tox2Read32(base, modelNode(base, actor) + kNodeTurn));
}

// Turns a player after such a hit and keeps them turned for as long as the hit stun lasts.
void spinPlayer(std::uint8_t* base, std::uint32_t actor, std::optional<Spin>& spin) {
    if (!spin) return;
    if (!tox2::isAction(tox2Read32(base, actor + kAction), tox2::ActorAction::HitStun)) {
        // The hit is registered a little before the hit stun starts.
        if (spin->frame > 2u)
            spin.reset();
        else
            ++spin->frame;
        return;
    }
    ++spin->frame;
    const float turn = std::remainder(spin->start + tox2::spinTurn(spin->frame, spin->frames, spin->length),
                                      2.0f * std::numbers::pi_v<float>);
    const std::uint32_t node = modelNode(base, actor);
    tox2Write32(base, node + kNodeTurn, std::bit_cast<std::uint32_t>(turn));
    tox2Write32(base, node + kNodeFlags, tox2Read32(base, node + kNodeFlags) | kNodeMoved);
}

constexpr std::uint32_t kNormalAttack = 0u;
constexpr std::uint32_t kStrongAttack = 1u;

// The attack's row in the game's arte table; 0 for an unknown attack.
std::uint32_t arteRow(const std::uint8_t* base, std::uint32_t attack) {
    const std::uint32_t table = tox2Read32(base, tox2Read32(base, 0x010aeb54u) + 8u);
    const std::uint32_t row = attack < 0x1000u ? tox2Read32(base, table + attack * 4u) : 0u;
    return row < 0x30000000u || row >= 0x3ff00000u ? 0u : row;
}

// The attack's kind in the game's arte table: 0 normal, 1 strong, above that artes. None for an unknown attack.
std::optional<std::uint32_t> kindOf(const std::uint8_t* base, std::uint32_t attack) {
    const std::uint32_t row = arteRow(base, attack);
    if (row == 0u) return std::nullopt;
    return tox2Read32(base, row + 8u);
}

bool isArte(const std::uint8_t* base, std::uint32_t attack) {
    return kindOf(base, attack).value_or(kNormalAttack) > kStrongAttack;
}

// Whether `attack` of `actor` is one of Yuri's altered artes.
bool isAltered(const std::uint8_t* base, std::uint32_t actor, std::uint32_t attack) {
    return playerOf(actor) && tox2::yuriArteAltered(attack) && isYuri(base, actor);
}

// Whether no limit on ground hits, knockdowns and launches holds `attack` of `actor`: an altered arte of Yuri's he paid
// one more AC for.
bool isLimitless(const std::uint8_t* base, std::uint32_t actor, std::uint32_t attack) {
    return isAltered(base, actor, attack) && g_duel.limit_break[*playerOf(actor)] == attack;
}

// Whether an unblocked hit lifts `actor` off the ground into hit stun: Yuri's two pickups, and every hit of an arte
// that breaks the limits and would only stagger someone standing.
bool picksUp(const std::uint8_t* base, std::uint32_t actor, std::uint32_t hit) {
    const std::uint32_t action = tox2Read32(base, actor + kAction);
    if (tox2::yuriPicksUp(yuriHitOf(base, hit), action)) return true;
    constexpr std::uint32_t kStagger = 1u;
    const std::uint32_t data = tox2Read32(base, hit + 0xacu);
    return tox2::isOnGround(action) && tox2Read8(base, hit + kHitBlocked) == 0u &&
           isLimitless(base, tox2Read32(base, hit + 0x14u), tox2Read32(base, hit + 0x2cu)) &&
           tox2Read32(base, data + 0x20u) == kStagger;
}

// How many hits the attack that `actor` prepares takes without a flinch, 0 without armor. The attack's script says how
// long it lasts, with the flag that makes the actor guard without the button.
std::uint32_t armorUp(const std::uint8_t* base, std::uint32_t actor) {
    if (!playerOf(actor) || !tox2::isAttacking(tox2Read32(base, actor + kAction))) return 0u;
    constexpr std::uint32_t kGuardsAlone = 0x4000u;
    if ((tox2Read32(base, actor + 0x190u) & kGuardsAlone) == 0u) return 0u;
    return tox2::armorHits(tox2Read32(base, actor + kAttack));
}

float attackSpeed(const std::uint8_t* base, std::uint32_t actor, PlaybackSpeed& speed) {
    const std::uint32_t action = tox2Read32(base, actor + kAction);
    const bool starts = tox2::isAction(action, tox2::ActorAction::AttackStart);
    const bool was_attacking = speed.attacking;
    speed.attacking = starts || tox2::isAction(action, tox2::ActorAction::Attack);
    if (!speed.attacking) return 1.0f;
    if (!was_attacking) {
        speed.opener = true;
    } else if (starts && tox2Read32(base, actor + kActionFrame) <= speed.frame) {
        speed.opener = false;
    }
    speed.frame = tox2Read32(base, actor + kActionFrame);
    const std::uint32_t attack = tox2Read32(base, actor + kAttack);
    if (const float move = tox2::moveSpeed(attack); move != 1.0f) return move;
    if (kindOf(base, attack) != kNormalAttack || tox2::windUpIsOver(attack, speed.frame)) return 1.0f;
    const std::uint32_t character = tox2Read32(base, tox2Read32(base, actor + kStatus) + 0x08u);
    return tox2::normalWindUpSpeed(character, speed.opener, speed.frame);
}

// Where the playback speed of an actor's animation is: in the scene object (+0x34) of its model (+0x50).
std::optional<std::uint32_t> playbackSpeedAddress(const std::uint8_t* base, std::uint32_t actor) {
    const auto valid = [](std::uint32_t object) { return object >= 0x30000000u && object < 0x3ff00000u; };
    const std::uint32_t model = tox2Read32(base, actor + 0x50u);
    const std::uint32_t scene = valid(model) ? tox2Read32(base, model + 0x34u) : 0u;
    if (!valid(scene)) return std::nullopt;
    return scene + 0x9e0u + 0x9d8u;
}

// The game sets the speed when a motion starts and some attacks change it on the way, so a value that is not the one
// written here is the game's new speed.
void applyAttackSpeed(std::uint8_t* base, std::uint32_t actor, PlaybackSpeed& speed) {
    const auto address = playbackSpeedAddress(base, actor);
    if (!address) return;
    const float now = std::bit_cast<float>(tox2Read32(base, *address));
    if (now != speed.versus) speed.game = now;
    speed.versus = speed.game * attackSpeed(base, actor, speed);
    if (now != speed.versus) tox2Write32(base, *address, std::bit_cast<std::uint32_t>(speed.versus));
}

// Shortens the wait of Alvin's charge. The attack's script counts it on its own stack, in thousandths of a frame from
// -40000 up to 0, 1000 a frame. No field of the actor leads to that script, so it is the one in the game's list whose
// count fits the attack's frame.
void speedUpCharge(std::uint8_t* base, std::uint32_t actor, ScriptWait& wait, std::uint32_t other_script) {
    constexpr std::uint32_t kScriptsToc = 0x010b8778u;
    constexpr std::uint32_t kCount = 0x1064u;
    constexpr std::int32_t kFrame = 1000;
    constexpr std::int32_t kWholeWait = -40 * kFrame;
    constexpr std::uint32_t kLastFrameToFind = 8u;
    constexpr int kMostScripts = 256;
    if (!tox2::isAction(tox2Read32(base, actor + kAction), tox2::ActorAction::Attack) ||
        tox2Read32(base, actor + kAttack) != tox2::kAlvinCharge) {
        wait = {};
        return;
    }
    const auto valid = [](std::uint32_t address) { return address >= 0x30000000u && address < 0x3ff00000u; };
    if (wait.script != 0u) {
        const auto now = static_cast<std::int32_t>(tox2Read32(base, wait.script + kCount));
        if (now == wait.left) return;  // the game is paused or in a hit stop
        if (now != wait.left + kFrame || now >= 0) {
            wait = {};
            return;
        }
        wait.left = now + static_cast<std::int32_t>(kFrame * (tox2::moveSpeed(tox2::kAlvinCharge) - 1.0f));
        tox2Write32(base, wait.script + kCount, static_cast<std::uint32_t>(wait.left));
        return;
    }
    const std::uint32_t frame = tox2Read32(base, actor + kActionFrame);
    const std::uint32_t scripts = tox2Read32(base, kScriptsToc);
    if (frame > kLastFrameToFind || scripts == 0u) return;
    const std::int32_t expected = kWholeWait + static_cast<std::int32_t>(frame) * kFrame;
    std::uint32_t node = tox2Read32(base, scripts + 0xecu);
    for (int i = 0; valid(node) && i < kMostScripts; i++) {
        const std::uint32_t script = node - 8u;
        node = tox2Read32(base, node);
        const auto count = static_cast<std::int32_t>(tox2Read32(base, script + kCount));
        if (script == other_script || count % kFrame != 0 || std::abs(count - expected) > kFrame) continue;
        wait = {.script = script, .left = count};
        return;
    }
}

// Whether a step can cancel the attack `actor` is in without a hit: Alvin's charge at any time, and Gaius' strong
// attack to the side until it can hit.
bool stepCancelsWithoutHit(const std::uint8_t* base, std::uint32_t actor) {
    const std::uint32_t attack = tox2Read32(base, actor + kAttack);
    return tox2::stepCancelsAlways(attack) ||
           (tox2::isAction(tox2Read32(base, actor + kAction), tox2::ActorAction::Attack) &&
            tox2::stepCancelsBeforeHit(attack, tox2Read32(base, actor + kActionFrame)));
}

// Lets the game read the step input in an attack that a step cancels without a hit. An attack's script turns the
// reading on when its next move may be entered; the script of Alvin's charge never does.
void readStepInput(std::uint8_t* base, std::uint32_t actor) {
    constexpr std::uint32_t kAttackFlags = 0x190u;
    constexpr std::uint32_t kReadsNextMove = 0x40000u;
    if (!tox2::isAction(tox2Read32(base, actor + kAction), tox2::ActorAction::Attack) ||
        !stepCancelsWithoutHit(base, actor))
        return;
    const std::uint32_t flags = tox2Read32(base, actor + kAttackFlags);
    if ((flags & kReadsNextMove) == 0u) tox2Write32(base, actor + kAttackFlags, flags | kReadsNextMove);
}

// An effect of a normal attack, as the game's effect manager holds it.
struct NormalEffect {
    std::uint32_t object = 0;
    std::uint32_t attack = 0;
    bool hits = false;     // carries a hit volume
    bool started = false;  // its script runs and its time counts down
    float seconds = 0.0f;  // the time left
};

constexpr std::uint32_t kEffectSeconds = 0xacu;

std::vector<NormalEffect> normalEffectsOf(const std::uint8_t* base, std::uint32_t actor) {
    constexpr std::uint32_t kBattleSystemToc = 0x010aed24u;  // points to the variable that holds the battle system
    constexpr std::uint32_t kHitOnlyResource = 0x4cu;        // EFF_BTS_999: nothing to see, only a hit volume
    constexpr std::uint32_t kStarted = 0x02u;
    constexpr std::uint32_t kEnding = 0x40u;
    constexpr int kMostEffects = 256;
    // A pointer field of an object; 0 when the object or the pointer is not in the battle's memory.
    const auto follow = [base](std::uint32_t object, std::uint32_t field) {
        const auto valid = [](std::uint32_t address) { return address >= 0x30000000u && address < 0x3ff00000u; };
        const std::uint32_t target = valid(object) ? tox2Read32(base, object + field) : 0u;
        return valid(target) ? target : 0u;
    };
    const auto first_node = [&](std::uint32_t list) { return follow(follow(list, 4u), 0x24u); };
    std::vector<NormalEffect> effects;
    const std::uint32_t system = tox2Read32(base, kBattleSystemToc);
    if (system == 0u) return effects;
    const std::uint32_t manager = follow(tox2Read32(base, system), 0x70u);
    std::uint32_t node = first_node(follow(manager, 0x2cu));
    for (int i = 0; node != 0u && i < kMostEffects; i++) {
        const std::uint32_t object = follow(node, 0u);
        if (object == 0u) break;
        node = follow(follow(object, 4u), 0x28u);
        const std::uint32_t attack = tox2Read32(base, object + 0x70u);
        if (tox2Read32(base, object + 0x40u) != actor || attack == 0u || kindOf(base, attack) != kNormalAttack)
            continue;
        const std::uint32_t resource = follow(object, 0x48u);
        const std::uint32_t flags = tox2Read32(base, object + 0x84u);
        if ((flags & kEnding) != 0u) continue;
        effects.push_back({.object = object,
                           .attack = attack,
                           .hits = (resource != 0u && tox2Read32(base, resource) == kHitOnlyResource) ||
                                   first_node(follow(object, 0x38u)) != 0u,
                           .started = (flags & kStarted) != 0u,
                           .seconds = std::bit_cast<float>(tox2Read32(base, object + kEffectSeconds))});
    }
    return effects;
}

// Ends the visual effects of a normal attack when its hit volumes are done, or, for an attack that has none, when the
// fighter's next action starts. The hit volumes keep their time, and so does everything seen while one is still out:
// a projectile must not turn invisible.
void endSpentEffects(std::uint8_t* base, std::uint32_t actor, std::uint32_t& attack_with_hits) {
    if (!tox2::effectsEndWithNormal(tox2Read32(base, tox2Read32(base, actor + kStatus) + 0x08u))) return;
    if (tox2::isAction(tox2Read32(base, actor + kAction), tox2::ActorAction::AttackStart)) attack_with_hits = 0u;
    const std::vector<NormalEffect> effects = normalEffectsOf(base, actor);
    const std::uint32_t action_frame = tox2Read32(base, actor + kActionFrame);
    for (const NormalEffect& effect : effects) {
        if (effect.hits) attack_with_hits = effect.attack;
    }
    for (const NormalEffect& effect : effects) {
        if (effect.hits || !effect.started || effect.seconds <= tox2::kEndedEffectSeconds) continue;
        const bool hits_left = std::ranges::any_of(effects, [&](const NormalEffect& other) {
            return other.hits && other.attack == effect.attack &&
                   (!other.started || other.seconds > tox2::kEndedEffectSeconds);
        });
        constexpr std::uint32_t kStartFrames = 3u;  // an effect can count a few frames more than its own attack
        const bool earlier_action = tox2Read32(base, effect.object + 0x20u) > action_frame + kStartFrames;
        if (!hits_left && (effect.attack == attack_with_hits || earlier_action))
            tox2Write32(base, effect.object + kEffectSeconds, std::bit_cast<std::uint32_t>(tox2::kEndedEffectSeconds));
    }
}
}  // namespace

bool tox2ArteUsedInCombo(const std::uint8_t* base, std::uint32_t actor, std::uint32_t arte) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player || !isArte(base, arte)) return false;
    const tox2::VersusCombo& combo = g_duel.on[1u - *player];
    const std::uint32_t blocker = tox2::lockedOutBy(arte);
    return combo.arteUsed(arte) || (blocker != 0u && combo.arteUsed(blocker));
}

std::uint32_t tox2YuriHitReaction(const std::uint8_t* base, std::uint32_t actor, std::uint32_t hit) {
    const std::lock_guard lock(g_mutex);
    if (!playerOf(actor) || tox2Read32(base, tox2Read32(base, actor + kStatus) + 0x10u) == 0u) return 0u;
    switch (yuriHitOf(base, hit)) {
        case tox2::YuriHit::LightLaunch: return 1u;
        case tox2::YuriHit::PickUp: return tox2::isOnGround(tox2Read32(base, actor + kAction)) ? 1u : 0u;
        case tox2::YuriHit::Trip: return 2u;
        case tox2::YuriHit::Stagger: return 3u;
        default: return 0u;
    }
}

bool tox2YuriAirHit(const std::uint8_t* base, std::uint32_t actor, std::uint32_t hit, std::uint32_t speeds[2]) {
    constexpr std::uint32_t kHitRecord = 0x38u;
    const std::lock_guard lock(g_mutex);
    const std::uint32_t attacker = tox2Read32(base, hit + 0x14u);
    if (!playerOf(actor) || !playerOf(attacker) || !isYuri(base, attacker)) return false;
    if (tox2Read8(base, hit + kHitBlocked) != 0u || standsOnGround(base, actor)) return false;
    const std::optional<tox2::AirHit> air = tox2::yuriAirHit(tox2Read32(base, hit + kHitRecord));
    if (!air) return false;
    speeds[0] = std::bit_cast<std::uint32_t>(air->push);
    speeds[1] = std::bit_cast<std::uint32_t>(air->lift);
    return true;
}

bool tox2YuriTaunts(const std::uint8_t* base, std::uint32_t actor, std::uint32_t motion) {
    constexpr std::uint32_t kTaunt = 27u;
    return motion == kTaunt && isYuri(base, actor);
}

bool tox2VersusDuel() { return tox2::pvpLocalVsDuel(); }

bool tox2IsYuri(const std::uint8_t* base, std::uint32_t actor) { return isYuri(base, actor); }

bool tox2YuriTextKey(std::uint8_t* base, std::uint32_t key, std::uint32_t own, std::uint32_t size) {
    if (key == 0u) return false;
    const std::string text = tox2::yuriTextKey(reinterpret_cast<const char*>(base) + key);
    if (text.empty() || text.size() >= size) return false;
    std::memcpy(base + own, text.c_str(), text.size() + 1u);
    return true;
}

bool tox2BreaksKnockdown(const std::uint8_t* base, std::uint32_t object) {
    const std::lock_guard lock(g_mutex);
    return isLimitless(base, tox2Read32(base, object + 0x14u), tox2Read32(base, object + 0x80u));
}

std::uint32_t tox2AlteredArte(const std::uint8_t* base, std::uint32_t actor, std::uint32_t arte) {
    constexpr std::uint32_t kTp = 0x14u;
    constexpr std::uint32_t kRowTp = 0x30u;
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player || !isYuri(base, actor)) return 0u;
    const std::uint32_t altered = tox2::yuriAlteredArte(arte);
    const std::uint32_t row = altered != 0u ? arteRow(base, altered) : 0u;
    if (row == 0u || tox2Read32(base, tox2Read32(base, actor + kStatus) + kTp) < tox2Read32(base, row + kRowTp))
        return 0u;
    return g_duel.on[1u - *player].arteUsed(altered) ? 0u : altered;
}

void tox2NoteTriggers(const std::uint8_t* base, std::uint32_t actor, bool both) {
    const std::lock_guard lock(g_mutex);
    if (const auto player = playerOf(actor)) g_duel.both_triggers[*player] = both && isYuri(base, actor);
}

void tox2NoteQueuedArte(const std::uint8_t* base, std::uint32_t actor) {
    constexpr std::uint32_t kPressed = 0x350u;  // what the last press asks for
    constexpr std::uint32_t kPressedArte = 3u;
    constexpr std::uint32_t kPressedAttack = 0x358u;
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player) return;
    const std::uint32_t queued =
            tox2Read32(base, actor + kPressed) == kPressedArte ? tox2Read32(base, actor + kPressedAttack) : 0u;
    std::uint32_t& queued_break = g_duel.queued_break[*player];
    if (g_duel.both_triggers[*player] && queued != 0u)
        queued_break = queued;
    else if (queued != queued_break)
        queued_break = 0u;
}

bool tox2BreaksLimits(const std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    const std::uint32_t attack = tox2Read32(base, actor + kAttack);
    if (!player || !isAltered(base, actor, attack)) return false;
    if (tox2::yuriLimitBreak() == tox2::LimitBreak::BothTriggers)
        return g_duel.both_triggers[*player] || g_duel.queued_break[*player] == attack;
    // What opens the combo decides: after a regular arte the altered ones break the limits; when an altered arte came
    // first, the whole combo keeps to the normal rules and the normal cost.
    const std::uint32_t opener = g_duel.on[1u - *player].firstArte();
    return opener != 0u && !isAltered(base, actor, opener);
}

void tox2LimitBreakPaid(const std::uint8_t* base, std::uint32_t actor, bool paid) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player) return;
    const std::uint32_t attack = tox2Read32(base, actor + kAttack);
    std::uint32_t& limit_break = g_duel.limit_break[*player];
    if (paid)
        limit_break = attack;
    else if (limit_break == attack)
        limit_break = 0u;
}

bool tox2NoWeaponElement(const std::uint8_t* base, std::uint32_t actor, std::uint32_t attack) {
    constexpr std::uint32_t kEnchantment = 0x3b8u;  // an element a buff gave the fighter's attacks
    if (!isYuri(base, actor) || tox2Read32(base, actor + kEnchantment) != 0u) return false;
    const std::uint32_t table = tox2Read32(base, tox2Read32(base, 0x010aeb54u) + 8u);
    const std::uint32_t row = attack != 0u && attack < 0x1000u ? tox2Read32(base, table + attack * 4u) : 0u;
    return row < 0x30000000u || row >= 0x3ff00000u || tox2Read32(base, row + 0x1cu) == 0u;
}

bool tox2YuriHits(const std::uint8_t* base, std::uint32_t hit) {
    const std::lock_guard lock(g_mutex);
    const std::uint32_t attacker = tox2Read32(base, hit + 0x14u);
    return playerOf(attacker) && isYuri(base, attacker);
}

std::uint32_t tox2BattleSoundsRoom(std::uint32_t own) {
    constexpr std::size_t kPage = 0x1000;
    const std::size_t size = tox2::yuriFileSize("STC_BTL.TSDSE3");
    // The game takes a file only when it is smaller than its room, so a full page more than needed.
    return size < own ? 0u : static_cast<std::uint32_t>((size / kPage + 1) * kPage);
}

bool tox2DuelOpponents(std::uint32_t actor, std::uint32_t other) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    const auto other_player = playerOf(other);
    return player && other_player && *player != *other_player;
}

bool tox2StaysInPlace(const std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    return playerOf(actor) && tox2::staysInPlace(tox2Read32(base, actor + kAction), tox2Read32(base, actor + kAttack));
}

bool tox2StepCancel(const std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player) return false;
    const std::uint32_t attack = tox2Read32(base, actor + kAttack);
    return stepCancelsWithoutHit(base, actor) || (g_duel.step_cancel[*player] && tox2::stepCancelsOnHit(attack));
}

void tox2ArmorTakesGuard(std::uint8_t* base, std::uint32_t hit) {
    constexpr std::uint32_t kGuardedBy = 0x70u;
    constexpr std::uint32_t kArte = 3u;  // not the button or a skill
    if (tox2Read8(base, hit + kHitBlocked) == 0u || tox2Read32(base, hit + kGuardedBy) != kArte) return;
    const std::lock_guard lock(g_mutex);
    if (armorUp(base, tox2Read32(base, hit + 0x18u)) == 0u) return;
    base[hit + kHitBlocked] = 0u;
    tox2Write32(base, hit + kGuardedBy, 0u);
}

Tox2Armor tox2ArmorAgainst(std::uint8_t* base, std::uint32_t actor, std::uint32_t hit) {
    constexpr std::uint32_t kGuardDamage = 0x2cu;
    // What the game notes in a hit on a fighter with Iron Stance. It shows the effect and plays the sound for it, and
    // gives no Stun with a hit that was held.
    constexpr std::uint32_t kHeld = 0x64u;
    constexpr std::uint32_t kStanceBroken = 0x69u;
    constexpr std::uint32_t kTakenBy = 0x6cu;
    constexpr std::uint32_t kIronStance = 2u;
    const std::lock_guard lock(g_mutex);
    const std::uint32_t hits = armorUp(base, actor);
    if (hits == 0u) return kTox2ArmorNone;
    const std::uint32_t player = *playerOf(actor);
    Armor& armor = g_duel.armor[player];
    if (armor.taken > hits) return kTox2ArmorBroken;
    const std::uint32_t data = tox2Read32(base, hit + 0xacu);
    const bool broken =
            armor.taken == hits || tox2::breaksArmor(std::bit_cast<float>(tox2Read32(base, data + kGuardDamage)));
    armor.taken = broken ? hits + 1u : armor.taken + 1u;
    base[hit + (broken ? kStanceBroken : kHeld)] = 1u;
    tox2Write32(base, hit + kTakenBy, kIronStance);
    tox2::logInfo("PVP: attack {:#x} on the armor of player {}: {}", tox2Read32(base, hit + 0x2cu), player + 1u,
                  broken ? "broken" : std::format("hit {} of {}", armor.taken, hits));
    return broken ? kTox2ArmorBroken : kTox2ArmorHolds;
}

bool tox2HitKeepsStanding(const std::uint8_t* base, std::uint32_t actor, std::uint32_t hit) {
    constexpr std::uint32_t kHitBreaksGuard = 0x68u;
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player) return false;
    g_duel.standing_hit_stun[*player] = 0.0f;
    if (tox2Read8(base, hit + kHitBlocked) != 0u || tox2Read8(base, hit + kHitBreaksGuard) != 0u) return false;
    if (tox2Read32(base, tox2Read32(base, actor + kStatus) + 0x10u) == 0u) return false;  // a KO keeps its fall
    const std::uint32_t attack = tox2Read32(base, hit + 0x2cu);
    const std::uint32_t action = tox2Read32(base, actor + kAction);
    if (tox2::alwaysStaggers(attack))
        return !tox2::isAction(action, tox2::ActorAction::Launched) && !tox2::isOnGround(action);
    if (picksUp(base, actor, hit)) {
        g_duel.standing_hit_stun[*player] = tox2::kStandingHitStun;
        return true;
    }
    if (!tox2::catchesInCombo(attack)) return false;
    const bool on_feet = standsOnGround(base, actor);
    float& hit_stun = g_duel.standing_hit_stun[*player];
    if (tox2::isAction(action, tox2::ActorAction::Launched))
        hit_stun = tox2::kStandingHitStun;
    else if (on_feet && tox2::isAction(action, tox2::ActorAction::HitStun))
        hit_stun = tox2::kHeldHitStun;
    return hit_stun != 0.0f;
}

float tox2TakeStandingHitStun(std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    return player ? std::exchange(g_duel.standing_hit_stun[*player], 0.0f) : 0.0f;
}

// The damage of a hit of Yuri's; anyone else's stays. His files bring hit records with the shares his moves have in
// Vesperia (RaeveinFG, 2026-12-22), so the game's number is right but for one thing: from a launched or lying opponent
// it takes a fifth unless the record is marked for ground hits. That is undone for his two pickups and for the artes
// that break the limits.
static std::uint32_t yuriDamage(const std::uint8_t* base, std::uint32_t actor, std::uint32_t full, std::uint32_t hit) {
    constexpr std::uint32_t kGroundCut = 5u;
    const std::uint32_t attacker = tox2Read32(base, hit + 0x14u);
    if (!playerOf(attacker) || !isYuri(base, attacker)) return full;
    const std::uint32_t attack = tox2Read32(base, hit + 0x2cu);
    const std::uint32_t data = tox2Read32(base, hit + 0xacu);
    const float share =
            std::bit_cast<float>(tox2Read32(base, hit + 0x74u)) * std::bit_cast<float>(tox2Read32(base, data + 0x24u));
    const std::uint32_t action = tox2Read32(base, actor + kAction);
    const bool ground_hit = tox2Read8(base, data + 0x66u) != 0u || tox2Read8(base, data + 0x6cu) != 0u;
    const tox2::YuriHit kind = tox2::yuriHit(attack);
    const bool pickup =
            kind == tox2::YuriHit::LightLaunch || kind == tox2::YuriHit::PickUp || isLimitless(base, attacker, attack);
    const bool cut = pickup && action >= 0x18u && action <= 0x1bu && !ground_hit;
    const std::uint32_t damage = cut ? full * kGroundCut : full;
    tox2::logInfo("PVP: Yuri attack {:#x} record {:#x}: {:.0f} %, opponent action {:#x}, {} -> {}", attack,
                  tox2Read32(base, hit + 0x38u), share * 100.0f, action, full, damage);
    return damage;
}

std::uint32_t tox2VersusDamage(const std::uint8_t* base, std::uint32_t actor, std::uint32_t full, std::uint32_t hit) {
    constexpr std::uint32_t kHitAttack = 0x2cu;
    constexpr std::uint32_t kHitFromBehind = 0x61u;
    // An arte goes on after the round has taken its caster out. It once knocked the winner out as well, for a point.
    const bool between_rounds = tox2::matchView().holds_hp;
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player) return full;
    if (between_rounds) return 0;
    const std::uint32_t hp = tox2Read32(base, tox2Read32(base, actor + kStatus) + 0x10u);
    if (hit != 0u) full = yuriDamage(base, actor, full, hit);
    tox2::DamagingHit damaging;
    if (hit == 0u) {
        if (full >= hp) return full;  // the game knocks a fighter out by taking all their HP
    } else {
        const std::uint32_t opponent = g_duel.actors[1u - *player];
        damaging.attack = tox2Read32(base, hit + kHitAttack);
        damaging.arte = isArte(base, damaging.attack);
        damaging.from_behind = tox2Read8(base, hit + kHitFromBehind) != 0u;
        damaging.attacker_character = tox2Read32(base, tox2Read32(base, opponent + kStatus) + 0x08u);
    }
    const std::uint32_t damage = tox2::versusDamage(full, tox2::pvpDamagePercent(), damaging);
    tox2::logInfo("PVP: damage to player {}: {} -> {} of {} HP, attack {:#x} ({}{})", *player + 1u, full, damage, hp,
                  damaging.attack, damaging.arte ? "arte" : "normal attack",
                  damaging.from_behind ? ", from behind" : "");
    if (hit != 0u) tox2::noteTrainingDamage(*player, std::min(damage, hp));
    return damage;
}

bool tox2BlockedNoAilment(const std::uint8_t* base, std::uint32_t actor, std::uint32_t hit) {
    const std::lock_guard lock(g_mutex);
    return playerOf(actor) && tox2Read8(base, hit + kHitBlocked) != 0u;
}

bool tox2HardKnockdown(std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    return player && g_duel.on[*player].untouchable();
}

bool tox2CritBonusUsed(const std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player) return false;
    if (!g_duel.on[1u - *player].takeCritBonus()) return true;
    g_duel.crit[*player] = true;
    // The game stacks these bonuses above the max AC (count at +0x6f68). Only one may be held, so with one held the
    // point is owed as ordinary AC instead.
    if (tox2Read32(base, tox2Read32(base, actor + kStatus) + 0x6f68u) == 0u) return false;
    ++g_duel.bonus_ac[*player];
    return true;
}

namespace tox2 {

std::uint32_t fullTpOf(std::uint8_t* base, std::uint32_t status) {
    return fullTp(tox2Read32(base, status + 0x6ef8u), tox2Read32(base, status + 0x28u),
                  pvpTraining() || pvpBalancedRules());
}

void giveVersusTp(std::uint8_t* base, std::uint32_t actor, std::uint32_t permille) {
    constexpr std::uint32_t kMaxTp = 9999u;
    const std::uint32_t status = tox2Read32(base, actor + kStatus);
    const std::uint32_t tp = tox2Read32(base, status + 0x14u);
    const std::uint32_t max_tp = fullTpOf(base, status);
    if (max_tp > kMaxTp || tp >= max_tp) return;
    const std::uint32_t gain = tpGain(max_tp, isCaster(tox2Read32(base, status + 0x08u)), permille);
    tox2Write32(base, status + 0x14u, std::min(tp + gain, max_tp));
}

void versusComboHit(std::uint8_t* base, std::uint32_t actor, std::uint32_t hit) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player || tox2Read8(base, hit + 0x64u) != 0u) return;  // +0x64: the hit has no effect on the actor
    const bool blocked = tox2Read8(base, hit + kHitBlocked) != 0u;
    const std::uint32_t attack = tox2Read32(base, hit + 0x2cu);
    const bool arte = isArte(base, attack);
    const std::uint32_t attacker = tox2Read32(base, hit + 0x14u);
    g_duel.on[*player].hit(attack, arte, blocked, isLimitless(base, attacker, attack));
    // The hook has two hit volumes; the second one does not start the spin again. Any other hit ends it.
    const YuriHit kind = yuriHitOf(base, hit);
    if (!tox2::yuriTurns(kind)) {
        g_duel.spin[*player].reset();
    } else if (!g_duel.spin[*player] || g_duel.spin[*player]->frame > 6u) {
        const float from = facing(base, actor);
        g_duel.spin[*player] =
                Spin{0u, tox2::spinFrames(kind), from, tox2::spinLength(kind, from, facing(base, attacker))};
    }
    if (!blocked && attacker == g_duel.actors[1u - *player] && tox2::stepCancelsOnHit(attack)) {
        g_duel.step_cancel[1u - *player] = true;
        logInfo("PVP: attack {:#x} hit in frame {}, a step can cancel it", attack,
                tox2Read32(base, attacker + kActionFrame));
    }
    if (!arte && attacker == g_duel.actors[1u - *player])
        giveVersusTp(base, attacker, blocked ? kTpNormalBlockPermille : kTpNormalHitPermille);
}

// Gives a player's attack its full armor back once it is over or has started again.
static void renewArmor(const std::uint8_t* base, std::uint32_t actor, Armor& armor) {
    const std::uint32_t frame = tox2Read32(base, actor + kActionFrame);
    const std::uint32_t action = tox2Read32(base, actor + kAction);
    const bool restarted = isAction(action, ActorAction::AttackStart) && frame < armor.frame;
    if (restarted || !isAttacking(action) || armorHits(tox2Read32(base, actor + kAttack)) == 0u) armor = Armor{};
    armor.frame = frame;
}

// Moves the opponent of a charged Splash towards the water, through the vector the game's own body push uses, so walls
// still stop them. The water falls where the opponent was at the release; `centre` keeps that place (x, z).
static void pullOpponent(std::uint8_t* base, std::uint32_t caster, std::uint32_t opponent,
                         std::optional<std::array<float, 2>>& centre) {
    constexpr std::uint32_t kPosition = 0xe8u;
    constexpr std::uint32_t kPush = 0xf4u;
    if (!pullsOpponent(tox2Read32(base, caster + kAction), tox2Read32(base, caster + kAttack))) {
        centre.reset();
        return;
    }
    const auto number = [base](std::uint32_t address) { return std::bit_cast<float>(tox2Read32(base, address)); };
    const std::array<float, 2> place{number(opponent + kPosition), number(opponent + kPosition + 8u)};
    if (!centre) centre = place;
    if (!canBePulled(tox2Read32(base, opponent + kAction))) return;
    const std::array<float, 2> step = pullStep((*centre)[0] - place[0], (*centre)[1] - place[1]);
    if (step[0] == 0.0f && step[1] == 0.0f) return;
    for (std::uint32_t i = 0; i < 2u; i++) {
        const std::uint32_t field = opponent + kPush + i * 8u;
        tox2Write32(base, field, std::bit_cast<std::uint32_t>(number(field) + step[i]));
    }
    tox2AddPlayerPush(opponent, step[0], step[1]);  // being pulled is not walking, so AC recovers as if standing
}

void versusComboFrame(std::uint8_t* base, std::uint32_t player1, std::uint32_t player2) {
    const std::lock_guard lock(g_mutex);
    const std::array<std::uint32_t, 2> actors{player1, player2};
    if (actors != g_duel.actors) {
        g_duel = Duel{};
        g_duel.actors = actors;
    }
    if (player1 == 0u || player2 == 0u) return;
    for (std::uint32_t j = 0; j < 2u; j++) {
        applyAttackSpeed(base, actors[j], g_duel.speed[j]);
        readStepInput(base, actors[j]);
        speedUpCharge(base, actors[j], g_duel.charge_wait[j], g_duel.charge_wait[1u - j].script);
        endSpentEffects(base, actors[j], g_duel.effect_hits[j]);
        renewArmor(base, actors[j], g_duel.armor[j]);
    }
    for (std::uint32_t j = 0; j < 2u; j++) {
        spinPlayer(base, actors[j], g_duel.spin[j]);
        if (!g_duel.on[j].untouchable()) pullOpponent(base, actors[1u - j], actors[j], g_duel.pull_centre[j]);
    }
    const std::array<std::uint32_t, 2> actions{tox2Read32(base, player1 + kAction),
                                               tox2Read32(base, player2 + kAction)};
    for (std::uint32_t j = 0; j < 2u; j++) {
        if (!isAction(actions[j], ActorAction::Attack)) g_duel.step_cancel[j] = false;
        const std::uint32_t attacker = 1u - j;
        const bool was_hard = g_duel.on[j].untouchable();
        if (g_duel.on[j].frame(actions[j], actions[attacker])) {
            ++g_duel.bonus_ac[attacker];
            giveVersusTp(base, actors[attacker], kTpHardKnockdownPermille);
        }
        if (g_duel.on[j].untouchable() != was_hard)
            logInfo("PVP: hard knockdown on player {} {}", j + 1u, was_hard ? "over" : "starts");
    }
}

std::uint32_t takeVersusBonusAc(std::uint32_t index) {
    const std::lock_guard lock(g_mutex);
    return std::exchange(g_duel.bonus_ac[index], 0u);
}

bool takeVersusCrit(std::uint32_t index) {
    const std::lock_guard lock(g_mutex);
    return std::exchange(g_duel.crit[index], false);
}

}  // namespace tox2
