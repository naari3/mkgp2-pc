// node --test src/worker.test.js: the Worker's own part (index.js), with
// "cloudflare:workers" stood in for and Cloudflare's TURN API faked. No
// request leaves this computer.
import test from "node:test";
import assert from "node:assert/strict";
import { register } from "node:module";

register("data:text/javascript," + encodeURIComponent(`
export async function resolve(specifier, context, next) {
  if (specifier === "cloudflare:workers") {
    return { url: "data:text/javascript,export class DurableObject { constructor(ctx, env) { this.ctx = ctx; this.env = env; } }", shortCircuit: true };
  }
  return next(specifier, context);
}`));
const { Room } = await import("./index.js");

const ask = (room, query, from = "203.0.113.5") =>
  room.fetch(new Request(`https://x.example/v1/room/r?${query}`, { headers: { "CF-Connecting-IP": from } })).then((r) => r.text());

test("without TURN settings no relay is handed out", async () => {
  const room = new Room({}, {});
  assert.equal(await ask(room, "token=aaaaaaaa&relay=1"), "id 1\n");
});

test("one's own TURN server: credentials from the secret, the same for the room, the secret not in the answer", async () => {
  const env = { TURN_SERVER: "203.0.113.9:3479", TURN_SECRET: "not-a-real-secret" };
  const room = new Room({}, env);
  const before = Math.floor(Date.now() / 1000);
  const a = await ask(room, "token=aaaaaaaa&relay=1");
  const m = /^turn 203\.0\.113\.9 3479 (\d+):mkgp2pc (\S+)$/m.exec(a);
  assert.ok(m, a);
  const ends = Number(m[1]);
  assert.ok(ends >= before + 86400 && ends <= before + 86402);
  assert.ok(!a.includes(env.TURN_SECRET));
  const b = await ask(room, "token=bbbbbbbb&relay=1", "198.51.100.7");
  assert.ok(b.includes(`${m[1]}:mkgp2pc ${m[2]}`));
  // a relayed member names the relay's address: allowed, it is the server's own
  assert.match(await ask(room, "token=aaaaaaaa&id=1&ip=203.0.113.9&port=50000&relay=1"), /^id 1$/m);
  assert.match(await ask(room, "token=aaaaaaaa&id=1&ip=192.0.2.1&port=50000&relay=1"), /^bad address/);
  assert.equal(await ask(room, "token=cccccccc"), "id 3\npeer 1 203.0.113.9 50000\n");
});

test("Cloudflare's TURN: asked once for the room, with the key", async () => {
  const calls = [];
  const saved = globalThis.fetch;
  globalThis.fetch = async (url, init) => {
    calls.push({ url: String(url), auth: init.headers.Authorization });
    return new Response(JSON.stringify({ iceServers: [{ urls: ["turn:turn.cloudflare.com:3478?transport=udp"], username: "u1", credential: "p1" }] }));
  };
  try {
    const room = new Room({}, { TURN_KEY_ID: "kid", TURN_KEY_API_TOKEN: "tok" });
    assert.match(await ask(room, "token=aaaaaaaa&relay=1"), /^turn turn\.cloudflare\.com 3478 u1 p1$/m);
    assert.match(await ask(room, "token=bbbbbbbb&relay=1"), /^turn turn\.cloudflare\.com 3478 u1 p1$/m);
    assert.equal(calls.length, 1);
    assert.ok(calls[0].url.includes("/turn/keys/kid/"));
    assert.equal(calls[0].auth, "Bearer tok");
  } finally {
    globalThis.fetch = saved;
  }
});
