# The relay for online matches

Two players on the internet never connect to each other directly, because each would learn the other's address. Both
connect to this relay, and it hands their messages on. It is a [Cloudflare Worker](https://developers.cloudflare.com/workers/)
in one file, `relay.js`, which also describes its messages. `docs/netplay.md` describes the game's side.

It stores and logs nothing about the players: no address, no name, nothing of a match. The one thing it keeps is a secret
of its own, from which it makes the players' keys, and how much of the day's share is used.

## Setting one up

A free account at Cloudflare is enough, without a credit card. With [Node.js](https://nodejs.org) installed, in this
folder:

1. `npx wrangler login` opens Cloudflare's page in the browser, where the owner of the account allows it.
2. `npx wrangler deploy` puts the relay online and prints its address, `https://x2-versus-relay.NAME.workers.dev`. NAME is
   the account's name for its Workers. Everybody can read it in the game's files, so check first that it says nothing
   about you (Workers & Pages > Subdomain in Cloudflare's dashboard).
3. The game takes the address with `wss://` in front, as `kRelay` in `runtime/src/overlay/online_screens.cpp` or in the
   file `localvs-relay.txt` beside the program.

`npx wrangler delete` takes it offline again.

## What it costs

Nothing: on the free plan the relay stops when the day's share is used up, and Cloudflare never charges for it. The share
is 100,000 requests a day, and 20 messages from the game count as one. A match sends about 120 messages a second, 60 from
each player, so all players together have about four and a half hours of matches a day. From 85 % on the relay takes no
new matches, so that those that run can end (`MOST_REQUESTS_A_DAY` in `wrangler.toml`), and the game says when it opens
again. The day begins at 00:00 UTC.

## Limits against misuse

The relay hands on only packets of this game, up to 1,280 bytes and 200 a second from each player of a match. A match has
two players and lasts four hours at most. The lobby takes 200 players, with 60 messages in ten seconds from each.

## Trying it

`test.html` runs `relay.js` in a browser, with stand-ins for what Cloudflare provides (see the comment in it). With
Node.js, `npx wrangler dev --port 48000` runs the real thing on this PC only, and `TOX2_RELAY=ws://127.0.0.1:48000` lets
the game use it.

`node check.mjs ws://127.0.0.1:48000`, or with `wss://` and the address of a relay that is online, asks a running relay
for everything it does: the list, a match of two, how long a packet takes, and every refusal.
