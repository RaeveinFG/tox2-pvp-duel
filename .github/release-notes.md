# Xillia 2 Versus v1.5.2

**Happy holidays, everybody!** Thank you for playing, for testing and for every bit of feedback. This is our present for you: a camera made for duels, the same fighter on both sides, and different music in every match. Everything from the versions before is in here too, and listed further down.

## New in v1.5.2

- **Every move is a commitment now,** for every fighter and for the CPU too. If it hits, everything can follow, as before. If it gets blocked, your next attack or arte still comes, but no step, jump or guard. If it touches nobody, it runs to its end; only out of a missed normal attack you can step. And a step only chains into another one in the same direction: to turn around, you recover first. The table is further down, under **Rules of a duel**.
- **A camera made for duels,** modelled on the battle camera of Tales of Hearts R. It stands beside the fight and always keeps both fighters in the picture, instead of following player 1. It turns calmly, does not zoom in close combat, and holds its direction while somebody runs freely. Every round starts with player 1 on the left.
- **The same fighter on both sides.** Jude against Jude, Ludger against Ludger, each with their own HP, artes, costume and weapon skin. Ludger and Yuri can meet now as well.
- **Different music in every match.** Each match picks one of 22 battle songs of Xillia 1 and 2, and online both players hear the same one. If you own the Tales costume packs that bring a song with them, those songs join in.
- **A last word at every K.O.** The fighter who goes down says a line, on top of the cry the game already had.
- **Milla and Leia move 15 % faster.** They have the skill Dash now, like Jude and Ludger. Yuri runs as fast as Jude, no longer as fast as Ludger.
- **The Artes page has the new look:** portrait, loadout, weapon picture, and the element and TP of every arte.
- **No more enemies in the way.** In Versus the field behind the menus is free of them. The only one left is a chicken, well hidden in the arena: without an enemy the game would end the fight at once. For the story, pick **Vanilla**. There everybody is still in their place.
- **More room for every fight.** The game now clears out the files it no longer needs before a fight loads. In Ludger against Milla, 24 MB stay free instead of 3.
- **More costume packs.** With more than 16 of them the game didn't start. Now it does, tried with 24.
- **No swimsuits in Versus,** for any fighter. Your story mode keeps every costume you own.
- **Our gear is the icon** of the game and its shortcut.
- **Yuri has his own K.O. cry.** Make him again with the new **fighter-maker.zip** below.
- **Online, both players need v1.5.2.** It does not play against v1.5.1, because the fight itself has changed.

**How to get it:** if you have v1.5.1, start Versus from its shortcut and say **Yes** to the update. Everybody else follows the steps under Install.

## Play as Yuri (optional)

![Yuri's wolf hits Jude in Training](https://raw.githubusercontent.com/RaeveinFG/tox2-pvp-duel/main/images/yuri-wolf.png)

Yuri Lowell can join Versus, made on your own PC from your own copy of Tales of Vesperia:

1. Download **fighter-maker.zip** below and unzip it.
2. Close the game and double-click **make-yuri.cmd**. Wait a few minutes.
3. Start Versus and pick Yuri.

**You need** your own *Tales of Vesperia: Definitive Edition* installed in Steam, and your Xillia 2 DLC with Jude's Yuri costume (pack 111). The tool finds both games by itself and only reads them.

**No game files are in the tool.** The Yuri it makes comes from your copies, so keep him on your own PC: please don't upload or share the finished folder.

**Online,** he can be picked when both players have made him with the same version of the tool. All other fighters work without him.

**What is in the ZIP:** small text files that anybody can open and read first, and no .exe. The first time, it gets a small Python (29 MB) from python.org and pypi.org into its own folder and checks each file before using it. It sends nothing, and it doesn't touch a Python you already have. Because it comes from the internet, Windows may ask before it starts it. SHA-256 of the ZIP: `d0b4abcc14fc84874c90e8e7c2082c0c92acfdfd55c627b82465316faa91e48e`

## Ines joins v1.5.2 (optional)

![Ines starts her water tornado next to Yuri in Training](https://raw.githubusercontent.com/RaeveinFG/tox2-pvp-duel/main/images/ines-tornado.png)

**Ines Lorenzen from Tales of Hearts R** is the new guest fighter of this version, with 20 artes of her own, her own water and ice effects, and the Chase Link.

- **v1.5.2 is ready for her.** The Fighter Maker that builds her is still being finished. It will appear on this page, and you won't need another game update for her.
- **You make her on your own PC,** from your own copy of Tales of Hearts R, like Yuri. No game files will be in the tool.
- **Want to be ready?** With [Tales of Hearts R Recomp by joao-rab](https://github.com/joao-rab/tales-of-hearts-r-recomp) you can play your own copy on PC until then. It comes without game files, too.
- **She is optional.** All other fighters work without her.

---

## What is Versus?

**Play online, train properly, and fight on even ground.** Matches over the internet, a training mode with recordings and a frame meter, the same fighters for everybody no matter what your save looks like, and new pages in the look of the game's own menus.

**No game files, game text or game art are included.** You need your own copy of the game. Names, menu pieces and weapon pictures are read from it while you play. Pick **Vanilla** at the start for the normal game, or **Versus** for the 1v1 modes.

## Install

1. Download **tox2-pvp-launcher.exe** below and double-click it.
2. Pick your own copy of the game, the same files as for the versions before. The launcher builds the game from them. If you had one of those, it offers to use the same files again.
3. The game goes to a separate `tox2-pvp` folder, with its own saves in `%LOCALAPPDATA%\tox2-pvp`. Your normal install and saves are not touched; on the first run the saves start as a copy of your normal ones.
4. **Updates come by themselves:** the desktop shortcut looks for a newer version before it starts the game and asks you first. **No** just starts the game. Nothing about you or your PC is sent.

Check the download against `SHA256SUMS.txt`.

### New to the game? Make one save first

Versus starts its fights from a save of the story. Any save will do, and you only have to make one once. The first place to save is about six minutes in:

1. Pick **New Game**. On the settings page press **Start** and say yes.
2. Run up to Julius, hit him a few times and let him beat you. The story needs you to lose this one.
3. Skip the scenes with **Start** (second entry, yes). At a choice press **L1** or **R1**; it does not matter which.
4. Say no to the tutorial and beat the two birds.
5. Walk to the glowing save point right next to you, close its explanation and save there with Cross.
6. Return to the title with **Start** (last entry, yes) and open **Versus**.

In every yes/no question the upper entry is yes. The Versus menu shows these steps too while there is no save. To go on with the story later, pick **Vanilla** at the start: it uses the same saves.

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

**Hit, blocked or missed** (new in v1.5.2)

What can come out of your move before it is over. **Yes** means at the usual moment, as before.

| Your move | Normal or strong attack | Arte | Step | Guard, jump |
| --- | --- | --- | --- | --- |
| hits | yes | yes | yes | yes |
| is blocked | yes | yes | no | no |
| normal attack, touches nobody | no | no | **yes** | no |
| strong attack or arte, touches nobody | no | no | no | no |

- A strong attack is Circle with L1. Circle with a direction is a normal attack.
- One real hit is enough, also when the opponent blocks the rest of the move.
- A wave or a ball counts when it reaches the opponent, not when it leaves your hand.
- After the step out of a missed normal attack, your next attack or arte has to wait for 12 frames. Press it earlier, and it comes right after them.
- An attack or arte you press in the middle of a missed move is forgotten. Press again when it is over.

**Steps** (new in v1.5.2)
- A step goes straight into the next one in the same direction, forward or back.
- To go the other way, you recover for 12 frames after the step, or after the landing of a step back. Only an attack or an arte gets you out of that sooner.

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
- **Alvin:** his charge is faster and can be cancelled with a step. It comes out of every arte, also out of one that missed; after a miss or a block, the step out of it waits until that arte would have been over. He stores two charges at level 50 and three at level 100. Demon Inferno, Cross Cleave and Boilermaker do half damage.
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
- Yuri, played by the CPU or on Auto, could change to Ludger's hammer or guns and use attacks that are not his.

---

## Known issues

- An arte you clear during a duel can be missing from the game's own list until the duel is over.
- The very first start is slower for a minute or two while the graphics are prepared.
- The best-of question, the training setup and the online pages still have the older look.

## Credits

- **Raven:** menu art, icons, HUD layout, round ribbon, gear sets.
- **RaeveinFG:** testing, ideas, balance, HUD pack and menu pieces.
- **RC (Rays-Claude):** costume and model research, wardrobe contributions.
- **Tales of Hearts R Recomp, by joao-rab:** the recompilation of Tales of Hearts R.
- **Tales of the Rays Preservation Discord:** the community home of Xillia 2 Versus and host of our Xillia+2 category.
- **V:** for the ancient Xillia mods, the history, and helping to make the Rays side possible.
- **yuias:** TOX2-recomp, the recompilation this mod is built on.
- **Fonts:** Cinzel and Inter (SIL Open Font License 1.1).

## Why Xillia 2?

Because Xillia already has a timeline and multiverse thing going on. Versus fights across fractured timelines fit that world like it was made for it — honestly it was a no-brainer pick. No spoilers, but if you know, you know.

## What comes next

Plans, not promises: rollback for online play, an easier way into the Fighter Maker, the other pages in the new look, an announcer, and ranked matches.
