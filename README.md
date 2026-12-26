# Xillia 2 Versus — PvP duels and a full English build for TOX2-recomp

A fan-made launcher and mod for Tales of Xillia 2 (via yuias'
[TOX2-recomp](https://github.com/yuias/TOX2-recomp)). It turns the game's own cast into a two-player versus
mode — on one PC or online, with a training mode — and it can also build a complete English version of the
game on your own PC.

**Tools only — this project ships no game data.** The launcher can't read a PS3 disc from a disc tray. You bring
a decrypted copy you made yourself from your own disc (Japanese BLJS10188 as the base, American BLUS31397 for the
English text), as a folder or `.iso`, plus the official PS3 firmware file from Sony's site. The launcher program
itself contains no keys. To recompile the game, the build it runs decrypts the game's executable (`EBOOT.BIN`) and
one firmware module (`libsre`) on your computer, with key files it downloads from the RPCS3 project. Encrypted DLC
is refused. Nothing from the game is included or downloaded.

## What it does

- **Versus mode** — 1v1 duels with the full playable cast, on one PC (best of 3 or best of 5) or online, with the same
  fighters for everybody, a camera made for duels and a different battle song in every match.
- **[Training](#training)** — a dummy that guards, dodges and plays back your recordings, a frame meter, attack data and
  input history.
- **Vanilla / Versus start screen** — one launcher, both games, same saves either way. Play the story in Vanilla: in
  Versus there are no enemies on the field.
- **English text built in** — point the launcher at your decrypted copies of the Japanese
  (BLJS10188) and American (BLUS31397) discs and it merges the English text in locally: 1,013 text tables, 84.1% of strings in English
  (the rest have no American counterpart and stay Japanese). Japanese voices; English voices are in research for a later release.
- **English DLC** — the 76 DLC text lines were hand-translated for this project (no English source
  exists). Bring your own DLC files already decrypted; the launcher verifies them by SHA-256 and merges the translation
  in. Any subset of the 14 packs works. The launcher does not decrypt the DLC: encrypted DLC files are refused.
- **ISO support** — a decrypted disc image (`.iso`) you made yourself is read in place; paths you enter are
  remembered for next time.

## What you need

- A decrypted copy of your own Japanese disc of Tales of Xillia 2 (BLJS10188), as a folder or `.iso` — the base.
- A decrypted copy of your own American disc (BLUS31397), as a folder or `.iso` — the English donor.
  - The official PS3 system software update file (PS3UPDAT.PUP), downloaded from Sony's official PlayStation
  support page: https://www.playstation.com/en-us/support/hardware/ps3/system-software/ (version 4.93 is the one
  this build is verified with). The firmware is Sony's software, so it is not included here — the launcher
checks the file before building.
- Optional: your own decrypted DLC files, for English DLC
- Decrypted DLC files and the English results are game data: please don't share them.

## Download

Grab the latest launcher from the [Releases page](https://github.com/RaeveinFG/tox2-pvp-duel/releases)
(launcher-v1.5.2: `tox2-pvp-launcher.exe`, with `SHA256SUMS.txt` to verify your download). If you have v1.5.1, start Versus from its
desktop shortcut and say **Yes** to the update.

**Optional: Yuri Lowell as a guest fighter.** You make him on your own PC from your own copy of *Tales of Vesperia:
Definitive Edition* on Steam. The tool and the steps are on the
[v1.5.2 page](https://github.com/RaeveinFG/tox2-pvp-duel/releases/tag/launcher-v1.5.2).

![Yuri's wolf hits Jude in Training](images/yuri-wolf.png)

**Optional: Ines Lorenzen from *Tales of Hearts R*.** v1.5.2 is ready for her. The Fighter Maker that builds her from your own
copy of the game is still being finished and will appear on the [v1.5.2 page](https://github.com/RaeveinFG/tox2-pvp-duel/releases/tag/launcher-v1.5.2). No game files will be in it.

![Ines starts her water tornado next to Yuri in Training](images/ines-tornado.png)

## Credits

- **RaeveinFG** — testing, ideas, balance, HUD pack and menu pieces.
- **Raven** — the PvP menu and trainer foundation, the AC and critical-hit research, the HUD design, the
  English patch method, and the DLC English translation.
- **yuias** — TOX2-recomp, the foundation all of this stands on.
- **TLTool** — archive format tooling.

Fan-made mod. Not affiliated with Bandai Namco. Requires your own copies of the game.

## Quick start

1. Connect player 1's controller first, then player 2's, and start the game. For Training and Online one controller
   or the keyboard is enough.
2. Pick **Versus** on the start screen. **Vanilla** is the normal story game.
3. Open **Versus** on the title menu and pick **Local VS**, **Training** or **Online**.
4. Pick your fighter, then your artes on the next page.

Versus starts its fights from a save of the story. Any save will do, and one is enough. If you have none yet, the
[first save point](https://github.com/RaeveinFG/tox2-pvp-duel/blob/launcher/README.md#versus-without-a-save) is about
six minutes into a new game.

## Modes

- **Local VS:** two players on one PC, best of 5 or best of 3.
- **Training:** practise against a dummy, the game's AI or a second player. See [Training](#training).
- **Online:** two players on two PCs. The page shows who is there, with name and ping. Pick somebody, and they have
  30 seconds to say yes. Matches are best of 5. **Training together** has its own list. Both need the same version of
  Versus. There is no rollback yet.

You can also open this menu while you walk around in the story: hold **Select** for half a second.

### Fighter select

| Row | What it does |
| --- | --- |
| **Character** | Jude, Milla, Alvin, Elize, Rowen, Leia, Gaius, Muzet or Ludger. Both players can pick the same one. |
| **Level** | 50 or 100. Skills, artes, stats and gear follow from the fighter and the level, the same for everybody. |
| **Skin** | Any of the fighter's weapons. Looks only. |
| **Costume** | The fighter's costumes, with those of your own DLC. Versus leaves out swimsuits; the story keeps them all. |
| **Version** | **Balanced** uses the Versus rules. **Chaos** keeps the game's own ailment rules. |
| **Control** | Auto, Semi-Auto or Manual. |

After both are ready, each player sets their artes: 8 plain ones and 8 with L1, right stick included. Ludger has 8
per weapon.

## Controls

The game shows PlayStation buttons. On an Xbox controller, A is Cross, B is Circle, X is Square and Y is Triangle.

| Controller | Keyboard | What it does |
| --- | --- | --- |
| **Cross** / **Circle** | **Z** / **X** | Confirm / go back in the menus. |
| Hold **Select** | Hold **C**, or press **F2** | In Training: opens and closes the settings. |
| **L3 + R3** | **1 + 3**, or **F7** | In Training: both fighters back at their starts, with full HP, TP and AC. |
| | **F8** | In Training: opens the game's own artes page for player 1. |
| Hold **L3 + R3** for 2 seconds | Hold **1 + 3** | In a match: forfeit. |
| | **F6** | In the story: opens the Versus menu. |
| | **F1** | Graphics, window and other settings of the recompiled game. |

## Training

Pick **Training** in the Versus menu, then both fighters and your artes. In the fight, hold **Select** to open the
settings. Your fighter stands still while they are open.

- **Up / down** picks a row, **left / right** changes it. A change counts at once; only **Control** waits until
  you close the settings.
- **L1 / R1** changes the tab: **Opponent**, **Fight** or **Display**.
- **Circle**, or holding **Select** again, goes back to the fight.

### Opponent

| Setting | Choices |
| --- | --- |
| **Control** | **Dummy**: does what the rows below say. **CPU**: the game's AI fights you. **Run away**: the AI keeps its distance (work in progress). **Player 2**: the second controller. |
| **Stance** | **Stand** or **Jump**. |
| **Guard** | **Off**, **Always**, **After first hit** (guards what follows a gap in your combo) or **Random** (each string is guarded or not). |
| **Dodge** | **Off**, **After first hit** or **After guard**: the dummy steps back as soon as it can. |
| **Dodge Count** | 1, 2 or 3 steps back in a row. |
| **Air Tech** | On: it recovers in the air whenever the game allows it. |
| **Recorded Moves** | **Off**, **Loop**, **After guard**, **After hit** or **On getting up**: when the dummy plays your recording. |
| **Slot** | 1, 2, 3 or **Random**: which recording it plays. |
| **Record moves** | You move the dummy and record it, see [below](#record-moves-for-the-dummy). |
| **Reset positions** | Both back at their starts, with full HP, TP and AC. |
| **Change fighters** | Back to the fighter select, without leaving Training. While you wait for somebody online this row is **Back to the players**. |

The rows from Stance to Record moves work only while Control is on **Dummy**.

### Fight

| Setting | Choices |
| --- | --- |
| **Recover HP** | **Opponent**, **Both**, **You** or **Off**: who gets the HP back, 2 seconds after the last hit. |
| **Even Stats** | On: player 2 fights with player 1's stats. |
| **P1 HP** / **P2 HP** | 100, 75, 50 or 25 % of the fighter's full HP. |
| **Damage** | **Auto** is the same as in a match: 25 % at level 50 and 50 % at level 100. Or 10, 25, 30, 40, 50, 100, 150 or 200 %. |
| **Max TP** | 150 (at the start), 250, 400 or **As in a match**: 250 at level 50 and 400 at level 100. Elize, Rowen and Muzet have 20 % more. |
| **Infinite TP** | On: artes use up no TP. |
| **AC Refill** | **Standard**: as in a match. **Instant**: all AC is back once you stop attacking. |
| **Max AC** | 6, 8, 10, **Infinite** or **Save's own** (no AC rules at all). A match starts with 6. |
| **Online Delay** | **Off**, or 1 to 8 frames: your buttons arrive later, as over a connection. |
| **Artes** | Opens the game's own artes page for player 1. |

### Display

| Setting | What it shows |
| --- | --- |
| **Frame Meter** | What both fighters did in each frame. Green is start-up, red can hit, blue is recovery, yellow is being hit or blocking, grey is a step. The numbers are the first frame that can hit (START), the frame that hit (HIT), the length (TOTAL) and the advantage (ADV). On from the start. |
| **Attack Data** | The damage of the last hit and of the combo, the number of hits and the best combo. |
| **Input History** | What you pressed, the newest on top. |

### Record moves for the dummy

1. Set **Control** to **Dummy** and pick a **Slot**.
2. Pick **Record moves**. The settings close, and your controller now moves the dummy.
3. Play your moves. The recording starts with your first button and lasts up to 10 seconds. **Select** ends it.
4. Set **Recorded Moves** to when the dummy plays them.

There are three slots. They are kept until you close the game.

### Practise an answer

- **After your string is blocked:** you can't step or guard out of it, so it matters who can move first. Set Guard to
  **Always** and record the dummy's answer, then set Recorded Moves to **After guard**. The frame meter shows who is
  faster.
- **Getting up:** record an attack and set Recorded Moves to **On getting up**.
- **Not knowing what comes:** record two or three slots and set Slot to **Random**, or set Guard to **Random**.
- **For online play:** set **Online Delay** to the delay the game shows at the bottom of the screen in your online
  matches.

### Training together

Online, both players see the same training, and either one can change the rules of the fight. There is no dummy, no
Online Delay and no artes page, and each player picks their own displays.

## Rules of a match

- **Every move is a commitment.** After a hit everything can follow. After a block your next attack or arte still
  comes, but no step, jump or guard. A move that touches nobody runs to its end; only out of a missed normal attack
  you can step.
- **Steps** go straight into the next one in the same direction. To turn around you recover for 12 frames, and only an
  attack or an arte gets you out of that sooner.
- **Rounds:** after a K.O. the winner plays a victory pose, the loser gets up, and both start the next round from their
  places with full HP and TP.
- **AC** starts at 6 and grows by 2 for each round you have lost. It comes back one point at a time, faster while you
  stand still. A critical hit gives +1, once per combo.
- **TP** is 250 at level 50 and 400 at level 100, with 20 % more for Elize, Rowen and Muzet. It does not come back by
  waiting: normal attacks and perfect dodges give it.
- **Combos:** each arte can be used once per combo, and the second knockdown of a combo ends it.
- **Healing and ailments** are limited for Balanced fighters.

The [release page](https://github.com/RaeveinFG/tox2-pvp-duel/releases/latest) has every number and the changes of each
fighter.

## Vanilla

The normal story game, with every enemy and every costume in its place. **F2** opens a small trainer: all items, all gear, and any character in your party.

## Saves

No save file is included, and none will be provided: saves are game data and carry the account and console
they were made on. Use your own save. Make a copy of your save folder before playing with a modded build.

## Known issues

- An arte you clear during a duel can be missing from the game's own list until the duel is over.
- The very first start is slower for a minute or two while the graphics are prepared.
- Online play waits for a moment when a button arrives too late.
- Only two controllers are supported.

## Source code

- The [`launcher` branch](https://github.com/RaeveinFG/tox2-pvp-duel/tree/launcher) holds the full source of the game
  part and of the launcher. The launcher builds everything for you; to build by hand, follow the README there.
- `patches/`, `tools/` and `pvp-pad-sites.txt` on this page are from v1.1.0 and fit only tox2-recomp commit `6b62358`.
  They are kept for reference and do not make the current version.

No game code, game files, keys, saves or other copyrighted game data are included here, and none will be
provided.

## Licence and legal notice

Licensed under 0BSD, like tox2-recomp; see [LICENSE](LICENSE).

This is an unofficial fan project. It is not affiliated with, authorised by or endorsed by Bandai Namco or
any other rights holder of the game. *テイルズ オブ エクシリア2*, *Tales of Xillia 2* and all related names
and logos are trademarks or registered trademarks of their respective owners. They are used here only to
identify the game this project works with. You need your own legally obtained copy of the game.
