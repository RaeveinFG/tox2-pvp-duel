#include "tox2/versus_combo.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <format>
#include <memory>
#include <mutex>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/arte_commands.h"
#include "core/arte_calls.h"
#include "core/burst_arte.h"
#include "core/burst_camera.h"
#include "core/chase_camera.h"
#include "core/chase_link.h"
#include "core/chase_look.h"
#include "core/commitment.h"
#include "core/fight_state.h"
#include "core/guest_fighter.h"
#include "core/log.h"
#include "core/match_rounds.h"
#include "core/motion_plays_out.h"
#include "core/mystic_arte.h"
#include "core/savage_wolf.h"
#include "core/super_meter.h"
#include "core/tc_counter.h"
#include "core/threads.h"
#include "core/thrown_turn.h"
#include "core/training_frames.h"
#include "core/versus_rules.h"
#include "tox2/body_push.h"
#include "tox2/duel_camera.h"
#include "tox2/ppu.h"

namespace {
constexpr std::uint32_t kStatus = 0x4c;
constexpr std::uint32_t kTpNow = 0x14;  // in the status
constexpr std::uint32_t kAcNow = 0x18;
constexpr std::uint32_t kAction = 0x14;
constexpr std::uint32_t kActionFrame = 0x20;
constexpr std::uint32_t kActionSeconds = 0x24;
constexpr std::uint32_t kAttack = 0x330;
constexpr std::uint32_t kHitBlocked = 0x62;
constexpr std::uint32_t kAttackFlags = 0x190;  // the actor's
constexpr std::uint32_t kMayFollow = 0x80000;  // a mystic arte may follow the arte that runs
constexpr std::uint32_t kMarks = 0x198;        // the actor's: falls when the scene of a mystic arte is over
constexpr std::uint32_t kFallsAfterScene = 0x1000000;
constexpr float kFadesAfter = 25.0f;          // no cut-in fades over the fight for longer than this after its arte
constexpr std::uint32_t kGuardLeft = 0x6f5c;  // in the status: how much the guard can still take, now and at rest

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

// What stands still while the other player's burst or mystic arte begins: where a fighter is, how they move and how far
// their action is.
struct Standing {
    std::uint32_t left = 0;               // frames
    std::optional<tox2::BurstPull> pull;  // of a burst, which goes by that instead
    std::array<float, 3> place{};
    std::array<float, 3> speed{};
    std::uint32_t action = 0;
    std::uint32_t frame = 0;
    float seconds = 0.0f;

    [[nodiscard]] bool stands() const { return left != 0u || pull.has_value(); }
};

// The mystic arte of a guest while it runs: Yuri's (core/savage_wolf.h), or one with a scene (core/guest_scene.h).
struct SavageWolf {
    bool due = false;        // it may start in this frame
    bool in_middle = false;  // the fight has been taken to the middle of the field
    bool cut_in = false;     // and the cut-in has come
    bool holds = false;      // and the wait for the shot has begun
    bool landed = false;     // a strike since the last frame
    bool falls = false;      // the opponent has no HP left and falls near the end
    bool over = false;       // they have fallen, or not
    float facing = 0.0f;     // how he stood when the fight went there
    float ground = 0.0f;     // and the height of the ground, for a scene
    bool low = false;        // it ends as it does with few HP
    float frame = 0.0f;      // of the motion
    tox2::WolfTaps taps;
};

struct Duel {
    std::array<std::uint32_t, 2> actors{};
    std::array<tox2::FighterMoment, 2> moments;
    std::array<tox2::VersusCombo, 2> on{};  // the combo running on each player
    std::array<std::uint32_t, 2> bonus_ac{};
    std::array<bool, 2> crit{};  // a critical hit gave its bonus, not taken yet
    std::array<PlaybackSpeed, 2> speed{};
    std::array<tox2::MotionPlaysOut, 2> plays_out{};
    std::array<ScriptWait, 2> charge_wait{};
    std::array<std::uint32_t, 2> effect_hits{};  // the attack running on each player, once it has hit volumes
    std::array<float, 2> standing_hit_stun{};    // of the hit this player is taking; 0: the game's own reaction
    std::array<std::optional<std::array<float, 2>>, 2> pull_centre{};  // what an arte pulls each player to
    std::array<std::optional<Spin>, 2> spin{};                         // the turn that a hit of Yuri's gave each player
    std::array<Armor, 2> armor{};
    std::array<bool, 2> step_cancel{};            // the attack this player is in hit, and a step can cancel it
    std::array<tox2::PickupRun, 2> pickup_run{};  // of this player's up slash, to an opponent who lies far away
    std::array<bool, 2> hit_by_heavy{};           // the last unblocked hit this player took was a heavy arte's
    std::array<tox2::ExtraPickup, 2> pickup{};    // of a player who is Yuri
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
    std::array<tox2::ExtraJabs, 2> extra_jabs{};  // of Yuri's Brutal Fang
    std::array<tox2::ArteCall, 2> calls{};  // the arte each player uses, for its name on the screen
    std::array<tox2::ChargeHold, 2> charge{};
    std::array<bool, 2> basic{};  // the last attack of this player was a basic one
    std::array<std::uint32_t, 2> since_attack{};  // frames since this player was in an attack, kLongAgo at most
    std::array<tox2::StepOutOfMiss, 2> out_of_miss{};
    std::array<tox2::TcGauge, 2> tc{};  // of a fighter who has it in the place of AC
    std::array<std::array<float, 2>, 2> stood{};  // where one with a gauge was in the last frame, x and z
    std::array<bool, 2> in_basic{};               // this player was in a basic attack in the last frame
    std::array<std::uint32_t, 2> ac_before{};     // and had so many AC
    std::array<std::uint32_t, 2> other_ac{};      // AC spent on something that is no attack, not reported yet
    std::array<bool, 2> chime{};        // the last TC of this player has just come back, and its sound has not
    // How far a player is in lines of their own, and the frames since the two fight, for what those lines leave to
    // chance.
    std::array<tox2::Speech, 2> speech{};
    std::uint32_t frames = 0;
    // The hits of each player's mystic arte so far, and what each player's guard could take before the scene.
    std::array<tox2::MysticHits, 2> mystic{};
    std::array<std::array<std::uint32_t, 2>, 2> guard{};
    // A scene was shown in the last frame, where the players were when it began (x, ground, z), and for how many frames
    // more the camera jumps to them.
    bool scene = false;
    // The player whom a mystic arte is for, from the press that starts it to the end of its scene, and for how many
    // frames that arte has not been running yet, or any more, without a scene.
    std::optional<std::uint32_t> scene_for;
    std::uint32_t scene_late = 0;
    std::array<std::array<float, 3>, 2> before_scene{};
    std::uint32_t camera_jumps = 0;
    // The script of this player's arte lets a mystic arte follow.
    std::array<bool, 2> may_follow{};
    std::array<tox2::BurstPress, 2> burst{};  // of a player who is Yuri
    std::array<tox2::BurstWindow, 2> burst_window{};
    std::array<tox2::BurstSign, 2> burst_sign{};
    std::array<tox2::BurstRest, 2> burst_rest{};
    std::array<bool, 2> lets_go_on{};         // whether the window for it was open when the game last looked
    std::array<Standing, 2> standing{};
    std::array<std::uint32_t, 2> burst_level{};  // of the last burst that each player has started
    std::array<tox2::Tension, 2> tension{};
    std::array<tox2::MysticHold, 2> mystic_hold{};
    std::array<SavageWolf, 2> wolf{};
    bool scene_of_wolf = false;           // the scene that runs, or the last one, was that arte
    std::array<bool, 2> down_by_burst{};  // this player is in a hard knockdown that a burst has brought
    std::array<bool, 2> fell{};           // this player was in the air since the opponent's attacks have hold of them
    std::array<bool, 2> burst_offered{};  // a press of R2 would bring Yuri a burst now
    std::array<std::uint32_t, 2> struck_by{};  // the arte this player is hit by and does not recover from, 0 for none
    std::array<bool, 2> thrown_turn{};    // the model of this player has the matrix of tox2ShowThrownTurn()
};

std::mutex g_mutex;
Duel g_duel;
bool g_miss_holds_guard = tox2::kMissHoldsGuard;  // only the unit tests change these two
bool g_block_holds_guard = tox2::kBlockHoldsGuard;
[[maybe_unused]] const bool g_duel_tracked = tox2::trackFightValue(g_duel, tox2::FightScope::Fight);
// The TP of both players. Not in Duel: what is left goes into the next round.
std::array<tox2::SuperMeter, 2> g_meters;
[[maybe_unused]] const bool g_meters_tracked = tox2::trackFightValue(g_meters, tox2::FightScope::Fight);

std::atomic<bool> g_scene_shown{false};
std::atomic<float> g_cut_in{-1.0f};  // for the picture only: how long the cut-in has been shown, in frames
std::atomic<std::uint32_t> g_cut_in_scene{0};
std::atomic<std::size_t> g_cut_in_guest{0};
float g_cut_in_fades = 0.0f;  // until when it goes on over the fight after the arte
// For the picture only as well: how it looks during that arte. Not in the state of the fight.
tox2::SceneLook g_scene_look;
tox2::CastLook g_cast_look;
tox2::DarkField g_dark_field;  // under g_mutex
std::mutex g_picture_look_mutex;
tox2::PictureLook g_picture_look;
std::chrono::steady_clock::time_point g_picture_look_at;

void setPictureLook(const tox2::PictureLook& look) {
    const std::lock_guard lock(g_picture_look_mutex);
    g_picture_look = look;
    g_picture_look_at = std::chrono::steady_clock::now();
}
// The mystic arte of a guest runs. Asked with and without g_mutex.
std::atomic<bool> g_wolf_runs{false};
std::atomic<bool> g_wolf_felled{false};  // and the opponent has fallen in it
[[maybe_unused]] const bool g_wolf_tracked = tox2::trackFightValue(g_wolf_runs, tox2::FightScope::Fight) &&
                                             tox2::trackFightValue(g_wolf_felled, tox2::FightScope::Fight);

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
// The scene that the mystic arte of `actor` is; null for Yuri's, and for everybody without one.
std::shared_ptr<const tox2::GuestScene> sceneOf(const std::uint8_t* base, std::uint32_t actor) {
    const std::optional<std::size_t> guest = guestPlace(base, actor);
    return guest ? tox2::guestScene(*guest) : nullptr;
}
// The numbers of Yuri's mystic arte (core/savage_wolf.h); null for everybody else, and for him without them.
std::shared_ptr<const tox2::WolfWay> wolfWayOf(const std::uint8_t* base, std::uint32_t actor) {
    const std::optional<std::size_t> guest = guestPlace(base, actor);
    const auto camera = guest ? tox2::guestCamera(*guest) : nullptr;
    return camera && camera->wolf.there() ? std::shared_ptr<const tox2::WolfWay>(camera, &camera->wolf) : nullptr;
}
bool isYuri(const std::uint8_t* base, std::uint32_t actor) { return guestPlace(base, actor).has_value(); }
// Whether `actor` is a guest with the D-pad controls.
bool dpadControls(const std::uint8_t* base, std::uint32_t actor) {
    const tox2::GuestFighter* const guest = guestOf(base, actor);
    return guest != nullptr && guest->dpad_controls;
}
// Whether they are played like that here, and not with everybody's inputs: how they step, dash and run goes by it.
// What their body does stays the same in both versions.
bool movesByDpad(const std::uint8_t* base, std::uint32_t actor, std::size_t player) {
    return dpadControls(base, actor) && !tox2::playsWithStick(player);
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

constexpr std::uint32_t kPlace = 0xe8u;  // x, y, z

// Puts an actor's model somewhere. The writes are those of the game's own function for it (fn_000391e4).
void putModelTo(std::uint8_t* base, std::uint32_t actor, const std::array<float, 3>& place) {
    constexpr std::uint32_t kNodePlace = 0x28u, kPlaceChanged = 0x18u;
    const std::uint32_t node = modelNode(base, actor);
    for (std::uint32_t i = 0; i < 3u; ++i)
        tox2Write32(base, node + kNodePlace + i * 4u, std::bit_cast<std::uint32_t>(place[i]));
    tox2Write32(base, node + kNodeFlags, tox2Read32(base, node + kNodeFlags) | kPlaceChanged);
}

// The model and the actor's copy of the place.
void putTo(std::uint8_t* base, std::uint32_t actor, const std::array<float, 3>& place) {
    putModelTo(base, actor, place);
    for (std::uint32_t i = 0; i < 3u; ++i)
        tox2Write32(base, actor + kPlace + i * 4u, std::bit_cast<std::uint32_t>(place[i]));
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

// How `actor` lies in the air while the last hit of Yuri's Blaze throws them up, if their own motion for it does not
// turn them; none for everybody else.
std::optional<tox2::ThrownPose> thrownByBlaze(const std::uint8_t* base, std::uint32_t actor) {
    constexpr std::uint32_t kMotion = 0x25cu, kHitBy = 0x3fcu, kCharacter = 0x2cu;
    const std::uint32_t motion = tox2Read32(base, actor + kMotion);
    if (!tox2::isAction(tox2Read32(base, actor + kAction), tox2::ActorAction::Launched) ||
        (motion != tox2::kThrownMotion && motion != tox2::kFallMotion))
        return std::nullopt;
    // Where his folder has no Blaze, the plain burst stands for it.
    const std::uint32_t attack = tox2Read32(base, actor + kHitBy);
    if (attack == 0u || attack != tox2::yuriBurst(tox2::BurstElement::Blaze) ||
        attack == tox2::yuriBurst(tox2::BurstElement::Plain))
        return std::nullopt;
    if (const tox2::GuestFighter* const guest = guestOf(base, actor))
        return guest->isYuri() ? std::nullopt : std::optional(tox2::kGuestThrownPose);
    return tox2::thrownPose(tox2Read32(base, actor + kCharacter));
}

// Where the camera of the fight stands, as an angle seen from the point it looks at.
float cameraYaw(const std::uint8_t* base) {
    constexpr std::uint32_t kBattleSystem = 0x010cf484u;  // points to the variable that holds it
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
        !movesByDpad(base, actor, player))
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
    // Their mystic arte is on its way while the button for it is held. The arte it comes out of ends that.
    if (sceneOf(base, actor) && g_duel.mystic_hold[player].counts() && g_duel.contact[player].hasHit() &&
        g_meters[player].paysMystic())
        return true;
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
    const std::uint32_t table = tox2Read32(base, tox2Read32(base, 0x010cf2b4u) + 8u);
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

// What `attack` costs `actor`, one of the two players, in TP.
std::uint32_t meterPrice(const std::uint8_t* base, std::uint32_t actor, std::uint32_t attack) {
    constexpr std::uint32_t kRowTp = 0x30u;
    if (const auto player = playerOf(actor); player && tox2::isYuriBurst(attack))
        return g_duel.tension[*player].burstTp();
    const tox2::GuestFighter* const guest = guestOf(base, actor);
    if (guest == nullptr || guest->isYuri()) return tox2::priceOfArte(attack, true, 0u);
    const std::uint32_t row = arteRow(base, attack);
    return tox2::priceOfArte(attack, false, row != 0u ? tox2Read32(base, row + kRowTp) : 0u);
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

// Whether `attack` of `actor` has Yuri's extra pickup: it came with the button, and it has paid for the pickup or still
// can.
bool hasExtraPickup(const std::uint8_t* base, std::uint32_t actor, std::uint32_t attack) {
    const auto player = playerOf(actor);
    if (!player || !g_duel.pickup[*player].has(attack)) return false;
    return g_duel.pickup[*player].paid() ||
           (!g_duel.on[1u - *player].extraUsed() && tox2Read32(base, tox2Read32(base, actor + kStatus) + kAcNow) != 0u);
}

// Whether a hit launches whoever it touches, by the reaction in its record.
bool blowsAway(const std::uint8_t* base, std::uint32_t hit) {
    constexpr std::uint32_t kReaction = 0x20u, kBlownAway = 3u;
    return tox2Read32(base, tox2Read32(base, hit + 0xacu) + kReaction) == kBlownAway;
}

// Whether a hit takes `actor` off the ground with the extra pickup. As long as the combo has its own one left, a hit
// that lifts them by itself does so with that.
bool takesExtraPickup(const std::uint8_t* base, std::uint32_t actor, std::uint32_t hit) {
    const auto player = playerOf(actor);
    const std::uint32_t action = tox2Read32(base, actor + kAction), attacker = tox2Read32(base, hit + 0x14u);
    if (!player || !tox2::isOnGround(action) || tox2Read8(base, hit + kHitBlocked) != 0u ||
        !hasExtraPickup(base, attacker, tox2Read32(base, hit + 0x2cu)))
        return false;
    if (g_duel.on[*player].pickedUp() || g_duel.pickup[1u - *player].paid()) return true;
    return !tox2::yuriPicksUp(yuriHitOf(base, hit), action) && !blowsAway(base, hit);
}

// Whether an unblocked hit lifts `actor` off the ground into hit stun: both up slashes of Yuri's, and every hit with
// the extra pickup that does not launch them anyway.
bool picksUp(const std::uint8_t* base, std::uint32_t actor, std::uint32_t hit) {
    return tox2::yuriPicksUp(yuriHitOf(base, hit), tox2Read32(base, actor + kAction)) ||
           (takesExtraPickup(base, actor, hit) && !blowsAway(base, hit));
}

// Takes the AC for the extra pickup of `player`, with the first hit that makes use of it.
void payForPickup(std::uint8_t* base, std::uint32_t player, std::uint32_t attack) {
    tox2::ExtraPickup& pickup = g_duel.pickup[player];
    if (pickup.paid()) return;
    pickup.pay();
    const std::uint32_t place = tox2Read32(base, g_duel.actors[player] + kStatus) + kAcNow;
    const std::uint32_t left = tox2Read32(base, place) - 1u;  // hasExtraPickup() asks for one
    tox2Write32(base, place, left);
    ++g_duel.other_ac[player];
    g_duel.ac_before[player] = left;  // a step in the next frame still pays its own
    tox2::logInfo("PVP: attack {:#x} of player {} takes the extra pickup, {} AC left", attack, player + 1u, left);
}

// How many hits the attack that `actor` prepares takes without a flinch, 0 without armor. The attack's script says how
// long it lasts, with the flag that makes the actor guard without the button.
std::uint32_t armorUp(const std::uint8_t* base, std::uint32_t actor) {
    if (!playerOf(actor) || !tox2::isAttacking(tox2Read32(base, actor + kAction))) return 0u;
    constexpr std::uint32_t kGuardsAlone = 0x4000u;
    if ((tox2Read32(base, actor + 0x190u) & kGuardsAlone) == 0u) return 0u;
    return tox2::armorHits(tox2Read32(base, actor + kAttack));
}

// How fast an attack of `actor`'s plays because it is Yuri's.
float ownSpeed(const std::uint8_t* base, std::uint32_t actor) {
    const std::uint32_t action = tox2Read32(base, actor + kAction);
    if (!tox2::isAction(action, tox2::ActorAction::AttackStart) && !tox2::isAction(action, tox2::ActorAction::Attack))
        return 1.0f;
    const tox2::GuestFighter* const guest = guestOf(base, actor);
    if (guest == nullptr || !guest->isYuri()) return 1.0f;
    const std::uint32_t attack = tox2Read32(base, actor + kAttack);
    return tox2::yuriSpeed(isArte(base, attack), tox2::ludgerNumber(attack));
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
    if (const float own = ownSpeed(base, actor); own != 1.0f) return own;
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
void applyAttackSpeed(std::uint8_t* base, std::uint32_t actor, PlaybackSpeed& speed, bool stands_still) {
    constexpr float kStill = 0.001f;  // not 0, by which some of the game's own sums would divide
    const auto address = playbackSpeedAddress(base, actor);
    if (!address) return;
    const float now = std::bit_cast<float>(tox2Read32(base, *address));
    if (now != speed.versus) speed.game = now;
    float versus = stands_still ? kStill : attackSpeed(base, actor, speed);
    if (const auto player = playerOf(actor); player && !stands_still && g_duel.plays_out[*player].playsOut())
        versus = g_duel.plays_out[*player].speed();
    speed.versus = speed.game * versus;
    if (now != speed.versus) tox2Write32(base, *address, std::bit_cast<std::uint32_t>(speed.versus));
}

// Shortens the wait of Alvin's charge. The attack's script counts it on its own stack, in thousandths of a frame from
// -40000 up to 0, 1000 a frame. No field of the actor leads to that script, so it is the one in the game's list whose
// count fits the attack's frame.
void speedUpCharge(std::uint8_t* base, std::uint32_t actor, ScriptWait& wait, std::uint32_t other_script) {
    constexpr std::uint32_t kScriptsToc = 0x010d8fe0u;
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

// How `actor`, who has a gauge, has moved since the last frame, when they were at `stood`, which is brought up to date.
// What the body push moved them is left out. The AC have the same in threads.cpp.
tox2::Footwork feetOf(const std::uint8_t* base, std::uint32_t actor, std::uint32_t opponent,
                      std::array<float, 2>& stood) {
    const auto place = [&](std::uint32_t of) {
        return std::array{numberAt(base, of + kPlace), numberAt(base, of + kPlace + 8u)};
    };
    const std::array<float, 2> here = place(actor), there = place(opponent);
    std::array<float, 2> pushed{};
    tox2TakePlayerPush(actor, pushed.data());
    const std::array<float, 2> moved{here[0] - stood[0] - pushed[0], here[1] - stood[1] - pushed[1]};
    stood = here;
    if (tox2::isReacting(tox2Read32(base, actor + kAction))) return tox2::Footwork::Standing;
    return tox2::footwork(moved, {there[0] - here[0], there[1] - here[1]},
                          tox2::isReacting(tox2Read32(base, opponent + kAction)));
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

// A step out of a basic attack costs one AC, or one TC, whether that attack has hit or missed (RaeveinFG, 2026-12-27).
// The game itself already takes one for every step of Rowen's and Muzet's; they do not pay twice.
void payForStep(std::uint8_t* base, std::uint32_t player) {
    const std::uint32_t actor = g_duel.actors[player], action = tox2Read32(base, actor + kAction);
    const std::uint32_t place = tox2Read32(base, actor + kStatus) + kAcNow, ac = tox2Read32(base, place);
    if (tox2::isStep(action) && g_duel.in_basic[player]) {
        if (hasGauge(base, actor)) {
            g_duel.tc[player].stepCancels();
        } else if (ac != 0u && ac >= g_duel.ac_before[player]) {
            tox2Write32(base, place, ac - 1u);
            ++g_duel.other_ac[player];
        }
    }
    g_duel.in_basic[player] = tox2::isAttacking(action) && isBasic(base, actor);
    g_duel.ac_before[player] = tox2Read32(base, place);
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
    // Yuri's basic attacks swing for so long that the game, which reads the next press from six frames before the next
    // attack on, lost every press before frame 18 to 31. Now it notes them all, and AttackContact forgets those that
    // come too early before the hit, as in every attack.
    const tox2::GuestFighter* const guest = guestOf(base, actor);
    const bool reads_all = guest != nullptr && guest->isYuri() && isBasic(base, actor) && standsOnGround(base, actor);
    if (!reads_all && !stepCancelsWithoutHit(base, actor)) {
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
    constexpr std::uint32_t kBattleSystemToc = 0x010cf484u;  // points to the variable that holds the battle system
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
        case tox2::YuriHit::Whirl:  // stays on their feet, or gets back on them
            if (tox2::isOnGround(tox2Read32(base, actor + kAction))) return 0u;
            return standsOnGround(base, actor) ? 3u : 4u;
        default: return 0u;
    }
}

bool tox2YuriAirHit(const std::uint8_t* base, std::uint32_t actor, std::uint32_t hit, std::uint32_t speeds[2]) {
    constexpr std::uint32_t kHitRecord = 0x38u;
    const std::lock_guard lock(g_mutex);
    const std::uint32_t attacker = tox2Read32(base, hit + 0x14u);
    if (!playerOf(actor) || !playerOf(attacker) || !isYuri(base, attacker)) return false;
    if (tox2Read8(base, hit + kHitBlocked) != 0u) return false;
    if (yuriHitOf(base, hit) == tox2::YuriHit::Whirl && tox2::isOnGround(tox2Read32(base, actor + kAction))) {
        // It raises somebody who lies with another push than the one for whoever stands, 8 a frame where that is 14.
        constexpr float kRaisedPush = 200.0f;
        speeds[0] = std::bit_cast<std::uint32_t>(kRaisedPush);
        speeds[1] = 0u;
        return true;
    }
    const std::optional<tox2::AirHit> air = tox2::yuriAirHit(tox2Read32(base, hit + kHitRecord));
    if (!air) return false;
    // In Vesperia a hit that reaches somebody who lies does to them what it does in the air. Those are marked in the
    // hit table; without the mark the game takes a fifth of the damage and leaves them lying. Whoever is hit in the air
    // there lies as soon as they touch the ground, and here they land on their feet in hit stun: for a burst, whose
    // cuts count on it, that is the same.
    constexpr std::uint32_t kReachesLying = 0x6cu;
    const bool lies = (tox2::isOnGround(tox2Read32(base, actor + kAction)) ||
                       (g_duel.fell[*playerOf(actor)] && tox2::isYuriBurst(tox2Read32(base, hit + 0x2cu)))) &&
                      tox2Read8(base, tox2Read32(base, hit + 0xacu) + kReachesLying) != 0u;
    const bool stands = standsOnGround(base, actor) && !lies;
    if (air->level) {
        constexpr std::uint32_t kRecordPush = 0x10u, kRecordLift = 0x14u;
        const std::uint32_t record = tox2Read32(base, hit + 0xacu);
        // A hit that leaves whoever stands on the ground still does.
        if (stands && numberAt(base, record + kRecordLift) <= 0.0f) return false;
        const float rises =
                numberAt(base, attacker + kPlace + 4u) + air->level->height - numberAt(base, actor + kPlace + 4u);
        speeds[0] = stands ? tox2Read32(base, record + kRecordPush) : std::bit_cast<std::uint32_t>(air->push);
        speeds[1] = std::bit_cast<std::uint32_t>(tox2::levelLift(rises, air->level->frames));
        return true;
    }
    if (stands) return false;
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

namespace {
// The game works a model's matrix out from its place, facing and size, and with this flag multiplies it by the one at
// kSecondMatrix. No fighter has that otherwise.
constexpr std::uint32_t kHasSecond = 0x40u;
constexpr std::uint32_t kSecondMatrix = 0x50u;

// The actor who had the turn, 0 without one.
std::uint32_t endThrownTurn(std::uint8_t* base, std::size_t player) {
    if (!std::exchange(g_duel.thrown_turn[player], false)) return 0u;
    const std::uint32_t flags = modelNode(base, g_duel.actors[player]) + kNodeFlags;
    tox2Write32(base, flags, (tox2Read32(base, flags) & ~kHasSecond) | kNodeMoved);
    return g_duel.actors[player];
}
}  // namespace

std::uint32_t tox2HideThrownTurn(std::uint8_t* base, std::uint32_t index) {
    const std::lock_guard lock(g_mutex);
    return endThrownTurn(base, index);
}

void tox2ShowThrownTurn(std::uint8_t* base) {
    constexpr std::uint32_t kNodePlace = 0x28u, kNodeSize = 0x40u;
    const std::lock_guard lock(g_mutex);
    for (std::size_t i = 0; i < 2u; ++i) {
        const std::uint32_t actor = g_duel.actors[i];
        if (actor == 0u || g_duel.thrown_turn[i]) continue;
        const std::optional<tox2::ThrownPose> pose = thrownByBlaze(base, actor);
        const std::uint32_t frame = tox2Read32(base, actor + kActionFrame);
        if (!pose || frame >= tox2::kThrownEnds) continue;
        const std::uint32_t node = modelNode(base, actor);
        const std::uint32_t flags = tox2Read32(base, node + kNodeFlags);
        if ((flags & kHasSecond) != 0u) continue;
        const std::array<float, 3> place{numberAt(base, node + kNodePlace), numberAt(base, node + kNodePlace + 4u),
                                         numberAt(base, node + kNodePlace + 8u)};
        const tox2::GuestMatrix matrix = tox2::thrownMatrix(*pose, frame, place, tox2::wrapTurn(facing(base, actor)),
                                                            numberAt(base, node + kNodeSize + 4u));
        for (std::uint32_t at = 0; at < matrix.size(); ++at)
            tox2Write32(base, node + kSecondMatrix + at * 4u, std::bit_cast<std::uint32_t>(matrix[at]));
        tox2Write32(base, node + kNodeFlags, flags | kHasSecond | kNodeMoved);
        g_duel.thrown_turn[i] = true;
    }
}

bool tox2YuriTaunts(const std::uint8_t* base, std::uint32_t actor, std::uint32_t motion) {
    constexpr std::uint32_t kTaunt = 27u;
    if (motion != kTaunt) return false;
    const tox2::GuestFighter* const guest = guestOf(base, actor);
    return guest != nullptr && guest->isYuri();
}

bool tox2VersusDuel() { return tox2::pvpLocalVsDuel(); }

bool tox2AskForArteSelect() {
    if (!tox2::pvpLocalVsDuel()) return false;
    tox2::requestPvpTrainingArtesMenu();
    return true;
}

bool tox2IsYuri(const std::uint8_t* base, std::uint32_t actor) { return isYuri(base, actor); }

std::uint32_t tox2GuestOf(const std::uint8_t* base, std::uint32_t actor) {
    const std::optional<std::size_t> place = guestPlace(base, actor);
    return place ? static_cast<std::uint32_t>(*place) + 1u : 0u;
}

const char* tox2GuestSounds(std::uint32_t guest) { return tox2::guestFighter(guest - 1u).sounds.c_str(); }

std::uint32_t tox2GuestVoice(const std::uint8_t* base, std::uint32_t actor) {
    const std::uint32_t guest = tox2GuestOf(base, actor);
    return guest != 0u && (!tox2::guestFighter(guest - 1u).isYuri() || tox2::guestHasLines(guest - 1u)) ? guest : 0u;
}

bool tox2GuestHasOwnLines(std::uint32_t guest) { return guest != 0u && tox2::guestHasLines(guest - 1u); }

bool tox2HasOwnLines(const std::uint8_t* base, std::uint32_t actor) {
    return tox2GuestHasOwnLines(tox2GuestOf(base, actor));
}

bool tox2OwnLineNow(const std::uint8_t* base, std::uint32_t actor, float time, char* line, std::size_t room) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    const std::optional<std::size_t> guest = guestPlace(base, actor);
    if (!player || !guest) return false;
    const std::uint32_t attack = tox2::ludgerNumber(tox2Read32(base, actor + kAttack));
    constexpr std::uint32_t kMotion = 0x25cu;
    const std::uint32_t motion = tox2Read32(base, actor + kMotion);
    const std::optional<tox2::VoiceLine> now = tox2::guestLineNow(*guest, g_duel.speech[*player], attack, motion, time,
                                                                  tox2::voiceDraw(g_duel.frames, *player));
    if (!now || now->name.size() > room) return false;
    tox2::logInfo("VOICE: player {} says {} in attack {:#x}, motion {}, frame {:.1f}", *player + 1u, now->name.data(),
                  attack, motion, time);
    std::ranges::copy(now->name, line);
    return true;
}

bool tox2GuestLine(std::uint32_t guest, const char* line, char* label, std::size_t room) {
    std::string own = std::string(tox2GuestSounds(guest)) + line;
    if (tox2GuestHasOwnLines(guest)) {
        // Such a guest can have several sounds for a line that comes often: "Damage_01", "Damage_01_2" and so on.
        std::uint32_t sounds = 1;
        while (tox2::guestHasSound(own + "_" + std::to_string(sounds + 1u))) ++sounds;
        const std::lock_guard lock(g_mutex);
        const std::uint32_t chosen = tox2::voiceDraw(g_duel.frames, guest) % sounds;
        if (chosen != 0u) own += "_" + std::to_string(chosen + 1u);
    }
    const bool there = own.size() < room && tox2::guestHasSound(own);
    const std::string& name = tox2::guestFighter(guest - 1u).name;
    if (there && tox2GuestHasOwnLines(guest))
        tox2::logInfo("VOICE: {} is heard with {}", name, own);
    else
        tox2::logDebug("VERSUS: {}: line {}{}", name, line, there ? "" : ", no sound for it");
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
    const std::uint32_t attacker = tox2Read32(base, object + 0x14u), attack = tox2Read32(base, object + 0x80u);
    const auto player = playerOf(attacker);
    return hasExtraPickup(base, attacker, attack) ||
           (player && tox2::isYuriBurst(attack) && g_duel.down_by_burst[1u - *player]) || tox2::isGuestMystic(attack) ||
           tox2::mysticArte(attack) != nullptr;
}

bool tox2PassesOver(const std::uint8_t* base, std::uint32_t actor, std::uint32_t object) {
    constexpr std::uint32_t kObjectRecord = 0x8cu;
    const std::lock_guard lock(g_mutex);
    if (!playerOf(actor)) return false;
    const std::optional<tox2::AirHit> air = tox2::yuriAirHit(tox2Read32(base, object + kObjectRecord));
    if (!air) return false;
    if (air->only_in_air && standsOnGround(base, actor)) return true;
    // In Vesperia most hits miss somebody who lies. The extra pickup is a rule of Versus and gets them up with every
    // arte.
    return air->not_lying && tox2::isOnGround(tox2Read32(base, actor + kAction)) &&
           !hasExtraPickup(base, tox2Read32(base, object + 0x14u), tox2Read32(base, object + 0x80u));
}

std::uint32_t tox2AlteredArte(const std::uint8_t* base, std::uint32_t actor, std::uint32_t arte) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player || !isYuri(base, actor)) return 0u;
    const std::uint32_t altered = tox2::yuriAlteredArte(arte);
    if (altered == 0u || arteRow(base, altered) == 0u || !g_meters[*player].pays(meterPrice(base, actor, altered)))
        return 0u;
    return g_duel.on[1u - *player].arteUsed(altered) ? 0u : altered;
}

void tox2NotePress(std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player) return;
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

bool tox2NoWeaponElement(const std::uint8_t* base, std::uint32_t actor, std::uint32_t attack) {
    constexpr std::uint32_t kEnchantment = 0x3b8u;  // an element a buff gave the fighter's attacks
    if (!isYuri(base, actor) || tox2Read32(base, actor + kEnchantment) != 0u) return false;
    const std::uint32_t table = tox2Read32(base, tox2Read32(base, 0x010cf2b4u) + 8u);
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
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    return player && movesByDpad(base, actor, *player) &&
           tox2::runsFromStep(tox2Read32(base, actor + kAction), tox2Read32(base, actor + kActionFrame),
                                        (tox2Read32(base, actor + kConditions) & kHoldsFreeRun) != 0u,
                                        tox2::holdsDirection(*player));
}

bool tox2CanDash(const std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    // The run back on the D-pad is free run for the game, but it has the double tap for its step.
    return player && movesByDpad(base, actor, *player) && !tox2::runsAlongLine(*player) && g_duel.dash[*player].canDash() &&
           tox2::dashesFromRun(tox2Read32(base, actor + kAction),
                               (tox2Read32(base, actor + kConditions) & kHoldsFreeRun) != 0u,
                               standsOnGround(base, actor));
}

bool tox2PaysEveryArte(const std::uint8_t* base, std::uint32_t actor) {
    return tox2::versusHasGauge(base, actor);
}

bool tox2StrongTakesStick(std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    return player && tox2::strongTakesStick(*player);
}

bool tox2RecoversFromDash(std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    return player && g_duel.dash[*player].refuses();
}

bool tox2RecoversFromStep(const std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    return player && !movesByDpad(base, actor, *player) &&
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

bool tox2FreeAfterHit(const std::uint8_t* base, std::uint32_t actor) {
    {
        // First, because the number is no fighter's outside of the fight and nothing can be read there.
        const std::lock_guard lock(g_mutex);
        const auto player = playerOf(actor);
        if (!player || !g_duel.contact[*player].hasHit()) return false;
    }
    const tox2::GuestFighter* const guest = guestOf(base, actor);
    return guest != nullptr && guest->isYuri() && isBasic(base, actor) && standsOnGround(base, actor);
}

void tox2PlaysMotionOut(const std::uint8_t* base, std::uint32_t actor) {
    constexpr std::uint32_t kMotion = 0x25cu;
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (player) g_duel.plays_out[*player].leavesAttack(tox2Read32(base, actor + kMotion), ownSpeed(base, actor));
}

bool tox2MotionWaits(std::uint32_t actor, std::uint32_t motion, double frames) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    return player && g_duel.plays_out[*player].waits(motion, static_cast<float>(frames));
}

bool tox2MotionPlaysOut(std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    return player && g_duel.plays_out[*player].playsOut();
}

bool tox2MotionIsOver(const std::uint8_t* base, std::uint32_t actor, std::uint32_t frames_left, double* frames) {
    constexpr std::uint32_t kMotion = 0x25cu;
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player || !g_duel.plays_out[*player].ends(tox2Read32(base, actor + kMotion), frames_left)) return false;
    *frames = g_duel.plays_out[*player].blend();
    return true;
}

bool tox2MissHoldsGuard() { return g_miss_holds_guard; }

bool tox2MissLetsStepOut(const std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    return player && g_duel.contact[*player].missed() && isBasic(base, actor) &&
           tox2Read32(base, actor + kActionFrame) >= tox2::StepOutOfMiss::kStepFrom;
}

bool tox2CannotPayStep(const std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player || !tox2::isAttacking(tox2Read32(base, actor + kAction)) || !isBasic(base, actor)) return false;
    if (hasGauge(base, actor)) return g_duel.tc[*player].tc() == 0u;
    return tox2Read32(base, tox2Read32(base, actor + kStatus) + kAcNow) == 0u;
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

float tox2AttackSpeed(const std::uint8_t* base, std::uint32_t actor) {
    {
        const std::lock_guard lock(g_mutex);
        if (!playerOf(actor)) return 1.0f;
    }
    return ownSpeed(base, actor);
}

bool tox2StrongStep(const std::uint8_t* base, std::uint32_t actor, float speed[2]) {
    constexpr float kFramesPerSecond = 60.0f;
    const tox2::GuestFighter* const guest = guestOf(base, actor);
    if (guest == nullptr || !(guest->own_normals || guest->isYuri()) ||
        !tox2::isAction(tox2Read32(base, actor + kAction), tox2::ActorAction::Attack))
        return false;
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player) return false;
    const std::uint32_t opponent = g_duel.actors[1u - *player];
    const float x = numberAt(base, opponent + kPlace) - numberAt(base, actor + kPlace);
    const float z = numberAt(base, opponent + kPlace + 8u) - numberAt(base, actor + kPlace + 8u);
    const float distance = std::sqrt(x * x + z * z);
    const std::uint32_t attack = tox2Read32(base, actor + kAttack), frame = tox2Read32(base, actor + kActionFrame);
    std::optional<float> step;
    if (guest->own_normals)
        step = tox2::strongStep(tox2::ludgerNumber(attack), g_duel.strong[*player], frame, distance,
                                attack != 0u && attack == chaseMove(base, actor, tox2::ChaseMove::Launch));
    else if (frame < tox2::kPickupStepFirst)
        g_duel.pickup_run[*player].begin(distance);
    else if (g_duel.pickup_run[*player].goes() && tox2::isOnGround(tox2Read32(base, opponent + kAction)) &&
             standsOnGround(base, opponent) &&
             (!g_duel.on[1u - *player].untouchable() || hasExtraPickup(base, actor, attack)))
        step = tox2::pickupStep(tox2::ludgerNumber(attack), frame, distance);
    if (step && !guest->own_normals) step = g_duel.pickup_run[*player].next(*step, distance);
    if (!step) return false;
    const float part = distance > 1.0f ? *step * kFramesPerSecond / distance : 0.0f;
    speed[0] = x * part;
    speed[1] = z * part;
    return true;
}

bool tox2HoldsHeight(const std::uint8_t* base, std::uint32_t actor) {
    const tox2::GuestFighter* const guest = guestOf(base, actor);
    const std::uint32_t action = tox2Read32(base, actor + kAction);
    const bool starts = tox2::isAction(action, tox2::ActorAction::AttackStart);
    if (guest == nullptr || !guest->isYuri() || !(starts || tox2::isAction(action, tox2::ActorAction::Attack)))
        return false;
    const std::uint32_t frame = starts ? 0u : tox2Read32(base, actor + kActionFrame);
    return !standsOnGround(base, actor) &&
           tox2::holdsHeight(tox2::ludgerNumber(tox2Read32(base, actor + kAttack)), frame);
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
    // The fighter stood in the second one for good, and not even the reset of Training ended it (RaeveinFG, 2026-12-25,
    // with the launch of a chase; 2026-12-26 with an arte that had missed, since one that lands is refused for the rest
    // of the combo anyway).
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

tox2::BurstMoment tox2::burstMoment(const std::uint8_t* base, float frame) {
    constexpr std::uint32_t kMotion = 0x25cu;
    const std::lock_guard lock(g_mutex);
    for (std::size_t player = 0; player < 2u; ++player) {
        const std::uint32_t actor = g_duel.actors[player];
        if (actor == 0u || !isAction(tox2Read32(base, actor + kAction), ActorAction::Attack)) continue;
        const std::optional<std::size_t> guest = guestPlace(base, actor);
        const auto camera = guest ? guestCamera(*guest) : nullptr;
        if (camera == nullptr) continue;
        const MotionShots* const shots = camera->shotsOf(ludgerNumber(tox2Read32(base, actor + kAttack)),
                                                         tox2Read32(base, actor + kMotion), g_duel.burst_level[player]);
        if (shots == nullptr) continue;
        return {.shots = {camera, shots},
                .player = player,
                .frame = frame,
                .at = {numberAt(base, actor + kPlace), numberAt(base, actor + kPlace + 4u),
                       numberAt(base, actor + kPlace + 8u)},
                .ground = numberAt(base, actor + kGroundHeight),
                .facing = facing(base, actor)};
    }
    return {};
}

// The guest whose mystic arte is a scene that has the picture now.
static std::optional<std::size_t> sceneHasPicture(const std::uint8_t* base) {
    if (!g_wolf_runs) return std::nullopt;
    const std::lock_guard lock(g_mutex);
    for (std::size_t player = 0; player < 2u; ++player) {
        const std::uint32_t actor = g_duel.actors[player];
        if (actor != 0u && tox2::isAttacking(tox2Read32(base, actor + kAction)) &&
            tox2::isGuestMystic(tox2Read32(base, actor + kAttack)) && sceneOf(base, actor))
            return player;
    }
    return std::nullopt;
}

std::optional<tox2::SceneView> tox2::showGuestScene(std::uint8_t* base, float frame) {
    constexpr std::uint32_t kMotion = 0x25cu;
    const std::optional<std::size_t> player = sceneHasPicture(base);
    if (!player) return std::nullopt;
    const std::lock_guard lock(g_mutex);
    const std::uint32_t actor = g_duel.actors[*player];
    const auto scene = sceneOf(base, actor);
    if (!scene || tox2Read32(base, actor + kMotion) != scene->motion || frame < scene->shows || frame >= scene->ends)
        return std::nullopt;
    const SceneShot shot = scene->at(frame);
    const SavageWolf& arte = g_duel.wolf[*player];
    const std::array<float, 3> middle{0.0f, arte.ground, 0.0f};
    // The fight has already brought everybody back inside its edge in this frame, and begins the next one with the
    // guest in the middle again. Only the picture has them further away.
    putModelTo(base, actor, inArena(scene->placeAt(frame), middle, arte.facing));
    return SceneView{.view = sceneView(shot, middle, arte.facing), .roll = shot.roll, .lens = shot.lens};
}

std::uint32_t tox2BurstCameraActor(const std::uint8_t* base) {
    if (const std::optional<std::size_t> player = sceneHasPicture(base)) return tox2::versusActor(*player);
    const tox2::BurstMoment moment = tox2::burstMoment(base, 0.0f);
    return moment.shots != nullptr ? tox2::versusActor(moment.player) : 0u;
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
        (!hasChase(base, g_duel.actors[0]) && !hasChase(base, g_duel.actors[1]) &&
         std::ranges::none_of(g_duel.burst_sign, &BurstSign::shown)))
        return forgetChaseView();
    ChaseView view{.camera = camera, .lens = lens, .links = g_duel.chase, .signs = g_duel.burst_sign, .opponents = {}};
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

float tox2MoreHitStun(const std::uint8_t* base, std::uint32_t actor, std::uint32_t hit) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    const std::uint32_t attacker = player ? g_duel.actors[1u - *player] : 0u;
    if (attacker == 0u || tox2Read32(base, hit + 0x14u) != attacker) return 0.0f;
    if (tox2Read8(base, hit + kHitBlocked) != 0u) return 0.0f;
    return tox2::moreHitStun(tox2Read32(base, hit + 0x2cu), tox2Read32(base, attacker + kActionFrame));
}

// The damage of a hit of Yuri's; anyone else's stays. His files bring hit records with the shares his moves have in
// Vesperia (RaeveinFG, 2026-12-22), so the game's number is right but for one thing: from a launched or lying opponent
// it takes a fifth unless the record is marked for ground hits. That is undone for both up slashes and for the extra
// pickup.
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
    const bool pickup = kind == tox2::YuriHit::LightLaunch || kind == tox2::YuriHit::PickUp ||
                        kind == tox2::YuriHit::Whirl || takesExtraPickup(base, actor, hit);
    const bool cut = pickup && action >= 0x18u && action <= 0x1bu && !ground_hit;
    const std::uint32_t damage = cut ? full * kGroundCut : full;
    tox2::logInfo("PVP: {} attack {:#x} record {:#x}: {:.0f} %, opponent action {:#x}, {} -> {}", guest->name, attack,
                  tox2Read32(base, hit + 0x38u), share * 100.0f, action, full, damage);
    return damage;
}

// All the HP that `player` can have.
static std::uint32_t ownHp(const std::uint8_t* base, std::uint32_t player) {
    return tox2Read32(base, tox2Read32(base, g_duel.actors[player] + kStatus) + 0x6ef4u);
}

// The HP `player` has at the start of a round: all of their own, or the share of them that the fight is set to.
static std::uint32_t hpAtStart(const std::uint8_t* base, std::uint32_t player) {
    const std::uint32_t own = ownHp(base, player);
    const std::uint32_t percent =
            tox2::pvpTraining() ? tox2::trainingHpPercent(static_cast<int>(player)) : tox2::pvpHpPercent();
    return percent < 100u ? static_cast<std::uint32_t>(std::uint64_t{own} * percent / 100u) : own;
}

// The rules for a mystic arte, of the game or of Yuri's; null for every other attack.
static const tox2::MysticArte* mysticRules(std::uint32_t attack) {
    if (const tox2::MysticArte* const arte = tox2::mysticArte(attack)) return arte;
    return tox2::isGuestMystic(attack) ? &tox2::kSavageWolf : nullptr;
}

// What a hit of a mystic arte takes from `player`. None of the other rules for damage counts here, not even the one for
// hits from behind: nobody can turn round in the scene.
static std::uint32_t mysticDamage(const std::uint8_t* base, std::uint32_t player, const tox2::MysticArte& arte,
                                  std::uint32_t full, std::uint32_t hit) {
    // The game's tables have the power of an arte and the share of it that each of its hits has.
    constexpr std::uint32_t kRowPower = 0x34u;
    const std::uint32_t attack = tox2Read32(base, hit + 0x2cu), row = arteRow(base, attack);
    const float whole = row != 0u ? std::bit_cast<float>(tox2Read32(base, row + kRowPower)) : 0.0f;
    const float power = std::bit_cast<float>(tox2Read32(base, hit + 0x74u)) *
                        std::bit_cast<float>(tox2Read32(base, tox2Read32(base, hit + 0xacu) + 0x24u));
    SavageWolf& wolf = g_duel.wolf[1u - player];
    const std::uint32_t attacker = g_duel.actors[1u - player];
    float share = whole > 0.0f ? power / whole : 1.0f;
    if (const auto scene = sceneOf(base, attacker))
        share = scene->share();
    else if (const auto way = &arte == &tox2::kSavageWolf ? wolfWayOf(base, attacker) : nullptr)
        share = way->share(tox2Read32(base, attacker + 0x25cu), wolf.frame, wolf.low);
    const std::uint32_t hp = tox2Read32(base, tox2Read32(base, g_duel.actors[player] + kStatus) + 0x10u);
    std::uint32_t damage = g_duel.mystic[1u - player].next(arte.percent, share, hpAtStart(base, player), hp);
    if (&arte == &tox2::kSavageWolf && damage >= hp) {
        wolf.falls = true;
        damage = hp - std::min(hp, 1u);
    }
    tox2::logInfo("PVP: damage to player {}: {} -> {} of {} HP, attack {:#x} (mystic arte, {:.3f} of it)", player + 1u,
                  full, damage, hp, attack, share);
    tox2::noteTrainingDamage(player, std::min(damage, hp));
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
    if (hit != 0u && tox2Read32(base, hit + 0x14u) == g_duel.actors[1u - *player]) {
        if (const tox2::MysticArte* const arte = mysticRules(tox2Read32(base, hit + kHitAttack)))
            return mysticDamage(base, *player, *arte, full, hit);
    }
    if (hit != 0u) full = yuriDamage(base, actor, full, hit);
    tox2::DamagingHit damaging;
    if (hit == 0u) {
        if (full >= hp) return full;  // the game knocks a fighter out by taking all their HP
    } else {
        const std::uint32_t opponent = g_duel.actors[1u - *player];
        damaging.attack = tox2Read32(base, hit + kHitAttack);
        damaging.arte = isArte(base, damaging.attack);
        damaging.from_behind = tox2Read8(base, hit + kHitFromBehind) != 0u;
        damaging.burst = tox2::isYuriBurst(damaging.attack);
        const auto& motion_artes = g_duel.motion_artes[1u - *player];
        damaging.by_motion = std::ranges::find(motion_artes, damaging.attack) != motion_artes.end();
        const std::uint32_t attacker = tox2Read32(base, opponent + kStatus);
        damaging.attacker_character = tox2Read32(base, attacker + 0x08u);
        damaging.boosted =
                tox2::isSpellBoosted(damaging.attacker_character, kindOf(base, damaging.attack).value_or(kNormalAttack),
                                     tox2Read32(base, attacker + 0x10u), hpAtStart(base, 1u - *player));
        const tox2::ChaseLink& chase = g_duel.chase[1u - *player];
        if (chase.running() || chase.damagePercent() < 100u) damaging.chase_percent = chase.damagePercent();
    }
    const std::uint32_t damage = tox2::versusDamage(full, tox2::pvpDamagePercent(), damaging);
    tox2::logInfo("PVP: damage to player {}: {} -> {} of {} HP, attack {:#x} ({}{}{}{}{})", *player + 1u, full, damage,
                  hp, damaging.attack, damaging.arte ? "arte" : "normal attack",
                  damaging.from_behind ? ", from behind" : "", damaging.by_motion ? ", by motion" : "",
                  damaging.boosted ? ", boosted" : "",
                  damaging.chase_percent ? std::format(", {} % in the link", *damaging.chase_percent) : "");
    if (hit != 0u) tox2::noteTrainingDamage(*player, std::min(damage, hp));
    return damage;
}

// The burst that `attack` is, if it is one with an element that Yuri's folder has. Where it lacks one, the plain burst
// stands for it.
static std::optional<tox2::BurstElement> elementOf(std::uint32_t attack) {
    if (!tox2::isYuriBurst(attack)) return std::nullopt;
    for (std::uint32_t i = 1; i <= tox2::kBurstElements; ++i)
        if (const auto element = static_cast<tox2::BurstElement>(i); attack == tox2::yuriBurst(element)) return element;
    return std::nullopt;
}

bool tox2KeepsAilmentOff(const std::uint8_t* base, std::uint32_t actor, std::uint32_t hit) {
    const std::lock_guard lock(g_mutex);
    if (!playerOf(actor)) return false;
    const auto burst = elementOf(tox2Read32(base, hit + 0x2cu));
    return tox2Read8(base, hit + kHitBlocked) != 0u || (burst && !tox2::fillsAilments(*burst));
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
    if (tox2::kAcWaitsForMysticArte && tox2MysticSceneRuns(base)) return true;
    if (!g_duel.on[1u - *player].takeCritBonus()) return true;
    g_duel.crit[*player] = true;
    // The game stacks these bonuses above the max AC (count at +0x6f68). Only one may be held, so with one held the
    // point is owed as ordinary AC instead.
    if (tox2Read32(base, tox2Read32(base, actor + kStatus) + 0x6f68u) == 0u) return false;
    ++g_duel.bonus_ac[*player];
    return true;
}

bool tox2MeterPrice(const std::uint8_t* base, std::uint32_t actor, std::uint32_t attack, std::uint32_t* tp) {
    const std::lock_guard lock(g_mutex);
    if (!playerOf(actor)) return false;
    *tp = meterPrice(base, actor, attack);
    return true;
}

bool tox2MeterRefuses(const std::uint8_t* base, std::uint32_t actor, std::int32_t change, std::uint32_t from,
                      std::uint32_t hit) {
    constexpr std::uint32_t kStarts = 0x00064cfcu, kGoesOn = 0x0005cae4u;  // an attack begins, or fires once more
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player || change == 0) return false;
    tox2::SuperMeter& meter = g_meters[*player];
    const auto tp = static_cast<std::uint32_t>(std::abs(change));
    if (change < 0 && (from == kStarts || from == kGoesOn)) {
        meter.payHeavy(tp);
        return false;
    }
    if (hit != 0u && tox2::stealsTp(tox2Read32(base, hit + 0x2cu))) {
        if (change < 0)
            meter.robbed(tp);
        else
            meter.steal(tp, tox2::fullTpOf(base, tox2Read32(base, actor + kStatus)));
        return false;
    }
    if (change > 0) meter.holdBack(tp);
    return true;
}

// Whether the attack of `actor` lets the next one out at this time of its motion. The game has a list of those windows,
// with a begin and an end for each, and takes the ones that are over out of it.
static bool letsGoOn(const std::uint8_t* base, std::uint32_t actor, double time) {
    constexpr std::uint32_t kFirst = 0x364u, kEnd = 0x368u, kSize = 8u;
    const std::uint32_t end = tox2Read32(base, actor + kEnd);
    for (std::uint32_t at = tox2Read32(base, actor + kFirst); at < end; at += kSize) {
        if (time >= numberAt(base, at) && time <= numberAt(base, at + 4u)) return true;
    }
    return false;
}

bool tox2MysticSceneRuns(const std::uint8_t* base) {
    if (!tox2::pvpLocalVsDuel()) return false;
    constexpr std::uint32_t kBattleSystem = 0x010cf484u;  // points to the variable that holds it
    constexpr std::uint32_t kFight = 0x38u;
    constexpr std::uint32_t kShown = 0x40u;  // whose mystic arte it is, else 0 (the game's own question is fn_000d90ac)
    const std::uint32_t variable = tox2Read32(base, kBattleSystem);
    const std::uint32_t system = variable != 0u ? tox2Read32(base, variable) : 0u;
    const std::uint32_t fight = system != 0u ? tox2Read32(base, system + kFight) : 0u;
    return (fight != 0u && tox2Read32(base, fight + kShown) != 0u) || tox2GuestMysticRuns(base);
}

bool tox2GuestMysticRuns(const std::uint8_t*) { return g_wolf_runs; }

bool tox2SceneHoldsKo(const std::uint8_t* base) { return tox2MysticSceneRuns(base) && !g_wolf_felled; }

// Whether the running combo of `player` has had a burst, whichever element.
static bool hadBurst(std::uint32_t player) {
    for (std::uint32_t i = 1; i <= tox2::kBurstElements; ++i)
        if (g_duel.on[1u - player].arteUsed(tox2::yuriBurst(static_cast<tox2::BurstElement>(i)))) return true;
    return false;
}

// The same for Yuri. His arcane artes let it come in their window for the next attack, once they have hit and the arte
// button has been held for long enough.
static std::uint32_t savageWolfDue(const std::uint8_t* base, std::uint32_t actor, std::size_t player, double time) {
    if (!g_duel.mystic_hold[player].longEnough() || hadBurst(static_cast<std::uint32_t>(player))) return 0u;
    const std::uint32_t mystic = tox2::guestMystic(*guestPlace(base, actor));
    if (mystic == 0u || arteRow(base, mystic) == 0u || !g_duel.contact[player].hasHit() || !letsGoOn(base, actor, time))
        return 0u;
    return mystic;
}

// And for a guest whose mystic arte is a scene: it belongs into the chase, like the Finisher, and comes out of every
// arte of theirs there that has hit, in its window for the next attack. That is the rule of their own game, only that a
// blocked hit counts there as well.
static std::uint32_t guestSceneDue(const std::uint8_t* base, std::uint32_t actor, std::size_t player, double time) {
    if (!g_duel.chase[player].running() || !g_duel.mystic_hold[player].longEnough()) return 0u;
    const std::uint32_t mystic = tox2::guestMystic(*guestPlace(base, actor));
    if (mystic == 0u || arteRow(base, mystic) == 0u || !g_duel.contact[player].hasHit() || !letsGoOn(base, actor, time))
        return 0u;
    return mystic;
}

bool tox2MysticButtonKept(const std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    return player && guestOf(base, actor) != nullptr && sceneOf(base, actor) &&
           g_duel.mystic_hold[*player].longEnough();
}

std::uint32_t tox2MysticArteDue(const std::uint8_t* base, std::uint32_t actor, double time) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player || tox2MysticSceneRuns(base)) return 0u;
    std::uint32_t mystic = 0;
    if (const tox2::GuestFighter* const guest = guestOf(base, actor)) {
        if (sceneOf(base, actor))
            mystic = guestSceneDue(base, actor, *player, time);
        else if (guest->isYuri() && wolfWayOf(base, actor))
            mystic = savageWolfDue(base, actor, *player, time);
    } else if ((tox2Read32(base, actor + kAttackFlags) & kMayFollow) != 0u) {
        // The script of an arcane arte sets the flag near its end, after a hit that was not blocked.
        const std::uint32_t status = tox2Read32(base, actor + kStatus), attack = tox2Read32(base, actor + kAttack);
        const tox2::MysticArte* const arte = tox2::mysticArteOf(tox2Read32(base, status + 0x08u), attack);
        if (arte != nullptr && tox2::mysticArte(attack) == nullptr && g_duel.mystic_hold[*player].longEnough())
            mystic = arte->attack;
    }
    if (mystic == 0u || !g_meters[*player].paysMystic()) return 0u;
    const std::uint32_t opponent = g_duel.actors[1u - *player];
    if (tox2Read32(base, tox2Read32(base, opponent + kStatus) + 0x10u) == 0u) return 0u;
    // The scene comes some frames after the start, and the other one may have started theirs in between.
    if (tox2::isAttacking(tox2Read32(base, opponent + kAction)) &&
        mysticRules(tox2Read32(base, opponent + kAttack)) != nullptr)
        return 0u;
    if (g_duel.on[1u - *player].arteUsed(mystic)) return 0u;
    g_duel.wolf[*player].due = true;
    return mystic;
}

void tox2MysticSceneEnds(std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player) return;
    const std::uint32_t attacker = g_duel.actors[1u - *player];
    const tox2::MysticArte* const arte = tox2::mysticArte(tox2Read32(base, attacker + kAttack));
    if (arte == nullptr) return;
    const std::uint32_t at = tox2Read32(base, actor + kStatus) + 0x10u, hp = tox2Read32(base, at);
    const std::uint32_t rest = g_duel.mystic[1u - *player].rest(arte->percent, hpAtStart(base, *player));
    if (rest == 0u || hp == 0u) return;
    tox2::logInfo("MYSTIC: {} HP more from player {}, who has {}, for the hits that did not reach", rest, *player + 1u,
                  hp);
    if (rest >= hp) {
        tox2Write32(base, actor + kMarks, tox2Read32(base, actor + kMarks) | kFallsAfterScene);
    } else {
        tox2Write32(base, at, hp - rest);
    }
    tox2::noteTrainingDamage(*player, std::min(rest, hp));
}

// The game puts whoever stands on the ground back onto it, as long as one of these two says that they do.
static void leaveGround(std::uint8_t* base, std::uint32_t actor) {
    constexpr std::uint32_t kKeptOnGround = 0x100u, kOnGround = 0x40u, kConditions = kAttackFlags + 4u;
    tox2Write32(base, actor + kAttackFlags, tox2Read32(base, actor + kAttackFlags) & ~kKeptOnGround);
    tox2Write32(base, actor + kConditions, tox2Read32(base, actor + kConditions) & ~kOnGround);
}

void tox2HangInScene(std::uint8_t* base, std::uint32_t actor) {
    leaveGround(base, actor);
    putTo(base, actor, {numberAt(base, actor + kPlace),
                        numberAt(base, actor + kGroundHeight) + tox2::sceneHeight(tox2Read32(base, actor + kActionFrame)),
                        numberAt(base, actor + kPlace + 8u)});
}

std::uint32_t tox2SceneMotion(const std::uint8_t* base, std::uint32_t actor) {
    if (!tox2MysticSceneRuns(base)) return 0u;
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player) return 0u;
    const tox2::MysticArte* const arte = tox2::mysticArte(tox2Read32(base, g_duel.actors[1u - *player] + kAttack));
    return arte != nullptr ? std::to_underlying(arte->opponent) : 0u;
}

constexpr std::uint32_t kShownMotion = 0x25cu;

// The burst with a wait that `player` runs now.
static std::optional<tox2::BurstElement> waitingBurst(const std::uint8_t* base, std::uint32_t player) {
    const std::uint32_t actor = g_duel.actors[player];
    if (!tox2::isAttacking(tox2Read32(base, actor + kAction))) return std::nullopt;
    const auto element = elementOf(tox2Read32(base, actor + kAttack));
    return element && tox2::swaysUntil(*element) != 0u ? element : std::nullopt;
}

constexpr std::uint32_t kSwaying = std::to_underlying(tox2::SceneMotion::Stunned);

static std::uint32_t burstMotion(const std::uint8_t* base, std::uint32_t player) {
    const std::uint32_t actor = g_duel.actors[player];
    if (!tox2::isAction(tox2Read32(base, actor + kAction), tox2::ActorAction::HitStun) || !standsOnGround(base, actor))
        return 0u;
    const auto element = waitingBurst(base, 1u - player);
    if (!element) return 0u;
    const std::uint32_t runs = tox2Read32(base, g_duel.actors[1u - player] + kActionFrame);
    const std::uint32_t since_hit = tox2Read32(base, actor + kActionFrame);
    const bool goes_on = tox2Read32(base, actor + kShownMotion) == kSwaying && since_hit < runs;
    return goes_on || tox2::startsToSway(*element, runs, since_hit) ? kSwaying : 0u;
}

// Whether `player` sways in a burst just now.
static bool sways(const std::uint8_t* base, std::uint32_t player) {
    return tox2Read32(base, g_duel.actors[player] + kShownMotion) == kSwaying && burstMotion(base, player) == kSwaying;
}

std::uint32_t tox2BurstMotion(const std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    return player ? burstMotion(base, *player) : 0u;
}

void tox2KeepsBurstSpeed(std::uint8_t* base, std::uint32_t actor) {
    const auto address = playbackSpeedAddress(base, actor);
    if (address && numberAt(base, *address) > 1.0f) tox2Write32(base, *address, std::bit_cast<std::uint32_t>(1.0f));
}

bool tox2KeepsBurstMotion(const std::uint8_t* base, std::uint32_t actor, std::uint32_t motion) {
    constexpr std::uint32_t kStance = 0u, kReels = 0xfu, kReelsOtherWay = 0x10u;
    if (motion != kStance && motion != kReels && motion != kReelsOtherWay) return false;
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player || !sways(base, *player)) return false;
    if (motion == kStance) return true;
    const auto element = waitingBurst(base, 1u - *player);
    return element && tox2Read32(base, g_duel.actors[1u - *player] + kActionFrame) < tox2::swaysUntil(*element);
}

// Whether a burst of the opponent runs or can come now, which his glyph shows, or has brought `player` where they are now. A recovery between two of its hits
// let the ones after it miss, and one after the last hit left Yuri open: he is still in the air then.
static bool heldByBurst(const std::uint8_t* base, std::uint32_t player) {
    constexpr std::uint32_t kHitBy = 0x3fcu;
    const std::uint32_t attacker = g_duel.actors[1u - player];
    if (g_duel.burst_offered[1u - player]) return true;
    return (tox2::isAttacking(tox2Read32(base, attacker + kAction)) &&
            tox2::isYuriBurst(tox2Read32(base, attacker + kAttack))) ||
           tox2::isYuriBurst(tox2Read32(base, g_duel.actors[player] + kHitBy));
}

bool tox2FallsForGood(const std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player) return false;
    return g_duel.on[*player].letsNobodyRecover() || g_duel.scene_for == *player || heldByBurst(base, *player) ||
           g_duel.struck_by[*player] != 0u;
}

void tox2StaysDownInScene(std::uint8_t* base, std::uint32_t actor) {
    constexpr std::uint32_t kNextAction = 0x1cu, kNothing = 0xffffffffu;
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player || !g_duel.scene || g_duel.scene_for != *player) return;
    if (tox2::isAction(tox2Read32(base, actor + kNextAction), tox2::ActorAction::GettingUp))
        tox2Write32(base, actor + kNextAction, kNothing);
}

bool tox2AfterMysticScene() {
    const std::lock_guard lock(g_mutex);
    return g_duel.camera_jumps != 0u;
}

// The burst that the press of `player` is for, if it can start.
static std::uint32_t burstAskedFor(const std::uint8_t* base, std::uint32_t player) {
    const auto element = g_duel.burst_window[player].element();
    const std::uint32_t burst = element ? tox2::yuriBurst(*element) : 0u;
    const bool starts = burst != 0u && arteRow(base, burst) != 0u && !hadBurst(player) &&
                        g_duel.burst_rest[player].over() && !isKnockedOut(base, g_duel.actors[1u - player]);
    return starts ? burst : 0u;
}

std::uint32_t tox2BurstDue(const std::uint8_t* base, std::uint32_t actor, double time) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player) return 0u;
    // Only Yuri's press asks, so nothing is read for anybody else.
    const bool lets_go_on = g_duel.burst[*player].asks() && letsGoOn(base, actor, time);
    g_duel.lets_go_on[*player] = lets_go_on;
    if (!g_duel.burst[*player].asks() || !tox2::burstMayCome(lets_go_on) || tox2MysticSceneRuns(base)) return 0u;
    if (!tox2::isAttacking(tox2Read32(base, actor + kAction))) return 0u;
    return burstAskedFor(base, *player);
}

std::uint32_t tox2BurstAfterArte(const std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player || !g_duel.burst[*player].asks() || !g_duel.burst_window[*player].after() ||
        tox2MysticSceneRuns(base) || !tox2::canJump(tox2Read32(base, actor + kAction)))
        return 0u;
    return burstAskedFor(base, *player);
}

// Has the opponent of `player`, whose burst or mystic arte begins, stand still for so many frames from now on.
static void stopOpponent(const std::uint8_t* base, std::uint32_t player, std::uint32_t frames) {
    const std::uint32_t opponent = g_duel.actors[1u - player];
    Standing& standing = g_duel.standing[1u - player];
    standing.left = frames;
    standing.pull.reset();
    for (std::uint32_t i = 0; i < 3u; ++i) {
        standing.place[i] = numberAt(base, opponent + kPlace + i * 4u);
        standing.speed[i] = numberAt(base, opponent + kSpeed + i * 4u);
    }
    standing.action = tox2Read32(base, opponent + kAction);
    standing.frame = tox2Read32(base, opponent + kActionFrame);
    standing.seconds = numberAt(base, opponent + kActionSeconds);
}

// The same for as long as his burst begins, while they are drawn in.
static void drawOpponentIn(const std::uint8_t* base, std::uint32_t player) {
    stopOpponent(base, player, 0u);
    Standing& standing = g_duel.standing[1u - player];
    const std::uint32_t actor = g_duel.actors[player], opponent = g_duel.actors[1u - player];
    standing.speed = {};  // the strike comes right after it, wherever they were on their way to
    standing.pull.emplace(tox2::BurstPull::Place{
            .from_him = {standing.place[0] - numberAt(base, actor + kPlace),
                         standing.place[2] - numberAt(base, actor + kPlace + 8u)},
            .height = std::max(standing.place[1] - numberAt(base, opponent + kGroundHeight), 0.0f)});
}

void tox2BurstStarts(const std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player) return;
    const std::uint32_t status = tox2Read32(base, actor + kStatus), hp = tox2Read32(base, status + 0x10u);
    g_duel.burst_level[*player] =
            tox2::burstLevel(hp, tox2::pvpTraining() ? ownHp(base, *player) : hpAtStart(base, *player));
    drawOpponentIn(base, *player);
    tox2::logInfo(
            "BURST: player {} with {} HP goes over to level {} from attack {:#x} in frame {}, {} hits, {} TP{}, {} "
            "AC left",
            *player + 1u, hp, g_duel.burst_level[*player], tox2Read32(base, actor + kAttack),
            tox2Read32(base, actor + kActionFrame), g_duel.on[1u - *player].hits(), g_duel.tension[*player].burstTp(),
            g_duel.tension[*player].on() ? " with Tension" : "", tox2Read32(base, status + kAcNow));
}

bool tox2DarkField(float color[3]) {
    const std::lock_guard lock(g_mutex);
    if (!g_dark_field.shown()) return false;
    std::ranges::copy(g_dark_field.color(), color);
    return true;
}

void tox2BurstStarted(std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player) return;
    g_duel.burst[*player].taken();
    if (const auto element = g_duel.burst_window[*player].element()) g_duel.burst_rest[*player].begins(*element);
}

std::uint32_t tox2ScriptAnswer(const std::uint8_t* base, std::uint32_t actor, std::uint32_t what) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player) return 0u;
    switch (what) {
        case kTox2AsksBurstLevel: return g_duel.burst_level[*player];
        case kTox2AsksNoHit: return g_duel.contact[*player].hasHit() ? 0u : 1u;
        case kTox2AsksExtraJabs: return g_duel.extra_jabs[*player].count();
        case kTox2AsksDistance: {
            const std::uint32_t opponent = g_duel.actors[1u - *player];
            return static_cast<std::uint32_t>(
                    std::hypot(numberAt(base, opponent + kPlace) - numberAt(base, actor + kPlace),
                               numberAt(base, opponent + kPlace + 8u) - numberAt(base, actor + kPlace + 8u)));
        }
        case kTox2AsksWolfTaps: return g_duel.wolf[*player].taps.taps();
        case kTox2AsksWolfLow: return g_duel.wolf[*player].low ? 1u : 0u;
        default: return 0u;
    }
}

// Near the end of a guest's mystic arte: what the hits that did not land would have taken goes now, and an opponent who
// has no HP left falls. Gives them in that case, else 0.
static std::uint32_t settleGuestMystic(std::uint8_t* base, std::uint32_t player) {
    SavageWolf& arte = g_duel.wolf[player];
    const std::uint32_t opponent = g_duel.actors[1u - player];
    const std::uint32_t at = tox2Read32(base, opponent + kStatus) + 0x10u, hp = tox2Read32(base, at);
    const std::uint32_t rest = g_duel.mystic[player].rest(tox2::kSavageWolf.percent, hpAtStart(base, 1u - player));
    if (hp == 0u) return 0u;
    if (!arte.falls && rest < hp) {
        tox2Write32(base, at, hp - rest);
        return 0u;
    }
    tox2Write32(base, opponent + kMarks, tox2Read32(base, opponent + kMarks) | kFallsAfterScene);
    g_wolf_felled = true;
    return opponent;
}

// A frame of a guest's mystic arte that is a scene. Both stand where it has them, in the middle of the field, so that
// the edge is nowhere near; the picture shows another place.
static std::uint32_t guestSceneFrame(std::uint8_t* base, std::uint32_t player, const tox2::GuestScene& scene,
                                     float frame) {
    SavageWolf& arte = g_duel.wolf[player];
    const std::uint32_t actor = g_duel.actors[player], opponent = g_duel.actors[1u - player];
    if (!arte.in_middle) {
        arte.facing = facing(base, actor);
        arte.ground = numberAt(base, actor + kGroundHeight);
    }
    if (frame >= scene.moves) {
        arte.in_middle = true;
        const std::array<float, 3> middle{0.0f, arte.ground, 0.0f};
        const std::array<float, 3> there = tox2::inArena({0.0f, 0.0f, scene.stands}, middle, arte.facing);
        g_duel.standing[1u - player].place = there;
        putTo(base, actor, middle);
        putTo(base, opponent, there);
        setFacing(base, actor, arte.facing);
        setFacing(base, opponent, tox2::wrapTurn(arte.facing + std::numbers::pi_v<float>));
        for (std::uint32_t i = 0; i < 3u; ++i) tox2Write32(base, actor + kSpeed + i * 4u, 0u);
    }
    if (frame < scene.falls || std::exchange(arte.over, true)) return 0u;
    return settleGuestMystic(base, player);
}

std::uint32_t tox2GuestMysticFrame(std::uint8_t* base, std::uint32_t actor, double time) {
    constexpr std::uint32_t kMotion = 0x25cu;
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player || !tox2::isGuestMystic(tox2Read32(base, actor + kAttack))) return 0u;
    SavageWolf& wolf = g_duel.wolf[*player];
    const std::uint32_t motion = tox2Read32(base, actor + kMotion), opponent = g_duel.actors[1u - *player];
    const float frame = wolf.frame = static_cast<float>(time);
    const bool finish = motion == tox2::kWolfFinish || motion == tox2::kWolfLowFinish;
    const std::optional<std::size_t> guest = guestPlace(base, actor);
    if (!guest) return 0u;
    g_cut_in_guest = *guest;
    if (const auto scene = tox2::guestScene(*guest)) {
        tox2::PictureLook look = g_cast_look.frame(true);  // as for the cast
        look.below_ground = motion == scene->motion && frame >= scene->shows && frame < scene->ends;
        setPictureLook(look);
        if (motion != scene->motion) return 0u;  // its first frame can still have the motion of the arte before it
        g_cut_in_scene = 0u;
        g_cut_in = frame;
        g_cut_in_fades = scene->fades;
        return guestSceneFrame(base, static_cast<std::uint32_t>(*player), *scene, frame);
    }
    const auto way = wolfWayOf(base, actor);
    if (!way) return 0u;
    setPictureLook(tox2::guestLookNow(*guest, g_scene_look, motion, frame));
    const auto in_middle = [&](std::uint32_t who) {
        return std::array<float, 3>{0.0f, numberAt(base, who + kPlace + 4u), 0.0f};
    };
    if (!wolf.in_middle) {
        wolf.facing = facing(base, actor);
        if (motion != tox2::kWolfStrikes || frame < way->cut) return 0u;
        wolf.in_middle = true;
        const std::uint32_t hp = tox2Read32(base, tox2Read32(base, actor + kStatus) + 0x10u);
        const auto own = static_cast<std::uint32_t>(*player);
        wolf.low = tox2::wolfEndsLow(hp, tox2::pvpTraining() ? ownHp(base, own) : hpAtStart(base, own));
        if (wolf.low) tox2::logInfo("MYSTIC: player {} has {} HP, so it ends with the shot from above", own + 1u, hp);
        g_duel.standing[1u - *player].place = in_middle(opponent);
    }
    if (finish && frame >= way->cut_in_from) {
        g_cut_in_scene = motion == tox2::kWolfLowFinish ? 1u : 0u;
        g_cut_in = frame - way->cut_in_from;
    }
    // Everything stands still while the cut-in is shown.
    if (finish && frame >= way->cut_in_from && !std::exchange(wolf.cut_in, true))
        stopOpponent(base, *player, static_cast<std::uint32_t>(way->cut_in_to - way->cut_in_from));
    if (motion == tox2::kWolfLowFinish && frame >= way->low_holds_from && !std::exchange(wolf.holds, true))
        stopOpponent(base, *player, static_cast<std::uint32_t>(way->low_holds_to - way->low_holds_from));
    putTo(base, opponent, in_middle(opponent));
    const auto place = way->placeAt(motion, frame, wolf.facing);
    if (!place) return 0u;
    if (place->at[1] > 0.0f) leaveGround(base, actor);
    putTo(base, actor, {place->at[0], numberAt(base, actor + kGroundHeight) + place->at[1], place->at[2]});
    setFacing(base, actor, place->facing);
    for (std::uint32_t i = 0; i < 3u; ++i) tox2Write32(base, actor + kSpeed + i * 4u, 0u);
    // By the motion: older files have only the one finish.
    const float falls = motion == tox2::kWolfLowFinish ? way->low_falls : way->falls;
    if (!finish || frame < falls || std::exchange(wolf.over, true)) return 0u;
    return settleGuestMystic(base, static_cast<std::uint32_t>(*player));
}

bool tox2GoesBack(const std::uint8_t* base, std::uint32_t actor, std::uint32_t attack) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    const tox2::GuestFighter* const guest = player ? guestOf(base, actor) : nullptr;
    if (guest == nullptr || !isArte(base, attack)) return false;
    if (tox2::isGuestMystic(attack)) return !g_duel.wolf[*player].due;
    if (!guest->isYuri()) return false;
    if (tox2::isYuriBurst(attack)) return !g_duel.burst[*player].asks();
    // The computer has a list of all his artes to choose from, and presses no R2.
    if (*player == 1u && tox2::pvpTrainingCpu() && tox2::yuriArteAltered(attack)) return true;
    if (!tox2::isAction(tox2Read32(base, actor + kAction), tox2::ActorAction::Attack)) return false;
    const std::uint32_t running = tox2Read32(base, actor + kAttack);
    // Artes only go up, but not where the press for a burst counts (RaeveinFG, 2026-12-27).
    if (g_duel.burst_window[*player].element()) return false;
    return tox2::isYuriBurst(running) || tox2::isGuestMystic(running) ||
           tox2::tierOf(tox2::ludgerNumber(attack)) < tox2::tierOf(tox2::ludgerNumber(running));
}

bool tox2IsMysticArte(std::uint32_t actor, std::uint32_t attack) {
    if (mysticRules(attack) == nullptr) return false;
    const std::lock_guard lock(g_mutex);
    return playerOf(actor).has_value();
}

// Takes back that `actor` has asked for a recovery out of their fall, which the game would carry out in its next frame.
static void forgetRecovery(std::uint8_t* base, std::uint32_t actor) {
    constexpr std::uint32_t kNextAction = 0x1cu, kRecovery = 0x1cu, kNothing = 0xffffffffu;
    if (tox2Read32(base, actor + kNextAction) == kRecovery) tox2Write32(base, actor + kNextAction, kNothing);
}

void tox2PayMysticArte(std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player) return;
    tox2::logInfo("MYSTIC: player {} goes over to it from attack {:#x} with {} TP left", *player + 1u,
                  tox2Read32(base, actor + kAttack), g_meters[*player].tp());
    g_meters[*player].payMystic();
    tox2Write32(base, tox2Read32(base, actor + kStatus) + kTpNow, g_meters[*player].tp());
    g_duel.mystic[*player] = {};
    g_duel.scene_for = 1u - *player;
    g_duel.scene_late = 0u;
    forgetRecovery(base, g_duel.actors[1u - *player]);
    if (g_duel.wolf[*player].due && guestOf(base, actor) != nullptr) {
        const auto scene = sceneOf(base, actor);
        const auto way = wolfWayOf(base, actor);
        const std::uint32_t frames = scene ? static_cast<std::uint32_t>(scene->hits.front()) : way ? way->holds : 0u;
        stopOpponent(base, *player, frames);
        g_duel.chase[*player].end();
        g_duel.flight[1u - *player] = {};
    }
    const std::uint32_t opponent = tox2Read32(base, g_duel.actors[1u - *player] + kStatus);
    for (std::uint32_t i = 0; i < 2u; ++i)
        g_duel.guard[1u - *player][i] = tox2Read32(base, opponent + kGuardLeft + i * 4u);
}

void tox2MysticHitLands(std::uint8_t* base, std::uint32_t actor, std::uint32_t damage, std::uint32_t hit) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player || hit == 0u || tox2Read32(base, hit + 0x14u) != g_duel.actors[1u - *player] ||
        tox2::mysticArte(tox2Read32(base, hit + 0x2cu)) == nullptr)
        return;
    const std::uint32_t status = tox2Read32(base, actor + kStatus), marks = tox2Read32(base, actor + kMarks);
    const bool falls = damage >= tox2Read32(base, status + 0x10u);
    tox2Write32(base, actor + kMarks, falls ? marks | kFallsAfterScene : marks & ~kFallsAfterScene);
    // With the mark the game has already broken the guard.
    for (std::uint32_t i = 0; i < 2u; ++i) tox2Write32(base, status + kGuardLeft + i * 4u, g_duel.guard[*player][i]);
}

namespace tox2 {

std::uint32_t fullTpOf(const std::uint8_t* base, std::uint32_t status) {
    return fullTp(tox2Read32(base, status + 0x6ef8u), tox2Read32(base, status + 0x28u),
                  pvpTraining() || pvpBalancedRules());
}

// Caller holds g_mutex.
static void fillMeter(std::uint8_t* base, std::uint32_t player, MeterSource source, std::uint32_t nth = 1u) {
    if (g_duel.actors[player] == 0u) return;
    const std::uint32_t status = tox2Read32(base, g_duel.actors[player] + kStatus);
    g_meters[player].gain(source, fullTpOf(base, status), nth);
    tox2Write32(base, status + kTpNow, g_meters[player].tp());
}

void gainMeter(std::uint8_t* base, std::uint32_t player, MeterSource source) {
    const std::lock_guard lock(g_mutex);
    fillMeter(base, player, source);
}

bool versusDodged(const std::uint8_t* base, std::uint32_t player) {
    const std::lock_guard lock(g_mutex);
    const std::uint32_t actor = g_duel.actors[player];
    return actor != 0u && isPerfectDodge(tox2Read32(base, actor + kAction), tox2Read32(base, actor + kAttack),
                                         g_duel.since_attack[1u - player]);
}

std::uint32_t holdMeter(std::uint8_t* base, std::uint32_t player, std::uint32_t status) {
    constexpr std::uint32_t kMostTp = 9999u;
    MeterFill fill = MeterFill::Never;
    if (pvpInfiniteTp())
        fill = MeterFill::Always;
    else if (pvpTraining() && trainingStartsFull())
        fill = MeterFill::AtStart;
    const bool open = matchView().phase == MatchPhase::Open;
    const std::uint32_t full = fullTpOf(base, status);
    const std::lock_guard lock(g_mutex);
    SuperMeter& meter = g_meters[player];
    if (full <= kMostTp) meter.frame(full, fill, open);
    if (tox2Read32(base, status + kTpNow) != meter.tp()) tox2Write32(base, status + kTpNow, meter.tp());
    return meter.tp();
}

void startMeters() {
    const std::lock_guard lock(g_mutex);
    for (SuperMeter& meter : g_meters) meter.start();
}

void logMeters() {
    constexpr std::array<const char*, kMeterSources> kNames{
            "hits", "blocked hits", "artes", "blocked artes", "hard knockdowns", "dodges", "being hit", "stolen"};
    constexpr double kFramesPerSecond = 60.0;
    const std::lock_guard lock(g_mutex);
    for (std::size_t player = 0; player < g_meters.size(); ++player) {
        const SuperMeter::Report report = g_meters[player].takeReport();
        std::string text;
        const auto line = [&text](const char* what, const SuperMeter::Report::Line& of, char sign) {
            if (of.times != 0u)
                text += std::format(", {} {}x {}{}", what, of.times, sign, SuperMeter::inTp(of.quarters));
        };
        for (std::size_t i = 0; i < kNames.size(); ++i) line(kNames[i], report.in[i], '+');
        line("heavy artes", report.heavy, '-');
        line("mystic artes", report.mystic, '-');
        line("lost to the opponent", report.robbed, '-');
        const double ready = report.ready_at / kFramesPerSecond;
        logInfo("METER: player {} in {:.0f} s: {} TP{}, now {}; {} TP {}; held back from the game {}x {}", player + 1u,
                report.frames / kFramesPerSecond, report.started, text, g_meters[player].tp(), kMysticArteTp,
                report.ready_at != 0u ? std::format("after {:.0f} s", ready) : std::string("not reached"),
                report.held_back.times, SuperMeter::inTp(report.held_back.quarters));
    }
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

// Whether `actor` does not recover after this hit of an arte, which knocks them down or throws them straight up.
static bool endsRecovery(const std::uint8_t* base, std::uint32_t actor, std::uint32_t hit) {
    constexpr std::uint32_t kPush = 0x10u, kLift = 0x14u, kReaction = 0x20u, kHitRecord = 0x38u;
    const std::uint32_t record = tox2Read32(base, hit + 0xacu), reaction = tox2Read32(base, record + kReaction);
    const bool in_air = !standsOnGround(base, actor) || isOnGround(tox2Read32(base, actor + kAction));
    float lift = numberAt(base, record + kLift);
    if (throwsStraightUp(reaction, numberAt(base, record + kPush), lift)) return true;
    if (in_air && isYuri(base, tox2Read32(base, hit + 0x14u))) {
        // Some of his hits have another speed for whoever is in the air, see tox2YuriAirHit(). One that brings the
        // opponent to a height holds them there, even where that is further down.
        if (const std::optional<AirHit> air = yuriAirHit(tox2Read32(base, hit + kHitRecord)))
            lift = air->level ? 0.0f : air->lift;
    }
    return knocksDown(reaction, lift, in_air);
}

static std::optional<BurstElement> burstOffered(const std::uint8_t* base, std::uint32_t player);

void versusComboHit(std::uint8_t* base, std::uint32_t actor, std::uint32_t hit) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player) return;
    const bool blocked = tox2Read8(base, hit + kHitBlocked) != 0u;
    const std::uint32_t attack = tox2Read32(base, hit + 0x2cu);
    const bool arte = isArte(base, attack);
    const std::uint32_t attacker = tox2Read32(base, hit + 0x14u);
    // A hit that armor takes without a flinch has touched as well. What attacks pass through never gets here.
    // Once they do not recover from a hit of an arte, the ones after it in the same use of it change nothing about that:
    // some slam an opponent down out of the air and then push them away (RaeveinFG, 2026-12-29). A wave or a spell can
    // still hit when the attacker does something else.
    const bool same_use = attack == g_duel.struck_by[*player] && (attack != tox2Read32(base, attacker + kAttack) ||
                                                                  g_duel.contact[1u - *player].hasHit());
    if (attacker == g_duel.actors[1u - *player]) {
        g_duel.contact[1u - *player].touch(attack, blocked);
        const std::uint32_t attacker = g_duel.actors[1u - *player];
        const tox2::GuestFighter* const by = guestOf(base, attacker);
        if (by != nullptr && by->isYuri() && !blocked && attack == tox2Read32(base, attacker + kAttack)) {
            g_duel.burst_window[1u - *player].hit(tox2::ludgerNumber(attack));
            // Whoever is thrown up asks for the recovery one frame later, before followBurst() has seen this hit.
            g_duel.burst_offered[1u - *player] = burstOffered(base, 1u - *player).has_value();
        }
        if (isYuri(base, attacker) && tox2::ExtraJabs::counts(tox2::ludgerNumber(attack)))
            g_duel.extra_jabs[1u - *player].touch();
        g_duel.wolf[1u - *player].landed = true;
    }
    if (tox2Read8(base, hit + 0x64u) != 0u) return;  // the actor did not flinch
    g_duel.struck_by[*player] = arte && !blocked && (same_use || endsRecovery(base, actor, hit)) ? attack : 0u;
    const bool fills = !arte || !g_duel.on[*player].arteUsed(attack);  // an arte only once in a combo
    const bool extra_pickup = takesExtraPickup(base, actor, hit);
    if (extra_pickup) payForPickup(base, 1u - *player, attack);
    g_duel.on[*player].hit(attack, arte, blocked, extra_pickup);
    if (arte && !blocked && attacker == g_duel.actors[1u - *player]) g_duel.chase[1u - *player].arteHit(attack);
    // The hook has two hit volumes; the second one does not start the spin again. Any other hit ends it.
    const YuriHit kind = yuriHitOf(base, hit);
    if (!tox2::yuriTurns(kind, !standsOnGround(base, actor))) {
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
    // A heavy arte is paid for with TP and brings none, neither by its hits nor by a hard knockdown, and so is a mystic
    // arte.
    const bool heavy = arte && attacker == g_duel.actors[1u - *player] &&
                       (meterPrice(base, attacker, attack) != 0u || mysticRules(attack) != nullptr);
    if (!blocked) g_duel.hit_by_heavy[*player] = heavy;
    if (fills && !heavy && attacker == g_duel.actors[1u - *player]) {
        const MeterSource hits = arte ? MeterSource::Arte : MeterSource::Hit;
        const MeterSource is_blocked = arte ? MeterSource::BlockedArte : MeterSource::BlockedHit;
        fillMeter(base, 1u - *player, blocked ? is_blocked : hits);
    }
    if (!blocked && attacker == g_duel.actors[1u - *player])
        fillMeter(base, *player, MeterSource::BeingHit, g_duel.on[*player].hits());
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

// Follows the button of Yuri's extra pickup, once per frame.
static void followPickup(const std::uint8_t* base, std::uint32_t player, std::uint32_t action) {
    constexpr std::uint32_t kPressed = 0x350u;  // what the last press asks for, 0 for nothing
    const std::uint32_t actor = g_duel.actors[player];
    const GuestFighter* const guest = guestOf(base, actor);
    if (guest == nullptr || !guest->isYuri()) {
        g_duel.pickup[player] = {};
        return;
    }
    g_duel.pickup[player].frame(holdsPickup(player), tox2Read32(base, actor + kPressed) != 0u || runsUp(action),
                                isAttacking(action), g_duel.contact[player].began(), tox2Read32(base, actor + kAttack));
}

// The burst that a press of R2 brings Yuri in this frame, if he can pay it.
static std::optional<BurstElement> burstOffered(const std::uint8_t* base, std::uint32_t player) {
    const std::uint32_t actor = g_duel.actors[player];
    const auto element = g_duel.burst_window[player].element();
    if (!element || hadBurst(player) || !g_duel.burst_rest[player].over() ||
        isKnockedOut(base, g_duel.actors[1u - player]) || tox2MysticSceneRuns(base))
        return std::nullopt;
    const std::uint32_t burst = yuriBurst(*element);
    if (burst == 0u || arteRow(base, burst) == 0u) return std::nullopt;
    const bool pays = g_meters[player].pays(g_duel.tension[player].burstTp()) &&
                      tox2Read32(base, tox2Read32(base, actor + kStatus) + kAcNow) != 0u;
    return pays ? element : std::nullopt;
}

// Has the opponent of `player`, whose burst is about to come, fall on if they recover in the air. They were at it for
// some twenty frames already when it began, landed in the middle of it and blocked the rest of its hits.
static void takeBackRecovery(std::uint8_t* base, std::uint32_t player) {
    constexpr std::uint32_t kReaction = 0x3e4u, kLaunches = 3u, kRecovery = 0x1cu;
    constexpr std::uint32_t kNextAction = 0x1cu, kNextIsNew = 0x28u;
    const std::uint32_t actor = g_duel.actors[1u - player];
    if (tox2Read32(base, actor + kAction) != kRecovery || standsOnGround(base, actor)) return;
    tox2Write32(base, actor + kReaction, kLaunches);
    tox2Write32(base, actor + kNextAction, static_cast<std::uint32_t>(ActorAction::Launched));
    base[actor + kNextIsNew] = 1u;
    logInfo("BURST: player {} does not recover any more", 2u - player);
}

// Follows the arte button of a player, and Yuri's R2, his Tension and his glyph on the opponent, once per frame.
static void followBurst(std::uint8_t* base, std::uint32_t player) {
    const std::uint32_t actor = g_duel.actors[player];
    const GuestFighter* const guest = guestOf(base, actor);
    const std::uint32_t action = tox2Read32(base, actor + kAction);
    const std::uint32_t running = isAttacking(action) ? tox2Read32(base, actor + kAttack) : 0u;
    if (guest == nullptr || !guest->isYuri()) {
        g_duel.burst[player] = {};
        g_duel.tension[player] = {};
        // Which of the game's artes a mystic arte may follow is known only near their end (kMayFollow). For a scene the
        // button may stay down from the arte before it on, as in the guest's own game.
        const bool held = guest != nullptr && sceneOf(base, actor) ? keepsArte(player) : holdsArte(player);
        g_duel.mystic_hold[player].frame(held, running != 0u);
        g_duel.burst_sign[player] = {};
        g_duel.burst_window[player] = {};
        g_duel.burst_rest[player] = {};
        g_duel.burst_offered[player] = false;
        return;
    }
    const bool was_tense = g_duel.tension[player].on(), asked = g_duel.burst[player].asks();
    g_duel.tension[player].frame(g_duel.on[1u - player].hits());
    g_duel.burst_rest[player].frame(isYuriBurst(running));
    BurstWindow& window = g_duel.burst_window[player];
    window.frame(running != 0u ? ludgerNumber(running) : 0u, canJump(action), g_duel.on[1u - player].hits() != 0u);
    g_duel.burst[player].frame(holdsR2(player), holdsArte(player),
                               window.element().has_value() && g_duel.burst_rest[player].over(),
                               window.after() || burstMayCome(g_duel.lets_go_on[player]));
    g_duel.mystic_hold[player].frame(holdsArte(player), tierOf(ludgerNumber(running)) == ArteTier::Arcane);
    g_duel.burst_sign[player].frame(burstOffered(base, player), isYuriBurst(running));
    if (g_duel.tension[player].on() != was_tense)
        logInfo("BURST: Tension of player {} {}", player + 1u, was_tense ? "is over" : "starts");
    if (g_duel.burst[player].asks() && !asked)
        logInfo("BURST: player {} presses R2 in frame {} of attack {:#x}", player + 1u,
                tox2Read32(base, actor + kActionFrame), running);
    g_duel.burst_offered[player] = burstOffered(base, player).has_value();
    if (g_duel.burst_offered[player] && g_duel.burst[player].asks()) takeBackRecovery(base, player);
}

static void followWolf(const std::uint8_t* base, std::uint32_t player) {
    SavageWolf& wolf = g_duel.wolf[player];
    const std::uint32_t actor = g_duel.actors[player];
    if (!isAttacking(tox2Read32(base, actor + kAction)) || !isGuestMystic(tox2Read32(base, actor + kAttack))) {
        wolf = {};
        return;
    }
    const std::uint32_t taps = wolf.taps.taps();
    wolf.due = false;
    const auto way = wolfWayOf(base, actor);
    wolf.taps.frame(holdsAttack(player), std::exchange(wolf.landed, false), way ? way->taps : tox2::WolfTapRule{});
    if (wolf.taps.taps() != taps) logInfo("MYSTIC: player {} gets strike {} more", player + 1u, taps + 1u);
}

// Keeps `player` where they are, or where a burst draws them, in the middle of whatever they do, while the other one's
// burst or mystic arte begins. When it is over they go on as if no time had passed.
static void standStill(std::uint8_t* base, std::uint32_t player) {
    constexpr std::uint32_t kMotion = 0x25cu;
    Standing& standing = g_duel.standing[player];
    if (!standing.stands()) return;
    const std::uint32_t actor = g_duel.actors[player], other = g_duel.actors[1u - player];
    const bool begins = isAttacking(tox2Read32(base, other + kAction));
    if (!begins || isKnockedOut(base, actor)) {
        standing = {};
        return;
    }
    // A wave or the like that was still on its way has hit them: they stand still in that.
    const std::uint32_t action = tox2Read32(base, actor + kAction), frame = tox2Read32(base, actor + kActionFrame);
    if (action != standing.action || frame < standing.frame) {
        standing.action = action;
        standing.frame = frame;
        standing.seconds = numberAt(base, actor + kActionSeconds);
    }
    if (standing.pull) {
        if (!standing.pull->frame(tox2Read32(base, other + kMotion))) {
            standing.pull.reset();
        } else {
            const BurstPull::Place now = standing.pull->now();
            standing.place = {numberAt(base, other + kPlace) + now.from_him[0],
                              numberAt(base, actor + kGroundHeight) + now.height,
                              numberAt(base, other + kPlace + 8u) + now.from_him[1]};
        }
    } else {
        --standing.left;
    }
    putTo(base, actor, standing.place);
    for (std::uint32_t i = 0; i < 3u; ++i)
        tox2Write32(base, actor + kSpeed + i * 4u, std::bit_cast<std::uint32_t>(standing.speed[i]));
    tox2Write32(base, actor + kActionFrame, standing.frame);
    tox2Write32(base, actor + kActionSeconds, std::bit_cast<std::uint32_t>(standing.seconds));
}

// Notes the arte that `player` has just begun. The moves of a chase have no name to show.
static void noteArteCall(const std::uint8_t* base, std::uint32_t player) {
    constexpr std::uint32_t kSystemMove = 13u;
    const std::uint32_t actor = g_duel.actors[player], attack = tox2Read32(base, actor + kAttack);
    const std::uint32_t kind = kindOf(base, attack).value_or(kSystemMove);
    if (kind <= kStrongAttack || kind == kSystemMove) return;
    for (const ChaseMove move : {ChaseMove::Warp, ChaseMove::Finisher, ChaseMove::Launch}) {
        if (attack == chaseMove(base, actor, move)) return;
    }
    g_duel.calls[player].begins(ludgerNumber(attack), movesByDpad(base, actor, player) && g_duel.by_motion[player]);
}

ArteCall versusArteCall(std::uint32_t player) {
    const std::lock_guard lock(g_mutex);
    return player < g_duel.calls.size() && pvpLocalVsDuel() ? g_duel.calls[player] : ArteCall{};
}

static void logMysticScene(const std::uint8_t* base, bool begins) {
    std::string players;
    for (std::uint32_t i = 0; i < 2u; ++i) {
        const std::uint32_t actor = g_duel.actors[i], status = tox2Read32(base, actor + kStatus);
        players += std::format(", player {} at {:.0f} {:.0f} with {} HP, {} TP, {} AC", i + 1u,
                               std::bit_cast<float>(tox2Read32(base, actor + 0xe8u)),
                               std::bit_cast<float>(tox2Read32(base, actor + 0xf0u)), tox2Read32(base, status + 0x10u),
                               tox2Read32(base, status + kTpNow), tox2Read32(base, status + kAcNow));
    }
    logInfo("MYSTIC: the scene {}{}", begins ? "begins" : "is over", players);
}

// The mystic arte that was for `player` is over: they are down from now on, or fall. For whoever has been lying since a
// hit in the middle of the scene only the time of it begins anew, or they would get up as soon as the fight goes on.
// The action itself would begin with the landing, which has been seen already.
static void knockDownAfterScene(std::uint8_t* base, std::uint32_t player) {
    constexpr std::uint32_t kNextAction = 0x1cu, kNextIsNew = 0x28u;
    const std::uint32_t actor = g_duel.actors[player], action = tox2Read32(base, actor + kAction);
    if (isKnockedOut(base, actor)) return;
    g_duel.on[player].knockDown();
    if (isAction(action, ActorAction::Launched)) {
        forgetRecovery(base, actor);
    } else if (isAction(action, ActorAction::LyingDown)) {
        tox2Write32(base, actor + kActionFrame, 0u);
        tox2Write32(base, actor + kActionSeconds, 0u);
    } else {
        tox2Write32(base, actor + kNextAction, static_cast<std::uint32_t>(ActorAction::LyingDown));
        base[actor + kNextIsNew] = 1u;
    }
    logInfo("MYSTIC: hard knockdown on player {}, out of action {:#x} in frame {}", player + 1u, action,
            tox2Read32(base, actor + kActionFrame));
}

// A mystic arte can end before it gets to its scene. Then whoever it was for may recover again.
static void forgetSceneThatNeverCame(const std::uint8_t* base) {
    constexpr std::uint32_t kStarts = 10u;  // so many frames may pass between the press and the arte
    if (!g_duel.scene_for || g_duel.scene) return;
    const std::uint32_t attacker = g_duel.actors[1u - *g_duel.scene_for];
    const bool runs = isAttacking(tox2Read32(base, attacker + kAction)) &&
                      mysticRules(tox2Read32(base, attacker + kAttack)) != nullptr;
    g_duel.scene_late = runs ? 0u : g_duel.scene_late + 1u;
    if (g_duel.scene_late > kStarts) g_duel.scene_for.reset();
}

// A scene has begun, or it is over: then both are put back to where they fought.
static void followScene(std::uint8_t* base, bool begins) {
    constexpr std::uint32_t kJumps = 3u;
    logMysticScene(base, begins);
    auto& before = g_duel.before_scene;
    if (begins) {
        for (std::uint32_t i = 0; i < 2u; ++i)
            if (mysticRules(tox2Read32(base, g_duel.actors[i] + kAttack)) != nullptr) g_duel.scene_for = 1u - i;
        g_duel.scene_of_wolf = g_wolf_runs;
        for (std::uint32_t i = 0; i < 2u; ++i)
            before[i] = {numberAt(base, g_duel.actors[i] + kPlace), numberAt(base, g_duel.actors[i] + kGroundHeight),
                         numberAt(base, g_duel.actors[i] + kPlace + 8u)};
        return;
    }
    if (const auto player = std::exchange(g_duel.scene_for, std::nullopt)) knockDownAfterScene(base, *player);
    if (g_duel.scene_of_wolf && !kSavageWolfEndsApart) {
        g_duel.camera_jumps = kJumps;
        return;
    }
    const auto places = placesAfterScene({before[0][0], before[0][2]}, {before[1][0], before[1][2]});
    for (std::uint32_t i = 0; i < 2u; ++i) {
        const std::array<float, 2>&here = places[i], &there = places[1u - i];
        putTo(base, g_duel.actors[i], {here[0], before[i][1], here[1]});
        setFacing(base, g_duel.actors[i], facingAlong(there[0] - here[0], there[1] - here[1]));
    }
    g_duel.camera_jumps = kJumps;
}

void versusComboFrame(std::uint8_t* base, std::uint32_t player1, std::uint32_t player2) {
    const std::lock_guard lock(g_mutex);
    const std::array<std::uint32_t, 2> actors{player1, player2};
    if (actors != g_duel.actors) {
        g_duel = Duel{};
        g_duel.actors = actors;
    }
    // Where the bodies did not push each other in the last frame, nothing has ended it yet.
    for (std::size_t i = 0; i < 2u; ++i) endThrownTurn(base, i);
    g_wolf_runs = std::ranges::any_of(actors, [&](std::uint32_t actor) {
        return actor != 0u && isAttacking(tox2Read32(base, actor + kAction)) &&
               isGuestMystic(tox2Read32(base, actor + kAttack));
    });
    const bool scene = player1 != 0u && player2 != 0u && tox2MysticSceneRuns(base);
    g_scene_shown = scene;
    if (player1 == 0u || player2 == 0u) {
        g_dark_field = {};
        return;
    }
    g_dark_field.frame(std::ranges::any_of(actors, [&](std::uint32_t actor) {
        const std::uint32_t attack = tox2Read32(base, actor + kAttack);
        if (!isAttacking(tox2Read32(base, actor + kAction))) return false;
        // The scene of a mystic arte does not show the map at all.
        return (isGuestMystic(attack) && !sceneOf(base, actor)) || (DarkField::kForBursts && isYuriBurst(attack));
    }));
    if (g_duel.camera_jumps != 0u) --g_duel.camera_jumps;
    if (!g_wolf_runs) {
        // Nothing of the arte is seen any more when its last frame is over but what fades over the fight.
        const float shown = g_cut_in + 1.0f;
        g_cut_in = shown > g_cut_in_fades - kFadesAfter && shown < g_cut_in_fades ? shown : -1.0f;
        g_wolf_felled = false;
        g_scene_look = {};
        setPictureLook(g_cast_look.frame(scene));
    }
    for (std::uint32_t j = 0; j < 2u; ++j) {
        const bool may_follow = (tox2Read32(base, actors[j] + kAttackFlags) & kMayFollow) != 0u;
        if (may_follow && !g_duel.may_follow[j])
            logInfo("MYSTIC: one may follow attack {:#x} of player {} in frame {}, with {} TP",
                    tox2Read32(base, actors[j] + kAttack), j + 1u, tox2Read32(base, actors[j] + kActionFrame),
                    g_meters[j].tp());
        g_duel.may_follow[j] = may_follow;
    }
    if (scene != std::exchange(g_duel.scene, scene)) followScene(base, scene);
    forgetSceneThatNeverCame(base);
    ++g_duel.frames;
    for (std::uint32_t j = 0; j < 2u; j++) {
        followString(base, actors[j], g_duel.strings[j]);
        const std::uint32_t action = tox2Read32(base, actors[j] + kAction);
        const std::uint32_t frame = tox2Read32(base, actors[j] + kActionFrame);
        g_duel.since_attack[j] = isAttacking(action) ? 0u : std::min(g_duel.since_attack[j] + 1u, kLongAgo);
        payForStep(base, j);
        // Everybody else keeps the steps of the game, towards the opponent and away from them.
        if (movesByDpad(base, actors[j], j)) {
            g_duel.dash[j].frame(action, frame);
            g_duel.step[j] = {};
        } else {
            g_duel.dash[j] = {};
            g_duel.step[j].frame(action, frame, wayTo(base, actors[j], actors[1u - j]));
            holdAfterStep(base, actors[j], g_duel.step[j]);
        }
        g_duel.out_of_miss[j].frame(action, frame, g_duel.basic[j] && g_duel.contact[j].missed());
        g_duel.contact[j].frame(action, frame, tox2Read32(base, actors[j] + kAttack));
        g_duel.extra_jabs[j].frame(g_duel.contact[j].began(), tox2::holdsAttack(j));
        g_duel.calls[j].frame(isAttacking(action) && !g_duel.contact[j].began());
        if (g_duel.contact[j].began()) noteArteCall(base, j);
        followPickup(base, j, action);
        followBurst(base, j);
        followWolf(base, j);
        g_duel.basic[j] = g_duel.contact[j].missed() && isBasic(base, actors[j]);
        forgetEarlyPress(base, actors[j], g_duel.contact[j]);
        const bool charges = isAttacking(action) && tox2Read32(base, actors[j] + kAttack) == kAlvinCharge;
        g_duel.charge[j].frame(charges, letsNoStepOut(base, actors[j], g_duel.contact[j]));
        g_duel.moments[j] = momentOf(base, actors[j], g_duel.strings[j].string);
        standStill(base, j);
        applyAttackSpeed(base, actors[j], g_duel.speed[j], g_duel.standing[j].stands());
        readStepInput(base, actors[j]);
        speedUpCharge(base, actors[j], g_duel.charge_wait[j], g_duel.charge_wait[1u - j].script);
        endSpentEffects(base, actors[j], g_duel.effect_hits[j]);
        renewArmor(base, actors[j], g_duel.armor[j]);
    }
    for (std::uint32_t j = 0; j < 2u; j++) {
        if (!g_duel.standing[j].stands()) spinPlayer(base, actors[j], g_duel.spin[j]);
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
            const Footwork feet = feetOf(base, actors[j], actors[1u - j], g_duel.stood[j]);
            // What brings AC back in threads.cpp: not attacking, pressing a blocking opponent or blocking in the air.
            const bool earns = !(kAcWaitsForMysticArte && scene) && !isAttacking(actions[j]) &&
                               !blocksInAir(actions[j], standsOnGround(base, actors[j])) &&
                               !isAction(actions[1u - j], ActorAction::BlockingHit);
            if (pvpTraining() && trainingMaxAc() == 0u) gauge.start();  // Training's endless AC
            if (pvpTraining() && trainingInstantAc() && earns) gauge.refill();
            gauge.frame(tcRests(actions[j]), !isReacting(actions[1u - j]), earns, feet);
            if (gauge.chimes()) g_duel.chime[j] = true;
        }
        if (!isAction(actions[j], ActorAction::Attack)) g_duel.step_cancel[j] = false;
        const std::uint32_t attacker = 1u - j;
        if (!isReacting(actions[j]))
            g_duel.fell[j] = false;
        else if (!standsOnGround(base, actors[j]))
            g_duel.fell[j] = true;
        const bool was_hard = g_duel.on[j].untouchable();
        if (g_duel.on[j].frame(actions[j], actions[attacker])) {
            if (!(kAcWaitsForMysticArte && scene)) ++g_duel.bonus_ac[attacker];
            if (!g_duel.hit_by_heavy[j]) fillMeter(base, attacker, MeterSource::HardKnockdown);
        }
        const bool is_hard = g_duel.on[j].untouchable();
        if (!is_hard)
            g_duel.down_by_burst[j] = false;
        else if (!was_hard)
            g_duel.down_by_burst[j] = kBurstReachesItsKnockdown && isAttacking(actions[attacker]) &&
                                      (isYuriBurst(tox2Read32(base, actors[attacker] + kAttack)) || g_wolf_runs);
        if (is_hard != was_hard) logInfo("PVP: hard knockdown on player {} {}", j + 1u, was_hard ? "over" : "starts");
    }
}

void setMissHoldsGuard(bool holds) { g_miss_holds_guard = holds; }

void setBlockHoldsGuard(bool holds) { g_block_holds_guard = holds; }

void resetChaseLinks() {
    // Before the first round of a match, and at every reset in Training, the meters start afresh as well.
    if (pvpTraining() || pvpScore(0) + pvpScore(1) == 0u) startMeters();
    const std::lock_guard lock(g_mutex);
    for (ChaseLink& chase : g_duel.chase) chase.reset();
    g_duel.on = {};  // the game counts its hits anew, and the artes from before would bring a mark without one
    g_duel.scene_for.reset();
    g_duel.struck_by = {};
    g_duel.flight = {};
    g_duel.tc = {};
    g_duel.chime = {};
    g_duel.calls = {};
    g_duel.burst_rest = {};
}

bool versusHasGauge(const std::uint8_t* base, std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    return playerOf(actor) && hasGauge(base, actor);
}

bool mysticSceneShown() { return g_scene_shown; }

std::uint32_t cutInScene() { return g_cut_in_scene; }

std::size_t cutInGuest() { return g_cut_in_guest; }

PictureLook pictureLookNow() {
    // Nothing takes the look away when the fight ends in the middle of the arte, so it needs a frame of the fight that
    // is not older than this.
    constexpr std::chrono::milliseconds kLasts{500};
    const std::lock_guard lock(g_picture_look_mutex);
    return std::chrono::steady_clock::now() - g_picture_look_at < kLasts ? g_picture_look : PictureLook{};
}

float cutInFrame() { return g_cut_in; }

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

std::optional<BurstRest> versusBurstRest(std::uint32_t actor) {
    const std::lock_guard lock(g_mutex);
    const auto player = playerOf(actor);
    if (!player || !g_duel.burst_rest[*player].last()) return std::nullopt;
    return g_duel.burst_rest[*player];
}

std::uint32_t takeVersusBonusAc(std::uint32_t index) {
    const std::lock_guard lock(g_mutex);
    return std::exchange(g_duel.bonus_ac[index], 0u);
}

std::uint32_t takeOtherAcSpent(std::uint32_t index) {
    const std::lock_guard lock(g_mutex);
    return std::exchange(g_duel.other_ac[index], 0u);
}

bool takeVersusCrit(std::uint32_t index) {
    const std::lock_guard lock(g_mutex);
    return std::exchange(g_duel.crit[index], false);
}

}  // namespace tox2
