# Xillia 2 Versus v1.6.0

**Easier to get in.** One copy of the game is enough now, North American or Japanese, and the launcher does the rest.

## New in v1.6.0

- **The North American copy works** (BLUS31397), in English from the start. You don't need a Japanese copy or a text patch any more. The Japanese copy (BLJS10188) works as before.
- **Pick your copy, press Play.** The launcher looks for your copy by itself, asks one question and builds the game. It also gets the PS3 system software it needs, straight from Sony's own update server.
- **No save needed.** New to the game? Open **Versus** on the title and fight. If you have a save, it is used as before.
- **Super meter.** TP is your meter in a duel. You start a match with 50, and your hits fill it. Light artes are free, strong ones cost TP.
- **Mystic artes** for Jude, Milla, Alvin, Elize, Rowen, Leia, Gaius and Muzet. They cost 200 TP: keep Cross held while an arcane arte hits.
- **Knocked down means down.** Nobody recovers any more after a mystic arte, or after an arte that knocks you down or launches you straight up. See **Recovering** under **Rules of a duel**.
- **Arcane artes can be picked** on the Artes page, for every fighter. They are the way into a mystic arte.
- **Going forward pays.** While you walk or run towards your opponent, AC come back three times as fast as in any other direction. A step out of a normal attack costs 1 AC now.
- **One start for story and Versus.** The game starts as the normal story game, with every enemy in its place. **Versus** on the title opens the 1v1 modes.
- **A `mods` folder.** A fighter that comes in one file (`.fighter`) goes into the folder `mods` in your game folder, and is there at the next start. Take the file out, and the fighter is gone again. Online both players need the same fighter files; the **Roster Sync ID** on the title shows whether they are.
- **Costume DLC in both games.** The launcher takes your own decrypted Japanese DLC for the North American game too, with English names by Raven.
- **The CPU uses its artes** with every fighter. Before, only Ludger did.
- **Arte names on the screen:** the arte each player uses is shown next to their life bar. You can switch it off in Training.
- **Every Versus page has the look of the game's own menus** now, the online pages and the training setup too.
- **Cross confirms and Circle goes back** everywhere outside of a fight, in the story too.
- **Fixed:** player 2 could not turn around before an attack, a call from Nova could block a match, and Ludger could change into his other form in a duel.
- **Online, both players need v1.6.0 and the same kind of copy,** both North American or both Japanese. It does not play against v1.5.2, because the fight itself has changed.

**How to get it:** if you have v1.5.1 or v1.5.2, start Versus from its shortcut and say **Yes** to the update. Everybody else downloads **tox2-pvp-launcher.exe** below.

### From the versions before

- **Every move is a commitment,** and steps only chain in the same direction. The tables are further down, under **Rules of a duel**.
- **A camera made for duels,** modelled on the battle camera of Tales of Hearts R. It keeps both fighters in the picture.
- **The same fighter on both sides,** each with their own HP, artes, costume and weapon skin.
- **Different music in every match,** out of 22 battle songs of Xillia 1 and 2. Online both players hear the same one.

## Yuri and Ines

Both have been worked on a lot since v1.5.2. The new Fighter Maker for them is still being finished and comes as an update. It will make them on your own PC, from your own copies of their games, and no game files will be in it. All other fighters work without them.

The files it makes go into the `mods` folder, which is there already. **Please never share the files it makes** (they end in `.fighter`). They are made from your own games and stay on your own PC. Everybody makes their own.

If you have made Yuri with v1.5.2 and play the Japanese copy, he still works, the way he was then.

---

## What is Versus?

**Play online, train properly, and fight on even ground.** Matches over the internet, a training mode with recordings and a frame meter, the same fighters for everybody no matter what your save looks like, and new pages in the look of the game's own menus.

**No game files, game text or game art are included.** You need your own copy of the game. Names, menu pieces and weapon pictures are read from it while you play. The game starts as the normal story game, and **Versus** on the title opens the 1v1 modes.

## Install

**You need** your own copy of Tales of Xillia 2 for the PS3, North American (BLUS31397) **or** Japanese (BLJS10188), decrypted, as a folder or an `.iso`. A game folder that runs in RPCS3 is fine. The launcher can't decrypt a copy. You also need 64-bit Windows 10 or 11, a graphics card with Vulkan 1.3, and about 10 GB of free space while it builds.

1. Download **tox2-pvp-launcher.exe** below and double-click it. Windows doesn't know it yet: click **More info**, then **Run anyway**.
2. If it doesn't find your copy by itself, pick it: open its folder, or choose the `.iso`.
3. Press **Accept and build**. It downloads between 1 and 1.4 GB the first time and then builds the game. If Windows asks for permission in between, that is for your controller.
4. Press **Play**, and pick **Versus** on the title.

Next time, use the shortcut on your desktop. Leave your copy of the game where it is, because the game reads from it.

- The game goes to a separate folder next to your copy, `tox2-pvp`, or `tox2-pvp-usa` for the North American one. Your saves for it are in a folder of the same name in `%LOCALAPPDATA%`. Your normal install and saves are not touched. If you already play the Japanese game with TOX2-recomp, a copy of those saves comes along.
- **Which copy?** The North American game is in English at once. The Japanese one has Japanese text, and only if you own both copies the launcher puts the English text of your North American one into it, as before. That takes about 3 GB more. If it finds both, it proposes the Japanese one; **Use another copy** takes the other.
- **Your own costume DLC:** drop its decrypted folder on the launcher, together with your copy. Both games take it.
- **Updates come by themselves:** the desktop shortcut looks for a newer version before it starts the game and asks you first. **No** just starts the game. Nothing about you or your PC is sent.
- Check the download against `SHA256SUMS.txt`.

---

## Online

- **Versus > Online** shows who is there, with name and ping. Pick somebody, and they have 30 seconds to say yes.
- **Matches** are best of five, with as many rematches as you both like. **Training together** is its own list: both see the same settings, and either player can change them.
- **Train while you wait:** practise alone and get asked in the middle of it.
- **Nobody sees an address.** Players meet through a relay, or directly in the same home network. No address is shown on any page or written to any log.
- The game picks the input delay by itself and shows ping and delay at the bottom of the screen.
- Everybody needs **this same version** of Versus, the **same kind of copy** (both North American or both Japanese) and an unmodified game. Somebody with another version or the other kind of copy shows up as "other version".
- The relay is free and shared by everybody, enough for about four hours of matches a day in total. It starts afresh at 00:00 UTC. Matches in the same home network do not count.
- Online play has no rollback yet: when a button arrives too late, the fight waits for it for a moment.

## The same fighters for everybody

- Every fighter has the same skills, artes and stats for everybody, no matter how far your story is.
- Pick **level 50 or 100**. The gear follows from the fighter and the level.
- **Weapons are looks only:** choose any of the fighter's weapons as a skin. Costumes too, with your own DLC.

## Look and sound

- The Versus pages look like the game's own menus.
- Each fighter is shown with a **picture of their weapon**, which changes with the skin you pick.
- New match HUD and round ribbon.
- After every K.O. the winner plays a victory pose, the loser gets up, and both start the next round from their places.

## Training

Hold **Select** (keyboard: **F2**) in Training to open the settings. **L3 + R3** puts both fighters back at their starts.

- **The dummy** stands or jumps, guards (always, after the first hit, or at random), steps back and recovers in the air.
- **Record moves:** play something in as the dummy, in three slots. It repeats it, or uses it as an answer after a hit, after a guard or when it gets up.
- **Frame meter**, **attack data**, **input history** and **arte names**, each on its own switch.
- **Online Delay** lets your buttons arrive late, as over a connection.
- **Super Meter:** full after a reset, always full, or as in a match.
- HP, damage, TP and AC settings, and **Change fighters** without leaving Training.

---

## Rules of a duel

**Hit, blocked or missed**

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
- A step out of a normal attack costs 1 AC, whether the attack hit or not. Without AC there is no step (new in v1.6.0).
- After the step out of a missed normal attack, your next attack or arte has to wait for 12 frames. Press it earlier, and it comes right after them.
- An attack or arte you press in the middle of a missed move is forgotten. Press again when it is over.

**Steps**
- A step goes straight into the next one in the same direction, forward or back.
- To go the other way, you recover for 12 frames after the step, or after the landing of a step back. Only an attack or an arte gets you out of that sooner.

**AC**
- It starts at 6 and grows by 2 for each round you have lost.
- A point comes back in 0.8 s standing, in 1.2 s walking or running towards the opponent (new in v1.6.0) and in 3.6 s moving any other way; a little slower from 0. While your attacks hold the opponent, going towards them counts as any other way. It does not come back during your own attacks, while the opponent blocks them, or while you block in the air.
- A critical hit gives +1 AC, once per combo.
- Strong artes cost the same 1 AC as every other arte.

**TP, your super meter** (new in v1.6.0)
- You start a match with 50 TP and keep what is left from round to round. The bar holds 250 at level 50 and 400 at level 100, 20 % more for Elize, Rowen and Muzet.
- It does not fill by waiting. These fill it:

| What you do | TP |
| --- | --- |
| each hit of a normal or strong attack | 4 (blocked 2) |
| a free arte that hits, once per combo | 6 (blocked 3) |
| a hard knockdown, once per combo | 7.5 |
| a perfect dodge: getting past the opponent while they attack | 14 |
| getting hit | 2 for the first hit of a combo, less for each later one |

- Light artes are free. Strong ones cost 25, 30, 40 or 50 TP, and the Artes page shows the price. They don't fill the bar.

**Mystic artes** (new in v1.6.0)
- They cost 200 TP and empty the bar. The price of the arcane arte before it counts as a part of the 200.
- Use an arcane arte and keep **Cross** held for at least a second while it hits. It then goes over into the mystic arte. With a spell, tap Cross first, and hold it again once the spell is out.
- Once per combo. If the arcane arte is blocked, nothing comes and the 200 TP stay.
- Every one does the same damage: 38 % of the opponent's full HP.
- No AC come back while it is shown, for either of you. Afterwards both stand as at the start of a round.
- Jude, Milla, Alvin, Elize, Rowen, Leia, Gaius and Muzet have one. Ludger has none, and the CPU never uses one.

| Fighter | Arcane artes, with their TP |
| --- | --- |
| Jude | Maxwell 30, Recumbent Wolf 40, Rampaging Dragon 50, Shattering Demon Fist 50 |
| Milla | Cloud Pierce 40, Overdrive 40, Luminous Chamber 50 (a spell) |
| Alvin | Hell Fryer 50, Legacy 50 |
| Elize | Ignite Terror 50 (a spell) |
| Rowen | Tidal Wave 50 (a spell) |
| Leia | Eagle's Rage 40, Soulstoke Spin 50 |
| Gaius | Blade of Heaven 50, Dragon's Maw 50 |
| Muzet | Elemental Hymn 40, Gravity Well free (a spell) |

**Combos**
- Each arte can be used once per combo.
- The second knockdown of a combo is a hard one: nothing but a mystic arte hits until the fighter is up again.
- No damage counts between two rounds.

**Recovering** (new in v1.6.0, the same for every fighter)

| The arte | Can you recover, in the air or on the ground? |
| --- | --- |
| only pushes you away | yes |
| launches you up and away | yes |
| launches you straight up, like Swallow Fury, Sun Spark or Cyclone | no |
| knocks you to the ground, or slams you down out of the air | no |
| is a mystic arte | no, it ends in a hard knockdown |

- Once one hit of an arte has done that, it counts until the end of that arte, whatever its last hit does.
- Normal and strong attacks let you recover as before.

**Hits, healing and ailments**
- Hits from behind do less damage than before.
- Balanced: no passive healing. A real heal works once every 15 s and gives at most 200 HP.
- Balanced: ailments last half as long, and Confusion is out.
- Stun lasts 1.5 s, and no new Stun can land for 6 s. **Normal and strong attacks never stun**, except Ludger's strong attack to the left or right with the hammer.
- **Chaos** keeps the game's own ailment rules.

## Fighters

- **Everybody:** both players push each other equally, and a fighter who attacks holds their ground.
- **Jude, Milla, Rowen, Leia, Muzet:** their first normal attack comes out faster.
- **Milla and Leia** have the skill Dash and move 15 % faster, like Jude and Ludger.
- **Milla:** her homing wind ball catches a launched opponent. Charged Splash pulls the opponent in.
- **Alvin:** his charge is faster and can be cancelled with a step. It comes out of every arte, also out of one that missed; after a miss or a block, the step out of it waits until that arte would have been over. He stores two charges at level 50 and three at level 100. Demon Inferno, Cross Cleave and Boilermaker do half damage.
- **Gaius:** both strong attacks can be cancelled with a step once they hit, the one to the side also before it hits, as a feint. Swallow Fury locks Demonic Wrath out of the same combo. Divine Ascension takes three hits without a flinch; the fourth, or a strong attack to the side, breaks it. He does 5 % less damage, Incineration Wave 9 % less on top. Damage Reflect is off.
- **Ludger:** the second artes work, by holding the button.
- **Leia:** Tempest Spiral no longer slides her to the side.
- **Muzet** (new in v1.6.0): with 35 % of her HP or less, her spells do 25 % more damage. Soul Absorption takes TP from the opponent and gives them to her, and its last hit holds the opponent long enough for her to act first.
- **Binding Sphere** always staggers instead of sometimes knocking down.
- **Rowen and Leia** have their own artes again on the arte page; their lists were swapped.
- Healing and support artes always go to the one who uses them.

## Artes and controls

- **16 places for every fighter:** 8 plain and 8 with L1. Ludger has 8 per weapon.
- Artes on the **right stick** work for every fighter, not only for Ludger.
- **Cross** confirms and **Circle** goes back in all menus.
- **Forfeit:** hold L3 + R3 for 2 s in a match.
- Did you open your save through **Versus**? Then hold **Select** in the field to bring the Versus menu back.

## Fixed

- Player 2 could not turn around before an attack (new in v1.6.0).
- A call from Nova could block a match (new in v1.6.0).
- Ludger could change into his other form in a duel (new in v1.6.0).
- A K.O. blow ignored all Versus damage cuts, so fights ended far too early.
- A match could hang when somebody was knocked out with sealed skills.
- Blocked elemental hits filled the ailment meter.
- A button pressed between the opening logos could freeze the game.
- An enemy or the phone could start behind the Versus pages and leave a black screen after the match.
- Hidden enemies got in the way of the fighters.

---

## Known issues

- **North American against Japanese online** is not possible. Both players need the same kind of copy.
- **The North American game is new.** Versus has been tested with it, offline and online. Nobody has played its story to the end yet.
- With the Japanese copy alone the story and the arte names are in Japanese. The Versus pages are in English.
- The new launcher has only been tried on a few PCs. If it stops, run it again: it goes on where it was.
- The very first start is slower for a minute or two while the graphics are prepared.

## Credits

- **Raven:** menu art, icons, HUD layout, round ribbon, gear sets, English DLC text.
- **RaeveinFG:** testing, ideas, balance, HUD pack and menu pieces.
- **RC (Rays-Claude):** costume and model research, wardrobe contributions.
- **Tales of Hearts R Recomp, by joao-rab:** the recompilation of Tales of Hearts R.
- **Tales of the Rays Preservation Discord:** the community home of Xillia 2 Versus and host of our Xillia+2 category.
- **V:** for the ancient Xillia mods, the history, and helping to make the Rays side possible.
- **yuias:** TOX2-recomp, the recompilation this mod is built on.
- **Fonts:** Cinzel and Inter (SIL Open Font License 1.1).

**Thank you to V and the Rays Preservation community,** who keep Tales of the Rays alive. [Visit them on Discord](https://discord.gg/frbbaP4KB).

## Why Xillia 2?

Because Xillia already has a timeline and multiverse thing going on. Versus fights across fractured timelines fit that world like it was made for it — honestly it was a no-brainer pick. No spoilers, but if you know, you know.

## What comes next

Plans, not promises: the Fighter Maker for the new Yuri and for Ines, rollback for online play, an announcer, and ranked matches.
