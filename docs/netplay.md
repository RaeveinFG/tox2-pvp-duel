# Online matches

Two PCs run the same Versus fight, each its own copy of the game. Only what the two players hold on their pads travels
between them ("lockstep"): a battle frame runs once the pads of both players are known for it. This works only when the
same pads give the same fight, to the last digit, on both PCs. Most of the work described here goes into that.

Rollback (running ahead with a guess and correcting it) is not there yet.

## Playing

Versus > Online on the title menu shows the players who are online now, each with a name and a ping. Picking one asks
them; they get a page with the question and say yes or no within 30 seconds. After a yes both are in the lobby and pick
their fighters. There are two lists, one for matches and one for training together: a player is in the list for what
they chose to be online for. Everyone starts as "Player" with a number and can change that under "Your name". In the
fight the names stand under those of the fighters.

Players find each other over the internet through a relay, and directly in the same home network or the same Tailscale
network. Nobody enters an address ([Finding each other](#finding-each-other)). Both need a program built from the same
sources, whoever built it: `tools/source_number.py` gives the sources a number at every build. And both need game files
with the same battle tables, so no mods that change its fights. The lobby compares them and names what differs. Costumes
are offered when both PCs have them.

"Train while you wait" starts a training alone. The others still see the player, and a question shows as a plate in the
fight. Holding Select opens it, and holding Select again closes it without an answer. After a yes the training ends by
itself: the game flees from the battle through its own menu, behind a page that says who is next.

Both may load any save, also one from the first minutes of the story. A save's own characters take no part in Versus:
the loaded ones are taken back to how the game first makes them and then all get the same artes and skills
(`core/versus_fighters.h`). The level's values come from the game's own table (`core/level_stats.h`) and the gear from a
list in the program (`gearFields()`). The lobby compares these characters as well. Should they differ all the same, the
host's travel to the guest, about 5 KB, and the guest plays with them from memory. No save is changed.

Matches are always the best of five, and the rematch question after a match keeps the connection. There is no pause.
After every K.O. both fighters stand at their starts again: the winner plays one of their victory poses, the loser gets
up and is out of breath. Then the next round begins, or the question for a rematch comes.

During a fight, a plate at the bottom of the screen shows the ping in milliseconds and the input delay in frames, which
the game chooses by itself. When the fight stood still for 25 ms or more because the other player's pad came too late,
it says "LAG" and for how long.

## Training together

Both see the same training: health that comes back, damage, TP and AC limits and so on are the same for both, and either
player can change them on the training page, held Select. A change travels with the player's pad and takes effect in the
same frame on both PCs, so the two fights stay equal (`core/training_options.h`). It is written as a step, "one up" or
"one down", so two changes that meet do not undo each other. The page belongs to the player who opened it: their fighter
stands still meanwhile, the other one plays on. L3 and R3 pressed together put both fighters back to their starts.
"Change fighters" takes both back to the lobby, and the next session goes on with the settings of the last one.

What only shows something is each player's own choice: the frame meter, the damage of the attacks, and the history of
the buttons (`training_frames.h`, `training_panels.h`). They read the fight and never write into it.

## Finding each other

Each PC that is online says once a second who its player is, on UDP port 47801 (`player_list.h`): the name, what they
are online for, whether they play with somebody, and whether both have the same program. It says so to the broadcast
address of each of its networks. Nothing reaches a whole Tailscale network at once, so its PCs are told one by one;
Windows has a route to each of them (`tailscalePeers()`). Players who know each other also exchange direct packets,
which give the ping and carry the question and its answer until both sides are done with them. A player who was not
heard of for five seconds leaves the list.

The one who asks becomes player 1 and hosts: their Versus build and random numbers count for both. When only the other
one has a Versus build, that one hosts. Two players who ask each other at the same moment have agreed. After the yes
both PCs open the connection for the match and send to each other at once (`match_maker.h`), so that a firewall that
only lets answers in opens on both sides.

No page, message, log line or report contains an address, neither this PC's nor the other one's, and none is stored.
Players stream their screens and send each other logs.

### The relay

Over the internet two PCs never talk to each other directly, because each would learn the other's address. Both connect
to a small server instead, which hands their messages on (`relay/`, a Cloudflare Worker; `relay/README.md` says how to
run one). Players are known to it by a number it gives out, and it stores and logs nothing about them.

The relay has a lobby, where every player who has the Online page open is, and one room for each match. The packets are
the same as at home, in the lobby those of `player_list.h` and in a room those of `net_packet.h`, so the rest of the game
does not know which way a match takes (`packet_line.h`). What differs is how often they go out. The relay's free share
of the day is counted in messages: the lobby gets one only when there is something new, and a match sends the pads of
every frame but nothing in between.

A player who is reachable at home and over the relay is taken at home, as long as the direct packets come back. The ping
of a player on the internet is an estimate until the match begins ("~80 ms"), the sum of both ways to the relay.

The connection to the relay is a WebSocket over port 443, which passes home routers and firewalls as a web page does.
It delivers everything in order. A packet lost on the way therefore holds up those behind it for a moment, where over
UDP the next packet would have made up for it. When the connection breaks, the match waits and goes on over a new one.

The program knows the address of its relay (`kRelay` in `online_screens.cpp`). A file `localvs-relay.txt` beside it with
one line, `wss://HOST`, names another one; an empty file turns the relay off.

## Parts

| Part | Files | What it does |
| --- | --- | --- |
| Connection | `runtime/src/net/` | Packets, input delay, checksums, reasons to end a match. `match_session.h` has no socket and no clock of its own, so the tests run two of them over a made-up line; `online_match.h` puts one on a socket and a thread |
| Fight | `runtime/src/core/online_fight.h` | Gives the game the pads of both players frame by frame, waits for the other side, paces the fight, compares the checksums, writes the report |
| Same fight on both sides | `runtime/src/core/state_hash.h`, `startFixedFight()` | Lets a battle run by its own frames instead of the PC's clock (next section) |
| Match | `runtime/src/core/match_flow.h`, `match_rounds.h` | Rounds, the question for a rematch, leaving the battle |
| Players | `runtime/src/net/player_list.h`, `player_finder.h`, `match_maker.h` | Who is online, the question and its answer, and the way to a connected match |
| Relay | `runtime/src/net/relay_client.h`, `web_socket.h`, `relay/relay.js` | The way to players on the internet: the game's side, and the server |
| Lobby | `runtime/src/overlay/online_lobby.h`, `online_menu.h`, `online_screens.cpp`, `online_identity.h` | The pages, the comparison of both PCs, and the setup both fights start from |

The input delay is chosen at the start of a fight and stays until its end: half the round trip, twice its variation and
5 ms, rounded up to frames; the side that measured the slower line decides. The lobby sends as often as a fight does
(every 15 ms). With pauses in between, the Wi-Fi radio of a laptop goes to sleep and answers up to 100 ms late, and a
fight on a fast line would start with ten frames of delay instead of one. Over the relay, where every packet counts, the
lobby sends every 100 ms, and the line is measured at the pace of a fight while both PCs load it.

Windows asks once whether the game may use the network, and a full-screen game can hide that question. Closed without an
answer it counts as a no. The page with the players therefore reads the firewall's rules once a second
(`windows_firewall.h`, it changes nothing) and says what to do if the game is blocked or not allowed yet.

## What makes two fights equal

The game was written for one console, so parts of a fight depend on when something else is done. Each of these made two
copies of the same fight drift apart, some only after thousands of frames. All of it is active between
`startFixedFight()` and `endFixedFight()`; a fight without a connection runs as it always did.

| What differed | What is done | Where |
| --- | --- | --- |
| Time: the game reads the PC's clock | A battle's clock counts its own frames, 60 to a second. The Versus rules use it too | `state_hash.cpp`, `match_clock.h` |
| The order in which other threads finish their work | Each frame waits until the work it started is done | `state_hash.cpp` (gate) |
| Loading takes a different number of frames, and so does a file that is first needed in the fight: a cast waits until the file of its effect is there | Until the match is decided, each frame waits for the files asked for so far. The picture stands still meanwhile, so what would take longest is loaded before the fight: Ludger's two other weapons | `load_gate.c`, `file_wait.h`, `fetchOtherWeapons()` |
| The fighters' own clocks, which count from the moment they are created | They get one fixed value at battle frame 1 | `setFighterClocks()` |
| The size of a fighter's body, measured where the fighter happens to stand while loading | It is measured as if everyone stood in the middle of the arena | `body_size.c` |
| Hidden enemies, which stand at random places | They neither push nor bend a fighter's run | `body_push.c`, `run_path.c` |
| Sounds: scripts wait for the end of a sound, which the audio device reports | A sound lasts the number of frames that follows from its length | `voice_clock.h` |
| Random numbers: effects draw from the same generators as the damage of a hit, and they start with the scene, not with the fight | Each place in the program that draws has numbers of its own, which follow from the match's seed and the frame | `fight_random.h` |
| The loaded save: the difficulty changes the damage of a Power Combo, bonuses bought for a new game double gauges, flags of the story open the second page of artes | A duel has its own answers for these, whatever save is loaded | `duel_answers.h` |
| The enemy hidden in the arena and Elize's doll, whose levels follow from the place where the save was made | The enemy gets fixed values, the doll those of its owner. The doll stands right behind its owner in the table, so player 2 is in slot 2 when player 1 is Elize: `arenaRoles()` tells who is who | `setOthersInArena()`, `core/arena_roles.h` |

A new cause shows up as a report whose checksums differ, see below.

The field goes on behind the Versus pages. An enemy that ran into the waiting party started a battle there, and a match
picked in the lobby ran inside it; Ludger's phone rang, and the screen stayed black after the match. Neither starts
while a Versus page or a match is open (`field_hold.h`).

Limits that are known: speech or music that already plays at battle frame 1 can end at different frames. A whole match
between two different PCs (both with AMD processors) had the same checksum in all of its 16,794 frames; an Intel
processor has not been part of a comparison yet. The program uses no approximate floating point instructions, which are
the ones whose results differ between processors.

## The connection

Everything goes over one UDP socket, or over the relay. Each packet carries the pads the other side has not confirmed
yet, so a lost packet costs nothing as long as the next one arrives in time. Messages of the lobby are repeated until
confirmed.

* **Own pad**: each PC has one player, so the controller whose button was pressed last counts, whichever number it has.
* **Input delay**: the own pad takes effect a few frames later, which gives it the time to travel. The delay follows
  from the measured line: half the round trip plus twice its variation. It is 1 frame at home and 3 at 50 ms ping.
* **Start**: both sides load the fight, tell each other when it is ready and begin battle frame 1 together.
* **Pace**: the side that is ahead makes its frames up to 5 % longer until both are level, so neither waits for the
  other in every frame.
* **Checksums**: both sides compare a checksum of the fight for every battle frame. When one differs, the match ends on
  both sides with a message.
* **Silence**: after 0.7 s without the other player's pad a notice appears, after 10 s the match ends.

## Reports

As soon as a match is decided, each PC writes `online-reports/last-match-pN.txt` beside the program (N is the player),
and `online-reports/differed-DATE-utc-pN.txt` when the two fights differed. A report holds the setup of the fight, what
both players held in every frame, the checksum of every frame, and each checked value of the last 90 frames. It has no
names or addresses. Closing the window during a fight writes it as well.

With the reports of both PCs the first value that differed is known. `TOX2_TEST_PADS=@FILE`, set on both sides, plays
the fight of a report again: it starts as soon as the two are connected. The input delay must not be longer than it was
in the recorded fight, because nothing can be pressed in the first frames up to the delay; without `TOX2_NET_LINE` it is
one frame.

## Trying it on one PC

These variables are for tests. Two copies can run side by side when each has its own `--hdd-dir`.

| Variable | Meaning |
| --- | --- |
| `TOX2_NET_LOCAL=1` | Only this PC takes part (127.0.0.1); the Windows firewall does not ask |
| `TOX2_NET_PORT=OWN,OTHER` | Listens on port OWN and looks for players on port OTHER. Two copies on one PC cannot use the same port |
| `TOX2_RELAY=ws://127.0.0.1:PORT` | Another relay than the usual one. Without encryption only on this PC. With `TOX2_NET_LOCAL=1` there is none unless this names one |
| `TOX2_NET_LINE=delay=40,jitter=10,loss=5,double=1,doze=100` | A made-up bad line: milliseconds one way, their variation, percent lost and doubled; `doze` is a Wi-Fi radio that needs up to so many milliseconds to wake up after a pause |
| `TOX2_TEST_PADS=A,B` | Made-up players; the same numbers play the same way each time, and 0 stands still. In training they also change settings |
| `TOX2_TEST_ALL_VALUES=1` | Every fight leaves a report with the checked values of all its frames, not only the last 90 |
| `TOX2_TEST_PADS=@FILE` | Plays the fight of a report again |
| `TOX2_TEST_REMATCH=TIMES` | How often the made-up players want a rematch |
| `TOX2_TEST_QUIET=1` | The sound device plays silence: its real timing without the noise |
| `TOX2_TEST_SLOW_FILES=MS` | While a fight runs, every read of a file takes that much longer. Set on one side only, it shows whether anything in the fight depends on when a file arrives |
| `TOX2_ONLINE_HP=PERCENT` | On the host: shorter rounds |
| `TOX2_PVP_RESEARCH=1` | Logs every change in the fighters' memory and every reader of the pads, about 50 lines a second. For any fight, not only an online one |
| `TOX2_ONLINE_SEED=NUMBER` | On the host: the same random numbers for every fight |
| `TOX2_FIXED_LOCAL_VS=1` | A Local VS duel on one PC that runs by its own frames, as an online one does |
| `TOX2_NET_HOST=[ADDRESS:]PORT`, `TOX2_NET_JOIN=ADDRESS:PORT`, `TOX2_NET_DELAY=FRAMES` | A connection without the menu, for runs without a window |
| `TOX2_FIGHT_PACE=off` | Without pictures: as fast as the PC can |

The traces that write down single reads, writes and calls of the game (`TOX2_TRACE_...` in `state_hash.cpp`) are only
compiled in with `cmake -DTOX2_HARNESS_TRACES=ON`. They check every guest access, which makes the program more than
three times as large, so a program for playing is built without them.

The tests `player_list`, `relay`, `match_session`, `online_match`, `online_lobby`, `online_menu`, `training` and
`match_flow` cover the parts that need no game; `ppu_overrides` covers the replaced functions of the game.
`relay/test.html` tests the relay itself in a browser.
