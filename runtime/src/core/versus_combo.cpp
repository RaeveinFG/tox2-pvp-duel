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

#include "core/arte_commands.h"
#include "core/chase_camera.h"
#include "core/chase_link.h"
#include "core/chase_look.h"
#include "core/commitment.h"
#include "core/fight_state.h"
#include "core/guest_fighter.h"
#include "core/log.h"
#include "core/match_rounds.h"
#include "core/tc_counter.h"
#include "core/threads.h"
#include "core/training_frames.h"
#include "core/versus_rules.h"
#include "tox2/body_push.h"
#include "tox2/ppu.h"

namespace {
constexpr std::uint32_t kStatus = 0x4c;
constexpr std::uint32_t kTpNow = 0x14;  // in the status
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

// The string of a guest with normals of their own, and the action it was followed to.
struct FollowedString {
    tox2::OwnString string;
    std::uint32_t action = 0;
    std::uint32_t frame = 0;
};

struct Duel {
    std::array<std::uint32_t, 2> actors{};
    std::array<tox2::FighterMoment, 2> moments;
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
    std::array<FollowedString, 2> strings{};
    // The artes each player started with their motion the last time. All of them, since a wave can still be on its way
    // when the next arte starts.
    std::array<std::array<std::uint32_t, tox2::kArtePlaces>, 2> motion_artes{};
    std::array<bool, 2> by_motion{};            // the last arte this player pressed came from a motion
    std::array<tox2::ChaseLink, 2> chase{};     // the chase of each player on the other
    std::array<tox2::ChaseFlight, 2> flight{};  // how the other's link moves each player
    std::array<bool, 2> strong{};               // this player's last normal came from the button of the strong attacks
    std::array<bool, 2> bell{};                 // this player's mark has just come, and its sound has not
    std::array<std::uint32_t, 2> standstill{};  // both stand still for so many frames with this player's hit under way
    std::array<std::uint32_t, 2> warp_press{};  // frames for which the last press of the guard still brings the warp
    std::array<bool, 2> threw{};                // the attack this player is in threw the other in their link
    std::array<std::uint32_t, 2> thrower{};     // the last attack that did, by Ludger's numbers
    std::array<bool, 2> finisher{};             // the attack button has been down since that hit
    std::array<bool, 2> placed{};               // the warp or Finisher under way has put this player to their place
    // After a warp: the way it went through the opponent, and for how many frames the player is held at the end of it.
    std::array<std::array<float, 2>, 2> through{};
    std::array<std::uint32_t, 2> arriving{};
    std::array<tox2::DashRecovery, 2> dash{};  // of a fighter with the D-pad controls
    std::array<tox2::StepRecovery, 2> step{};  // of everybody else
    std::array<tox2::AttackContact, 2> contact{};
    std::array<tox2::ChargeHold, 2> charge{};
    std::array<bool, 2> basic{};  // the last attack of this player was a basic one
    std::array<tox2::StepOutOfMiss, 2> out_of_miss{};
    std::array<tox2::TcGauge, 2> tc{};  // of a fighter who has it in the place of AC
    std::array<bool, 2> chime{};        // the last TC of this player has just come back, and its sound has not
};

std::mutex g_mutex;
Duel g_duel;
bool g_miss_holds_guard = tox2::kMissHoldsGuard;  // only the unit tests change these two
bool g_block_holds_guard = tox2::kBlockHoldsGuard;
[[maybe_unused]] const bool g_duel_tracked = tox2::trackFightValue(g_duel, tox2::FightScope::Fight);

std::optional<std::uint32_t> playerOf(std::uint32_t actor) {
    if (actor == 0u || !tox2::pvpLocalVsDuel()) return std::nullopt;
    if (actor == g_duel.actors[0]) return 0u;
    if (actor == g_duel.actors[1]) return 1u;
    return std::nullopt;
}

std::optional<std::size_t> guestPlace(const std::uint8_t* base, std::uint32_t actor) {
    constexpr std::uint32_t kFighterRow = 0x44u;
    return tox2::guestOfRow(tox2Read32(base, actor + kFighterRow));
}
// The guest who `actor` is; null for one of the game's own fighters.
const tox2::GuestFighter* guestOf(const std::uint8_t* base, std::uint32_t actor) {
    const std::optional<std::size_t> place = guestPlace(base, actor);
    return place ? &tox2::guestFighter(*place) : nullptr;
}
bool isYuri(const std::uint8_t* base, std::uint32_t actor) { return guestPlace(base, actor).has_value(); }
// Whether `actor` is a guest with the D-pad controls.
bool dpadControls(const std::uint8_t* base, std::uint32_t actor) {
    const tox2::GuestFighter* const guest = guestOf(base, actor);
    return guest != nullptr && guest->dpad_controls;
}

// Whether a fighter touches the ground, by the bit the game itself goes by when it picks the reaction to a hit.
bool standsOnGround(const std::uint8_t* base, std::uint32_t actor) {
    return (tox2Read32(base, actor + 0x194u) & 0x40u) != 0u;
}

// What a hit of a guest's with that number does beyond its own reaction. Only Yuri's normals do something.
tox2::YuriHit guestHit(const tox2::GuestFighter& guest, std::uint32_t attack) {
    return guest.isYuri() ? tox2::yuriHit(tox2::ludgerNumber(attack)) : tox2::YuriHit::Plain;
}

// What an unblocked hit of Yuri's does; Plain for every other hit.
tox2::YuriHit yuriHitOf(const std::uint8_t* base, std::uint32_t hit) {
    const std::uint32_t attacker = tox2Read32(base, hit + 0x14u);
    if (tox2Read8(base, hit + kHitBlocked) != 0u || !playerOf(attacker)) return tox2::YuriHit::Plain;
    const tox2::GuestFighter* const guest = guestOf(base, attacker);
    return guest != nullptr ? guestHit(*guest, tox2Read32(base, hit + 0x2cu)) : tox2::YuriHit::Plain;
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

void setFacing(std::uint8_t* base, std::uint32_t actor, float turn) {
    const std::uint32_t node = modelNode(base, actor);
    tox2Write32(base, node + kNodeTurn, std::bit_cast<std::uint32_t>(turn));
    tox2Write32(base, node + kNodeFlags, tox2Read32(base, node + kNodeFlags) | kNodeMoved);
}

float numberAt(const std::uint8_t* base, std::uint32_t address) {
    return std::bit_cast<float>(tox2Read32(base, address));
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
    setFacing(base, actor,
              std::remainder(spin->start + tox2::spinTurn(spin->frame, spin->frames, spin->length),
                             2.0f * std::numbers::pi_v<float>));
}

// Where the camera of the fight stands, as an angle seen from the point it looks at.
float cameraYaw(const std::uint8_t* base) {
    constexpr std::uint32_t kBattleSystem = 0x010aed24u;  // points to the variable that holds it
    constexpr std::uint32_t kCamera = 0x68u;              // in the battle system
    constexpr std::uint32_t kYaw = 0x68u;                 // in the camera
    std::uint32_t at = tox2Read32(base, kBattleSystem);
    if (at != 0u) at = tox2Read32(base, at);
    if (at != 0u) at = tox2Read32(base, at + kCamera);
    return at != 0u ? numberAt(base, at + kYaw) : 0.0f;
}

constexpr std::uint32_t kLastAction = 0x18u;
constexpr std::uint32_t kConditions = 0x194u;
constexpr std::uint32_t kHoldsFreeRun = 0x10u;
constexpr std::uint32_t kSpeed = 0x100u;  // in the arena: x, y, z in units a second
constexpr std::uint32_t kPlace = 0xe8u;   // x, y, z
constexpr std::uint32_t kGroundHeight = 0x188u;

// Turns a fighter with the D-pad controls to the opponent after a run. Nothing is remembered: the way there follows
// from the two places and the facing of each frame. The slide goes on in its own direction.
void turnAfterRun(std::uint8_t* base, std::uint32_t actor, std::uint32_t opponent) {
    constexpr std::uint32_t kTurnsBy = 0x140u;  // what the game itself turns the fighter by; 1 in a slide: the speed
    if (!dpadControls(base, actor)) return;
    if ((tox2Read32(base, actor + kConditions) & kHoldsFreeRun) != 0u) return;
    const float most =
            tox2::turnAfterRunPerFrame(tox2Read32(base, actor + kAction), tox2Read32(base, actor + kLastAction),
                                       tox2Read32(base, actor + kActionFrame));
    if (most == 0.0f) return;
    const float x = numberAt(base, opponent + kPlace) - numberAt(base, actor + kPlace);
    const float z = numberAt(base, opponent + kPlace + 8u) - numberAt(base, actor + kPlace + 8u);
    if (x == 0.0f && z == 0.0f) return;
    tox2Write32(base, actor + kTurnsBy, 0u);
    const float now = facing(base, actor);
    const float next = tox2::turnedTowards(now, tox2::facingAlong(x, z), cameraYaw(base), most);
    if (next != now) setFacing(base, actor, next);
}

// Sends a dash out of free run into the direction of the stick, in its first frame; the game has aimed it at the
// opponent. The double tap on the D-pad is a step like everybody's and comes without free run.
void aimDash(std::uint8_t* base, std::uint32_t actor, std::uint32_t player) {
    constexpr std::uint32_t kStep = 0xfu;
    constexpr std::uint32_t kStickWay = 0x160u;  // the stick's direction in the arena, of length 1
    if (tox2Read32(base, actor + kAction) != kStep || tox2Read32(base, actor + kActionFrame) != 0u ||
        (tox2Read32(base, actor + kConditions) & kHoldsFreeRun) == 0u || tox2::runsAlongLine(player) ||
        !dpadControls(base, actor))
        return;
    const float x = numberAt(base, actor + kStickWay), z = numberAt(base, actor + kStickWay + 8u);
    if (std::fabs(x * x + z * z - 1.0f) > 0.01f) return;
    const float along = numberAt(base, actor + kSpeed), across = numberAt(base, actor + kSpeed + 8u);
    const float speed = std::sqrt(along * along + across * across);
    tox2Write32(base, actor + kSpeed, std::bit_cast<std::uint32_t>(x * speed));
    tox2Write32(base, actor + kSpeed + 8u, std::bit_cast<std::uint32_t>(z * speed));
    setFacing(base, actor, tox2::facingAlong(x, z));
}

// The number `actor` has for a move of the chase, 0 for everybody but a guest whose folder has them.
std::uint32_t chaseMove(const std::uint8_t* base, std::uint32_t actor, tox2::ChaseMove move) {
    const std::optional<std::size_t> guest = guestPlace(base, actor);
    return guest ? tox2::guestChaseMove(move, *guest) : 0u;
}
bool hasChase(const std::uint8_t* base, std::uint32_t actor) {
    return chaseMove(base, actor, tox2::ChaseMove::Warp) != 0u;
}

bool isKnockedOut(const std::uint8_t* base, std::uint32_t actor) {
    return tox2Read32(base, tox2Read32(base, actor + kStatus) + 0x10u) == 0u;
}

// Whether `player` has something on its way after an attack that threw the other in their link: a warp or the Finisher
// that is pressed already, or, close enough to them, another attack or a press for one that the game has noted. The run
// up to the opponent is no attack yet.
bool followsUp(const std::uint8_t* base, std::uint32_t player) {
    constexpr std::uint32_t kNoted = 0x350u;
    const std::uint32_t actor = g_duel.actors[player], opponent = g_duel.actors[1u - player];
    if (g_duel.finisher[player] || (g_duel.warp_press[player] > 0u && g_duel.chase[player].hasWarps())) return true;
    const std::uint32_t action = tox2Read32(base, actor + kAction);
    // The warp has done its part when it began. What counts after it is a hit.
    const std::uint32_t warp = chaseMove(base, actor, tox2::ChaseMove::Warp);
    if (tox2::isAttacking(action) && warp != 0u && tox2Read32(base, actor + kAttack) == warp) return false;
    const float x = numberAt(base, opponent + kPlace) - numberAt(base, actor + kPlace);
    const float z = numberAt(base, opponent + kPlace + 8u) - numberAt(base, actor + kPlace + 8u);
    constexpr float kReach = tox2::ChaseLink::kConfirmReach;
    if (tox2::runsUp(action) || x * x + z * z > kReach * kReach) return false;
    const bool other =
            !g_duel.threw[player] || tox2::ludgerNumber(tox2Read32(base, actor + kAttack)) != g_duel.thrower[player];
    return tox2Read32(base, actor + kNoted) != 0u || (tox2::isAttacking(action) && other);
}

// The link is over because nobody followed up, so the opponent is free: on the ground the hit stun ends, and in the air
// they fall as after any other launch, out of which the game lets them recover.
void setFree(std::uint8_t* base, std::uint32_t opponent) {
    constexpr std::uint32_t kActionTime = 0x24u;  // in seconds
    constexpr std::uint32_t kHitStunFrames = 0x3e8u, kReaction = 0x3e4u;
    constexpr std::uint32_t kStandUpFrames = 0x3ecu;  // after the hit stun; 26 with the attacks that start a link
    constexpr float kStandsUp = 4.0f;
    constexpr std::uint32_t kLaunches = 3u;  // the reaction to a hit that launches
    constexpr std::uint32_t kNextAction = 0x1cu, kNextIsNew = 0x28u;
    constexpr float kFramesPerSecond = 60.0f;
    constexpr float kInTheAir = 10.0f;
    if (!tox2::isAction(tox2Read32(base, opponent + kAction), tox2::ActorAction::HitStun)) return;
    if (numberAt(base, opponent + kPlace + 4u) - numberAt(base, opponent + kGroundHeight) > kInTheAir) {
        tox2Write32(base, opponent + kReaction, kLaunches);
        tox2Write32(base, opponent + kNextAction, static_cast<std::uint32_t>(tox2::ActorAction::Launched));
        base[opponent + kNextIsNew] = 1u;
        return;
    }
    const float now = numberAt(base, opponent + kActionTime) * kFramesPerSecond;
    if (numberAt(base, opponent + kHitStunFrames) > now)
        tox2Write32(base, opponent + kHitStunFrames, std::bit_cast<std::uint32_t>(now));
    if (numberAt(base, opponent + kStandUpFrames) > kStandsUp)
        tox2Write32(base, opponent + kStandUpFrames, std::bit_cast<std::uint32_t>(kStandsUp));
}

// Follows the link of a player on the other: counts the artes up to the mark, and while the link runs, whoever was hit
// stays in the hit stun until it is over.
void followChase(std::uint8_t* base, std::uint32_t player) {
    constexpr std::uint32_t kComboHits = 0x404u;  // on whoever is hit, unblocked ones
    constexpr std::uint32_t kActionTime = 0x24u;  // in seconds
    constexpr std::uint32_t kHitStunFrames = 0x3e8u;
    constexpr float kFramesPerSecond = 60.0f;
    constexpr float kLonger = 30.0f;  // at the end of the link they are free after that many frames
    const std::uint32_t actor = g_duel.actors[player], opponent = g_duel.actors[1u - player];
    if (!hasChase(base, actor)) return;
    tox2::ChaseLink& chase = g_duel.chase[player];
    const bool was_marked = chase.marked(), was_running = chase.running(), was_pinned = chase.pinned();
    if (isKnockedOut(base, actor) || isKnockedOut(base, opponent)) chase.end();
    const tox2::VersusCombo& combo = g_duel.on[1u - player];
    chase.frame(tox2Read32(base, opponent + kComboHits), combo.landedArtes(), combo.newestArte());
    if (chase.marked() && !was_marked) {
        g_duel.bell[player] = true;
        tox2::logInfo("PVP: player {} has the mark for the chase", player + 1u);
    }
    if (!tox2::isAction(tox2Read32(base, actor + kAction), tox2::ActorAction::Attack)) g_duel.threw[player] = false;
    if (!tox2::holdsAttack(player) || !g_duel.threw[player]) g_duel.finisher[player] = false;
    // While both stand still and he only begins to fly nobody can warp yet, but that is when people press the button
    // (RaeveinFG's session of 2026-12-25, 20:45: eight links without a warp). So the press waits as long as that.
    const bool too_early =
            chase.standsStill() || (g_duel.threw[player] && g_duel.flight[1u - player].done < tox2::kOpenAfterThrow);
    if (g_duel.warp_press[player] > 0u && !too_early) --g_duel.warp_press[player];
    if (chase.endUnlessFollowed(followsUp(base, player))) {
        tox2::logInfo("PVP: nobody followed up in the chase of player {}", player + 1u);
        setFree(base, opponent);
    }
    if (!chase.running()) {
        if (was_running) tox2::logInfo("PVP: the chase of player {} is over", player + 1u);
        g_duel.flight[1u - player] = {};
        g_duel.finisher[player] = false;
        g_duel.warp_press[player] = 0u;
        return;
    }
    if (was_pinned && !chase.pinned()) g_duel.flight[1u - player] = {};  // no hit came, so they fall
    const std::uint32_t action = tox2Read32(base, opponent + kAction);
    // Nothing sets them free while it runs, but a reset in Training puts both back at their starts.
    if (!chase.standsStill() && !tox2::isReacting(action)) chase.end();
    if (!tox2::isAction(action, tox2::ActorAction::HitStun)) return;
    const float until = numberAt(base, opponent + kActionTime) * kFramesPerSecond + kLonger;
    if (numberAt(base, opponent + kHitStunFrames) < until)
        tox2Write32(base, opponent + kHitStunFrames, std::bit_cast<std::uint32_t>(until));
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

bool hasGauge(const std::uint8_t* base, std::uint32_t actor) {
    const tox2::GuestFighter* const guest = guestOf(base, actor);
    return guest != nullptr && guest->tc_gauge;
}

// What `attack` takes out of the gauge of `actor`, and which of the two counts of basic attacks it belongs to.
// `strong`: it comes from the button of the strong attacks.
struct GaugeUse {
    tox2::TcCost cost = tox2::TcCost::Nothing;
    bool in_air = false;
};
GaugeUse gaugeUse(const std::uint8_t* base, std::uint32_t actor, std::uint32_t attack, bool strong) {
    const std::uint32_t number = tox2::ludgerNumber(attack);
    const bool launch = attack != 0u && attack == chaseMove(base, actor, tox2::ChaseMove::Launch);
    // What follows an attack that goes up is one in the air, also while the game still has the fighter on the ground.
    const auto normal = tox2::ownNormal(number);
    return {.cost = tox2::tcCost(number, isArte(base, attack), launch, strong),
            .in_air = normal ? tox2::isAirNormal(*normal) : !standsOnGround(base, actor)};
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

// Whether the mark of a chase is on the opponent of `player`. Then both strong attacks come out of every arte and every
// basic attack as an arte would, also when the string has had them before (RaeveinFG, 2026-12-26).
bool strongAttackStartsLink(std::uint32_t player) {
    return g_duel.chase[player].marked() && !g_duel.chase[player].running();
}

tox2::FighterMoment momentOf(const std::uint8_t* base, std::uint32_t actor, const tox2::OwnString& string) {
    constexpr std::uint32_t kState = 0x190u;
    constexpr std::uint32_t kListens = 0x40000u;  // set by the attack's script, 8 frames before the next one can start
    constexpr std::uint32_t kPressed = 0x350u;    // what the last press asks for, 0 for nothing
    const std::uint32_t action = tox2Read32(base, actor + kAction);
    const bool begins = tox2::attackBegins(action, tox2Read32(base, actor + kActionFrame));
    const bool on_ground = standsOnGround(base, actor);
    const auto player = playerOf(actor);
    const tox2::TcGauge* const gauge = player && hasGauge(base, actor) ? &g_duel.tc[*player] : nullptr;
    const bool spent = gauge != nullptr && !gauge->canUseBasic(!on_ground) && !gauge->canKnock();
    const std::uint32_t attack = tox2Read32(base, actor + kAttack);
    const bool in_arte = tox2::isAttacking(action) && isArte(base, attack) &&
                         attack != chaseMove(base, actor, tox2::ChaseMove::Launch);
    const tox2::DashRecovery dash = player ? g_duel.dash[*player] : tox2::DashRecovery{};
    return {.attack_begins = begins,
            // A press at the beginning of such a step waits for its end like one in an attack.
            .attacking = begins || tox2::isAttacking(action) || (player && g_duel.out_of_miss[*player].holdsAttacks()),
            .listens = (tox2Read32(base, actor + kState) & kListens) != 0u,
            .noted = tox2Read32(base, actor + kPressed) != 0u,
            .no_normals = spent || !tox2::nextOwnNormal(string, tox2::PressDirection::None, !on_ground),
            .no_artes = gauge != nullptr && !gauge->canUseArte(),
            .recovers = dash.on(),
            .dashed = dash.way(),
            .free = tox2::isFree(action) || (on_ground && tox2::isStep(action)),
            .can_jump = on_ground && tox2::canJump(action) && !dash.on(),
            .in_air = !on_ground,
            .tp = tox2Read32(base, tox2Read32(base, actor + kStatus) + kTpNow),
            .marked = player && strongAttackStartsLink(*player),
            .knocks = in_arte && gauge != nullptr && gauge->canKnock()};
}

// Follows the string of normals. Artes in between do not end it; it is over as soon as no attack runs.
void followString(const std::uint8_t* base, std::uint32_t actor, FollowedString& followed) {
    const tox2::GuestFighter* const guest = guestOf(base, actor);
    if (guest == nullptr || !guest->own_normals) return;
    const std::uint32_t action = tox2Read32(base, actor + kAction);
    if (!tox2::isAttacking(action)) {
        followed = {};
        return;
    }
    const std::uint32_t frame = tox2Read32(base, actor + kActionFrame);
    const bool new_attack = !tox2::isAttacking(followed.action) ||
                            (action == followed.action ? frame < followed.frame
                                                       : tox2::isAction(action, tox2::ActorAction::AttackStart));
    followed.action = action;
    followed.frame = frame;
    if (!new_attack) return;
    const auto normal = tox2::ownNormal(tox2::ludgerNumber(tox2Read32(base, actor + kAttack)));
    if (normal) followed.string = tox2::withOwnNormal(followed.string, *normal);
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
    const auto player = playerOf(actor);
    return (tox2::stepCancelsAlways(attack) && (!player || g_duel.charge[*player].left() == 0u)) ||
           (tox2::isAction(tox2Read32(base, actor + kAction), tox2::ActorAction::Attack) &&
            tox2::stepCancelsBeforeHit(attack, tox2Read32(base, actor + kActionFrame)));
}

// The way from one fighter to the other on the ground.
tox2::GroundWay wayTo(const std::uint8_t* base, std::uint32_t actor, std::uint32_t opponent) {
    const float x = numberAt(base, opponent + kPlace) - numberAt(base, actor + kPlace);
    const float z = numberAt(base, opponent + kPlace + 8u) - numberAt(base, actor + kPlace + 8u);
    const float distance = std::sqrt(x * x + z * z);
    return distance > 1.0f ? tox2::GroundWay{x / distance, z / distance} : tox2::GroundWay{0.0f, 1.0f};
}

// Whether the attack `actor` is in can miss. A move that the game lists as one of its system never touches anybody:
// Ludger's change of weapon, Alvin's charge and others. Neither does the warp of a chase.
bool canMiss(const std::uint8_t* base, std::uint32_t actor) {
    constexpr std::uint32_t kSystemMove = 13u;
    const std::uint32_t attack = tox2Read32(base, actor + kAttack);
    return kindOf(base, attack).value_or(kSystemMove) != kSystemMove &&
           attack != chaseMove(base, actor, tox2::ChaseMove::Warp);
}

bool isBasic(const std::uint8_t* base, std::uint32_t actor) {
    return kindOf(base, tox2Read32(base, actor + kAttack)) == kNormalAttack;
}

// Whether that attack has touched nobody, or was only blocked, so that no step comes out of it.
bool letsNoStepOut(const std::uint8_t* base, std::uint32_t actor, const tox2::AttackContact& contact) {
    return (contact.missed() || contact.onlyBlocked()) && canMiss(base, actor);
}

bool isAlvin(const std::uint8_t* base, std::uint32_t actor) {
    constexpr std::uint32_t kAlvin = 3u;
    return tox2Read32(base, tox2Read32(base, actor + kStatus) + 0x08u) == kAlvin;
}

// Takes back what a fighter has asked for in this frame while they recover from a step: to walk or run another way than
// it went, and, once they have asked for another way, a guard and a jump as well. Attacks may start.
void holdAfterStep(std::uint8_t* base, std::uint32_t actor, tox2::StepRecovery& recovery) {
    constexpr std::uint32_t kRequested = 0x1cu, kNothingRequested = 0xffffffffu;
    constexpr std::uint32_t kFreeRun = 4u, kRunning = 5u, kJumpStart = 7u, kGuarding = 0xau;
    constexpr std::uint32_t kStickWay = 0x160u;  // the stick's direction in the arena, of length 1
    const std::uint32_t action = tox2Read32(base, actor + kAction), frame = tox2Read32(base, actor + kActionFrame);
    if (recovery.left(action, frame) == 0u) return;
    const std::uint32_t requested = tox2Read32(base, actor + kRequested);
    bool waits = recovery.recovers() && (requested == kJumpStart || requested == kGuarding);
    if (requested == kFreeRun || requested == kRunning) {
        const tox2::GroundWay way{numberAt(base, actor + kStickWay), numberAt(base, actor + kStickWay + 8u)};
        // The computer walks without a stick.
        const bool by_stick = std::fabs(way[0] * way[0] + way[1] * way[1] - 1.0f) <= 0.01f;
        waits = by_stick ? recovery.refuses(way, action, frame) : recovery.recovers();
    }
    if (waits) tox2Write32(base, actor + kRequested, kNothingRequested);
}

constexpr std::uint32_t kStoredStep = 0x35cu, kNoStep = 0xffffffffu;

// Makes the game forget a press that it has noted too early in an attack that has touched nobody, or a step in one that
// has only been blocked.
void forgetEarlyPress(std::uint8_t* base, std::uint32_t actor, tox2::AttackContact& contact) {
    constexpr std::uint32_t kPressed = 0x350u, kPressedAttack = 0x358u, kPressedArte = 3u;
    const std::uint32_t pressed = tox2Read32(base, actor + kPressed);
    const bool blocked = contact.onlyBlocked();
    // The step out of a basic attack that has touched nobody comes as early as before, so it stays noted.
    const bool keeps_step = contact.missed() && isBasic(base, actor);
    const bool noted =
            (blocked || contact.missed()) &&
            ((pressed != 0u && !blocked) || (!keeps_step && tox2Read32(base, actor + kStoredStep) != kNoStep));
    if (!contact.forgets(noted && canMiss(base, actor), pressed == kPressedArte && !blocked)) return;
    if (blocked) {
        tox2Write32(base, actor + kStoredStep, kNoStep);
        return;
    }
    tox2Write32(base, actor + kPressed, 0u);
    tox2Write32(base, actor + kPressedAttack, 0u);
    if (!keeps_step) tox2Write32(base, actor + kStoredStep, kNoStep);
}

// Lets the game read the step input in an attack that a step cancels without a hit. An attack's script turns the
// reading on when its next move may be entered; the script of Alvin's charge never does.
void readStepInput(std::uint8_t* base, std::uint32_t actor) {
    constexpr std::uint32_t kAttackFlags = 0x190u;
    constexpr std::uint32_t kReadsNextMove = 0x40000u;
    if (!tox2::isAction(tox2Read32(base, actor + kAction), tox2::ActorAction::Attack)) return;
    if (!stepCancelsWithoutHit(base, actor)) {
        // A step asked for shortly before the charge lets it out is noted, and comes then. An older one is forgotten.
        const auto player = playerOf(actor);
        const std::uint32_t left = player ? g_duel.charge[*player].left() : 0u;
        if (left > tox2::StepRecovery::kEarly) tox2Write32(base, actor + kStoredStep, kNoStep);
        if (left == 0u || left > tox2::StepRecovery::kEarly) return;
    }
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
    float lift = air->lift;
    if (air->draws_to) {
        const float missing =
                numberAt(base, attacker + kPlace + 4u) + *air->draws_to - numberAt(base, actor + kPlace + 4u);
        lift = tox2::drawnLift(lift, missing);
    }
    speeds[0] = std::bit_cast<std::uint32_t>(air->push);
    speeds[1] = std::bit_cast<std::uint32_t>(lift);
    return true;
}

bool tox2YuriTaunts(const std::uint8_t* base, std::uint32_t actor, std::uint32_t motion) {
    constexpr std::uint32_t kTaunt = 27u;
    if (motion != kTaunt) return false;
    const tox2::GuestFighter* const guest = guestOf(base, actor);
    return guest != nullptr && guest->isYuri();
}

bool tox2VersusDuel() { return tox2::pvpLocalVsDuel(); }

bool tox2IsYuri(const std::uint8_t* base, std::uint32_t actor) { return isYuri(base, actor); }

std::uint32_t tox2GuestOf(const std::uint8_t* base, std::uint32_t actor) {
    const std::optional<std::size_t> place = guestPlace(base, actor);
    return place ? static_cast<std::uint32_t>(*place) + 1u : 0u;
}

const char* tox2GuestSounds(std::uint32_t guest) { return tox2::guestFighter(guest - 1u).sounds.c_str(); }

std::uint32_t tox2GuestVoice(const std::uint8_t* base, std::uint32_t actor) {
    const std::uint32_t guest = tox2GuestOf(base, actor);
    return guest != 0u && !tox2::guestFighter(guest - 1u).isYuri() ? guest : 0u;
}

bool tox2GuestLine(std::uint32_t guest, const char* line, char* label, std::size_t room) {
    const std::string own = std::string(tox2GuestSounds(guest)) + line;
    const bool there = own.size() < room && tox2::guestHasSound(own);
    tox2::logDebug("VERSUS: {}: line {}{}", tox2::guestFighter(guest - 1u).name, line,
                   there ? "" : ", no sound for it");
    if (!there) return false;
    std::memcpy(label, own.c_str(), own.size() + 1);
    return true;
}

std::uint32_t tox2YuriTablesRoom() { return tox2::yuriTablesRoom(); }

void tox2YuriTablesAt(std::uint32_t address) { tox2::setYuriTablesPlace(address); }

std::uint32_t tox2YuriFighterRow(std::uint32_t position) { return tox2::yuriFighterRow(position); }

std::uint32_t tox2YuriAttackList(std::uint32_t position) { return tox2::yuriAttackList(position); }

bool tox2BuildsYuri(const std::uint8_t* base, std::uint32_t actor) {
    constexpr std::uint32_t kLudger = 9u;
    constexpr std::uint32_t kCharacter = 0x2cu;
    constexpr std::uint32_t kPosition = 0x30u;
    constexpr std::uint32_t kSide = 0x34u;  // 0 the party, 1 the enemies
    return actor != 0u && tox2Read32(base, actor + kCharacter) == kLudger && tox2Read32(base, actor + kSide) == 0u &&
           tox2::yuriFighterRow(tox2Read32(base, actor + kPosition)) != 0u;
}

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

bool tox2PassesOver(const std::uint8_t* base, std::uint32_t actor, std::uint32_t object) {
    constexpr std::uint32_t kObjectRecord = 0x8cu;
    const std::lock_guard lock(g_mutex);
    if (!playerOf(actor) || !standsOnGround(base, actor)) return false;
    const std::optional<tox2::AirHit> air = tox2::yuriAirHit(tox2Read32(base, object + kObjectRecord));
    return air && air->only_in_air;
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
    const auto player = playerOf(actor);
    if (!player) return;
    g_duel.both_triggers[*player] = both && isYuri(base, actor);
    if (const auto by_motion = tox2::arteByMotion(*player)) g_duel.by_motion[*player] = *by_motion;
}

bool tox2ExtraArtes(std::uint32_t actor, std::uint32_t artes[8]) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    const auto extra = player ? tox2::extraArtes(*player) : std::nullopt;
    if (!extra) return false;
    static_assert(tox2::kButtonPlaces == 8u);
    std::ranges::copy(*extra, artes);
    return true;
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
    if (tox2::yuriLimitBreak(*guestPlace(base, actor)) == tox2::LimitBreak::BothTriggers)
        return g_duel.both_triggers[*player] || g_duel.queued_break[*player] == attack;
    // What opens the combo decides: after a regular arte the altered ones break the limits; when an altered arte came
    // first, the whole combo keeps to the normal rules and the normal cost.
    const std::uint32_t opener = g_duel.on[1u - *player].firstArte();
    return opener != 0u && !isAltered(base, actor, opener);
}

void tox2GuestAttacks(const std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    const std::uint32_t attack = tox2Read32(base, actor + kAttack);
    if (!player) return;
    if (hasGauge(base, actor)) {
        const GaugeUse use = gaugeUse(base, actor, attack, g_duel.strong[*player]);
        tox2::TcGauge& gauge = g_duel.tc[*player];
        switch (use.cost) {
            case tox2::TcCost::Arte: gauge.arteStarts(use.in_air); break;
            case tox2::TcCost::Basic: gauge.basicStarts(use.in_air); break;
            case tox2::TcCost::Knock: gauge.knockStarts(); break;
            case tox2::TcCost::Launch: gauge.launchStarts(); break;
            case tox2::TcCost::Nothing: break;
        }
        if (tox2::isStrong(use.cost) && g_duel.chase[*player].running()) gauge.strongInLink();
    }
    if (!isArte(base, attack)) return;
    auto& artes = g_duel.motion_artes[*player];
    std::ranges::replace(artes, attack, 0u);
    if (!g_duel.by_motion[*player]) return;
    if (const auto place = std::ranges::find(artes, 0u); place != artes.end()) *place = attack;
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

std::uint32_t tox2GuestOfHit(const std::uint8_t* base, std::uint32_t hit) {
    const std::lock_guard lock(g_mutex);
    const std::uint32_t attacker = tox2Read32(base, hit + 0x14u);
    return playerOf(attacker) ? tox2GuestOf(base, attacker) : 0u;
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

bool tox2RunsFromStep(const std::uint8_t* base, std::uint32_t actor) {
    if (!dpadControls(base, actor)) return false;
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    return player && tox2::runsFromStep(tox2Read32(base, actor + kAction), tox2Read32(base, actor + kActionFrame),
                                        (tox2Read32(base, actor + kConditions) & kHoldsFreeRun) != 0u,
                                        tox2::holdsDirection(*player));
}

bool tox2CanDash(const std::uint8_t* base, std::uint32_t actor) {
    if (!dpadControls(base, actor)) return false;
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    // The run back on the D-pad is free run for the game, but it has the double tap for its step.
    return player && !tox2::runsAlongLine(*player) && g_duel.dash[*player].canDash() &&
           tox2::dashesFromRun(tox2Read32(base, actor + kAction),
                               (tox2Read32(base, actor + kConditions) & kHoldsFreeRun) != 0u,
                               standsOnGround(base, actor));
}

bool tox2RecoversFromDash(std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    return player && g_duel.dash[*player].refuses();
}

bool tox2RecoversFromStep(const std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    return player && !dpadControls(base, actor) &&
           g_duel.step[*player].left(tox2Read32(base, actor + kAction), tox2Read32(base, actor + kActionFrame)) != 0u;
}

bool tox2RefusesStep(const std::uint8_t* base, std::uint32_t actor, std::uint32_t step, bool* comes_later) {
    const std::lock_guard lock(g_mutex);
    *comes_later = false;
    const auto player = playerOf(actor);
    if (!player) return false;
    const std::uint32_t action = tox2Read32(base, actor + kAction), frame = tox2Read32(base, actor + kActionFrame);
    tox2::StepRecovery& recovery = g_duel.step[*player];
    *comes_later = recovery.left(action, frame) <= tox2::StepRecovery::kEarly;
    return recovery.refuses(tox2::StepRecovery::wayOf(step, wayTo(base, actor, g_duel.actors[1u - *player])), action,
                            frame);
}

bool tox2HasMissed(const std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    return player && g_duel.contact[*player].missed() && canMiss(base, actor);
}

bool tox2MissHoldsGuard() { return g_miss_holds_guard; }

bool tox2MissLetsStepOut(const std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    return player && g_duel.contact[*player].missed() && isBasic(base, actor) &&
           tox2Read32(base, actor + kActionFrame) >= tox2::StepOutOfMiss::kStepFrom;
}

bool tox2StepHoldsAttacks(std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    return player && g_duel.out_of_miss[*player].holdsAttacks();
}

bool tox2OnlyBlocked(const std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    return player && g_duel.contact[*player].onlyBlocked() && canMiss(base, actor);
}

bool tox2BlockHoldsGuard() { return g_block_holds_guard; }

bool tox2MayCharge(const std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    return player && isAlvin(base, actor) && letsNoStepOut(base, actor, g_duel.contact[*player]);
}

void tox2NoteAttackEnd(std::uint32_t actor, std::uint32_t frames) {
    const std::lock_guard lock(g_mutex);
    if (const auto player = playerOf(actor)) g_duel.charge[*player].arteEndsIn(frames);
}

double tox2OwnBlend(const std::uint8_t* base, std::uint32_t actor, std::uint32_t motion, double frames) {
    constexpr std::uint32_t kMotion = 0x25cu;
    const tox2::GuestFighter* const guest = guestOf(base, actor);
    if (guest == nullptr || !guest->own_normals) return frames;
    const std::lock_guard lock(g_mutex);
    return playerOf(actor) ? tox2::ownBlend(tox2Read32(base, actor + kMotion), motion, frames) : frames;
}

bool tox2StrongStep(const std::uint8_t* base, std::uint32_t actor, float speed[2]) {
    constexpr float kFramesPerSecond = 60.0f;
    const tox2::GuestFighter* const guest = guestOf(base, actor);
    if (guest == nullptr || !guest->own_normals ||
        !tox2::isAction(tox2Read32(base, actor + kAction), tox2::ActorAction::Attack))
        return false;
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player) return false;
    const std::uint32_t opponent = g_duel.actors[1u - *player];
    const float x = numberAt(base, opponent + kPlace) - numberAt(base, actor + kPlace);
    const float z = numberAt(base, opponent + kPlace + 8u) - numberAt(base, actor + kPlace + 8u);
    const float distance = std::sqrt(x * x + z * z);
    const std::uint32_t attack = tox2Read32(base, actor + kAttack);
    const auto step =
            tox2::strongStep(tox2::ludgerNumber(attack), g_duel.strong[*player], tox2Read32(base, actor + kActionFrame),
                             distance, attack != 0u && attack == chaseMove(base, actor, tox2::ChaseMove::Launch));
    if (!step) return false;
    const float part = distance > 1.0f ? *step * kFramesPerSecond / distance : 0.0f;
    speed[0] = x * part;
    speed[1] = z * part;
    return true;
}

bool tox2StandsForAttack(const std::uint8_t* base, std::uint32_t actor) {
    if (!dpadControls(base, actor) || tox2::goesOnWithItsWay(tox2::ludgerNumber(tox2Read32(base, actor + kAttack))))
        return false;
    const std::lock_guard lock(g_mutex);
    return playerOf(actor) &&
           tox2::standsForAttack(tox2Read32(base, actor + kAction), tox2Read32(base, actor + kLastAction),
                                 tox2Read32(base, actor + kActionFrame), standsOnGround(base, actor));
}

bool tox2StopsShort(const std::uint8_t* base, std::uint32_t actor) {
    constexpr std::uint32_t kStopping = 6u;
    if (tox2Read32(base, actor + kAction) != kStopping || !dpadControls(base, actor)) return false;
    const std::lock_guard lock(g_mutex);
    return playerOf(actor).has_value();
}

double tox2StoppingFriction(const std::uint8_t* base, std::uint32_t actor, double frame_time) {
    if (!(frame_time > 0.0)) return 0.0;
    const double speed = std::hypot(tox2ReadF32(base, actor + kSpeed), tox2ReadF32(base, actor + kSpeed + 8u));
    const double left = tox2::stoppingSpeed(speed, tox2Read32(base, actor + kActionFrame));
    // The game stops whoever is slower than the friction. One that is only as high can leave a rest.
    return (left > 0.0 ? std::max(speed - left, 0.0) : speed + 1.0) / frame_time;
}

bool tox2NeverWalksBack(const std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    return playerOf(actor) && dpadControls(base, actor);
}

bool tox2NotOfGuest(const std::uint8_t* base, std::uint32_t actor, std::uint32_t attack) {
    constexpr std::uint32_t kKind = 8u, kWeapon = 12u;
    const std::optional<std::size_t> guest = guestPlace(base, actor);
    if (!guest) return false;
    const std::uint32_t row = arteRow(base, attack);
    return tox2::foreignToGuest(*guest, attack, row != 0u ? tox2Read32(base, row + kKind) : kNormalAttack,
                                row != 0u ? tox2Read32(base, row + kWeapon) : 0u);
}

bool tox2NotTheNextNormal(const std::uint8_t* base, std::uint32_t actor, std::uint32_t attack) {
    constexpr std::uint32_t kPress = 0x350u;  // the kind of the press: 1 for a normal, 2 for a strong attack
    constexpr std::uint32_t kStrong = 2u;
    constexpr std::uint32_t kPressDirection = 0x354u;
    const tox2::GuestFighter* const guest = guestOf(base, actor);
    if (guest == nullptr || !guest->own_normals) return false;
    const auto normal = tox2::ownNormal(tox2::ludgerNumber(attack));
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player) return false;
    // Once hers are refused the game goes on to the normals of Ludger's other weapons, and those are none of hers.
    if (!normal) return kindOf(base, attack) == kNormalAttack;
    const auto direction = static_cast<tox2::PressDirection>(tox2Read32(base, actor + kPressDirection));
    const std::uint32_t press = tox2Read32(base, actor + kPress);
    if (press == kStrong && *normal == tox2::OwnNormal::AirBreakAway && !standsOnGround(base, actor) &&
        strongAttackStartsLink(*player)) {
        g_duel.strong[*player] = true;  // whatever the string had before
        return false;
    }
    if (tox2::nextOwnNormal(g_duel.strings[*player].string, direction, !standsOnGround(base, actor),
                            press == kStrong) != normal)
        return true;
    // The game forgets the press before the attack begins.
    if (press != 0u) g_duel.strong[*player] = press == kStrong;
    return false;
}

bool tox2TcRefuses(const std::uint8_t* base, std::uint32_t actor, std::uint32_t attack) {
    constexpr std::uint32_t kPress = 0x350u;  // the kind of the press: 1 for a normal, 2 for a strong attack
    constexpr std::uint32_t kStrong = 2u;
    if (!hasGauge(base, actor)) return false;
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player) return false;
    const GaugeUse use = gaugeUse(base, actor, attack, tox2Read32(base, actor + kPress) == kStrong);
    const tox2::TcGauge& gauge = g_duel.tc[*player];
    switch (use.cost) {
        case tox2::TcCost::Arte: return !gauge.canUseArte();
        case tox2::TcCost::Basic: return !gauge.canUseBasic(use.in_air);
        case tox2::TcCost::Knock: return !gauge.canKnock() && !strongAttackStartsLink(*player);
        case tox2::TcCost::Launch: return !gauge.canLaunch() && !strongAttackStartsLink(*player);
        case tox2::TcCost::Nothing: break;
    }
    return false;
}

bool tox2RunsAlready(const std::uint8_t* base, std::uint32_t actor, std::uint32_t attack) {
    // The fighter stood in the second one for good, and not even the reset of Training ended it (RaeveinFG, 2026-12-25:
    // "she is getting stuck", with the launch of a chase; 2026-12-26 with an arte that had missed, since one that lands
    // is refused for the rest of the combo anyway).
    if (attack == 0u || !tox2::isAction(tox2Read32(base, actor + kAction), tox2::ActorAction::Attack) ||
        tox2Read32(base, actor + kAttack) != attack || guestOf(base, actor) == nullptr)
        return false;
    return isArte(base, attack) || attack == chaseMove(base, actor, tox2::ChaseMove::Launch);
}

bool tox2FollowsBreak(const std::uint8_t* base, std::uint32_t actor, std::uint32_t attack) {
    const std::uint32_t running = tox2Read32(base, actor + kAttack);
    if (!tox2::isAction(tox2Read32(base, actor + kAction), tox2::ActorAction::Attack) || running == 0u) return false;
    const tox2::GuestFighter* const guest = guestOf(base, actor);
    if (guest == nullptr || !guest->own_normals) return false;
    const std::uint32_t launch = chaseMove(base, actor, tox2::ChaseMove::Launch);
    // These are strong attacks for the game, no artes, so its table need not be asked.
    const auto breaks = [&](std::uint32_t of) {
        const std::uint32_t number = tox2::ludgerNumber(of);
        const auto normal = tox2::ownNormal(number);
        return tox2::isStrong(tox2::tcCost(number, false, launch != 0u && of == launch, false)) ||
               (normal && tox2::isBreakAttack(*normal));
    };
    const auto normal = [](std::uint32_t of) { return tox2::ownNormal(tox2::ludgerNumber(of)); };
    if (!breaks(running) || (!breaks(attack) && !normal(attack))) return false;
    // The last attack of a string is one as well. Under the mark the other two come out of that too, but not out of
    // each other: there the first of them starts the link.
    constexpr std::uint32_t kPress = 0x350u, kStrong = 2u;
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    const bool to_link = !normal(attack) || tox2Read32(base, actor + kPress) == kStrong;
    return !(to_link && normal(running) && player && !g_duel.strong[*player] && strongAttackStartsLink(*player));
}

bool tox2HitInLink(const std::uint8_t* base, std::uint32_t actor, std::uint32_t hit) {
    constexpr float kHitStun = 60.0f;  // followChase() makes it longer for as long as the link runs
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player || tox2Read32(base, hit + 0x14u) != g_duel.actors[1u - *player]) return false;
    if (!g_duel.chase[1u - *player].running() || tox2Read8(base, hit + kHitBlocked) != 0u || isKnockedOut(base, actor))
        return false;
    g_duel.standing_hit_stun[*player] = kHitStun;
    return true;
}

bool tox2TakeBell(std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    return player && std::exchange(g_duel.bell[*player], false);
}

bool tox2TakeChime(std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    return player && std::exchange(g_duel.chime[*player], false);
}

double tox2TakeStandstill(std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    return player ? std::exchange(g_duel.standstill[1u - *player], 0u) : 0.0;
}

bool tox2LinkMoves(const std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    return player && g_duel.flight[*player].on &&
           tox2::isAction(tox2Read32(base, actor + kAction), tox2::ActorAction::HitStun);
}

void tox2LinkSpeed(std::uint32_t actor, double frame_time, float speed[3]) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    std::fill_n(speed, 3, 0.0f);
    if (!player || g_duel.chase[1u - *player].standsStill()) return;
    std::ranges::copy(g_duel.flight[*player].step(static_cast<float>(frame_time) * 60.0f), speed);
}

bool tox2ChaseRuns(std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    return player && g_duel.chase[*player].running();
}

std::uint32_t tox2NextChaseMove(const std::uint8_t* base, std::uint32_t actor, bool guard_pressed) {
    // Set while the running attack lets the next one start. Its script says from when to when.
    constexpr std::uint32_t kWindows = 0x1a0u;
    constexpr std::uint32_t kAttackWindow = 8u;
    constexpr std::uint32_t kRemembered = 8u;  // frames, as for every other press
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player || !g_duel.chase[*player].running()) return 0u;
    if (guard_pressed) g_duel.warp_press[*player] = kRemembered;
    if (g_duel.chase[*player].standsStill()) return 0u;
    const std::uint32_t action = tox2Read32(base, actor + kAction);
    const bool attacks = tox2::isAction(action, tox2::ActorAction::Attack);
    // The attacks that throw have no window of their own, because nothing follows them outside of a link.
    const bool open = (tox2Read32(base, actor + kWindows) & kAttackWindow) != 0u ||
                      (g_duel.threw[*player] && g_duel.flight[1u - *player].done >= tox2::kOpenAfterThrow);
    const std::uint32_t warp = chaseMove(base, actor, tox2::ChaseMove::Warp);
    if (g_duel.finisher[*player] && attacks && open) {
        g_duel.finisher[*player] = false;
        g_duel.chase[*player].followedUp();
        return chaseMove(base, actor, tox2::ChaseMove::Finisher);
    }
    if (g_duel.warp_press[*player] == 0u || !g_duel.chase[*player].hasWarps() ||
        !tox2::canWarp(action, open, attacks && tox2Read32(base, actor + kAttack) == warp))
        return 0u;
    constexpr std::uint32_t kWholeAc = 32u;  // more than anybody has; it never goes over the most they may have
    g_duel.warp_press[*player] = 0u;
    // It gives the whole string back, and the AC or the basic attacks of the gauge (RaeveinFG, 2026-12-25).
    g_duel.strings[*player] = {};
    if (!hasGauge(base, actor)) g_duel.bonus_ac[*player] += kWholeAc;
    g_duel.chase[*player].warp();
    g_duel.tc[*player].warps();
    return warp;
}

bool tox2IsChaseAttack(const std::uint8_t* base, std::uint32_t actor, std::uint32_t attack, bool* warps) {
    const std::uint32_t warp = chaseMove(base, actor, tox2::ChaseMove::Warp);
    if (warp == 0u || (attack != warp && attack != chaseMove(base, actor, tox2::ChaseMove::Finisher))) return false;
    *warps = attack == warp;
    return true;
}

bool tox2IsChaseMove(const std::uint8_t* base, std::uint32_t actor, bool* warps) {
    return tox2IsChaseAttack(base, actor, tox2Read32(base, actor + kAttack), warps);
}

constexpr std::uint32_t kArrivalFrames = 5u;

// At the edge of the arena there is no room behind the opponent. The game keeps the fighter inside, and pushes two
// bodies in one spot apart to any side. So the opponent makes room, and until then she is put behind them again in
// every frame. Nobody can see her yet. Caller holds g_mutex.
static bool makesRoom(const std::uint8_t* base, std::uint32_t player, float place[3]) {
    constexpr float kRoomFrames = 3.0f;
    constexpr float kNearEnough = 5.0f;
    std::uint32_t& frames = g_duel.arriving[player];
    if (frames == 0u) return false;
    const std::uint32_t actor = g_duel.actors[player], opponent = g_duel.actors[1u - player];
    const std::array<float, 2>& way = g_duel.through[player];
    const std::array<float, 2> other{numberAt(base, opponent + kPlace), numberAt(base, opponent + kPlace + 8u)};
    if (frames == kArrivalFrames) {  // the game has moved her for the first time since the warp
        const float behind = (numberAt(base, actor + kPlace) - other[0]) * way[0] +
                             (numberAt(base, actor + kPlace + 8u) - other[1]) * way[1];
        const float missing = tox2::kWarpBehind - std::max(behind, 0.0f);
        if (missing < kNearEnough) {
            frames = 0u;
            return false;
        }
        tox2::ChaseFlight& flight = g_duel.flight[1u - player];
        flight = {.by = {.away = missing, .frames = kRoomFrames},
                  .direction = {-way[0], -way[1]},
                  .done = 0.0f,
                  .on = true,
                  .stays = flight.on && flight.stays};
    }
    --frames;
    place[0] = other[0] + way[0] * tox2::kWarpBehind;
    place[1] = numberAt(base, actor + kPlace + 4u);
    place[2] = other[1] + way[1] * tox2::kWarpBehind;
    return true;
}

// The spikes hold the opponent of `player` where they are, and the game does not move them. Caller holds g_mutex.
static void pinOpponent(std::uint32_t player) {
    g_duel.chase[player].pin();
    g_duel.flight[1u - player] = {.by = {}, .on = true, .stays = true};
}

bool tox2ChasePlace(std::uint8_t* base, std::uint32_t actor, float place[3]) {
    bool warps = false;
    const bool moves = tox2::isAction(tox2Read32(base, actor + kAction), tox2::ActorAction::Attack) &&
                       tox2IsChaseMove(base, actor, &warps);
    const std::uint32_t frame = tox2Read32(base, actor + kActionFrame);
    const bool arrives = moves && frame == (warps ? tox2::kWarpArrives : tox2::kFinisherArrives);
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player) return false;
    if (!moves || !warps) g_duel.arriving[*player] = 0u;
    if (moves && frame == (warps ? tox2::kWarpPins : tox2::kFinisherArrives)) pinOpponent(*player);
    // In slow motion the same frame of the attack lasts for several of the fight.
    if (std::exchange(g_duel.placed[*player], arrives) || !arrives) return makesRoom(base, *player, place);
    const std::uint32_t opponent = g_duel.actors[1u - *player];
    const std::array<float, 3> other{numberAt(base, opponent + kPlace), numberAt(base, opponent + kPlace + 4u),
                                     numberAt(base, opponent + kPlace + 8u)};
    const std::array<float, 2> way{other[0] - numberAt(base, actor + kPlace),
                                   other[2] - numberAt(base, actor + kPlace + 8u)};
    const float ground = numberAt(base, opponent + kGroundHeight);
    const std::array<float, 3> at = tox2::chasePlace(other, way, ground, !warps);
    std::ranges::copy(at, place);
    if (at[1] > ground) {
        // The game puts whoever stands on the ground back onto it, as long as one of these two says that they do.
        constexpr std::uint32_t kConditions = 0x190u;
        constexpr std::uint32_t kKeptOnGround = 0x100u, kOnGround = 0x40u;
        tox2Write32(base, actor + kConditions, tox2Read32(base, actor + kConditions) & ~kKeptOnGround);
        tox2Write32(base, actor + kConditions + 4u, tox2Read32(base, actor + kConditions + 4u) & ~kOnGround);
    }
    setFacing(base, actor, tox2::facingAlong(other[0] - at[0], other[2] - at[2]));
    if (warps) {
        g_duel.through[*player] = {(at[0] - other[0]) / tox2::kWarpBehind, (at[2] - other[2]) / tox2::kWarpBehind};
        g_duel.arriving[*player] = kArrivalFrames;
    }
    return true;
}

tox2::ChaseShot tox2::chaseShot(const std::uint8_t* base) {
    const std::lock_guard lock(g_mutex);
    for (std::size_t player = 0; player < 2u; ++player) {
        const std::uint32_t actor = g_duel.actors[player];
        if (actor == 0u || !hasChase(base, actor)) continue;
        bool warps = false;
        std::optional<std::uint32_t> finisher;
        if (isAction(tox2Read32(base, actor + kAction), ActorAction::Attack) && tox2IsChaseMove(base, actor, &warps) &&
            !warps)
            finisher = tox2Read32(base, actor + kActionFrame);
        const ChaseShot shot = chaseShotOf(player, g_duel.chase[player], g_duel.flight[1u - player], finisher);
        if (shot.kind != ChaseShot::Kind::None || shot.dark) return shot;
    }
    return {};
}

void tox2::noteChaseCamera(const std::uint8_t* base, const CameraView& camera, float lens) {
    const std::lock_guard lock(g_mutex);
    if (g_duel.actors[0] == 0u || g_duel.actors[1] == 0u ||
        (!hasChase(base, g_duel.actors[0]) && !hasChase(base, g_duel.actors[1])))
        return forgetChaseView();
    ChaseView view{.camera = camera, .lens = lens, .links = g_duel.chase, .opponents = {}};
    for (std::size_t player = 0; player < 2u; ++player) {
        for (std::uint32_t i = 0; i < 3u; ++i)
            view.opponents[player][i] = numberAt(base, g_duel.actors[1u - player] + kPlace + i * 4u);
    }
    noteChaseView(view);
}

std::uint32_t tox2StepLanding(const std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const tox2::GuestFighter* const guest = playerOf(actor) ? guestOf(base, actor) : nullptr;
    if (guest == nullptr) return 0u;
    const std::optional<std::size_t> step =
            tox2::landsFromStep(tox2Read32(base, actor + kAction), tox2Read32(base, actor + kLastAction));
    return step ? guest->step_landings[*step] : 0u;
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
    const tox2::GuestFighter* const guest = playerOf(attacker) ? guestOf(base, attacker) : nullptr;
    if (guest == nullptr) return full;
    const std::uint32_t attack = tox2Read32(base, hit + 0x2cu);
    const std::uint32_t data = tox2Read32(base, hit + 0xacu);
    const float share =
            std::bit_cast<float>(tox2Read32(base, hit + 0x74u)) * std::bit_cast<float>(tox2Read32(base, data + 0x24u));
    const std::uint32_t action = tox2Read32(base, actor + kAction);
    const bool ground_hit = tox2Read8(base, data + 0x66u) != 0u || tox2Read8(base, data + 0x6cu) != 0u;
    const tox2::YuriHit kind = guestHit(*guest, attack);
    const bool pickup =
            kind == tox2::YuriHit::LightLaunch || kind == tox2::YuriHit::PickUp || isLimitless(base, attacker, attack);
    const bool cut = pickup && action >= 0x18u && action <= 0x1bu && !ground_hit;
    const std::uint32_t damage = cut ? full * kGroundCut : full;
    tox2::logInfo("PVP: {} attack {:#x} record {:#x}: {:.0f} %, opponent action {:#x}, {} -> {}", guest->name, attack,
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
        const auto& motion_artes = g_duel.motion_artes[1u - *player];
        damaging.by_motion = std::ranges::find(motion_artes, damaging.attack) != motion_artes.end();
        damaging.attacker_character = tox2Read32(base, tox2Read32(base, opponent + kStatus) + 0x08u);
        const tox2::ChaseLink& chase = g_duel.chase[1u - *player];
        if (chase.running() || chase.damagePercent() < 100u) damaging.chase_percent = chase.damagePercent();
    }
    const std::uint32_t damage = tox2::versusDamage(full, tox2::pvpDamagePercent(), damaging);
    tox2::logInfo("PVP: damage to player {}: {} -> {} of {} HP, attack {:#x} ({}{}{}{})", *player + 1u, full, damage,
                  hp, damaging.attack, damaging.arte ? "arte" : "normal attack",
                  damaging.from_behind ? ", from behind" : "", damaging.by_motion ? ", by motion" : "",
                  damaging.chase_percent ? std::format(", {} % in the link", *damaging.chase_percent) : "");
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

// What an unblocked hit of `player` does to their chase. Caller holds g_mutex.
static void hitInChase(const std::uint8_t* base, std::uint32_t player, std::uint32_t attack) {
    ChaseLink& chase = g_duel.chase[player];
    const std::uint32_t launch = ludgerNumber(chaseMove(base, g_duel.actors[player], ChaseMove::Launch));
    const bool launches = launch != 0u && attack == launch;
    const bool breaks = launches || startsChase(attack, g_duel.strong[player]);
    if (breaks && chase.strongAttackHit()) {
        g_duel.standstill[player] = ChaseLink::kStandstill;
        g_duel.tc[player].strongInLink();
        logInfo("PVP: the chase of player {} starts", player + 1u);
    }
    if (!chase.running()) return;
    if (breaks) g_duel.tc[player].refill();
    chase.letGo();
    chase.followedUp();
    if (attack == ludgerNumber(chaseMove(base, g_duel.actors[player], ChaseMove::Finisher))) {
        chase.end();
        return;
    }
    const std::uint32_t actor = g_duel.actors[player], opponent = g_duel.actors[1u - player];
    std::optional<ChaseThrow> by = chaseThrow(!launches                     ? attack
                                              : standsOnGround(base, actor) ? kThrowsUp
                                                                            : kThrowsDown);
    g_duel.threw[player] = by.has_value();
    g_duel.thrower[player] = by ? attack : 0u;
    g_duel.finisher[player] = by && holdsAttack(player);
    if (!by) {
        g_duel.flight[1u - player] = {};
        return;
    }
    if (!chase.standsStill()) {  // it does already when this hit started the link
        chase.standAgain();
        g_duel.standstill[player] = ChaseLink::kShortStandstill;
    }
    chase.waitForFollowUp(tox2Read32(base, actor + kActionFrame));
    if (by->to_ground)
        by->down = std::max(numberAt(base, opponent + kPlace + 4u) - numberAt(base, opponent + kGroundHeight), 0.0f);
    // Away from the fighter, along the line between the two.
    const float x = numberAt(base, opponent + kPlace) - numberAt(base, actor + kPlace);
    const float z = numberAt(base, opponent + kPlace + 8u) - numberAt(base, actor + kPlace + 8u);
    const float distance = std::sqrt(x * x + z * z);
    const std::array<float, 2> direction =
            distance > 1.0f ? std::array{x / distance, z / distance} : std::array{0.0f, 1.0f};
    g_duel.flight[1u - player] = {.by = *by, .direction = direction, .done = 0.0f, .on = true, .stays = by->stays()};
}

void versusComboHit(std::uint8_t* base, std::uint32_t actor, std::uint32_t hit) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player) return;
    const bool blocked = tox2Read8(base, hit + kHitBlocked) != 0u;
    const std::uint32_t attack = tox2Read32(base, hit + 0x2cu);
    const bool arte = isArte(base, attack);
    const std::uint32_t attacker = tox2Read32(base, hit + 0x14u);
    // A hit that armor takes without a flinch has touched as well. What attacks pass through never gets here.
    if (attacker == g_duel.actors[1u - *player]) g_duel.contact[1u - *player].touch(attack, blocked);
    if (tox2Read8(base, hit + 0x64u) != 0u) return;  // the actor did not flinch
    g_duel.on[*player].hit(attack, arte, blocked, isLimitless(base, attacker, attack));
    if (arte && !blocked && attacker == g_duel.actors[1u - *player]) g_duel.chase[1u - *player].arteHit(attack);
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
    if (!blocked && attacker == g_duel.actors[1u - *player] && hasChase(base, attacker))
        hitInChase(base, 1u - *player, tox2::ludgerNumber(attack));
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
    constexpr std::uint32_t kPush = 0xf4u;
    if (!pullsOpponent(tox2Read32(base, caster + kAction), tox2Read32(base, caster + kAttack))) {
        centre.reset();
        return;
    }
    const auto number = [base](std::uint32_t address) { return std::bit_cast<float>(tox2Read32(base, address)); };
    const std::array<float, 2> place{number(opponent + kPlace), number(opponent + kPlace + 8u)};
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

std::uint32_t versusActor(std::uint32_t index) {
    const std::lock_guard lock(g_mutex);
    return pvpLocalVsDuel() ? g_duel.actors[index] : 0u;
}

net::NetPad versusFightPad(std::uint32_t index, const net::NetPad& pad) {
    const std::lock_guard lock(g_mutex);
    if (index >= g_duel.dash.size() || !pvpLocalVsDuel()) return pad;
    return g_duel.dash[index].pad(pad, g_duel.chase[index].running());
}

FighterMoment versusMoment(std::uint32_t index) {
    const std::lock_guard lock(g_mutex);
    return index < g_duel.moments.size() ? g_duel.moments[index] : FighterMoment{};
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
        followString(base, actors[j], g_duel.strings[j]);
        const std::uint32_t action = tox2Read32(base, actors[j] + kAction);
        const std::uint32_t frame = tox2Read32(base, actors[j] + kActionFrame);
        // Everybody else keeps the steps of the game, towards the opponent and away from them.
        if (dpadControls(base, actors[j])) {
            g_duel.dash[j].frame(action, frame);
            g_duel.step[j] = {};
        } else {
            g_duel.dash[j] = {};
            g_duel.step[j].frame(action, frame, wayTo(base, actors[j], actors[1u - j]));
            holdAfterStep(base, actors[j], g_duel.step[j]);
        }
        g_duel.out_of_miss[j].frame(action, frame, g_duel.basic[j] && g_duel.contact[j].missed());
        g_duel.contact[j].frame(action, frame, tox2Read32(base, actors[j] + kAttack));
        g_duel.basic[j] = g_duel.contact[j].missed() && isBasic(base, actors[j]);
        forgetEarlyPress(base, actors[j], g_duel.contact[j]);
        const bool charges = isAttacking(action) && tox2Read32(base, actors[j] + kAttack) == kAlvinCharge;
        g_duel.charge[j].frame(charges, letsNoStepOut(base, actors[j], g_duel.contact[j]));
        g_duel.moments[j] = momentOf(base, actors[j], g_duel.strings[j].string);
        applyAttackSpeed(base, actors[j], g_duel.speed[j]);
        readStepInput(base, actors[j]);
        speedUpCharge(base, actors[j], g_duel.charge_wait[j], g_duel.charge_wait[1u - j].script);
        endSpentEffects(base, actors[j], g_duel.effect_hits[j]);
        renewArmor(base, actors[j], g_duel.armor[j]);
    }
    for (std::uint32_t j = 0; j < 2u; j++) {
        spinPlayer(base, actors[j], g_duel.spin[j]);
        turnAfterRun(base, actors[j], actors[1u - j]);
        aimDash(base, actors[j], j);
        if (!g_duel.on[j].untouchable()) pullOpponent(base, actors[1u - j], actors[j], g_duel.pull_centre[j]);
    }
    for (std::uint32_t j = 0; j < 2u; j++) followChase(base, j);
    const std::array<std::uint32_t, 2> actions{tox2Read32(base, player1 + kAction),
                                               tox2Read32(base, player2 + kAction)};
    for (std::uint32_t j = 0; j < 2u; j++) {
        if (hasGauge(base, actors[j])) {
            TcGauge& gauge = g_duel.tc[j];
            if (pvpTraining() && trainingMaxAc() == 0u) gauge.start();  // Training's endless AC
            gauge.frame(tcRests(actions[j]), !isReacting(actions[1u - j]));
            if (gauge.chimes()) g_duel.chime[j] = true;
        }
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

void setMissHoldsGuard(bool holds) { g_miss_holds_guard = holds; }

void setBlockHoldsGuard(bool holds) { g_block_holds_guard = holds; }

void resetChaseLinks() {
    const std::lock_guard lock(g_mutex);
    for (ChaseLink& chase : g_duel.chase) chase.reset();
    g_duel.flight = {};
    g_duel.tc = {};
    g_duel.chime = {};
}

bool versusHasGauge(const std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    return playerOf(actor) && hasGauge(base, actor);
}

std::optional<VersusGauge> versusGauge(const std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player || !hasGauge(base, actor)) return std::nullopt;
    const ChaseLink& chase = g_duel.chase[*player];
    return VersusGauge{
            .tc = g_duel.tc[*player].shown(),
            .sign = {
                    .ready = chase.ready(), .waited = chase.waited(), .mark = chase.marked(), .link = chase.running()}};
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
