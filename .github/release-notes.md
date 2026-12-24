# Xillia 2 Versus v1.5.1

**Versus now updates itself.** This version brings the updater and one balance fix, on top of everything from v1.5.0, which is all listed below.

## New in v1.5.1

- **Updates from the shortcut:** the desktop shortcut looks for a newer version before it starts the game. If there is one, a window asks you. **Yes** downloads it, checks it, builds the game again from the same files and starts it. **No** just starts the game, and you are not asked about that version again for a day.
- Nothing is updated without your yes, nothing about you or your PC is sent, and without a network the game simply starts.
- **Get v1.5.1 by hand this one time:** v1.5.0 and older can't update themselves yet.
- **Gaius no longer hurts you for hitting him:** his skill Damage Reflect is off in Versus. It sent damage back to the attacker with every hit, from a quarter to two thirds of what you dealt to him in our tests. The rest of Gaius is unchanged.
- **Online, both players need v1.5.1.** It does not play against v1.5.0.

---

## What is Versus?

**Play online, train properly, and fight on even ground.** Matches over the internet, a training mode with recordings and a frame meter, the same fighters for everybody no matter what your save looks like, and new pages in the look of the game's own menus.

**No game files, game text or game art are included.** You need your own copy of the game. Names, menu pieces and weapon pictures are read from it while you play. Pick **Vanilla** at the start for the normal game, or **Versus** for the 1v1 modes.

## Install

1. Download **tox2-pvp-launcher.exe** below and double-click it.
2. Pick your own copy of the game, the same files as for v1.4.0 and v1.5.0. The launcher builds the game from them. If you had v1.5.0, it offers to use the same files again.
3. The game goes to a separate `tox2-pvp` folder, with its own saves in `%LOCALAPPDATA%\tox2-pvp`. Your normal install and saves are not touched; on the first run the saves start as a copy of your normal ones.

Check the download against `SHA256SUMS.txt`.

### New to the game? Make one save first

Versus starts its fights from a save of the story. Any save will do, and you only have to make one once. The first place to save is about six minutes in:

1. Pick **New Game**. On the settings page press **Start** and say yes.
2. Run up to Julius, hit him a few times and let him beat you. The story needs you to lose this one.
3. Skip the scenes with **Start** (second entry, yes). At a choice press **L1** or **R1**; it does not matter which.
4. Say no to the tutorial and beat the two birds.
5. Walk to the glowing save point right next to you, close its explanation and save there with Cross.
6. Return to the title with **Start** (last entry, yes) and open **Versus**.

In every yes/no question the upper entry is yes. The Versus menu shows these steps too while there is no save.

---

## Online

- **Versus > Online** shows who is there, with name and ping. Pick somebody, and they have 30 seconds to say yes.
- **Matches** are best of five, with as many rematches as you both like. **Training together** is its own list: both see the same settings, and either player can change them.
- **Train while you wait:** practise alone and get asked in the middle of it.
- **Nobody sees an address.** Players meet through a relay, or directly in the same home network. No address is shown on any page or written to any log.
- The game picks the input delay by itself and shows ping and delay at the bottom of the screen.
- Everybody needs **this same version** of Versus and an unmodified copy of the game. The lobby says what differs.
- The relay is free and shared by everybody, enough for about four hours of matches a day in total. It starts afresh at 00:00 UTC. Matches in the same home network do not count.
- Online play has no rollback yet: when a button arrives too late, the fight waits for it for a moment.

## The same fighters for everybody

- Every fighter has the same skills, artes and stats for everybody, no matter how far your story is.
- Pick **level 50 or 100**. The gear follows from the fighter and the level.
- **Weapons are looks only:** choose any of the fighter's weapons as a skin. Costumes too, with your own DLC.

## New look

- The **Versus menu** and the **fighter select** now look like the game's own menus.
- Each fighter is shown with a **picture of their weapon**, which changes with the skin you pick.
- New match HUD and round ribbon.
- After every K.O. the winner plays a victory pose, the loser gets up, and both start the next round from their places.

## Training

Hold **Select** (keyboard: **F2**) in Training to open the settings. **L3 + R3** puts both fighters back at their starts.

- **The dummy** stands or jumps, guards (always, after the first hit, or at random), steps back and recovers in the air.
- **Record moves:** play something in as the dummy, in three slots. It repeats it, or uses it as an answer after a hit, after a guard or when it gets up.
- **Frame meter**, **attack data** and **input history**, each on its own switch.
- **Online Delay** lets your buttons arrive late, as over a connection.
- HP, damage, TP and AC settings, and **Change fighters** without leaving Training.

---

## Rules of a duel

**AC**
- It starts at 6 and grows by 2 for each round you have lost.
- A point comes back in 0.8 s standing and in 3.6 s moving; a little slower from 0. It does not come back during your own attacks, while the opponent blocks them, or while you block in the air.
- A critical hit gives +1 AC, once per combo.

**TP**
- 250 at level 50 and 400 at level 100. Elize, Rowen and Muzet have 20 % more.
- Every round starts with full TP. It does not come back by waiting: normal attacks and perfect dodges give it.

**Combos**
- Each arte can be used once per combo.
- The second knockdown of a combo is a hard one: nothing hits until the fighter is up again.
- No damage counts between two rounds.

**Hits, healing and ailments**
- Hits from behind do less damage than before.
- Balanced: no passive healing. A real heal works once every 15 s and gives at most 200 HP.
- Balanced: ailments last half as long, and Confusion is out.
- Stun lasts 1.5 s, and no new Stun can land for 6 s. **Normal and strong attacks never stun**, except Ludger's strong attack to the left or right with the hammer.
- **Chaos** keeps the game's own ailment rules.

## Fighters

- **Everybody:** both players push each other equally, and a fighter who attacks holds their ground.
- **Jude, Milla, Rowen, Leia, Muzet:** their first normal attack comes out faster.
- **Milla:** her homing wind ball catches a launched opponent. Charged Splash pulls the opponent in.
- **Alvin:** his charge is faster and can be cancelled with a step. He stores two charges at level 50 and three at level 100. Demon Inferno, Cross Cleave and Boilermaker do half damage.
- **Gaius:** both strong attacks can be cancelled with a step once they hit, the one to the side also before it hits, as a feint. Swallow Fury locks Demonic Wrath out of the same combo. Divine Ascension takes three hits without a flinch; the fourth, or a strong attack to the side, breaks it. He does 5 % less damage, Incineration Wave 9 % less on top. Damage Reflect is off.
- **Ludger:** the second artes work, by holding the button.
- **Leia:** Tempest Spiral no longer slides her to the side.
- **Binding Sphere** always staggers instead of sometimes knocking down.
- **Rowen and Leia** have their own artes again on the arte page; their lists were swapped.
- Healing and support artes always go to the one who uses them.

## Artes and controls

- **16 places for every fighter:** 8 plain and 8 with L1. Ludger has 8 per weapon.
- Artes on the **right stick** work for every fighter, not only for Ludger.
- **Cross** confirms and **Circle** goes back in all Versus menus.
- **Forfeit:** hold L3 + R3 for 2 s in a match.
- Hold **Select** in the field to open the Versus menu.

## Fixed

- A K.O. blow ignored all Versus damage cuts, so fights ended far too early.
- A match could hang when somebody was knocked out with sealed skills.
- Blocked elemental hits filled the ailment meter.
- A button pressed between the opening logos could freeze the game.
- An enemy or the phone could start behind the Versus pages and leave a black screen after the match.
- Hidden enemies got in the way of the fighters.

---

## Known issues

- An arte you clear during a duel can be missing from the game's own list until the duel is over.
- The very first start is slower for a minute or two while the graphics are prepared.
- The best-of question, the arte page, the training setup and the online pages still have the older look.

## Credits

- **Raven:** menu art, icons, HUD layout, round ribbon, gear sets.
- **RaeveinFG:** testing, ideas, balance, HUD pack and menu pieces.
- **yuias:** TOX2-recomp, the recompilation this mod is built on.
- **Fonts:** Cinzel and Inter (SIL Open Font License 1.1).

## Why Xillia 2?

Because Xillia already has a timeline and multiverse thing going on. Versus fights across fractured timelines fit that world like it was made for it — honestly it was a no-brainer pick. No spoilers, but if you know, you know.

## What comes next

Plans, not promises: rollback for online play, the other pages in the new look, a camera for duels, an announcer, and ranked matches.
