# Xillia 2 Versus — PvP duels and a full English build for TOX2-recomp

A fan-made launcher and mod for Tales of Xillia 2 (via yuias'
[TOX2-recomp](https://github.com/yuias/TOX2-recomp)). It turns the game's own cast into a two-player versus
mode — any party member vs any other — and, as of 1.2.0, it can also build a complete English version of the
game on your own PC.

**Tools only — this project ships no game data.** Everything is built locally from copies you own.

## What it does

- **Versus mode** — 1v1 duels with the full playable cast, round scoring (Best of 3 / Best of 5), a clickable
  in-fight settings panel, and a trainer foundation underneath.
- **Vanilla / Versus start screen** — one launcher, both games, same saves either way.
- **English text built in (1.2.0)** — point the launcher at your Japanese disc (BLJS10188) and your American
  disc (BLUS31397) and it merges the English text in locally: 1,013 text tables, 84.1% of strings in English
  (the rest have no American counterpart and stay Japanese). Japanese voices.
- **English DLC (1.2.0)** — the 76 DLC text lines were hand-translated for this project (no English source
  exists). Bring your own DLC files already decrypted; the launcher verifies them by SHA-256 and merges the
  translation in. Any subset of the 14 packs works. The launcher contains no decryption code and no keys.
- **ISO support** — reads your disc images in place; paths you enter are remembered for next time.

Details: [English text](https://github.com/RaeveinFG/tox2-pvp-duel/blob/launcher/tools/launcher/README.md#english-text)
and [English DLC](https://github.com/RaeveinFG/tox2-pvp-duel/blob/launcher/tools/launcher/README.md#english-dlc)
in the launcher's README.

## What you need

- Your own Japanese copy of Tales of Xillia 2 (BLJS10188), decrypted, as a disc folder or `.iso` — the base.
- The official PS3 system software update file (`PS3UPDAT.PUP`), downloaded from Sony's official PlayStation
  support page: https://www.playstation.com/en-us/support/hardware/ps3/system-software/ (use the PS3 system
  software download on that page; version 4.93 is the one this build is verified with). The firmware is
  Sony's software, so it is not included here — the launcher checks the file before building.
- Optional: your own American copy (BLUS31397) — the English donor. Without it the text stays Japanese.
- Optional: your own decrypted DLC files, for English DLC (needs the American copy).
- Decrypted DLC files and the English results are game data: please don't share them.

## Download

Grab the latest launcher from the [Releases page](https://github.com/RaeveinFG/tox2-pvp-duel/releases/latest)
(launcher-v1.2.0: `tox2-pvp-launcher.exe`, with `SHA256SUMS.txt` to verify your download). The game goes to
`<game-dir>\tox2-pvp\`, next to a normal install, which is left alone; saves live in
`%LOCALAPPDATA%\tox2-pvp\hdd`, a copy of your normal saves made on the first run. The launcher builds the
source on the [`launcher` branch](https://github.com/RaeveinFG/tox2-pvp-duel/tree/launcher). The patch and
steps further down are for people who build tox2-recomp themselves.

## Credits

- **RaeveinFG** — PvP mode, launcher, project lead.
- **Raven** — the PvP menu and trainer foundation, the AC and critical-hit research, the HUD design, the
  English patch method, and the DLC English translation.
- **yuias** — TOX2-recomp, the foundation all of this stands on.
- **[TLTool](https://github.com/DaZombieKiller/TalesOfTools)** — archive format tooling (MIT).

Fan-made mod. Not affiliated with Bandai Namco. Requires your own copies of the game.

## Quick start

1. Connect player 1's controller first, then player 2's. Ports follow connection order.
2. Put the two fighters in your party: **F2** → Advanced → Party, Position 1 and Position 2. The change takes
   effect from the next battle.
3. Start any battle and press **F3**. The duel starts and the HUD opens.
4. Press **F3** again to go back to a normal battle.

## Keys

| Key | What it does |
| --- | --- |
| **F3** | Starts or ends the 1v1 match (in battle). Opens the HUD. |
| **F5** | Shows or hides the HUD. |
| **F2** | The PvP menu: fighters, party and character setup. |
| **F4** | Freezes or unfreezes the enemies. |
| **F1** | The recomp's own menu (graphics, window, stats). |

## Starting a match (F3)

F3 does everything a duel needs at once:

- player 2's fighter turns hostile,
- the enemies freeze and the other party members step aside,
- rounds start as **best of 3**, at 0 - 0,
- both fighters are refilled.

## The HUD (F3 / F5)

The HUD sits in the top left corner. It shows:

- the match state (**FIGHTING**, **READY (F3)** or **NO BATTLE**) and the FPS,
- both players with their character, side (**PARTY** or **HOSTILE**) and HP, or **KO**,
- the rounds with the score as dots, and **P1 WINS** / **P2 WINS** when a set is won.

Its buttons change the rules during the match. They take mouse clicks only, so the controllers and the
keyboard keep playing the game.

| Setting | Choices |
| --- | --- |
| **Rounds** | **Bo3** or **Bo5**. **Reset** starts a new set: the score goes to 0 - 0, a knocked-out player is revived and both are refilled. |
| **Even Stats** | On: player 2 fights with player 1's stats. |
| **HP** | Off, 1000, 3000 or 5000: both players fight with the same HP. **Refill** restores it. |
| **Damage** | 50%, 100%, 150% or 200%. |
| **TP** | Normal or Infinite. |
| **Back Off** | On: after a KO the winner runs a few steps away from the loser, so the next round doesn't start with them on top of each other. Off by default. |
| **AC** | **Balance** or **Chaos**, see below. |

### Rounds

A knocked-out player gives the other a point. The winner then uses a Life Bottle on them, and both start the
next round at full HP. Both players also get **30 TP** at the end of every round. When the set is won, the
loser stays down until **Reset**.

### AC: Balance or Chaos

AC (Assault Counter) is how many attacks a fighter can chain before they have to stop.

**Balance** (the default) gives both players the same AC:

- **Max AC 5** for everyone, whatever weapon they carry. Weapons that raise AC in the menu (for example
  Insect Maw, 5 → 8) still fight with 5.
- **Guarding gives no AC.** In the game, holding guard randomly gives +1.
- **Critical hits give +1 AC each** and keep stacking.
- **A perfect dodge gives +1 AC**, at most +2 at a time, up to 7. A perfect dodge is a dodge that ends behind
  the opponent, like Jude's Snap Pivot.

**Chaos** plays by the game's own rules: the weapon decides max AC, guarding can give AC, and crits stop
after +3.

## The PvP menu (F2)

- **P1 Fighter / P2 Fighter**: pick who each player controls.
- **Freeze Enemies** and **Solo Duel** (the other party members step aside). F3 switches both on.
- **PvP Characters**: both players fight with the characters saved by **Save characters for PvP** (under
  Advanced), so a duel always uses the same builds. They stay on until the battle ends.
- **All Gear**: gives every piece of equipment, for custom builds.
- **Advanced**:
  - **Party Position 1 to 4**: put any member into the party (from the next battle).
    **Allow the same character twice** tries a mirror match (experimental).
  - **Save characters for PvP**: saves the party's current builds for PvP Characters.
  - **Level party to 30 / 50 / 100**: raises the party's level; it applies after you win one battle.
  - **Member hostile** checkboxes, the site list reload and a table of every fighter.

### Adding late-game characters

The Party pickers list every character the game knows, but a character works only once your save has them:
use a save from after they join the party. Level them with **Level party to** if they are behind, and
use **Save characters for PvP** to keep the build.

## Saves

No save file is included, and none will be provided: saves are game data and carry the account and console
they were made on. Use your own save. Make a copy of your save folder before playing with a modded build.

## Known issues

- **Camera.** When the AI controls one of the two fighters (for example you play P2 and the AI plays P1),
  the camera can turn to the frozen enemies.
- **Back Off** steers by the camera, not by the opponent, so it sometimes only guards in place. It does
  nothing when the AI wins the round.
- **Perfect dodge** is detected from the fighters' positions, so a dodge that ends very far away or a fast
  side step can be missed. Only Jude has Snap Pivot.
- **Stats are not evened out** beyond Even Stats: levels and equipment still decide damage and HP. A way to
  normalize them is planned.
- **All Gear** can leave odd counts for items you already had.
- **Mirror match** (the same character on both sides) is experimental: both share one character record.
- **30 FPS in battle.** The game itself runs battles at 30 and menus at 60.
- Only two controllers are supported. Members made hostile beyond P2 stay AI-controlled.
- The site numbers and AC edits fit only the generated code of tox2-recomp commit `6b62358`.

## What this repository contains

- `patches/tox2-pvp-runtime.patch`: runtime changes against tox2-recomp commit `6b62358`. They add
  two-controller input (`--multi-pad`), the F2 PvP menu, the F3 match key and the HUD, the AC rules, the
  PvP section of the F1 menu, the actor watch these work through, and an F9 guest snapshot used during
  research.
- `tools/pvp_instrument.py`: edits the generated code **on your machine**, after tox2-recomp has generated it
  from your own copy of the game.
- `pvp-pad-sites.txt`: the list of side-marker reads that report "party" for the hostile player while PvP is
  on.

No game code, game files, keys, saves or other copyrighted game data are included here, and none will be
provided.

## Building it yourself

1. Set up and build tox2-recomp at commit `6b62358` as its README describes, with your own dump of the game.
   That build creates `generated/ppu`.
2. In the tox2-recomp folder, apply the patch and run the script:
   ```
   git apply path/to/patches/tox2-pvp-runtime.patch
   python path/to/tools/pvp_instrument.py
   ```
   The script stops without changing anything if the generated code doesn't match what it expects.
3. Build again (every generated file recompiles, so this takes a while).
4. Copy `pvp-pad-sites.txt` next to `tox2_game.exe` (`build/release/bin`).
5. Run `tox2_game.exe --multi-pad` (plus your usual options).

If you applied an earlier version of the patch, undo it first (`git apply -R` with the old patch, or
`git checkout -- runtime cmake docs` and delete `runtime/src/pvp_menu`), then apply this one. If you ran an
earlier `pvp_instrument.py`, regenerate `generated/ppu` before running the new one.

## How it works

The game marks each battle actor's side with a word at `+0x34` (0 = party, 1 = enemy). Making a player
hostile sets their marker to 1 and clears the party bit `0x2` of their faction word `+0x278`. Over 2,000
places in the game read that marker. `pvp_instrument.py` routes each read through a helper. While PvP is on,
the reads listed in `pvp-pad-sites.txt` see that player as party: those decide "player-controlled, not AI",
pass their buttons through, and handle artes. Every other read sees them as an enemy, so lock-on and hit
checks work. The list is reread each time PvP turns on.

Rounds use the game's own KO and revive: a KO sets bit `0x2000000` of actor word `+0x198`, and the revive
gives the standing player the item command a Life Bottle use leaves on its user (`+0x474` item, `+0x478`
target, start bit `0x4000000` in `+0x19c`).

The AC rules work on each fighter's status record: current AC at `+0x18`, base max AC at `+0x30` and the AC
ceiling the weapon and the bonuses raise at `+0x6efc`. Balance holds the ceiling at 5 plus the bonuses held.
`pvp_instrument.py` also adds two switches to the generated code: one skips the guard's AC bonus
(`fn_0005d2dc`), the other lifts the game's limit of 3 critical-hit bonuses (`fn_00249bb8`).

The site list was found by testing subsets in play. Some reads must stay as enemy:

- Sites 103, 104, 130 and 132 include the hit check.
- Sites 271 and 272 are a same-team test that the camera, lock-on and arte code all use. They are listed only
  for the arte callers (`271@0x...` lines).

## Licence and legal notice

Licensed under 0BSD, like tox2-recomp; see [LICENSE](LICENSE).

This is an unofficial fan project. It is not affiliated with, authorised by or endorsed by Bandai Namco or
any other rights holder of the game. *テイルズ オブ エクシリア2*, *Tales of Xillia 2* and all related names
and logos are trademarks or registered trademarks of their respective owners. They are used here only to
identify the game this project works with. You need your own legally obtained copy of the game.
