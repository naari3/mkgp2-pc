# Play between distant PCs (room name, STUN, hole punching, relay)

[cabinet_link.md](cabinet_link.md) says how the link between cabinets works
and how its data travels (UDP, one port per cabinet). This page is about the
step before: two to four PCs behind home routers finding a way to each other
without anybody opening a port. Code: `port/platform/triforce/netmeet.c`,
hooks in `netlink.c`; server: `port/server/rendezvous/`.

State 2026-11-12: two copies of the no-graphics build on Linux, each behind
its own emulated NAT router (network namespaces, `iptables MASQUERADE`),
with a local STUN server and the server code under Node, meet by room name,
get cabinet numbers 1 and 2 and connect (`port/server/rendezvous/test/`).
Not checked: Windows (the executable links with the WinHTTP code, it has not
run), the Worker on Cloudflare, Cloudflare's STUN server, real routers,
three and four players, a race played this way.

2026-12-30: a TURN relay for players behind symmetric routers
([below](#the-relay-turn-for-symmetric-routers), `netrelay.c`), checked the
same way with coturn as the relay. Cloudflare's relay is not switched on.

## Using it

Every player sets the same two things and starts the game:

    MKGP2PC_LINK_ROOM=<any text>          the room name, agreed between the players
    MKGP2PC_LINK_SERVER=https://<name>.workers.dev

In the launcher: tab 通信, 合言葉 and 仲介サーバー; PCB ID can stay as it is
(two players with the same number are sorted out by the server) or 自動.
The 通信 choice must not be ひとりで遊ぶ, which switches the link off
(`MKGP2PC_LINK=0`) and with it the room; the checks on this page ran with
アーケード方式 (`MKGP2PC_LINK_MODE=arcade`, link on from the start).
`MKGP2PC_LINK_PEERS` and port forwarding are not needed.

What to look for in the log (`gfx.log` / standard error):

    link: room: this is cabinet 2
    link: room: this cabinet is reached from outside at 203.0.113.12:29565
    link: room: the router keeps one outside port for all destinations; direct connections can work
    link: room: cabinet 1 is at 203.0.113.11:29564

| variable | meaning |
|---|---|
| `MKGP2PC_LINK_ROOM` | room name, any text (sent percent-encoded, UTF-8). Whoever knows it can join, so it is also the password |
| `MKGP2PC_LINK_SERVER` | address of the rendezvous server, `https://...` (or `http://` for tests) |
| `MKGP2PC_LINK_STUN` | `host:port[,host:port]`, default `stun.cloudflare.com:3478,stun.cloudflare.com:53`. The second is only asked to see what kind of router this is |
| `MKGP2PC_LINK_RELAY` | `auto` (default): use a relay only behind a symmetric router; `1` always; `0` never |
| `MKGP2PC_LINK_TURN`, `_TURN_USER`, `_TURN_PASS` | a TURN relay `host:port` and its credentials, instead of the one the rendezvous server hands out |

## Setting up the server (once, by whoever hosts it)

The server is a Cloudflare Worker with one Durable Object class; the free
plan is enough (a player sends one small request every two seconds while
the game runs with a room).

    cd port/server/rendezvous
    npx wrangler login
    npx wrangler deploy

`wrangler deploy` prints the address (`https://mkgp2pc-rendezvous.<account>.workers.dev`);
that is `MKGP2PC_LINK_SERVER` for everybody. `npm test` runs the room logic's
tests, `npm run local` serves the same rooms from Node on 127.0.0.1:8787.

For the relay (optional; see the relay section for what it costs): create a
Cloudflare Realtime TURN key (dashboard, Realtime, TURN), then
`npx wrangler secret put TURN_KEY_ID` and `npx wrangler secret put
TURN_KEY_API_TOKEN` with its id and secret, and deploy again.

## Updating the server (whoever hosts it)

Nothing deploys the Worker by itself: no workflow of this repository
runs `wrangler`, and a merge changes nothing on Cloudflare (the Worker
deployed on 2026-11-12 stayed as it was through every later change of
`port/server/rendezvous`). If the Worker was ever connected to the
repository in Cloudflare's dashboard (Workers & Pages, mkgp2pc-rendezvous,
Settings, Build: "Git repository"), it would deploy on every push to main;
it should say "not connected".

On a PC with Node.js, in a clone of this repository at the main of
2026-12-31 or later (the commit that has this section):

    cd port/server/rendezvous
    npx wrangler login                 (once; opens the browser)
    npx wrangler deployments list      (what is deployed now, to come back to)
    npx wrangler deploy

Then check it (`curl` is in Windows too; the room name is any test name):

    curl "https://mkgp2pc-rendezvous.<account>.workers.dev/v1/room/check-0?token=0123456789abcdef&id=0"
        id 1
    curl "https://mkgp2pc-rendezvous.<account>.workers.dev/v1/room/check-0?token=0123456789abcdef&id=0&ip=192.0.2.1&port=5000"
        bad address: not the one this request came from

(The second one is answered `id 1` instead if the request went over IPv6:
add `-4` to curl.) A game of two players in a room, as before, shows
`link: room: cabinet N is at` on both. To go back:
`npx wrangler rollback` (the version before), or
`npx wrangler rollback <version id>` from the list above.

For the relay too (optional, see the relay section): after the deploy,
`npx wrangler secret put TURN_KEY_ID` and `npx wrangler secret put
TURN_KEY_API_TOKEN` (each takes effect at once; no second deploy). A
relayed player names the relay's address; the Worker takes only the
addresses Cloudflare lists for its TURN service (141.101.90.1,
162.159.207.1; not tried, no TURN key here). If a relayed player's
`gfx.log` says `link: room: bad address: not the one this request came
from`, find the address in its `link: relay: this cabinet is reached
through the relay at A.B.C.D:port` line and add it:
`npx wrangler deploy --var RELAY_ADDRESSES:141.101.90.1,162.159.207.1,A.B.C.D`.

What changed in the 2026-12-31 version (census.md 90): a member may name
only the address its request came from, or a relay's; requests over IPv6
are taken as before, since their address cannot be compared. Older games
send the same requests and are answered the same, unless they named an
address that was not theirs. Cloudflare keeps no logs of the requests
(`[observability] enabled = false`): their addresses carry the room
names, the tokens and the players' addresses.

## How it works

1. **Cabinet number.** At boot (`mkgp2pc_boot_cabinet`) the game asks the
   server for a number: the one of `MKGP2PC_PCB_ID` if nobody in the room
   has it, else the first free one. This request waits (5 s at most).
   In the launcher's network versus (`MKGP2PC_LINK_MODE=network`) the link
   sleeps until a player chooses network versus at the title, and the
   server forgets the number meanwhile; the choice asks again
   (`mkgp2pc_linkflow_begin`), for the number given at boot if it is still
   free. Before 2026-12-30 it took the lowest number it did not hear, which
   behind routers is always 1 (census.md 78).
2. **Own public address.** The cabinet's UDP socket (29564 + number - 1)
   sends a STUN Binding request (RFC 8489) to the STUN server. The answer
   names the address and port the router gave that socket. It is asked
   again every 20 s. A second destination (port 53 of the same server) is
   asked once: if it reports another port, the router numbers every
   destination differently (symmetric NAT) and the log says so.
3. **The others' addresses.** A thread asks the server every two seconds:
   `GET /v1/room/<name>?token=<random>&id=<n>&ip=<a.b.c.d>&port=<p>`. The
   answer is text, `id 2` and one `peer <n> <ip> <port>` per other member.
   A member that has not asked for 15 s is dropped from the room.
4. **Hole punching.** `netlink.c` treats a room member like a cabinet named
   in `MKGP2PC_LINK_PEERS`: it sends it the announcement datagram once a
   second. The first one out makes the own router let that member's
   datagrams in; both sides do it, so after a second or two they pass in
   both directions and the game's connect succeeds. From then on the link
   is exactly the one of cabinet_link.md, directly between the players.
   If a member's datagrams come from another port than the server said,
   that port is used.

With a room, datagrams from addresses that are neither a member's nor
private (this PC, 10/8, 172.16/12, 192.168/16, 169.254/16) are ignored.
Source addresses can be forged; the datagrams are still neither encrypted
nor signed.

Members the server stops listing are left alone: once the players have
each other's addresses, a race does not depend on the server.

Two players behind the same router have the same public address; they are
left to the LAN announcements, as without a room.

## What goes where

- The STUN server sees the player's public address (it has to).
- The rendezvous server sees room name, cabinet number and public address
  and gives them to the members of the same room. It keeps them in memory
  only, for 15 s after the last request.
- With a camera chosen in the launcher (none is by default), the photo the
  game takes of the player goes to every member playing with them, as
  between the arcade's cabinets ([camera.md](camera.md), "Privacy"). The
  servers do not see it, a relay passes it on.
- Every member of a room learns the others' public addresses. That is
  inherent in a direct connection.
- No game data passes through either server.

## When it does not connect

The network entry screen says which of the cases below it is when it can
tell (no answer from the room or STUN server, room full, nobody else in the
room, others listed but none heard; census.md 79).

- **Symmetric NAT** (the log line "gives every destination another outside
  port"): mobile connections, some shared-IPv4 access lines. The other side
  aims at a port that is not the one used towards it. Without a relay it
  works only when the other side's router accepts datagrams from any port
  of an address it has sent to. With a relay, see below.
- **Routers that answer instead of dropping.** Found while testing with
  Linux routers: if the first datagram from the other side arrives before
  this side has sent one, and the router does not silently drop it, the
  router remembers that port pair as taken and gives this side's own
  datagrams another outside port. Home routers normally drop.
- **IPv4 only.** Neither netlink.c nor the room handles IPv6. On access
  lines with shared IPv4 (MAP-E, DS-Lite) the IPv4 side is a NAT at the
  provider or with a restricted port range; how those behave here has not
  been tried. IPv6 between such lines would avoid NAT altogether and is the
  obvious next step.

## The relay (TURN), for symmetric routers

A cabinet whose router turned out symmetric (step 2) asks a TURN server
(RFC 8656; `port/platform/triforce/netrelay.c`) for an address of its own
there, and names that one in the room instead of the one from STUN. The
others need nothing new: they treat it like any member's address, send
their announcements there (which opens their own routers for the
answers), and the server hands their datagrams to the cabinet. The
cabinet sends its own through the server too (one ChannelBind per
destination, then ChannelData frames: 4 bytes more per datagram). Only
the players behind such routers use the relay; a race between two of
them goes through it both ways.

Where the relay comes from, first found wins:

    MKGP2PC_LINK_TURN=host:port      a TURN server named by hand, with
    MKGP2PC_LINK_TURN_USER=<name>    its long-term credentials
    MKGP2PC_LINK_TURN_PASS=<text>
    the rendezvous server            asked with `&relay=1`, it answers
                                     `turn <host> <port> <user> <pass>`
                                     when it has a relay to hand out

`MKGP2PC_LINK_RELAY=auto` (default) uses the relay only behind a
symmetric router, `1` always (some firewalls block hole punching
outright), `0` never.

The Worker hands out Cloudflare's relay (Cloudflare Realtime TURN) only
when it has the secrets `TURN_KEY_ID` and `TURN_KEY_API_TOKEN` of a TURN
key; it then generates one set of credentials per room (valid 24 h,
renewed after 12 h). Without them, as deployed now, it never answers a
`turn` line and nothing changes. Setting up a TURN key and putting the
secrets on the Worker is the owner's decision: Cloudflare counts the data
it sends to the players (1000 GB a month free, then $0.05 per GB). Anybody
who knows the server's address can get the credentials, as anybody can
join a room; the usage shows in Cloudflare's TURN analytics under the
identifier `mkgp2pc`.

How much passes: a two-player race at 60 frames a second, measured on the
link (`MKGP2PC_TRACE_LINK`, sync_smoke versus with `MKGP2PC_HZ=60`), is
about 22 KB/s from the host and 5 KB/s from a client, 120 datagrams a
second each way; with UDP and relay headers about 26 and 9 KB/s. A relayed
player is therefore sent at most about 100 MB an hour of racing (less in
the menus, about 1.5 KB/s).

Logs: `relay: asking ... for an address`, `relay: this cabinet is reached
through the relay at A:P`, `relay: datagrams to A:P go through the relay`;
`relay: refused (error 401, the credentials)` and `no answer from the
relay server` when it does not work (tried again every 30 s).

## The test rig

`port/server/rendezvous/test/net.sh` (root, needs `iproute2` and `iptables`)
builds this out of network namespaces:

    inet (203.0.113.1: STUN, rendezvous, TURN) -- r1 (203.0.113.11) -- h1 (192.168.1.2)
                                            \_ r2 (203.0.113.12) -- h2 (192.168.2.2)

`HOMES=3` or `HOMES=4` adds r3/h3 and r4/h4 (203.0.113.13, .14).
`NAT1=random` ... `NAT4=random` makes that router a symmetric one.
`test/run.sh SECONDS` (with `ISO=`) starts the servers and one copy in h1
and h2. `TURN=1` also runs coturn's `turnserver` (`apt install coturn`) on
203.0.113.1:3479 and has the rendezvous server (`src/local.js`, from
`MKGP2PC_TEST_TURN`) hand it out as the Worker would hand out Cloudflare's.
`test/homes.py N` (with `ISO=`, needs socat and coturn) plays games in a
row with one copy in each of h1..hN, set up as the launcher's network
versus with a room name, the relay running: entry, race on the automatic
driver, results, attract loop, and the next game (census.md 82).
`test/stranger.py` (with `ISO=`, `HOMES=3` or more) puts one copy alone in
a room in h1 and sends it, from h3 outside the room, every kind of datagram
for every cabinet; it passes when the copy takes none of them in
(census.md 88).
Results 2026-11-12, relay rows 2026-12-30:

| routers | result |
|---|---|
| both keep ports | numbers 1 and 2 given, addresses exchanged, connected, 2 connections, round trip 1-2 ms |
| both keep ports, both players ask for number 1 | the second is told "taken" and becomes 2; connected |
| r2 symmetric | noticed and logged on h2; no connection (r1 is port-restricted) |
| r2 symmetric, `TURN=1` | h2 gets a relayed address, h1 aims at it; connected both ways |
| both symmetric, `TURN=1` | both get relayed addresses; connected through the relay both ways, 6 minutes without a break (allocation refreshed at 5 min, channels every 2 min) |
| no room, two copies on one PC | found by announcements as before |
| `homes.py`: three and four homes, 2 and 4 symmetric (relayed), the others direct (2026-12-31) | before: the first game linked, in the second every relayed copy stayed out (the relay answered 437 to every new allocation, asked for every frame); now three games in a row with three players, and two with four over 80 ms round trip, 40 ms jitter and 2 % loss (census.md 82) |
| `stranger.py`: a copy alone in a room, h3 not in it (2026-12-31) | 920 datagrams of every kind for every cabinet: none taken in, 880 counted as not understood, the 40 STUN answers ignored (census.md 88) |
| launcher's network versus (2026-12-30), both keep ports | before: both took cabinet 1, the server said "taken", nobody met, each raced alone; now numbers 1 and 2, one race of two karts, also with 50 ms, 60 ms jitter and 3 % loss and with the second player starting 50 s later |
