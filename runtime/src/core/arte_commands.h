#pragma once

// Command artes: an arte comes out with a motion of the stick and a button, as in a fighting game. The motions and
// their buttons are those a guest brings from their own game.
//
// A fighter who is played like that has no other way to an arte than its own motion and button, and the right stick as
// the easy one, with L1 or without: they are meant to be hard to play (RaeveinFG, 2026-12-25). The arte button with a
// direction, which is everybody else's way, does nothing for them.
//
// A command is only another way to press an arte's own buttons. The program reads the motion from this PC's controller
// and gives the game the buttons of the place the arte lies on (direction and arte button, or right stick, with L1 or
// without). So the other PC of an online match gets a normal pad and needs to know nothing about commands, except for
// the damage: an arte done with its motion hits harder (see arteByMotion()).

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "net/net_packet.h"

namespace tox2 {

inline constexpr std::size_t kArteMotions = 16;
// Where an arte can lie: the arte button with no direction, up, side and down, the right stick up, left, right and
// down, then the same eight with L1. The game has no more places than these.
inline constexpr std::size_t kGamePlaces = 16;
// A guest can have more artes than that (RaeveinFG, 2026-12-25: twenty). The others lie on extra places, which only
// their motion reaches. For the game such a place is the arte button with a direction, with L1 or without, and the left
// stick at rest says that other artes lie there in this frame (see extraArtes()).
inline constexpr std::size_t kButtonPlaces = 8;  // those of the arte button, four without L1 and four with it
inline constexpr std::size_t kExtraPlaces = 2 * kButtonPlaces;
inline constexpr std::size_t kArtePlaces = kGamePlaces + kExtraPlaces;

enum class CommandButton : std::uint8_t { Arte, Attack, Guard };

struct ArteCommand {
    std::uint8_t motion = 0;  // below kArteMotions
    CommandButton button = CommandButton::Arte;
    bool operator==(const ArteCommand&) const = default;
};

using ArteCommands = std::array<std::optional<ArteCommand>, kArtePlaces>;

// The motion in the digits of a number pad, for a fighter who looks to the right: "236" is down, down-right, right.
std::string_view motionDigits(std::size_t motion);
// "236a": the digits, then a for the arte button, n for the normal attack or g for the guard. Nothing for anything
// else.
std::optional<ArteCommand> commandFromText(std::string_view text);
std::string commandText(const ArteCommand& command);

// The pad that makes the game start the arte on `place`. `right`: the opponent is on the right in the picture.
net::NetPad artePlacePad(std::size_t place, bool right);
// The same after a motion. The game sees no difference, but both PCs can tell it from the arte's own buttons.
net::NetPad motionPad(std::size_t place, bool right);

// The pad of a fighter with the D-pad controls, as in the game such a guest comes from (RaeveinFG, 2026-12-24 and
// 2026-12-25): the D-pad moves the fighter as the left stick does for everybody else, and the left stick is free run in
// its direction, which is L2 and the left stick for the game. The right stick keeps its artes.
net::NetPad movePad(net::NetPad held);

// What a fighter does, as far as their presses go by it.
struct FighterMoment {
    // The run to the opponent for an attack, or the first frames of one. The game such a guest comes from has neither.
    bool attack_begins = false;
    bool attacking = false;   // from that run until the last attack is over
    bool listens = false;     // the running attack is far enough for the next press
    bool noted = false;       // the game has that press; a newer one would take its place
    bool no_normals = false;  // the string is over, only an arte can follow
    bool no_artes = false;    // the TC for them are spent
    bool recovers = false;    // from a dash (see DashRecovery)
    // The way of the stick for that dash. Another one the same way comes out of the recovery.
    std::array<int, 2> dashed{};
    bool free = true;  // an attack can start, on the ground or in the air
    bool can_jump = false;
    bool in_air = false;
    std::uint32_t tp = 0;
    bool marked = false;  // the mark of a chase is on the opponent, so both strong attacks start it
    bool knocks = false;  // the strong attack that knocks away can come out of the arte that runs
};

// The D-pad for that, with her dash (RaeveinFG, 2026-12-24): left or right twice is a step, and whoever keeps the
// direction held goes from the step into the run. For the game a step is a flick of the stick, so any short press on
// the D-pad would be one, also inside a motion, where it swallows the arte. That is why a press towards the opponent
// sends the stick only part of the way, and down and the first frames of up nothing at all. Back is free run from its
// first frame. In their own game such fighters turn round and run when they go back, where this game walks them
// backwards, facing the opponent; and they do so at once (RaeveinFG, 2026-12-25).
//
// Free run has a dash too, in the direction of the left stick: with the guard button, or with the stick itself, twice
// quickly in one direction. For the game both are the guard button pressed in free run (see dashesFromRun() in
// core/versus_rules.h).
class MovePad {
public:
    static constexpr int kTap = 12;       // frames each for the first tap and for the pause after it
    static constexpr int kFlick = 3;      // frames the stick is out for the step
    static constexpr int kFlickEnds = 3;  // frames it is back in the middle after that
    // Of 100: from 80 on it is a step (measured, 2026-12-24), also when a stick that was not out for long is let go.
    // She runs as fast with this as with all of it (measured, 2026-12-25), so it stays for as long as the direction is
    // held.
    static constexpr int kGentle = 70;
    // How long a direction belongs to a button that was pressed with it. After that she runs back even while the button
    // is still down (RaeveinFG, 2026-12-25: she stood there or walked backwards after an attack).
    static constexpr int kPress = 8;
    // Up is the jump, which is guard and up for this game. In their own game such fighters crouch for six frames before
    // they leave the ground, and an attack in that time is still the launcher (measured, 2026-12-25). So up waits as
    // long.
    static constexpr int kCrouch = 4;
    static constexpr int kJump = 6;       // frames guard and up are held for it
    static constexpr int kNextJump = 30;  // frames until another one, unless she has left the ground by then

    // Once per frame of the fight, with what the player holds. Gives movePad() of it, the dash and the jump. `right`:
    // the opponent is on the right in the picture. `recovers`: from the last dash, which went `dashed`. A dash another
    // way waits for the end of that, for as long as its direction is held.
    net::NetPad frame(const net::NetPad& held, bool right, bool can_jump = false, bool recovers = false,
                      const std::array<int, 2>& dashed = {});

private:
    int way_ = 0;               // -1 left, 1 right, 0 nothing, 2 any other direction
    int frames_ = 0;            // since way_ is what it is
    int tapped_ = 0;            // the direction of a short tap that ended just now
    int dash_ = 0;              // the direction of the dash while it is held
    int flicked_ = 0;           // frames of the flick given out in this dash; below 0 before one that had to wait
    int since_down_ = kTap;     // frames since down was let go
    int since_press_ = kPress;  // frames since another button than a direction was pressed
    std::uint16_t last_ = 0;    // the buttons of the last frame

    // Up while it is held: nothing, or not for a jump, since it belongs to a motion or a button.
    static constexpr int kNoJump = -1;

    net::NetPad jump(const net::NetPad& pad);
    // Follows the left stick and gives `pad` the guard button when the stick was out twice quickly in one direction.
    net::NetPad withStickDash(net::NetPad pad, bool out, bool recovers, const std::array<int, 2>& dashed);

    // The left stick: whether it is out, for how long that has been so, how far it was out at most, and whether that
    // was only a short time, right before this one.
    bool stick_out_ = false;
    int stick_frames_ = kTap;
    int dash_frames_ = kTap;  // the same, but it stands still while a dash waits
    std::array<int, 2> stick_way_{};
    std::array<int, 2> tapped_way_{};

    int up_ = kNoJump;   // frames up has been held for a jump
    int sideways_ = 0;   // where that jump goes: -1 left, 0 straight up, 1 right
    int jump_ = 0;       // frames guard and up are still held for the game
    int next_jump_ = 0;  // frames until the next one
};

// The pad of the same fighters with everybody's inputs: the left stick moves them, and their artes lie on the arte
// button with a direction. Only the way back is their own. They have no walk backwards, so whoever holds the stick back
// turns round and runs along the line, as on the D-pad. The first frames of that go to the game as they are, since it
// makes the step out of a quick push.
class StickPad {
public:
    static constexpr int kQuick = 6;  // frames the way back is still the game's
    static constexpr int kPress = 8;  // how long a direction belongs to a button that was pressed with it, see MovePad

    // Once per frame of the fight, with what the player holds. `right`: the opponent is on the right in the picture.
    net::NetPad frame(net::NetPad pad, bool right);

private:
    int back_ = 0;              // frames the stick has been held back without a button
    int since_press_ = kPress;  // frames since a button was pressed
    std::uint16_t last_ = 0;    // the buttons of the last frame
};

// The places whose arte can start now, one bit each.
using ArtePlaceBits = std::uint32_t;
inline constexpr auto kEveryArtePlace = static_cast<ArtePlaceBits>((std::uint64_t{1} << kArtePlaces) - 1u);
static_assert(kArtePlaces <= 32);

class CommandPad {
public:
    // Frames of the fight, 60 a second.
    static constexpr int kPressed = 4;  // how long the arte's buttons are down; longer would ask for an altered arte

    // Once per frame of the fight: what the player holds goes in, what the game gets comes out. The motions are read
    // from `stick`, which MovePad may move less than the player does. `forced`: the arte button does nothing without a
    // motion. Only artes in `ready` come out; for the others the motion is none, so an attack button stays an attack.
    //
    // The game the motions come from takes every motion that is among the last directions, however they came there.
    // Here a motion has to begin fresh ("we have to combat stored inputs", RaeveinFG, 2026-12-25; every case of the
    // rule was tried): its first direction was pressed after the last press of a button, so down and attack, then up
    // and attack are two attacks; and a side that was held longer than a tap was a walk and begins no short motion, so
    // walking up and then doing down, down-right, right is that motion and not right, down, down-right.
    //
    // The direction a motion ended with belongs to it until the stick is let go or another button is pressed. While the
    // button of the motion is still down the game would see the stick all the way out, and let go it would be a step,
    // which ends the run up to the opponent together with the arte (measured, 2026-12-27: lost every time the direction
    // went up before the button, 5 to 8 frames after it was pressed). So the stick goes only part of the way there, as
    // for the walk (MovePad::kGentle). That and the run back do the arte no harm.
    net::NetPad frame(const net::NetPad& held, const net::NetPad& stick, bool right, const ArteCommands& commands,
                      bool forced = false, ArtePlaceBits ready = kEveryArtePlace);
    net::NetPad frame(const net::NetPad& held, bool right, const ArteCommands& commands) {
        return frame(held, held, right, commands);
    }

private:
    static constexpr std::size_t kKept = 64;

    std::uint8_t ago(std::size_t frames) const { return directions_[(at_ + kKept - frames) % kKept]; }
    // Whether the stick went straight from one side of `direction` to the other `back` frames ago.
    bool rolledOver(std::uint8_t direction, std::size_t back) const;
    bool done(std::size_t motion) const;

    std::array<std::uint8_t, kKept> directions_{};  // the newest at at_; 5 is the middle, as on a number pad
    std::size_t since_press_ = kKept;               // frames since a button that ends motions was pressed
    bool right_ = true;                             // where the opponent was in the last frame
    std::size_t at_ = 0;
    std::uint16_t last_ = 0xffff;  // the buttons of the last frame; whatever is held at first is no new press
    std::uint16_t swallowed_ = 0;  // finished a command and are still down
    std::optional<std::size_t> place_;
    int left_ = 0;
    bool still_out_ = false;  // the direction of the last motion has not been let go
};

// The place of L1 and the arte button without a direction. Nobody with the D-pad controls gets there with an arte.
inline constexpr std::size_t kLaunchPlace = 8;

// The two strong attacks of a fighter who starts a chase (core/chase_link.h) with either of them: L1 and the attack
// button launches the opponent, L1 and the arte button knocks them away (RaeveinFG, 2026-12-25). For the game the one
// that knocks away is its own strong attack, which is L1 and the attack button, and the launch is an attack on
// kLaunchPlace. On the ground, L1 and the attack button with up or down stays what it is for the game: the dodge.
class StrongButtons {
public:
    static constexpr int kPressed = 4;  // frames the buttons of the launch are down; longer asks for an altered arte

    // Once per frame of the fight. `pad`: what the game would get, `held`: the same before the motions were read, with
    // all buttons. While the button of the launch stays down the pad says so with a sign that holdsAttack() reads: the
    // Finisher of the link goes by it.
    net::NetPad frame(net::NetPad pad, const net::NetPad& held, bool right, bool in_air = false);

private:
    std::uint16_t last_ = 0xffff;  // whatever is held at first is no new press
    bool launches_ = false;        // the attack button began a launch and is still down
    bool knocks_ = false;          // the same for the arte button and the attack that knocks away
    int left_ = 0;
};

// The presses made while an attack runs. The game itself takes one from some frame of the attack on and forgets any
// other. Here the newest one waits for that frame, but not for long: 8 frames, as in the game such a guest comes from.
// So every attack is a press of its own, and nothing goes on after the last one. Until 2026-12-25 up to six presses
// waited in their order, and she went on swinging.
class PressQueue {
public:
    static constexpr int kPressed = 4;          // frames a press is held for the game
    static constexpr int kReleased = 2;         // frames after it, so that the next one is a new press
    static constexpr int kRemembered = 8;       // frames a normal attack waits
    static constexpr int kArteRemembered = 24;  // and an arte, about one attack: its motion takes a while to do again
    static constexpr int kStarts = 3;           // frames until the first press shows as an attack

    // `delay`: how many frames later the game sees a pad, as over a connection.
    net::NetPad frame(net::NetPad pad, const FighterMoment& moment, int delay = 0);

private:
    struct Press {
        net::NetPad pad;
        int left = 0;  // frames it still counts; 0: no press
        bool arte = false;
        // Waits as long as an arte does, and only another one of these takes its place: an arte, and the strong attack
        // under the mark of a chase, which cancels everything that an arte does, or out of an arte, however fast the
        // press comes (RaeveinFG, 2026-12-26).
        bool lasting = false;
    };
    void note(const net::NetPad& pad, const FighterMoment& moment, bool attacking, int delay);
    void offer(const FighterMoment& moment, int delay);

    Press waiting_{};
    // A strong attack whose time was over before the mark of a chase came. It comes back when the mark does, within the
    // time an arte would have waited.
    Press faded_{};
    bool given_ = false;  // waiting_ has been given out at least once, and the game has not noted it yet
    // The last press in the air, until an attack comes of it. In the last three frames of a fall it is too late for an
    // attack in the air and too early for one on the ground (measured, 2026-12-25), so it is offered again there.
    Press from_air_{};
    bool falls_ = false;
    net::NetPad held_{};
    int held_left_ = 0;            // frames held_ stays down for the game
    int next_ = 0;                 // frames until a press may be given again
    int starts_ = 0;               // frames in which the last press may still turn out to start an attack
    std::uint16_t last_ = 0;       // what starts attacks and was down in the last frame
    std::uint16_t swallowed_ = 0;  // of that, what the game does not get while it stays down
    // The attack button of the last press the game took is still down. The game sees it so, because an attack that
    // throws the opponent in a chase goes over into the Finisher while the button is held.
    bool stays_down_ = false;
};

// The recovery after a dash (RaeveinFG, 2026-12-25 and 26). Until it is over there is no guard and no jump. The run and
// the next dash may go on where the dash went, and any other direction leaves the fighter where they are.
//
// This belongs to the fight and not to the controller of this PC: it goes by the pads as the game gets them, so online
// both PCs work out the same.
class DashRecovery {
public:
    static constexpr std::uint32_t kFrames = 12;  // of the fight, after the dash itself
    // A guard button pressed that short before the end still dashes. One that is down for longer only guards.
    static constexpr std::uint32_t kEarly = 8;

    // Once per frame of the fight: what the fighter does (+0x14 of the actor), and for how many frames (+0x20).
    void frame(std::uint32_t action, std::uint32_t action_frame);
    // Once per frame: takes out of `pad`, which the game is about to get, what has to wait. `warps`: the guard button
    // is the warp of a chase, which nothing holds back.
    net::NetPad pad(net::NetPad pad, bool warps);

    [[nodiscard]] bool on() const { return left_ > 0; }
    [[nodiscard]] const std::array<int, 2>& way() const { return way_; }
    // Whether the dash that the stick asks for has to wait.
    [[nodiscard]] bool refuses() const;
    // Whether the guard button may start a dash. The game takes one that was held back until now for a new press.
    [[nodiscard]] bool canDash() const { return !refuses() && guard_ <= kEarly; }

private:
    // So many pads without a frame of the fight between them: it stands still, and a menu may be reading them.
    static constexpr std::uint32_t kPaused = 3;

    std::uint32_t action_ = 0;
    std::uint32_t action_frame_ = 0;
    std::uint32_t left_ = 0;         // frames until it is over
    std::uint32_t guard_ = 0;        // frames the guard button has been down
    std::uint32_t pads_ = 0;         // since the last frame of the fight
    std::array<int, 2> stick_{};     // where the left stick is, nowhere unless it is out
    std::array<int, 2> next_way_{};  // where the next dash would go
    std::array<int, 2> way_{};       // where this one went
};

// What an arte on a place needs to start.
struct ArteNeeds {
    std::uint32_t tp = 0;
    bool on_ground = false;
};
ArtePlaceBits readyPlaces(const std::array<ArteNeeds, kArtePlaces>& needs, const FighterMoment& moment);

// How a player of the match on this PC plays: set before the fight starts, read once per frame of it. Any thread.
struct FightControls {
    ArteCommands commands{};
    std::array<ArteNeeds, kArtePlaces> needs{};
    // A fighter with controls of their own has two versions, and never both of these. For everybody else neither is
    // set.
    bool dpad = false;      // Command: the D-pad moves, see movePad(), and an arte comes out with its motion only
    bool stick = false;     // Tales: everybody's inputs, see StickPad
    bool launches = false;  // has the attack of kLaunchPlace, see StrongButtons
    bool extra_pickup = false;  // R1 is Yuri's extra pickup, see ExtraPickup in core/versus_rules.h
    std::array<std::uint32_t, kExtraPlaces> extra{};  // the artes on the extra places, by their numbers in the fight
};
void setFightControls(std::size_t player, const FightControls& controls);

// Where player 2 stands in the picture, from the camera of the duel. Any thread.
void setSecondPlayerOnRight(bool right);

// Tells what `player` plays in this frame, as the game gets it: online the same on both PCs.
void notePlayedPad(std::size_t player, const net::NetPad& pad);

// Whether `player` has the Tales version of a fighter with controls of their own (FightControls::stick). It stays the
// same for the whole fight, online on both PCs.
bool playsWithStick(std::size_t player);

// Whether the stick of such a player stands in the middle for a strong attack with L1 (StrongButtons), whatever they
// hold. When they had only just pushed it, the game would take that for a flick, which is a step.
bool strongTakesStick(std::size_t player);

// Whether `player` runs along the line between the two fighters, which is how a fighter with the D-pad controls goes
// back. For the game it is free run, but the camera stays as it is.
bool runsAlongLine(std::size_t player);

// Whether `player`, with the D-pad controls, holds left or right of the D-pad and no button with it, so they want to
// run and do nothing else. The run back is free run for the game, which counts too.
bool holdsDirection(std::size_t player);

// Whether `player` holds the attack button in this frame, as the game gets it. Online the same on both PCs.
bool holdsAttack(std::size_t player);

// Whether R1 of `player` is an extra pickup (FightControls::extra_pickup). The game must never see it then: for the game
// it opens the panel about the opponent, which stops the battle.
bool picksUpWithR1(std::size_t player);

// Whether such a player holds it in this frame. Online the same on both PCs.
bool holdsPickup(std::size_t player);

// Whether `player` holds the arte button in this frame, as the game gets it. Online the same on both PCs.
bool holdsArte(std::size_t player);

// The same with the button itself. The game does not see it any more when it has given a command, until it is let go.
// Online the same on both PCs, too.
bool keepsArte(std::size_t player);

// Whether `player` holds R2 in this frame, as the game gets it. Online the same on both PCs.
bool holdsR2(std::size_t player);

// Whether the arte that `player` asks for in this frame comes from a motion and not from the arte's own buttons, the
// right stick or a shortcut with L1; nothing while they ask for none. Online the same on both PCs.
std::optional<bool> arteByMotion(std::size_t player);

// The artes that lie on the arte button in this frame in the place of the game's own, because `player` did the motion
// of one of them: four without L1 and four with it, 0 for none. Nothing in any other frame. Online the same on both
// PCs.
std::optional<std::array<std::uint32_t, kButtonPlaces>> extraArtes(std::size_t player);

// The pad of `player` without its free run, for a fighter who has no AC left and cannot run away. With the D-pad
// controls the run along the line is the only way back, so the left stick then does what left and right of the D-pad
// do.
net::NetPad withoutFreeRun(std::size_t player, net::NetPad pad);

// What the game gets of what `player` holds on this PC, once per frame of the fight. Main guest thread.
// `delay`: how many frames later the game sees it.
net::NetPad fightControlsPad(std::size_t player, const net::NetPad& held, const FighterMoment& moment = {},
                             int delay = 0);

}  // namespace tox2
