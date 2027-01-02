// node --test port/server/rendezvous/src/room.test.js
import test from "node:test";
import assert from "node:assert/strict";
import { RoomState, plainIpv4, relayAddressesOf, relayFromIceServers, relayFromSecret, relayOf, roomOf, STALE_MS } from "./room.js";

const q = (o) => new URLSearchParams(o);

test("numbers are given in order and kept", () => {
  const r = new RoomState();
  assert.equal(r.handle(q({ token: "aaaaaaaa" }), 0).text, "id 1\n");
  assert.equal(r.handle(q({ token: "bbbbbbbb" }), 10).text, "id 2\n");
  assert.equal(r.handle(q({ token: "aaaaaaaa" }), 20).text, "id 1\n");
});

test("addresses reach the others only", () => {
  const r = new RoomState();
  r.handle(q({ token: "aaaaaaaa", id: "1", ip: "203.0.113.5", port: "29564" }), 0);
  assert.equal(r.handle(q({ token: "bbbbbbbb", id: "2", ip: "198.51.100.7", port: "40001" }), 10).text,
    "id 2\npeer 1 203.0.113.5 29564\n");
  assert.equal(r.handle(q({ token: "aaaaaaaa", id: "1", ip: "203.0.113.5", port: "29564" }), 20).text,
    "id 1\npeer 2 198.51.100.7 40001\n");
});

test("a wanted number that is held is refused, a free one is given", () => {
  const r = new RoomState();
  r.handle(q({ token: "aaaaaaaa", id: "3" }), 0);
  const a = r.handle(q({ token: "bbbbbbbb", id: "3" }), 10);
  assert.equal(a.status, 409);
  assert.equal(a.text, "taken 3\n");
  assert.equal(r.handle(q({ token: "bbbbbbbb" }), 20).text, "id 1\n");
});

test("the fifth is told the room is full; silent members leave", () => {
  const r = new RoomState();
  for (const t of ["aaaaaaaa", "bbbbbbbb", "cccccccc", "dddddddd"]) {
    r.handle(q({ token: t }), 0);
  }
  assert.equal(r.handle(q({ token: "eeeeeeee" }), 10).text, "full\n");
  assert.equal(r.handle(q({ token: "eeeeeeee" }), STALE_MS + 1).text, "id 1\n");
});

test("bad input", () => {
  const r = new RoomState();
  assert.equal(r.handle(q({ token: "x" }), 0).status, 400);
  assert.equal(r.handle(q({ token: "aaaaaaaa", id: "5" }), 0).status, 400);
  assert.equal(r.handle(q({ token: "aaaaaaaa", ip: "1.2.3", port: "5" }), 0).status, 400);
  assert.equal(r.handle(q({ token: "aaaaaaaa", ip: "1.2.3.4", port: "0" }), 0).status, 400);
  assert.equal(roomOf("/v1/room/%E3%81%82abc"), "%E3%81%82abc");
  assert.equal(roomOf("/v1/room/a/b"), null);
});

test("a relay is named only to a member that asks", () => {
  const r = new RoomState();
  const relay = relayOf("turn.example 3478 user pass");
  assert.equal(r.handle(q({ token: "aaaaaaaa" }), 0, relay).text, "id 1\n");
  assert.equal(r.handle(q({ token: "aaaaaaaa", relay: "1" }), 0, relay).text, "id 1\nturn turn.example 3478 user pass\n");
  assert.equal(r.handle(q({ token: "aaaaaaaa", relay: "1" }), 0, null).text, "id 1\n");
  assert.equal(relayOf(""), null);
  assert.deepEqual(
    relayFromIceServers({
      iceServers: [
        { urls: ["stun:stun.cloudflare.com:3478"] },
        {
          urls: ["turn:turn.cloudflare.com:3478?transport=tcp", "turn:turn.cloudflare.com:3478?transport=udp"],
          username: "u",
          credential: "c",
        },
      ],
    }),
    { host: "turn.cloudflare.com", port: 3478, user: "u", pass: "c" },
  );
  assert.equal(relayFromIceServers({ iceServers: [{ urls: "turns:turn.cloudflare.com:5349?transport=tcp" }] }), null);
});

test("a member names only its own address", () => {
  const r = new RoomState();
  const a = q({ token: "aaaaaaaa", id: "1", ip: "203.0.113.5", port: "29564" });
  assert.equal(r.handle(a, 0, null, "198.51.100.7").status, 403);
  assert.equal(r.handle(a, 0, null, "198.51.100.7").text, "bad address: not the one this request came from\n");
  assert.equal(r.handle(a, 0, null, "203.0.113.5").text, "id 1\n");
  assert.equal(r.handle(a, 0, null, "::ffff:203.0.113.5").text, "id 1\n");
  // the same router: both have the same outside address, other ports
  const b = q({ token: "bbbbbbbb", id: "2", ip: "203.0.113.5", port: "40001" });
  assert.equal(r.handle(b, 10, null, "203.0.113.5").text, "id 2\npeer 1 203.0.113.5 29564\n");
  // over IPv6 the address cannot be compared: taken as before
  const c = q({ token: "cccccccc", id: "3", ip: "192.0.2.9", port: "50000" });
  assert.equal(r.handle(c, 20, null, "2001:db8::1").status, 200);
  // not known (old callers): as before
  assert.equal(r.handle(q({ token: "dddddddd", id: "4", ip: "192.0.2.10", port: "1" }), 30).status, 200);
  // leading zeros are the same address
  assert.equal(r.handle(q({ token: "aaaaaaaa", id: "1", ip: "203.0.113.05", port: "29564" }), 40, null, "203.0.113.5").text.split("\n")[0], "id 1");
});

test("a relayed member names an address of the relay", () => {
  const r = new RoomState();
  const relay = relayOf("203.0.113.1 3479 user pass");
  const relayAt = relayAddressesOf("", relay);
  assert.deepEqual(relayAt, ["203.0.113.1"]);
  const ask = (o) => r.handle(q(o), 0, relay, "198.51.100.7", relayAt);
  assert.equal(ask({ token: "aaaaaaaa", id: "1", ip: "203.0.113.1", port: "49152", relay: "1" }).status, 200);
  assert.equal(ask({ token: "aaaaaaaa", id: "1", ip: "203.0.113.1", port: "49152" }).status, 403);
  assert.equal(ask({ token: "aaaaaaaa", id: "1", ip: "203.0.113.9", port: "49152", relay: "1" }).status, 403);
  assert.deepEqual(relayAddressesOf("141.101.90.1, 162.159.207.1"), ["141.101.90.1", "162.159.207.1"]);
  assert.deepEqual(relayAddressesOf("", relayOf("turn.example 3478 u p")), []);
  assert.equal(plainIpv4("::ffff:10.0.0.1"), "10.0.0.1");
  assert.equal(plainIpv4("2001:db8::1"), "");
});

test("an empty room is empty after its members went silent", () => {
  const r = new RoomState();
  r.handle(q({ token: "aaaaaaaa" }), 0);
  r.sweep(STALE_MS + 1);
  assert.equal(r.empty, true);
});

test("credentials for a TURN server of one's own end at the given time and do not show the secret", async () => {
  // HMAC-SHA1("not-a-real-secret", "1798934400:mkgp2pc"), base64, worked out by Python's hmac module
  const r = await relayFromSecret("turn.example.net:3479", "not-a-real-secret", 1798848000000, 86400);
  assert.deepEqual(r, { host: "turn.example.net", port: 3479, user: "1798934400:mkgp2pc", pass: "jW1YWeEPfoX56zo1WKcKFNa/hrU=" });
  assert.equal((await relayFromSecret("203.0.113.1", "s", 0, 60)).port, 3478);
  assert.equal(await relayFromSecret("", "s", 0, 60), null);
  assert.equal(await relayFromSecret("turn.example.net", "", 0, 60), null);
  assert.equal(await relayFromSecret("a b:1", "s", 0, 60), null);
  assert.equal(await relayFromSecret("host:70000", "s", 0, 60), null);
  const text = new RoomState().handle(q({ token: "aaaaaaaa", relay: "1" }), 0, r).text;
  assert.ok(!text.includes("not-a-real-secret"));
  assert.match(text, /^turn turn\.example\.net 3479 1798934400:mkgp2pc \S+$/m);
});
