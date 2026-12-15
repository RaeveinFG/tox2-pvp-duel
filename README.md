# Tales of Xillia 2 — PvP Duel Mode for TOX2-recomp

Two-player duels for TOX2-recomp, with a PvP menu, rounds and balance options. Tools only, no game data.

## Download

**[tox2-pvp-launcher.exe](https://github.com/RaeveinFG/tox2-pvp-duel/releases/latest)** builds the game with
PvP from your own copy of *Tales of Xillia 2* (the decrypted BLJS10188 disc folder and the PS3 4.93
`PS3UPDAT.PUP`), like the normal tox2-launcher. Double-click it and pick the two files. The game goes to
`<game-dir>\tox2-pvp\`, next to a normal install, which is left alone. Saves live in
`%LOCALAPPDATA%\tox2-pvp\hdd`, a copy of your normal saves made on the first run. The launcher builds the
source on the [`launcher` branch](https://github.com/RaeveinFG/tox2-pvp-duel/tree/launcher).

The patch and steps below are for people who build tox2-recomp themselves.

A two-player duel mode for [tox2-recomp](https://github.com/yuias/TOX2-recomp), the
unofficial PC recompilation of *Tales of Xillia 2* (BLJS10188). Any party member can fight any
other, each player on their own controller, in any battle.

## The PvP menu (F2)

Press **F2** in game to open the PvP menu:

- **P1 Fighter / P2 Fighter**: pick who each player controls.
- **1v1 Match**: starts the duel. P2 turns hostile, the enemies freeze, the other party members
  step aside, and rounds start. Turn it off to go back to a normal battle.
- **Player HP bars** for both fighters.
- **Rules**:
  - **HP Limit**: both players fight with the same HP (1000, 3000, 5000 or a slider). **Refill**
    restores it.
  - **Freeze Enemies** and **Solo Duel** (others step aside), switched on by 1v1 Match.
  - **Damage**: 50%, 100%, 150% or 200%.
  - **Even Stats**: P2 gets P1's stats (experimental).
  - **Infinite TP**.
  - **Rounds**: **Best of 3** or **Best of 5**. A knocked-out player gives the other a point. The
    winner then uses a Life Bottle on them and both start the next round at full HP. When the set
    is won, the loser stays down until **Reset**, which starts a new set.
  - **Back Off**: after a KO the winner backsteps (guard + stick back) before the Life Bottle. Off by default: the step follows the camera, not the opponent, so it often only guards in place.
    The stick follows the camera, so the steps don't always go away from the loser yet.
- **Advanced**: make any party member hostile, reload the site list, change the party (takes
  effect from the next battle), and a table of every fighter's slot, controller, side and target.

Older keys still work: **F3** turns party member 2 hostile, **F4** freezes the enemies and **F5**
hides them (experimental: only freezes so far). The **F1** menu has the same controls under PvP.

## Saves

No save file is included, and none will be provided: saves are game data and carry the account
and console they were made on. Use your own save. Any point in the story works once the
characters you want are in the party; the Party list in the menu can swap in any member who has
joined. Make a copy of your save folder before playing with a modded build.

## What this repository contains

- `patches/tox2-pvp-runtime.patch`: runtime changes against tox2-recomp commit `6b62358`. They add
  two-controller input (`--multi-pad`), the F2 PvP menu, the F3/F4/F5 keys, the PvP section of the
  F1 menu, the actor watch these work through, and an F9 guest snapshot used during research.
- `tools/pvp_instrument.py`: edits the generated code **on your machine**, after tox2-recomp has
  generated it from your own copy of the game.
- `pvp-pad-sites.txt`: the list of side-marker reads that report "party" for the hostile player
  while PvP is on.

No game code, game files, keys, saves or other copyrighted game data are included here, and none
will be provided.

## Setup

1. Set up and build tox2-recomp at commit `6b62358` as its README describes, with your own dump of
   the game. That build creates `generated/ppu`.
2. In the tox2-recomp folder, apply the patch and run the script:
   ```
   git apply path/to/patches/tox2-pvp-runtime.patch
   python path/to/tools/pvp_instrument.py
   ```
   The script stops without changing anything if the generated code doesn't match what the site
   list expects.
3. Build again (every generated file recompiles, so this takes a while).
4. Copy `pvp-pad-sites.txt` next to `tox2_game.exe` (`build/release/bin`).

If you applied an earlier version of the patch, undo it first (`git apply -R` with the old patch,
or `git checkout -- runtime cmake docs` and delete `runtime/src/pvp_menu`), then apply this one.

## Playing

1. Connect player 1's controller first, then player 2's. Ports follow connection order.
2. Run `tox2_game.exe --multi-pad` (plus your usual options).
3. Let the splash screens finish without pressing anything.
4. Start any battle, press **F2**, pick the fighters and turn on **1v1 Match**.

## How it works

The game marks each battle actor's side with a word at `+0x34` (0 = party, 1 = enemy). Making a
player hostile (1v1 Match, F3 or the menu) sets their marker to 1 and clears the party bit `0x2` of
their faction word `+0x278`. Over 2,000 places in the game read that marker.
`pvp_instrument.py` routes each read through a helper. While PvP is on, the reads listed in
`pvp-pad-sites.txt` see that player as party: those decide "player-controlled, not AI", pass their
buttons through, and handle artes. Every other read sees them as an enemy, so lock-on and hit
checks work. The list is reread each time PvP turns on.

Rounds use the game's own KO and revive: a KO sets bit `0x2000000` of actor word `+0x198`, and the
revive gives the standing player the item command a Life Bottle use leaves on its user (`+0x474`
item, `+0x478` target, start bit `0x4000000` in `+0x19c`).

The list was found by testing subsets in play. Some reads must stay as enemy:

- Sites 103, 104, 130 and 132 include the hit check.
- Sites 271 and 272 are a same-team test that the camera, lock-on and arte code all use. They
  are listed only for the arte callers (`271@0x...` lines).

## Limitations

- Only two controllers are supported. Members made hostile beyond P2 stay AI-controlled.
- The same character on both sides (a mirror match) doesn't work: both share one character record.
- Party changes take effect from the next battle, not mid-battle.
- Even Stats and Back Off are experimental.
- Arte shortcuts on the right stick are untested.
- The site numbers fit only the generated code of commit `6b62358`.

## Credits

- yuias: TOX2-recomp
- PvP mode by RaeveinFG

## Licence and legal notice

Licensed under 0BSD, like tox2-recomp; see [LICENSE](LICENSE).

This is an unofficial fan project. It is not affiliated with, authorised by or endorsed by
Bandai Namco or any other rights holder of the game. *テイルズ オブ エクシリア2*, *Tales of Xillia 2*
and all related names and logos are trademarks or registered trademarks of their respective
owners. They are used here only to identify the game this project works with. You need your own
legally obtained copy of the game.
