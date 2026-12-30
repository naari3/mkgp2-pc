// Rendezvous server of the mkgp2-pc cabinet link, as a Cloudflare Worker.
// It only tells the members of a room each other's public UDP address
// (docs/port/internet_play.md); no game data passes through it.
//
//   GET /v1/room/<name>?token=<hex>&id=<0-4>[&ip=<a.b.c.d>&port=<n>][&relay=1]
//
// relay=1 comes from a member behind a symmetric router. With the secrets
// TURN_KEY_ID and TURN_KEY_API_TOKEN set (a Cloudflare Realtime TURN key:
// `wrangler secret put TURN_KEY_ID` ...), the answer then names
// Cloudflare's TURN relay with credentials that last a day; the game
// datagrams of that member pass through it. Without them nothing changes.
//
// One Durable Object per room name keeps the members in memory. When
// Cloudflare unloads an idle object the room is empty anyway; members that
// are still there name their number again with the next request.
import { DurableObject } from "cloudflare:workers";
import { RoomState, relayFromIceServers, roomOf } from "./room.js";

const HEADERS = { "content-type": "text/plain; charset=utf-8", "cache-control": "no-store" };
const RELAY_TTL_S = 86400;
const RELAY_RENEW_MS = 12 * 3600 * 1000; /* so that handed-out credentials last 12 h at least */

export class Room extends DurableObject {
  constructor(ctx, env) {
    super(ctx, env);
    this.state = new RoomState();
    this.env = env;
    this.relay = null; // {relay, at}: one set of credentials for the room
  }

  async relayFor(now) {
    const env = this.env;
    if (!env.TURN_KEY_ID || !env.TURN_KEY_API_TOKEN) {
      return null;
    }
    if (this.relay === null || now - this.relay.at > RELAY_RENEW_MS) {
      const response = await fetch(`https://rtc.live.cloudflare.com/v1/turn/keys/${env.TURN_KEY_ID}/credentials/generate-ice-servers`, {
        method: "POST",
        headers: { Authorization: `Bearer ${env.TURN_KEY_API_TOKEN}`, "Content-Type": "application/json" },
        body: JSON.stringify({ ttl: RELAY_TTL_S, customIdentifier: "mkgp2pc" }),
      });
      const relay = response.ok ? relayFromIceServers(await response.json()) : null;
      if (relay === null) {
        return this.relay !== null ? this.relay.relay : null;
      }
      this.relay = { relay, at: now };
    }
    return this.relay.relay;
  }

  async fetch(request) {
    const query = new URL(request.url).searchParams;
    const now = Date.now();
    const relay = query.get("relay") === "1" ? await this.relayFor(now) : null;
    const answer = this.state.handle(query, now, relay);
    return new Response(answer.text, { status: answer.status, headers: HEADERS });
  }
}

export default {
  async fetch(request, env) {
    const url = new URL(request.url);
    const room = roomOf(url.pathname);
    if (request.method !== "GET" || room === null) {
      return new Response("mkgp2-pc rendezvous\n", { status: room === null ? 404 : 405, headers: HEADERS });
    }
    return env.ROOMS.get(env.ROOMS.idFromName(room)).fetch(request);
  },
};
