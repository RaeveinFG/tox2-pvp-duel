// Checks a relay that is running, on this PC or online: node check.mjs ws://127.0.0.1:48000
// It behaves like a few copies of the game that meet in the lobby and in a room, and like some that break the rules.

import http from "node:http";
import https from "node:https";

const relay = process.argv[2]?.replace(/\/$/, "");
if (!relay) {
    console.log("usage: node check.mjs ws://HOST:PORT or wss://HOST");
    process.exit(2);
}

let passed = 0;
let failed = 0;
function check(ok, what) {
    if (ok) {
        ++passed;
    } else {
        ++failed;
        console.log(`FAILED ${what}`);
    }
}

const wait = (ms) => new Promise((done) => setTimeout(done, ms));

// The status the relay answers with, before any WebSocket is there.
function statusOf(path, headers) {
    const url = new URL(relay.replace(/^ws/, "http") + path);
    return new Promise((done, fail) => {
        const request = (url.protocol === "https:" ? https : http).request(url, { headers });
        request.on("upgrade", (response, socket) => {
            socket.destroy();
            done(response.statusCode);
        });
        request.on("response", (response) => {
            response.resume();
            done(response.statusCode);
        });
        request.on("error", fail);
        request.end();
    });
}

const kUpgrade = {
    Connection: "Upgrade",
    Upgrade: "websocket",
    "Sec-WebSocket-Version": "13",
    "Sec-WebSocket-Key": Buffer.from("0123456789abcdef").toString("base64"),
};

class Player {
    received = [];
    closed = false;

    static async open(path, headers = {}) {
        const player = new Player();
        player.socket = new WebSocket(relay + path, { headers });
        player.socket.binaryType = "arraybuffer";
        await new Promise((done, fail) => {
            player.socket.onopen = done;
            player.socket.onerror = () => fail(new Error(`no connection to ${path}`));
            // Listens from the start: the lobby's first message can come together with the answer.
            player.socket.onmessage = ({ data }) => player.received.push(typeof data === "string" ? data : Buffer.from(data));
        });
        player.socket.onclose = () => (player.closed = true);
        player.socket.onerror = () => {};
        return player;
    }
    async lobbyPass() {
        await this.until(() => this.received.length > 0);
        const first = this.received.shift();
        check(first?.length === 25 && first[0] === 3, "the first message is the player's number and key");
        this.number = first.readUInt32LE(1);
        this.key = first.subarray(5, 21).toString("hex");
        this.opens_in = first.readUInt32LE(21);
        return this;
    }
    pass() {
        return { "X-Number": String(this.number), "X-Key": this.key };
    }
    send(bytes) {
        this.socket.send(bytes);
    }
    async until(done, ms = 5000) {
        for (const end = Date.now() + ms; !done() && Date.now() < end; ) await wait(5);
        return done();
    }
    async got(bytes) {
        const at = () => this.received.findIndex((each) => Buffer.isBuffer(each) && each.equals(bytes));
        await this.until(() => at() >= 0);
        const index = at();
        if (index >= 0) this.received.splice(index, 1);
        return index >= 0;
    }
    close() {
        this.socket.close();
    }
}

const enterLobby = async (headers) => (await Player.open("/v1/lobby", headers)).lobbyPass();
const lobbyPacket = (text) => Buffer.concat([Buffer.from("T2VP"), Buffer.from(text)]);
const matchPacket = (text, size = 60) => Buffer.concat([Buffer.from("T2VN"), Buffer.from(text.padEnd(size, "."))]);
const toAll = (packet) => Buffer.concat([Buffer.from([1]), packet]);
function toOne(number, packet) {
    const head = Buffer.alloc(5);
    head[0] = 2;
    head.writeUInt32LE(number, 1);
    return Buffer.concat([head, packet]);
}
function from(number, packet) {
    const head = Buffer.alloc(5);
    head[0] = packet ? 1 : 2;
    head.writeUInt32LE(number, 1);
    return packet ? Buffer.concat([head, packet]) : head;
}
const roomPath = () => `/v1/room/${Buffer.from(crypto.getRandomValues(new Uint8Array(8))).toString("hex")}`;

// Other people can be online while this runs, so only messages from these players count.
async function lobby() {
    const a = await enterLobby();
    const b = await enterLobby();
    check(a.number !== b.number && a.key !== b.key, "two players have their own numbers");
    check(a.opens_in === 0, "matches are open");
    a.send(toAll(lobbyPacket("card of a")));
    check(await b.got(from(a.number, lobbyPacket("card of a"))), "a card goes to those who are there");
    const c = await enterLobby();
    check(await c.got(from(a.number, lobbyPacket("card of a"))), "and to those who come later");
    b.send(toOne(a.number, lobbyPacket("question")));
    check(await a.got(from(b.number, lobbyPacket("question"))), "a message to one player arrives");
    await wait(300);
    check(!c.received.some((each) => each.includes("question")), "and nobody else gets it");
    a.send("ping");
    check(await a.until(() => a.received.includes("pong")), "a ping is answered");

    const again = await enterLobby(a.pass());
    check(again.number === a.number, "a broken line comes back with its number");
    check(await a.until(() => a.closed), "and the old line is closed");
    const wrong = await enterLobby({ "X-Number": String(b.number), "X-Key": "0".repeat(32) });
    check(wrong.number !== b.number, "a number without its key is not given away");
    wrong.close();
    again.close();
    check(await b.got(from(a.number)), "the others hear that a player left");
    return [b, c];
}

async function room(a, b) {
    const path = roomPath();
    const first = await Player.open(path, a.pass());
    const second = await Player.open(path, b.pass());
    first.send(matchPacket("from the first"));
    second.send(matchPacket("from the second", 1200));
    check(await second.got(matchPacket("from the first")), "a packet arrives as it was sent");
    check(await first.got(matchPacket("from the second", 1200)), "also a large one, the other way");
    const third = await enterLobby();
    check((await statusOf(path, { ...kUpgrade, ...third.pass() })) === 409, "a third player is refused");
    check((await statusOf(path, { ...kUpgrade, ...third.pass(), "X-Key": "1".repeat(32) })) === 403, "a wrong key too");
    check((await statusOf(path, kUpgrade)) === 403, "and one without a key");
    third.close();
    first.close();
    const back = await Player.open(path, a.pass());
    back.send(matchPacket("back again"));
    check(await second.got(matchPacket("back again")), "a player comes back after the line broke");

    // As much as a match sends, both ways.
    const sent = new Map();
    const times = [];
    for (const [to, answers] of [[second, false], [back, true]]) {
        to.socket.onmessage = ({ data }) => {
            const packet = Buffer.from(data);
            if (!answers) second.send(packet);
            else times.push(performance.now() - sent.get(packet.readUInt32LE(4)));
        };
    }
    const kPackets = 300;
    for (let i = 0; i < kPackets; ++i) {
        const packet = matchPacket("", 80);
        packet.writeUInt32LE(i, 4);
        sent.set(i, performance.now());
        back.send(packet);
        await wait(1000 / 60);
    }
    await back.until(() => times.length === kPackets);
    times.sort((x, y) => x - y);
    check(times.length === kPackets, "every packet of a match arrives");
    const at = (share) => times[Math.floor((times.length - 1) * share)]?.toFixed(1);
    console.log(`there and back: half within ${at(0.5)} ms, 99 % within ${at(0.99)} ms, the slowest ${at(1)} ms`);
    back.close();
    second.close();
}

async function rules() {
    const breaks = async (what, open, ...messages) => {
        const player = await open();
        for (const message of messages) player.send(message);
        check(await player.until(() => player.closed), what);
        player.close();
    };
    const guest = await enterLobby();
    const inRoom = () => Player.open(roomPath(), guest.pass());
    await breaks("text is refused in the lobby", enterLobby, "hello");
    await breaks("a packet that is not the game's too", enterLobby, toAll(Buffer.from("GET / HTTP/1.1")));
    await breaks("and one that is too large", enterLobby, toAll(lobbyPacket("x".repeat(520))));
    await breaks("and too many at once", enterLobby, ...Array(61).fill(toOne(1, lobbyPacket("flood"))));
    await breaks("text is refused in a room", inRoom, "hello");
    await breaks("a packet that is not a match's too", inRoom, lobbyPacket("lobby packet"));
    await breaks("and one that is too large", inRoom, matchPacket("", 1300));
    await breaks("and too many at once", inRoom, ...Array(2001).fill(matchPacket("", 8)));
    guest.close();
    check((await statusOf("/v1/lobby", {})) === 426, "a browser gets nothing");
    check((await statusOf("/", kUpgrade)) === 404, "there is nothing else");
    check((await statusOf("/v1/room/123", kUpgrade)) === 404, "a room has a full number");
}

const players = await lobby();
await room(...players);
await rules();
for (const player of players) player.close();
await wait(200);
console.log(`relay check: ${passed} passed, ${failed} failed`);
process.exit(failed === 0 ? 0 : 1);
