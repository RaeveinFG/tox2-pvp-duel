# Tales of Xillia 2 — PvP Duel Mode for TOX2-recomp

Two-player Ludger vs Jude duels for TOX2-recomp. Tools only, no game data.

A two-player duel mode for [tox2-recomp](https://github.com/yuias/TOX2-recomp), the
unofficial PC recompilation of *Tales of Xillia 2* (BLJS10188). In any battle:

- **F4** freezes the spawned enemies (they stay alive, because the battle ends when they die).
- **F3** puts Jude on the enemy side. A second controller keeps controlling him, and both
  characters can lock on, deal damage and use artes against each other.

Press either key again to undo it.

The same controls are in the in-game menu: press **F1** and open the **PvP** section. It can make
party member 2, 3 or 4 hostile, toggle the enemy freeze, reload the site list, and shows every
fighter's slot, controller, side and current target.

## What this repository contains

- `patches/tox2-pvp-runtime.patch`: runtime changes against tox2-recomp commit `6b62358`. They add
  two-controller input (`--multi-pad`), the F3/F4 keys, the PvP section of the F1 menu, the actor
  watch these work through, and an F9 guest snapshot used during research.
- `tools/pvp_instrument.py`: edits the generated code **on your machine**, after tox2-recomp has
  generated it from your own copy of the game.
- `pvp-pad-sites.txt`: the list of side-marker reads that report "party" for Jude while F3 is on.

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

## Playing

1. Connect player 1's controller first, then player 2's. Ports follow connection order.
2. Run `tox2_game.exe --multi-pad` (plus your usual options).
3. Let the splash screens finish without pressing anything.
4. In a battle with Jude in the party and set to controller 2, press **F4**, then **F3**.

## How it works

The game marks each battle actor's side with a word at `+0x34` (0 = party, 1 = enemy). F3 sets
Jude's marker to 1 and clears the party bit `0x2` of his faction word `+0x278`. Over 2,000 places
in the game read that marker. `pvp_instrument.py` routes each read through a helper. While F3 is
on, the reads listed in `pvp-pad-sites.txt` see Jude as party: those decide "player-controlled,
not AI", pass his buttons through, and handle artes. Every other read sees him as an enemy, so
lock-on and hit checks work. The list is reread each time F3 turns on.

The list was found by testing subsets in play. Some reads must stay as enemy:

- Sites 103, 104, 130 and 132 include the hit check.
- Sites 271 and 272 are a same-team test that the camera, lock-on and arte code all use. They
  are listed only for the arte callers (`271@0x...` lines).

## Limitations

- Tested with Jude as party member 2. Members 3 and 4 can be made hostile from the menu, but only
  two controllers are supported, so they stay AI-controlled.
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
