// The relay for matches over the internet, a Cloudflare Worker. Players who have the Online page open see each other in
// the lobby, and the two of a match meet in a room. All their messages go through here, so that nobody learns the
// address of another player.
//
// Nothing about a player is stored or logged: the lobby has names only for as long as the players are connected, and
// what the players of a match send goes to the other one without being kept.
//
// The game's side is runtime/src/net/relay_client.cpp. All numbers are little-endian.
//
// /v1/lobby, binary messages
//   from the game
//     1, bytes...                                  to all players who are there. The last one also goes to those who come later
//     2, player (u32), bytes...                    to this player
//   to the game
//     1, player (u32), bytes...                    from this player
//     2, player (u32)                              this player left
//     3, player (u32), key (16 bytes), time (u32)  the game's own number and key, first of all. The relay takes no new
//                                                  matches for so many seconds. Comes again when that time changes
// /v1/room/MATCH (16 hex digits only the two players know), binary messages
//   Each one goes to the other player as it is.
//
// The number and the key come back in the headers X-Number (decimal) and X-Key (32 hex digits): a room asks for them, and
// in the lobby a player whose line broke keeps the number that way.
// The text "ping" is answered with "pong", without waking the relay up.
// Refused: 403 the key is wrong, 404 no such place, 409 the room has two players, 426 not a WebSocket, 429 no new
// matches today, 503 the lobby is full.

import { DurableObject } from "cloudflare:workers";

const MOST_PLAYERS = 200;
const MOST_LOBBY_BYTES = 512;
const MOST_ROOM_BYTES = 1280;
// In ten seconds, from one player. A match needs about 60 a second.
const MOST_LOBBY_MESSAGES = 60;
const MOST_ROOM_MESSAGES = 2000;
const LONGEST_MATCH_MS = 4 * 60 * 60 * 1000;
// The game pings every 25 seconds.
const GONE_AFTER_MS = 70 * 1000;
const LAST_NUMBER = 0x0ffffffe;

// How the game's packets start. Nothing else is passed on.
const PLAYER_PACKET = 0x50563254; // "T2VP"
const MATCH_PACKET = 0x4e563254; // "T2VN"

// What Cloudflare counts: so many messages that come in are one request.
const MESSAGES_PER_REQUEST = 20;
// The lobby writes the day's count down after so many requests, and a room reports after so many messages.
const REQUESTS_PER_NOTE = 5;
const MESSAGES_PER_REPORT = 2000;

export default {
    async fetch(request, env) {
        if (request.headers.get("Upgrade")?.toLowerCase() !== "websocket") return refuse(426);
        const path = new URL(request.url).pathname;
        const room = /^\/v1\/room\/([0-9a-f]{16})$/.exec(path);
        if (!room && path !== "/v1/lobby") return refuse(404);
        // Only these headers go on. The rest, with the player's address in it, ends here.
        const headers = { Upgrade: "websocket" };
        for (const name of ["X-Number", "X-Key"]) {
            const value = request.headers.get(name);
            if (value) headers[name] = value;
        }
        const place = room ? env.ROOM.get(env.ROOM.idFromName(room[1])) : lobbyOf(env);
        return place.fetch(new Request(request.url, { headers }));
    },
};

function lobbyOf(env) {
    return env.LOBBY.get(env.LOBBY.idFromName("lobby"));
}

function refuse(status) {
    return new Response(null, { status });
}

function passIn(request) {
    return { number: Number(request.headers.get("X-Number") ?? 0), key: request.headers.get("X-Key") ?? "" };
}

// The player's end of a new WebSocket. `player` stays with the relay's end of it, also while the object sleeps.
function accept(state, player) {
    const [client, server] = Object.values(new WebSocketPair());
    state.acceptWebSocket(server, [String(player.number)]);
    server.serializeAttachment(player);
    return [server, new Response(null, { status: 101, webSocket: client })];
}

// The players who are connected, as [WebSocket, player]. One that is closing has no number any more.
function connected(state, number) {
    const sockets = number === undefined ? state.getWebSockets() : state.getWebSockets(String(number));
    return sockets.map((socket) => [socket, socket.deserializeAttachment()]).filter(([, player]) => player?.number);
}

function close(socket) {
    try {
        socket.serializeAttachment({ number: 0 });
        socket.close(1000);
    } catch {
        // It was closed already.
    }
}

function send(socket, bytes) {
    try {
        socket.send(bytes);
    } catch {
        // The line has just ended. The close event follows.
    }
}

function startsWith(bytes, offset, mark) {
    return bytes.byteLength >= offset + 4 && new DataView(bytes).getUint32(offset, true) === mark;
}

// Counts the messages of each player over ten seconds.
class Rates {
    #counts = new WeakMap();

    tooMany(socket, most) {
        const now = Date.now();
        const count = this.#counts.get(socket);
        if (!count || now - count.since >= 10000) {
            this.#counts.set(socket, { since: now, messages: 1 });
            return false;
        }
        return ++count.messages > most;
    }
}

function fromPlayer(number, bytes) {
    const message = new Uint8Array(5 + bytes.byteLength);
    message[0] = 1;
    new DataView(message.buffer).setUint32(1, number, true);
    message.set(new Uint8Array(bytes), 5);
    return message;
}

function playerLeft(number) {
    const message = new Uint8Array(5);
    message[0] = 2;
    new DataView(message.buffer).setUint32(1, number, true);
    return message;
}

function yourPass(player, opens_in) {
    const message = new Uint8Array(25);
    const view = new DataView(message.buffer);
    message[0] = 3;
    view.setUint32(1, player.number, true);
    for (let i = 0; i < 16; ++i) message[5 + i] = parseInt(player.key.slice(2 * i, 2 * i + 2), 16);
    view.setUint32(21, opens_in, true);
    return message;
}

// There is one lobby. It sleeps between the messages, which costs nothing.
export class Lobby extends DurableObject {
    #rates = new Rates();
    #secret;
    #today;
    #noted;

    constructor(state, env) {
        super(state, env);
        state.setWebSocketAutoResponse(new WebSocketRequestResponsePair("ping", "pong"));
        state.blockConcurrencyWhile(async () => {
            let secret = await state.storage.get("secret");
            if (!secret) {
                secret = crypto.getRandomValues(new Uint8Array(32));
                await state.storage.put("secret", secret);
            }
            const algorithm = { name: "HMAC", hash: "SHA-256" };
            this.#secret = await crypto.subtle.importKey("raw", secret, algorithm, false, ["sign"]);
            this.#today = (await state.storage.get("today")) ?? { day: "", requests: 0 };
            this.#noted = this.#today.requests;
        });
    }

    async fetch(request) {
        this.#count(1);
        let { number, key } = passIn(request);
        if (!(await this.#isPass(number, key))) {
            do {
                number = 1 + (crypto.getRandomValues(new Uint32Array(1))[0] % LAST_NUMBER);
            } while (connected(this.ctx, number).length !== 0);
            key = await this.#keyFor(number);
        }
        this.#clean();
        // The same player over a new line: the others notice nothing.
        for (const [old] of connected(this.ctx, number)) close(old);
        const others = connected(this.ctx);
        if (others.length >= MOST_PLAYERS) return refuse(503);
        const player = { number, key, since: Date.now(), card: null };
        const [socket, response] = accept(this.ctx, player);
        send(socket, yourPass(player, this.#opensIn()));
        for (const [, other] of others) {
            if (other.card) send(socket, fromPlayer(other.number, other.card));
        }
        return response;
    }

    webSocketMessage(socket, message) {
        const player = socket.deserializeAttachment();
        if (!player?.number) return;
        this.#count(1 / MESSAGES_PER_REQUEST);
        const kind = typeof message !== "string" && message.byteLength > 0 ? new Uint8Array(message)[0] : 0;
        const start = kind === 2 ? 5 : 1;
        if (
            (kind !== 1 && kind !== 2) ||
            message.byteLength > MOST_LOBBY_BYTES ||
            !startsWith(message, start, PLAYER_PACKET) ||
            this.#rates.tooMany(socket, MOST_LOBBY_MESSAGES)
        ) {
            this.#leave(socket);
            return;
        }
        this.#clean();
        const bytes = message.slice(start);
        const all = kind === 1;
        if (all) socket.serializeAttachment({ ...player, card: bytes });
        const to = all ? undefined : new DataView(message).getUint32(1, true);
        for (const [other] of connected(this.ctx, to)) {
            if (other !== socket) send(other, fromPlayer(player.number, bytes));
        }
    }

    webSocketClose(socket) {
        this.#leave(socket);
    }

    webSocketError(socket) {
        this.#leave(socket);
    }

    // For the rooms: whether this is the player's own number, and for how long no new match may start.
    async admit(number, key) {
        this.#count(2); // this question, and the connection to the room
        return { known: await this.#isPass(number, key), opens_in: this.#opensIn() };
    }

    // For the rooms: so many of their messages came in.
    used(messages) {
        this.#count(1 + messages / MESSAGES_PER_REQUEST);
    }

    #leave(socket) {
        const player = socket.deserializeAttachment();
        close(socket);
        if (!player?.number) return;
        for (const [other] of connected(this.ctx)) send(other, playerLeft(player.number));
    }

    // A PC that lost its power or its network does not say goodbye. It shows by the pings that are missing.
    #clean() {
        for (const [socket, player] of connected(this.ctx)) {
            const pinged = this.ctx.getWebSocketAutoResponseTimestamp(socket)?.getTime() ?? 0;
            if (Date.now() - Math.max(pinged, player.since) > GONE_AFTER_MS) this.#leave(socket);
        }
    }

    // Only this object can make a key, so it need not remember who has which.
    async #keyFor(number) {
        const signed = await crypto.subtle.sign("HMAC", this.#secret, new TextEncoder().encode(`player ${number}`));
        return Array.from(new Uint8Array(signed, 0, 16), (byte) => byte.toString(16).padStart(2, "0")).join("");
    }

    async #isPass(number, key) {
        return Number.isInteger(number) && number >= 1 && number <= LAST_NUMBER && key === (await this.#keyFor(number));
    }

    // The free share is counted by the day, in UTC. Beyond it Cloudflare refuses everything, also in the middle of a
    // match. So new matches stop a bit earlier, and those that run can end.
    #count(requests) {
        const day = new Date().toISOString().slice(0, 10);
        if (this.#today.day !== day) {
            this.#today = { day, requests: 0 };
            this.#noted = 0;
        }
        const was_open = this.#opensIn() === 0;
        this.#today.requests += requests;
        const closed_now = was_open && this.#opensIn() !== 0;
        if (closed_now || this.#today.requests - this.#noted >= REQUESTS_PER_NOTE) {
            this.#noted = this.#today.requests;
            this.ctx.storage.put("today", { ...this.#today });
        }
        if (!closed_now) return;
        for (const [socket, player] of connected(this.ctx)) send(socket, yourPass(player, this.#opensIn()));
    }

    #opensIn() {
        if (this.#today.requests < Number(this.env.MOST_REQUESTS_A_DAY)) return 0;
        const midnight = new Date();
        midnight.setUTCHours(24, 0, 0, 0);
        return Math.max(Math.ceil((midnight.getTime() - Date.now()) / 1000), 1);
    }
}

// One for each match.
export class Room extends DurableObject {
    #rates = new Rates();
    #messages = 0; // not reported yet
    #players = new Set(); // who has been here, to come back when the line broke

    constructor(state, env) {
        super(state, env);
        state.setWebSocketAutoResponse(new WebSocketRequestResponsePair("ping", "pong"));
        for (const [, player] of connected(state)) this.#players.add(player.number);
    }

    async fetch(request) {
        const { number, key } = passIn(request);
        const { known, opens_in } = await lobbyOf(this.env).admit(number, key);
        if (!known) return refuse(403);
        if (!this.#players.has(number)) {
            if (opens_in > 0) return refuse(429);
            if (this.#players.size >= 2) return refuse(409);
            this.#players.add(number);
        }
        for (const [old] of connected(this.ctx, number)) close(old);
        return accept(this.ctx, { number, since: Date.now() })[1];
    }

    webSocketMessage(socket, message) {
        const player = socket.deserializeAttachment();
        if (!player?.number) return;
        if (
            typeof message === "string" ||
            message.byteLength > MOST_ROOM_BYTES ||
            !startsWith(message, 0, MATCH_PACKET) ||
            this.#rates.tooMany(socket, MOST_ROOM_MESSAGES) ||
            Date.now() - player.since > LONGEST_MATCH_MS
        ) {
            this.#leave(socket);
            return;
        }
        for (const [other] of connected(this.ctx)) {
            if (other !== socket) send(other, message);
        }
        if (++this.#messages >= MESSAGES_PER_REPORT) this.#report();
    }

    webSocketClose(socket) {
        this.#leave(socket);
    }

    webSocketError(socket) {
        this.#leave(socket);
    }

    #leave(socket) {
        close(socket);
        if (connected(this.ctx).length === 0) this.#report();
    }

    #report() {
        if (this.#messages === 0) return;
        this.ctx.waitUntil(lobbyOf(this.env).used(this.#messages));
        this.#messages = 0;
    }
}
