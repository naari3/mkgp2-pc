// The same rooms under plain Node, for tests without Cloudflare:
//   node port/server/rendezvous/src/local.js [port [address]]     (default 8787 127.0.0.1)
import http from "node:http";
import { RoomState, relayAddressesOf, relayOf, roomOf } from "./room.js";

// MKGP2PC_TEST_TURN="host port user pass": a relay to hand out (test/run.sh TURN=1).
// MKGP2PC_TEST_RELAY_ADDRESSES: the addresses it gives out (default: its host).
const relay = relayOf(process.env.MKGP2PC_TEST_TURN);
const relayAddresses = relayAddressesOf(process.env.MKGP2PC_TEST_RELAY_ADDRESSES, relay);
const MAX_ROOMS = 10000;

const rooms = new Map();
const port = Number(process.argv[2] || 8787);
const host = process.argv[3] || "127.0.0.1";
http
  .createServer((req, res) => {
    let url;
    try {
      url = new URL(req.url, "http://localhost"); // "//x" is not a path but a host: the server went down on it
    } catch {
      res.writeHead(404).end("mkgp2-pc rendezvous\n");
      return;
    }
    const name = roomOf(url.pathname);
    if (req.method !== "GET" || name === null) {
      res.writeHead(404).end("mkgp2-pc rendezvous\n");
      return;
    }
    const now = Date.now();
    if (!rooms.has(name)) {
      if (rooms.size >= MAX_ROOMS) {
        for (const [n, r] of rooms) { // rooms whose members all went silent
          r.sweep(now);
          if (r.empty) {
            rooms.delete(n);
          }
        }
      }
      if (rooms.size >= MAX_ROOMS) {
        res.writeHead(503, { "content-type": "text/plain; charset=utf-8" }).end("busy\n");
        return;
      }
      rooms.set(name, new RoomState());
    }
    const room = rooms.get(name);
    const answer = room.handle(url.searchParams, now, relay, req.socket.remoteAddress || "", relayAddresses);
    if (room.empty) {
      rooms.delete(name);
    }
    res.writeHead(answer.status, { "content-type": "text/plain; charset=utf-8" }).end(answer.text);
  })
  .listen(port, host, () => console.log(`rendezvous on http://${host}:${port}`));
