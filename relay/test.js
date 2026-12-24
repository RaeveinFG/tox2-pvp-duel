// The tests for test.html.

const out = document.getElementById("out");
let passed = 0;
let failed = 0;
const lines = [];

function check(ok, what) {
    if (ok) {
        ++passed;
        return;
    }
    ++failed;
    const line = new Error().stack.split("\n").find((each) => /test\.js:\d+/.test(each) && !each.includes("check"));
    lines.push(`FAILED ${what} (${line?.trim() ?? "?"})`);
}

// The clock of relay.js. It stands still unless a test moves it.
let now = Date.UTC(2026, 11, 23, 12, 0, 0);
const RealDate = Date;
globalThis.Date = class extends RealDate {
    constructor(...args) {
        super(...(args.length === 0 ? [now] : args));
    }
    static now() {
        return now;
    }
};

// What Cloudflare provides.
globalThis.Request = class {
    constructor(url, { headers = {} } = {}) {
        this.url = url;
        const all = new Map(Object.entries(headers).map(([name, value]) => [name.toLowerCase(), value]));
        this.headers = { get: (name) => all.get(name.toLowerCase()) ?? null, names: [...all.keys()] };
    }
};
globalThis.Response = class {
    constructor(body, { status = 200, webSocket = null } = {}) {
        Object.assign(this, { body, status, webSocket });
    }
};
globalThis.WebSocketRequestResponsePair = class {
    constructor(request, response) {
        Object.assign(this, { request, response });
    }
};

const later = () => new Promise((done) => setTimeout(done, 0));
const settle = async () => {
    for (let i = 0; i < 5; ++i) await later();
};

// One end of a WebSocket. What the relay's end gets goes to its object.
class End {
    readyState = 1;
    received = [];
    closed = false;

    send(message) {
        if (this.readyState !== 1) throw new TypeError("the WebSocket is closed");
        const copy = typeof message === "string" ? message : new Uint8Array(message).slice().buffer;
        this.other.take(copy);
    }
    take(message) {
        if (this.readyState !== 1) return;
        if (!this.state) {
            this.received.push(message);
        } else if (message === this.state.answers?.request) {
            this.answered = new Date();
            this.other.take(this.state.answers.response);
        } else {
            ++this.state.messages;
            this.state.object.webSocketMessage(this, message);
        }
    }
    close(code) {
        if (this.readyState === 3) return;
        this.readyState = 3;
        this.closed = true;
        this.other.closedByOther(code);
    }
    closedByOther(code) {
        if (this.readyState === 3) return;
        if (!this.state) {
            this.readyState = 3;
            this.closed = true;
            return;
        }
        this.readyState = 2;
        this.state.object.webSocketClose(this, code, "", true);
        this.readyState = 3;
    }
    serializeAttachment(value) {
        this.attachment = structuredClone(value);
    }
    deserializeAttachment() {
        return structuredClone(this.attachment ?? null);
    }
}
globalThis.WebSocketPair = class {
    constructor() {
        const [client, server] = [new End(), new End()];
        client.other = server;
        server.other = client;
        this[0] = client;
        this[1] = server;
    }
};

// The state of an object: what stays when it sleeps.
class State {
    sockets = [];
    stored = new Map();
    writes = 0;
    messages = 0;
    waiting = [];

    storage = {
        get: async (name) => structuredClone(this.stored.get(name)),
        put: async (name, value) => {
            ++this.writes;
            this.stored.set(name, structuredClone(value));
        },
    };
    setWebSocketAutoResponse(pair) {
        this.answers = pair;
    }
    getWebSocketAutoResponseTimestamp(socket) {
        return socket.answered ?? null;
    }
    acceptWebSocket(socket, tags) {
        socket.state = this;
        socket.tags = tags;
        this.sockets.push(socket);
    }
    getWebSockets(tag) {
        // The real one also returns those that are closing.
        this.sockets = this.sockets.filter((socket) => socket.readyState !== 3);
        return this.sockets.filter((socket) => tag === undefined || socket.tags.includes(tag));
    }
    waitUntil(promise) {
        this.waiting.push(promise);
    }
    blockConcurrencyWhile(work) {
        this.ready = work();
    }
}

const relay = await import("./relay.js");

class World {
    constructor(most = "85000") {
        const place = (kind) => {
            const objects = new Map();
            return {
                objects,
                idFromName: (name) => name,
                get: (name) => {
                    if (!objects.has(name)) this.wake(kind, name, new State(), objects);
                    const state = objects.get(name);
                    const call = async (method, ...args) => {
                        await state.ready;
                        return state.object[method](...args);
                    };
                    return {
                        fetch: (request) => call("fetch", request),
                        admit: (...args) => call("admit", ...args),
                        used: (...args) => call("used", ...args),
                    };
                },
            };
        };
        this.env = { LOBBY: place(relay.Lobby), ROOM: place(relay.Room), MOST_REQUESTS_A_DAY: most };
        this.wakeAll = async () => {
            for (const [kind, { objects }] of [[relay.Lobby, this.env.LOBBY], [relay.Room, this.env.ROOM]]) {
                for (const [name, state] of objects) this.wake(kind, name, state, objects);
            }
            await settle(); // Cloudflare holds every event back until the object is ready
        };
    }
    // As after a sleep: a new object with the same state.
    wake(Kind, name, state, objects) {
        state.object = new Kind(state, this.env);
        objects.set(name, state);
    }
    get lobby() {
        return this.env.LOBBY.objects.get("lobby");
    }

    async open(path, headers = {}, extra = {}) {
        const request = new Request(`https://relay.example${path}`, { headers: { Upgrade: "websocket", ...headers, ...extra } });
        const response = await relay.default.fetch(request, this.env);
        await settle();
        return response;
    }
    async player(name, pass) {
        const response = await this.open("/v1/lobby", pass ? headersOf(pass) : {});
        const player = { response, socket: response.webSocket };
        [player.pass, ...player.seen] = messagesOf(player);
        if (name) player.socket.send(toAll(name));
        return player;
    }
}

const headersOf = ({ number, key }) => ({ "X-Number": String(number), "X-Key": key });

function packet(mark, text) {
    const bytes = new Uint8Array(4 + text.length);
    new DataView(bytes.buffer).setUint32(0, mark, true);
    bytes.set(new TextEncoder().encode(text), 4);
    return bytes;
}
const card = (text) => packet(0x50563254, text);
const matchPacket = (text) => packet(0x4e563254, text);
function toAll(text) {
    return Uint8Array.of(1, ...card(text));
}
function toPlayer(number, text) {
    const head = new Uint8Array(5);
    head[0] = 2;
    new DataView(head.buffer).setUint32(1, number, true);
    return Uint8Array.of(...head, ...card(text));
}

// What arrived since the last time, readable.
function messagesOf({ socket }) {
    return socket.received.splice(0).map((message) => {
        if (typeof message === "string") return { text: message };
        const view = new DataView(message);
        const number = view.getUint32(1, true);
        const rest = new Uint8Array(message, 5);
        if (view.getUint8(0) === 1) return { from: number, says: new TextDecoder().decode(rest.slice(4)) };
        if (view.getUint8(0) === 2) return { left: number };
        const key = Array.from(rest.slice(0, 16), (byte) => byte.toString(16).padStart(2, "0")).join("");
        return { number, key, opens_in: view.getUint32(21, true) };
    });
}
const same = (one, other) => JSON.stringify(one) === JSON.stringify(other);

async function testPlaces() {
    const world = new World();
    const plain = await relay.default.fetch(new Request("https://relay.example/v1/lobby"), world.env);
    check(plain.status === 426, "no WebSocket");
    for (const path of ["/", "/v1/room/12", "/v1/room/00000000000000zz", "/v1/lobby/x", "/v2/lobby"]) {
        check((await world.open(path)).status === 404, `no place ${path}`);
    }
    // Nothing else about the player goes on to the objects.
    let seen = null;
    const env = { LOBBY: { idFromName: (name) => name, get: () => ({ fetch: (request) => (seen = request) }) } };
    await relay.default.fetch(
        new Request("https://relay.example/v1/lobby", {
            headers: { Upgrade: "websocket", "CF-Connecting-IP": "192.0.2.1", "X-Number": "5", "User-Agent": "x" },
        }),
        env,
    );
    check(same(seen.headers.names, ["upgrade", "x-number"]), "only the needed headers");
}

async function testLobby() {
    const world = new World();
    const first = await world.player("First");
    check(first.response.status === 101 && first.pass.number > 0 && first.pass.key.length === 32, "a pass");
    check(first.pass.opens_in === 0, "open");
    const second = await world.player("Second");
    check(same(second.seen, [{ from: first.pass.number, says: "First" }]), "sees who was there");
    check(same(messagesOf(first), [{ from: second.pass.number, says: "Second" }]), "sees who comes");
    check(first.pass.number !== second.pass.number && first.pass.key !== second.pass.key, "different");
    const third = await world.player();
    second.socket.send(toPlayer(first.pass.number, "hello"));
    check(same(messagesOf(first), [{ from: second.pass.number, says: "hello" }]), "to one player");
    check(messagesOf(third).length === 0 && messagesOf(second).length === 0, "and to nobody else");
    second.socket.send(toPlayer(12345, "nobody"));
    second.socket.send(toAll("Second again"));
    check(same(messagesOf(third), [{ from: second.pass.number, says: "Second again" }]), "a new card");
    messagesOf(first);

    // Asleep between the messages.
    await world.wakeAll();
    first.socket.send(toAll("First again"));
    check(same(messagesOf(second), [{ from: first.pass.number, says: "First again" }]), "after a sleep");
    const messages = world.lobby.messages;
    first.socket.send("ping");
    check(same(messagesOf(first), [{ text: "pong" }]) && world.lobby.messages === messages, "ping");
    const fourth = await world.player();
    check(
        same(
            fourth.seen.map((each) => each.says).sort(),
            ["First again", "Second again"],
        ),
        "the last cards",
    );
    messagesOf(third);

    second.socket.close(1000);
    check(same(messagesOf(first), [{ left: second.pass.number }]), "somebody leaves");
    check(same(messagesOf(third), [{ left: second.pass.number }]), "all learn it");
}

async function testSamePlayer() {
    const world = new World();
    const first = await world.player("First");
    const second = await world.player("Second");
    messagesOf(first);
    messagesOf(second);
    // The line broke, and the relay does not know yet.
    const again = await world.player("Second", second.pass);
    check(again.pass.number === second.pass.number && again.pass.key === second.pass.key, "the same number");
    check(second.socket.closed && same(messagesOf(first), [{ from: second.pass.number, says: "Second" }]), "nobody left");
    // It knew.
    again.socket.close(1000);
    check(same(messagesOf(first), [{ left: second.pass.number }]), "left");
    const back = await world.player("Second", second.pass);
    check(back.pass.number === second.pass.number, "still the same number");
    // Also after the relay slept.
    await world.wakeAll();
    const later_on = await world.player("Second", second.pass);
    check(later_on.pass.number === second.pass.number, "and after a sleep");
    // With a wrong key it is somebody else.
    const thief = await world.player("Thief", { number: first.pass.number, key: "0".repeat(32) });
    check(thief.pass.number !== first.pass.number && !first.socket.closed, "a wrong key");
    for (const number of ["-1", "0", "1.5", "268435455", "x", "1e3"]) {
        const strange = await world.player(null, { number, key: second.pass.key });
        check(strange.response.status === 101 && strange.pass.number !== Number(number), `number ${number}`);
    }
}

async function testNoGoodbye() {
    const world = new World();
    const first = await world.player("First");
    const second = await world.player("Second");
    messagesOf(first);
    for (let i = 0; i < 5; ++i) {
        now += 25000;
        first.socket.send("ping");
        if (i < 2) second.socket.send("ping");
    }
    messagesOf(first);
    const third = await world.player("Third");
    const names = third.seen.map((each) => each.says);
    check(same(names, ["First"]), "a player without pings is gone");
    check(messagesOf(first).some((each) => each.left === second.pass.number), "and the others learn it");
}

async function testBadLobbyMessages() {
    const world = new World();
    const good = await world.player("Good");
    for (const [what, message] of [
        ["text", "hello"],
        ["empty", new Uint8Array(0)],
        ["unknown kind", Uint8Array.of(7, ...card("x"))],
        ["not of the game", Uint8Array.of(1, 1, 2, 3, 4, 5)],
        ["too short", Uint8Array.of(2, 1)],
        ["too long", Uint8Array.of(1, ...card("x".repeat(600)))],
    ]) {
        const bad = await world.player();
        messagesOf(good);
        bad.socket.send(message);
        check(bad.socket.closed && same(messagesOf(good), [{ left: bad.pass.number }]), what);
    }
    const loud = await world.player();
    for (let i = 0; i < 300 && !loud.socket.closed; ++i) loud.socket.send(toAll(`${i}`));
    check(loud.socket.closed && messagesOf(good).length < 80, "too many");
    for (let i = 0; i < 30; ++i) {
        good.socket.send(toAll(`${i}`));
        now += 200;
    }
    check(!good.socket.closed, "not too many");
}

async function testRoom() {
    const world = new World();
    const [first, second, third] = [await world.player("1"), await world.player("2"), await world.player("3")];
    const path = "/v1/room/0123456789abcdef";
    check((await world.open(path)).status === 403, "without a pass");
    check((await world.open(path, { "X-Number": "5", "X-Key": first.pass.key })).status === 403, "a wrong pass");
    const one = { socket: (await world.open(path, headersOf(first.pass))).webSocket };
    const two = { socket: (await world.open(path, headersOf(second.pass))).webSocket };
    check((await world.open(path, headersOf(third.pass))).status === 409, "a third player");
    const texts = (end) => end.socket.received.splice(0).map((each) => new TextDecoder().decode(new Uint8Array(each, 4)));
    for (let i = 0; i < 5; ++i) one.socket.send(matchPacket(`a${i}`));
    two.socket.send(matchPacket("b"));
    check(same(texts(two), ["a0", "a1", "a2", "a3", "a4"]) && same(texts(one), ["b"]), "each to the other");
    // Another room does not hear them.
    const other = (await world.open("/v1/room/0000000000000001", headersOf(third.pass))).webSocket;
    one.socket.send(matchPacket("x"));
    check(other.received.length === 0, "one room each");
    texts(two);

    // The line breaks. Both ways to come back work: over the old one, and after it.
    const again = { socket: (await world.open(path, headersOf(first.pass))).webSocket };
    check(one.socket.closed && !two.socket.closed, "the old line is closed");
    two.socket.send(matchPacket("c"));
    check(same(texts(again), ["c"]), "the new one gets everything");
    again.socket.close(1000);
    two.socket.close(1000);
    const third_time = { socket: (await world.open(path, headersOf(first.pass))).webSocket };
    const two_again = { socket: (await world.open(path, headersOf(second.pass))).webSocket };
    check((await world.open(path, headersOf(third.pass))).status === 409, "still nobody else");
    third_time.socket.send(matchPacket("d"));
    check(same(texts(two_again), ["d"]), "both are back");

    // The runtime restarts the object.
    await world.wakeAll();
    third_time.socket.send(matchPacket("e"));
    check(same(texts(two_again), ["e"]), "after a restart");
    check((await world.open(path, headersOf(third.pass))).status === 409, "a third player after a restart");

    two_again.socket.send("ping");
    check(two_again.socket.received.splice(0)[0] === "pong", "ping");
    for (const [what, message] of [
        ["text", "hello"],
        ["not of the game", Uint8Array.of(1, 2, 3, 4, 5)],
        ["too short", Uint8Array.of(0x54)],
        ["too long", matchPacket("x".repeat(1300))],
    ]) {
        const bad = (await world.open("/v1/room/00000000000000aa", headersOf(third.pass))).webSocket;
        bad.send(message);
        check(bad.closed, what);
    }
}

async function testRoomLimits() {
    const world = new World();
    const [first, second] = [await world.player("1"), await world.player("2")];
    const path = "/v1/room/00000000000000ff";
    const one = (await world.open(path, headersOf(first.pass))).webSocket;
    const two = (await world.open(path, headersOf(second.pass))).webSocket;
    // Ten minutes at full speed, and the lobby counts it.
    const before = world.lobby.stored.get("today")?.requests ?? 0;
    for (let i = 0; i < 600 * 60; ++i) {
        one.send(matchPacket("p"));
        two.send(matchPacket("p"));
        if (i % 60 === 0) {
            now += 1000;
            await later();
        }
    }
    check(!one.closed && !two.closed, "a whole match");
    one.close(1000);
    two.close(1000);
    await settle();
    const used = world.lobby.stored.get("today").requests - before;
    check(used > 3550 && used < 3700, `counted ${used}`);
    check(world.lobby.writes < 100, `${world.lobby.writes} writes`);

    const loud = (await world.open(path, headersOf(first.pass))).webSocket;
    for (let i = 0; i < 5000 && !loud.closed; ++i) loud.send(matchPacket("p"));
    check(loud.closed, "too many");
    const long = (await world.open(path, headersOf(first.pass))).webSocket;
    now += 3.9 * 3600 * 1000;
    long.send(matchPacket("p"));
    check(!long.closed, "a long match");
    now += 0.2 * 3600 * 1000;
    long.send(matchPacket("p"));
    check(long.closed, "too long");
}

async function testUsedUp() {
    now = Date.UTC(2026, 11, 23, 20, 0, 0);
    const world = new World("60");
    const [first, second] = [await world.player("1"), await world.player("2")];
    messagesOf(first);
    messagesOf(second);
    const one = (await world.open("/v1/room/0000000000000001", headersOf(first.pass))).webSocket;
    check(messagesOf(first).length === 0, "still open");
    for (let i = 0; i < 2000; ++i) {
        one.send(matchPacket("p"));
        now += 10;
    }
    await settle();
    const told = messagesOf(first);
    const four_hours = 4 * 3600;
    check(told.length === 1 && told[0].number === first.pass.number && told[0].key === first.pass.key, "all are told");
    check(told[0]?.opens_in > four_hours - 60 && told[0]?.opens_in <= four_hours, `opens in ${told[0]?.opens_in}`);
    check((await world.open("/v1/room/0000000000000002", headersOf(second.pass))).status === 429, "no new match");
    // Who plays goes on, also over a new line.
    check((await world.open("/v1/room/0000000000000001", headersOf(first.pass))).status === 101, "the old one runs");
    const third = await world.player("3");
    check(third.pass.opens_in > 0, "those who come learn it at once");
    await world.wakeAll();
    check((await world.open("/v1/room/0000000000000002", headersOf(second.pass))).status === 429, "also after a sleep");
    now = Date.UTC(2026, 11, 24, 0, 0, 1);
    check((await world.open("/v1/room/0000000000000002", headersOf(second.pass))).status === 101, "the next day");
    const fourth = await world.player("4");
    check(fourth.pass.opens_in === 0, "open again");
}

async function testFull() {
    const world = new World();
    const players = [];
    for (let i = 0; i < 200; ++i) players.push(await world.player(`${i}`));
    check(players.every((player) => player.response.status === 101), "200 players");
    check((await world.open("/v1/lobby")).status === 503, "no more");
    check((await world.player("5", players[5].pass)).response.status === 101, "but one who was there");
    const seen = players[199].seen;
    check(new Set(seen.map((each) => each.from)).size === 199, "each sees all");
}

try {
    await testPlaces();
    await testLobby();
    await testSamePlayer();
    await testNoGoodbye();
    await testBadLobbyMessages();
    await testRoom();
    await testRoomLimits();
    await testUsedUp();
    await testFull();
} catch (error) {
    ++failed;
    lines.push(`stopped: ${error.stack}`);
}
lines.push(`relay.js tests: ${passed} passed, ${failed} failed`);
out.textContent = lines.join("\n");
document.title = failed === 0 ? "passed" : "failed";
