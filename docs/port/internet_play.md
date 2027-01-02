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
([below](#the-relay-turn-when-direct-does-not-get-through), `netrelay.c`), checked the
same way with coturn as the relay. Cloudflare's relay is not switched on.
2027-01-02: the relay also when nothing comes from a member of the room
(a firewall), a relay of one's own (coturn) handed out by the Worker with
credentials that end after a day, a relay in the launcher's file, and
[the steps after choosing](#after-the-choice-the-steps) between the two.

## Using it

Every player sets the same two things and starts the game:

    MKGP2PC_LINK_ROOM=<any text>          the room name, agreed between the players
    MKGP2PC_LINK_SERVER=https://<name>.workers.dev

In the launcher: tab 通信, 合言葉 and 仲介サーバー; PCB ID can stay as it is
(two players with the same number are sorted out by the server) or 自動.
The 通信 choice must not be ひとりで遊ぶ, which switches the link off
(`MKGP2PC_LINK=0`) and with it the room. 通信対戦 (`network`) is what a
player picks: the copy asks the room for its number again when the coin
takes it to the entry screen (PR 211, `test/homes.py` plays it through
routers and a relay). The early checks on this page ran with アーケード方式
(`MKGP2PC_LINK_MODE=arcade`, link on from the start), which works too.
`MKGP2PC_LINK_PEERS` and port forwarding are not needed. The player's guide
in the game's folder (`port/gfx/package/README.txt`, "通信対戦") says the
same in Japanese.

Walked through on 2027-01-02 as the guide says, under Wine on Linux: two
settings programs in one fresh folder, 通信対戦, one 合言葉, a server of
`npm run local`, a coin in each window: both came to one entry screen
("現在の参加者 2人"), one press took both into the card question. On one
PC the copies meet through the LAN announcements whatever the room says,
and the log says `cannot find the STUN server` when the PC reaches no
STUN server (the cloud); between homes that STUN answer is needed.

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
| `MKGP2PC_LINK_RELAY` | `auto` (default): use a relay only when direct does not get through (a symmetric router, or nothing from a member of the room in 12 s); `1` always; `0` never. Launcher file: `relay=` |
| `MKGP2PC_LINK_TURN`, `_TURN_USER`, `_TURN_PASS` | a TURN relay `host:port` and its credentials, instead of the one the rendezvous server hands out. Launcher file: `turn=`, `turn_user=`, `turn_pass=` (in `[settings]` of `mkgp2-pc.ini`, no field in the window) |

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

## The relay (TURN), when direct does not get through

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

`MKGP2PC_LINK_RELAY=auto` (default) uses the relay only when direct does
not get through: behind a symmetric router, or when a member of the room
has sent nothing in 12 s since its address came (a firewall that drops
datagrams it did not ask for; every member sends an announcement a
second). The log says `relay: nothing came from cabinet N at A:P in 12 s;
this cabinet asks for the relay`. The other side usually notices the same
a moment later and asks too; the two then talk relay to relay. `1` uses
the relay always, `0` never. When neither the settings nor the server
name a relay, nothing changes: the cabinet keeps trying direct, as before
(since 2027-01-02, census.md 133).

A relay named in the settings is asked with `&relay=1` too, so that the
rendezvous server lets the cabinet name the relay's address; the server
allows only the relay addresses it knows (`RELAY_ADDRESSES`, see below),
otherwise the log says `room: bad address: not the one this request came
from`.

The Worker hands out a relay in one of two ways, and none without
settings. With the var `TURN_SERVER` (`host:port` of one's own coturn) and
the secret `TURN_SECRET` (that coturn's `static-auth-secret`) it makes the
credentials itself, in the way coturn's `use-auth-secret` checks them: the
user name is the time they end and `:mkgp2pc`, the password the base64 of
HMAC-SHA1 over the user name with the secret. They end after a day; the
secret never leaves the Worker; `src/worker.test.js` checks this without
Cloudflare. That one wins when both kinds are set. Cloudflare's relay
(Cloudflare Realtime TURN) it hands out only when it has the secrets `TURN_KEY_ID` and `TURN_KEY_API_TOKEN` of a TURN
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

## How much delay a race stands

A relay makes the way between players longer. How a race plays with a
longer way, measured on 2027-01-02 with `port/tools/link_conditions.py` (Linux, no-graphics
copies on one computer, the delay, jitter and loss added inside each copy
on every datagram, both ways; census.md 136). One whole race each, on the
automatic driver with the item button pressed over and over.

| round trip, jitter, loss | copies | race finished, all agree | race speed: seconds under 0.95 (worst second) | item button on a client (host) | the host waited for a client | round trip seen |
|---|---|---|---|---|---|---|
| 0 ms | 2 | yes | 0 (0.98) | 66 ms (17) | 3 times | 3 ms |
| 0 ms | 4 | yes | 0 (0.98) | 72-81 ms (17) | 10 | 5 ms |
| 50 ms, 10, 1 % | 2 | yes | 0 (0.98) | 162 ms (16) | 23 | 62 ms |
| 50 ms, 10, 1 % | 4 | yes | 0 (0.97) | 154-158 ms (16) | 49 | 64 ms |
| 100 ms, 20, 2 % | 2 | yes | 0 (0.97) | 223 ms (17) | 26 | 122 ms |
| 100 ms, 20, 2 % | 4 | yes | 0 (0.95) | 217-222 ms (17) | 38 | 123 ms |
| 200 ms, 40, 3 % | 2 | yes | 1-2 (0.74) | 355 ms (17) | 39 | 242 ms |
| 200 ms, 40, 3 % | 4 | yes | 0 (0.97) | 346-351 ms (17) | 45 | 249 ms |
| 300 ms, 60, 5 % | 2 | yes | 0 (0.97) | 463 ms (16) | 38 | 369 ms |
| 300 ms, 60, 5 % | 4 | yes, but slowed | 9-17 (0.52) | 353-473 ms, worst 1 s (17) | 239 | 372 ms |
| since census.md 138: 300 ms, 0, 5 % | 4 | yes | 0-2 (0.65 on a client, host 0.93) | 356-380 ms (17) | 81 | 307 ms |
| since census.md 138: 300 ms, 60, 5 % | 4 | yes | 1-3 (0.73 on a client, host 0.94) | 419-445 ms, worst 850 ms (17) | 92 | 368 ms |

- **The wheel and pedals** of every player act on that player's own kart
  at once, at any delay ("own input" 0 ms on a client, one frame on the
  host), because each client drives its own kart. What the delay changes
  is where the others' karts are seen and when an item arrives.
- **The item button** goes through the host: on a client it takes about
  66 ms and the round trip once more. With 100 ms round trip that is
  about a fifth of a second; with 200 ms about a third.
- **Waits**: the host waits when a client's frame is late (`the host
  waited N times` in the log). Up to 200 ms that is a few dozen times in a
  race of two and a half minutes, each a frame or two. It cannot be seen
  as a speed change: the race clock stays at 1.00. At 300 ms with 5 % loss and four players it
  was 239 times, and 9 to 17 seconds of the race ran slower (down to half
  speed in the worst second). Since census.md 138 it is about 90 times and
  1 to 3 seconds; see "Why four players on a long, lossy way ran slow".
- **Before the link breaks**: a player that sends nothing for 3 s ends the
  race for everyone with the game's link error screen (the arcade's rule,
  census.md 72). At 200 ms round trip a client held still for 2 s came
  back, and the race went on with its times 1.1 s behind. Held still for
  3.5 s, it ended on the link error screen after 35 s. The margin is
  therefore the 3 s less the round trip.

So: up to 100 ms round trip (most of Japan, or a relay in the same
country) a race plays as on one network except that items arrive a little
later. 200 ms (across an ocean) still plays, with items about a third of a
second late. 300 ms plays for two, and since census.md 138 and 139 also
for four, without a player standing still when a few datagrams in a row
are lost. These are lines made worse evenly; a real line with longer bursts
of loss can do worse.

### Why four players on a long, lossy way ran slow

Measured 2027-01-02 (Linux, four nogfx copies, one race each; census.md 138):

| round trip, jitter, loss | host waits | seconds under 0.95 |
|---|---|---|
| 300 ms, 0, 0 | 0 | 0 |
| 300 ms, 60 ms, 0 | 11 | 0 |
| 0 ms, 0, 5 % | 38 | 0 |
| 300 ms, 0, 5 % | 115-140 | 5-11 |

So it took a long way and loss together. It was not the computer running
four copies (they kept pace without loss), nor the reordering from jitter.

- **The stop.** Every datagram carries its new bytes and the earlier
  unconfirmed ones as far as they fit (cabinet_link.md), so one lost
  datagram costs nothing. At 300 ms the host has about 6 KB on the way to
  each client and a datagram holds 1,200 bytes: a frame's bytes go out in
  three or four datagrams. When all of those are lost (about twice a race
  at 5 %), the client waits for a repeat: the hole is seen with the next
  datagram, the hint goes back and the repeat comes, one round trip and a
  little. The client stood still for 22 frames (0.37 s). No transport can
  make that shorter than the round trip; sending every byte a second time
  more was tried and never had anything to send.
- **What slowed everybody.** Then the 22 frames arrived at once. The host's
  rule (netlink.c `mkgp2pc_link_backlog`) took that for a client that is
  behind and waited a retrace for each, 22 times in 1.4 s: every copy ran
  at 0.75 for a second or two, two or three times a race.
- **The change.** When a client's count has not grown since the host's last
  wait for it, the host now waits for it at most once in 30 frames. The 22
  frames are then worked off over about 8 s at 0.97, which the race clock
  does not show. A client that keeps falling further behind (a slower
  machine) makes the count grow and is waited for as before. Only the
  host's pacing changed; what the host sends is the same, so the copies
  still agree on every kart.
- **What was left** after that: the client that lost the datagrams still
  stood still for a third of a second (its worst second 0.65); the others
  went on. The next part takes that away too.

### Every byte five times over a long way

A stop of a client needs the repeat, a round trip, and the repeat can only
be avoided by having the bytes already. Since census.md 139 each new byte
of the game goes out five times in all when it stays unconfirmed that long
(netlink.c `flush`, `MKGP2PC_LINK_COVER`, default 5; 0 = as before): after
the usual filled-up datagram, one or two more with the earlier unconfirmed
bytes. On a short way the bytes are confirmed before that, and nothing more
goes out. Measured 2027-01-02 (Linux, nogfx copies, one race each, every
copy agreeing on ranks and laps; `MKGP2PC_LINK_LOSS_RUN=4` loses four
datagrams in a row each time):

| round trip, jitter, loss | copies | seconds under 0.95, each copy: as before | five times | host sends, one run (entry and race) | a client sends |
|---|---|---|---|---|---|
| 0 ms | 4 | 0 | 0 | 14 MB, nothing more | 5.5 MB, nothing more |
| 300 ms, 0, 5 % | 4 | 2-8 (worst 0.65) | 0 (0.97) | 44 to 67 MB | 45 MB, nothing more |
| 300 ms, 0, 1 % four in a row | 4 | 16-29 (0.42) | 0-1 (0.93) | 44 to 67 MB | 45 MB |
| 300 ms, 60 ms, 5 % | 4 | 1-3 (0.73) | 0 (0.95) | 64 MB | 44 MB |
| 300 ms, 0, 5 % | 2 | 2-5 (0.67) | 0 (0.98) | 21 MB | 14 MB |

- **The cost** is the host's sending, half as much again, only while the
  way is long; a client sends little new and its datagrams cover it already.
  At 300 ms with three clients the host sends about 67 MB in a run of about
  three minutes. Through a relay that counts once per relayed player.
- Each byte always in three datagrams was not enough; a fixed 2,400 more
  bytes a frame did as well as five times but made the host's 44 MB 122 MB.
- **With an older build**: a datagram with bytes the receiver has already
  is taken as before, so the builds mix. Only what a build sends changes:
  a new host with old clients raced with no second under 0.95; an old host
  with new clients raced as before (one client 4 seconds, 0.73).
- The item button on a client stays its 66 ms plus a round trip (since
  census.md 144 one frame more, below).

## A slower PC, or one that stops

The arcade program makes every cabinet go at the pace of the slowest: the
host waits for a client that falls behind, and the clients wait for the
host's frames. Measured 2027-01-02 (Linux, four nogfx copies, no delay
added, one race each; `link_conditions.py --event "rate host at 5 to 40"`
makes one copy 40 frames a second from 5 s after the start, as a PC that
cannot keep 60; census.md 144):

| the slow copy | every copy's race clock | race times (60 frames: 142-153 s) | the slow copy's item button | ended |
|---|---|---|---|---|
| host at 50 | 0.83 | 144-146 s | 20 ms | all at the goal, all agree |
| host at 40 | 0.67 | 143-145 s | 25 ms | the same |
| host at 30 | 0.50 | 144-145 s | 33 ms | the same |
| a client at 50 | 0.83 | 145-147 s | 142 ms | the same |
| a client at 40 | 0.67 | 144-145 s | 208 ms | the same |
| a client at 30 | 0.50 | 144-148 s | 304 ms | the same |

So a PC at 40 frames a second makes the race of everybody go at two
thirds of its speed, as a slow cabinet would, and nobody is cut off. The
race times stay those of a race at 60: neither the slower PC's kart nor the
others' gain or lose by it.

Two things went wrong before (census.md 144):

- **A slow host gave the clients faster karts.** Each client drives its
  own kart (cabinet_link.md "The own kart"). When the host's next frame had
  not come, a client played the newest again, as the arcade program does,
  and that moved its own kart once more while the race stood. With the host
  at 40 the clients' karts went round in two thirds of the race's time and
  the host's kart did not reach the goal before the race ended. The same
  happened, a little, at each wait of the host: with a client at 50 the
  host waits ten times a second, and the other clients' karts gained as
  much. Now a client that drives its own kart waits for the host's next
  frame instead. It sees the host's frames one frame later, so the item
  button on a client takes one frame more (0 ms: 66-83 ms before, 88-100
  ms now); its own wheel and pedals still act at once.
- **A slow client fell further behind all race.** After each wait the
  host wanted a client's count to stay up for four frames again: at most
  one wait in five, not enough for a client at 40 (the host ran at 0.75,
  the client at 0.67, and its frames piled up: the item button 1.5 s late
  and the race did not end). Census.md 138 made it worse at 50. Now a count
  that climbs step by step to 6 makes the host wait at every ask.

**Stops.** Moving the window, minimizing it and another program in front
do not stop the game on Windows (interruptions.md; under Wine). A PC that
stands still altogether (four copies, one stopped by SIGSTOP 20 s into
the race): for 2 s, host or client, the race goes on after one to three
slow seconds on each copy, and every copy agrees at the goal; for 4 s, host or
client, every copy ends on the game's link error screen, the arcade's
limit of 3 s (census.md 72).

## After the choice: the steps

Nothing of this is done yet; the live Worker hands out no relay. Either
way, the players need nothing new: a build from 2027-01-02 on asks the
room's server for the relay by itself when direct does not get through.

With Cloudflare's relay:

1. Cloudflare dashboard, Realtime, TURN: create a TURN key.
2. In `port/server/rendezvous`: `npx wrangler secret put TURN_KEY_ID`
   and `npx wrangler secret put TURN_KEY_API_TOKEN` with its id and
   secret. They take effect at once.
3. Try it with two PCs, one with `relay=1` in its `mkgp2-pc.ini`: its
   `gfx.log` says `relay: this cabinet is reached through the relay at
   A.B.C.D:port`. If the other side says `room: bad address`, add that
   address as described in "Updating the server".
4. Watch the usage in Cloudflare's TURN analytics (identifier `mkgp2pc`):
   1000 GB a month free, then $0.05 per GB.

With a server of one's own (a small VPS with a public IPv4 address):

1. `apt install coturn`, and in `/etc/turnserver.conf`:
   `listening-port=3478`, `fingerprint`, `use-auth-secret`,
   `static-auth-secret=<a long random text>`, `realm=mkgp2pc`,
   `no-tcp-relay`, `no-tls`, `no-dtls`, `no-cli`,
   `denied-peer-ip=10.0.0.0-10.255.255.255` (and the other private
   ranges), `total-quota=20`. Open UDP 3478 and the relay ports
   (`min-port`/`max-port`, for example 49152-49300) in its firewall.
2. In `port/server/rendezvous`: `npx wrangler secret put TURN_SECRET`
   with the same text, and `npx wrangler deploy --var
   TURN_SERVER:<its IPv4 address>:3478`. With a name instead of an
   address, also `--var RELAY_ADDRESSES:<its IPv4 address>`.
3. Try it as step 3 above; coturn's log shows the allocation.
4. What it costs is the server's traffic: about 100 MB an hour of racing
   for each relayed player (below).

Keep the key, the secret and the generated credentials out of the
repository: they live only as Worker secrets (`wrangler secret put`,
never in `wrangler.toml`). The game writes none of them where others may
read them: its log prints no user name or password, and the dump
folders' `state.txt` has `hidden MKGP2PC_LINK_ROOM`,
`hidden MKGP2PC_LINK_TURN_USER`, `hidden MKGP2PC_LINK_TURN_PASS` (and
any MKGP2* name with PASS, SECRET or TOKEN) in place of their values
(`port/platform/include/mkgp2pc/secret_env.h`). A password typed into
`mkgp2-pc.ini` stays in that file; do not send it along with a log.

## The test rig

`port/server/rendezvous/test/net.sh` (root, needs `iproute2` and `iptables`)
builds this out of network namespaces:

    inet (203.0.113.1: STUN, rendezvous, TURN) -- r1 (203.0.113.11) -- h1 (192.168.1.2)
                                            \_ r2 (203.0.113.12) -- h2 (192.168.2.2)

`HOMES=3` or `HOMES=4` adds r3/h3 and r4/h4 (203.0.113.13, .14).
`BLOCK_DIRECT=1` makes every router drop what goes to another home, so
only a relay at 203.0.113.1 links them. `port/tools/link_conditions.py
--netns` runs copy K in hK (control ports through socat), with `--set
NAME=VALUE` for the room, the server and a relay.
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
| `link_conditions.py --netns --copies 2` and `4`, `net.sh BLOCK_DIRECT=1` (no datagram from one home to another), coturn with `use-auth-secret`, the server making credentials from its secret (2027-01-02) | every copy noticed after 12 s that nothing came, asked for the relay and was linked through it; a whole race, all copies agree on ranks and laps, times within 0.014 s. Input delay of the item button the same as direct (66-83 ms with relay, 65-84 ms direct, 4 copies): the relay's own work adds nothing to measure here, the extra is only the way to the relay and back (census.md 133) |
| the same with the relay named in the settings (`MKGP2PC_LINK_TURN`, credentials made by hand), 2 copies, 80 ms round trip, 10 ms jitter, 1 % loss (2027-01-02) | before: the credentials of the settings were lost (copied onto themselves) and the server refused the relay's address; each copy raced alone. Now linked through the relay, a whole race, item button 190 ms on the client |
| `stranger.py`: a copy alone in a room, h3 not in it (2026-12-31) | 920 datagrams of every kind for every cabinet: none taken in, 880 counted as not understood, the 40 STUN answers ignored (census.md 88) |
| launcher's network versus (2026-12-30), both keep ports | before: both took cabinet 1, the server said "taken", nobody met, each raced alone; now numbers 1 and 2, one race of two karts, also with 50 ms, 60 ms jitter and 3 % loss and with the second player starting 50 s later |
