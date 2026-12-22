# Development control port

A way for a program (a test script, a coding agent) to operate a running copy
of the game: press its buttons, turn its wheel, wait for frames, take its
picture and read its state. The window does not need the focus, so two
copies on one PC can be driven side by side, which the keyboard cannot do.

Code: `port/platform/debug/control.c` (the port itself, both executables),
`port/gfx/video_aurora.c` (keys and control port merged, the picture),
`port/tools/mkgp2ctl.py` (client and MCP server).

## Turning it on

```
MKGP2PC_CONTROL=29701
```

The game then listens on TCP port 29701 of `127.0.0.1` and says so in the
log (`control: development control port open on 127.0.0.1:29701`). Without
the variable nothing listens. The launcher has no setting for it on purpose:
it is for development, and a player's copy should not have it open. To use it
with the launcher, put the variable on the launcher's その他 page (extra
variables), or start `mkgp2-gfx.exe` with it in the environment.

Each copy needs its own number; the number is how copies are told apart. For
a two-cabinet test: `MKGP2PC_CONTROL=29701` for the first copy and `29702`
for the second (the link itself uses UDP 29564 to 29568, see
[`cabinet_link.md`](cabinet_link.md)).

What keeps strangers out:

- off unless asked for;
- bound to the loopback address only, so nothing outside the PC reaches it;
- the first line of a connection has to be `mkgp2ctl`, otherwise the
  connection is dropped. A web page open in a browser on the same PC can make
  the browser connect to a local port, but cannot choose the first line it
  sends.

Any program of the same user on the same PC can use the port while it is
open, and through `read` see the game's memory. That is the intent; it is
also why it is not for normal play.

## The client

```sh
python3 port/tools/mkgp2ctl.py -p 29701 status
python3 port/tools/mkgp2ctl.py -p 29701 "press item" "wait 180" "shot C:/tmp/a.jpg"
python3 port/tools/mkgp2ctl.py -p 29701 -p 29702 karts
```

Every argument is one command; they are sent in order over one connection
and the answers are printed. Several `-p` send the same commands to each
copy in turn. The exit code is 1 when a command was refused. Python 3.8 or
later, standard library only.

### As an MCP server

```sh
python3 port/tools/mkgp2ctl.py --mcp
```

speaks MCP over stdin/stdout with two tools:

| Tool | Arguments | Result |
|---|---|---|
| `mkgp2_send` | `port`, `commands` (list of strings) | the answers as text |
| `mkgp2_screenshot` | `port` | the copy's picture as a JPEG image |

Registered with Claude Code, on the PC the game runs on:

```sh
claude mcp add mkgp2 -- python3 C:/path/to/mkgp2-pc/port/tools/mkgp2ctl.py --mcp
```

## Commands

The game answers every command with `ok` or `error <why>`; lines before
that (printed as they are by the client) carry the result.

Looking:

| Command | Answer |
|---|---|
| `status` | `retrace` (frame counter), `paused`, `menu` (the port's Esc menu is open), `flow` and `scene` (numbers of `port/platform/include/mkgp2pc/nav.h`: flow 3 = attract and selection screens, 4 = race), `cabinet` (number in a link), `host` (1: this copy leads the linked race), `debug`, `race_started` (the countdown is over), `race_ended`, `autodrive` |
| `karts` | one line per kart object of the race: its number, `own` for the kart this copy drives, its position `x y z`, and from the game's own ranking the path `node` it is at, its `lap` (-1 before the line is first crossed, then 0 for the first lap) and its `rank` (0 = first) |
| `overlay` | the text of the game's debug overlay on the last frame (only with debugging on, see [`debug.md`](debug.md)) |
| `shot <file>` | the picture of the next frame drawn goes to the file: `.jpg` (at most 1280 wide) or `.png` (as drawn). `ok` comes when the file is written. Give a full path; a relative one is taken from the game's working directory |
| `sym <name>` | address of a symbol of the executable (functions and data keep the decompilation's names) |
| `read <where> [count]` | bytes in hex (default 16, at most 4096). `<where>` is `name`, `name+0x10` or a number |
| `u32` / `u16` / `f32 <where> [count]` | the same as 32-bit words, 16-bit words, floats |

`sym` and `read` address the PC process, not the console: a global is found
by its name, not by its `0x80......` address. They exist in the rendering
executable only (it reads its own symbol table, as for dumps).

Controls:

| Command | Effect |
|---|---|
| `press <button> [frames]` | holds the button for that many frames (default 6), then lets go |
| `hold <button>` / `release <button>` | down until released |
| `release all` | every button up, wheel and pedals no longer set |
| `steer <-1..1>` | wheel position, -1 full left, 1 full right; stays until changed |
| `accel <0..1>`, `brake <0..1>` | pedal positions; stay until changed |
| `coin`, `card`, `back` | a coin; the card into the card unit; one selection screen back |

| `autodrive on` / `autodrive off` | this copy's kart drives itself round the course, see below |

Buttons: `item` (the item button, "decide" in the selection screens),
`cancel`, `left`, `right` (the wheel to its end, as the arrow keys),
`accel`, `brake` (pedal to the floor), `test`, `service`, and the developers'
buttons `devup`, `devdown`, `devstart`, `devsub` (they do something only
with debugging on). What the port holds down is added to the keyboard and
controller: a button is down when either holds it. Everything goes into the
recording of inputs, so a dump made during a driven session replays
([`dumps.md`](dumps.md)).

Time:

| Command | Effect |
|---|---|
| `wait <frames>` | answers `ok` when that many frames have passed; commands sent after it on the same connection are held back until then |
| `pause` / `resume` | stops and continues the game (the P key, but saying which) |
| `step` | while paused: one frame |
| `quit` | the game ends as when its window is closed |

Other script commands work as commands too: `menu`, `dump`, `debug`,
`debugpage`, `flow=<n>,<e>`, `sw=`, `an<ch>=`, `op=` (their meaning is in the
header of `port/nogfx/input_script.c`). Note that the raw `sw=` / `an=` /
`op=` values are overwritten on the next frame once a key, a controller or a
`press` has been used; use `press`, `hold`, `steer` instead.

While the game is paused, `wait` does not come back (no frames pass): use
`step`. `shot` while paused takes the window's picture where the system can
give it (Windows) and otherwise advances one frame for it.

Limits: four connections at a time; the port's own Esc menu is not operated
by `press` (use `menu` to close it and `flow=` to change screens); commands
are taken once per frame, so during a long load the answer waits for the
load.

## The automatic driver

`autodrive on` makes this copy's kart follow the middle of the road until
`autodrive off` (or `release all`). It is for tests that need a race to be
driven to its end: the finish, the result screens and what follows cannot
be reached by a script that only presses the pedal.

The road's middle is the course's path, the list of nodes the game itself
uses for its computer karts, the ranking and the wrong-way sign
(`Path_GetWaypointPtr` on the race's path manager; solo race, versus and
time attack each have one, and the driver takes the one that holds this
copy's kart). Every frame the driver finds the node nearest to the kart,
aims at the first node at least 150 units further on and turns the wheel by
the angle between that direction and the way the kart moves; the pedal is
down except in a corner too tight for the speed. A kart that stands against
something for a second and a half backs off for a second. Nothing is pushed
into the game: the driver sets wheel and pedals exactly as `steer` and
`accel` do, so a linked race sees an ordinary player and the inputs are in
the recording.

It only drives: it starts when the countdown is over and lets go when the
race has ended. Menus before and after are for the client (`press item`).
It does not use items and does not avoid other karts.

`autodrive` alone answers with what it is doing: `driving` (1 while it
steers), the kart's `node`, `lap` and `rank`, its `speed` in units per
frame, the `angle` to its target in radians, the `target` distance and
`still` (frames without movement). `autodrive on <lookahead> <gain>` changes
the aiming distance (default 150) and the wheel per radian (default 1.6).

A whole race for two linked copies:

```sh
ctl="python3 port/tools/mkgp2ctl.py -p 29701 -p 29702"
# selection screens: press until both are in the race
until $ctl status | grep -c "flow 4" | grep -q 2; do $ctl "press item 4" "wait 40" >/dev/null; done
$ctl "autodrive on"
# ... poll `status` until race_ended 1, then until flow is no longer 4
```

## Example: two copies through the join screen

```sh
ctl="python3 port/tools/mkgp2ctl.py"
$ctl -p 29701 -p 29702 status
$ctl -p 29701 "press item" "wait 240" "shot /tmp/a.jpg"
$ctl -p 29702 "wait 1" "shot /tmp/b.jpg"
$ctl -p 29701 -p 29702 karts
```

## The protocol

For another client: connect, send `mkgp2ctl\n`, read `ok mkgp2-pc control 1`.
Then one command per line; the answer is zero or more lines `= <text>`
followed by `ok` or `error <text>`. Commands are answered in order.

## What was tested

2026-12-22, 32-bit Linux, rendering executable under Xvfb (software GL):

- Two copies at once (`MKGP2PC_LINK_MODE=network`, control ports 29701 and
  29702), neither window ever given a key: coin and `press item` on both
  brought both to the network entry screen showing two participants; a loop
  of `status` / `press item` / `wait` took both through the selection screens
  into the race (flow 4); `accel 1` and `steer` drove the karts; `karts` on
  both copies named the same two karts at matching places, each marking its
  own.
- `pause`, `step`, `resume`, `wait` (held back while paused), `sym`, `read`,
  `u32`, `quit`, a refused first line (an HTTP request), unknown commands.
- The MCP mode: `initialize`, `tools/list`, `tools/call` of both tools.
- The no-graphics executable: `status`, `coin`, `press`, `wait`, `quit`.

The automatic driver, same day and machine:

- Solo race on the cup the selection screen starts on: three laps, finished
  first; on cup 3 (`g_cupId`), round 1: finished fourth of six. In both the
  game went on to the next flow by itself after the finish.
- Versus, two linked copies, both with `autodrive on`, on the course the
  entry screens lead to by pressing the item button only: both drove two
  laps, the race ended and both copies showed the award ceremony.
- Cup 5, round 1 could not be tried: the game dies while that course loads
  (`Path_CountWaypointsAndSnapGround` under `clLineManager::SetupLines`),
  before any driving. Reported as a fault of its own.

Not tested: Windows (the code is compiled by CI there, never run), `shot`
with a picture (under Xvfb Aurora cannot read the frame back, so `shot`
answers with an error on that machine; on Windows it uses the read-back of
the F9 dump), `sym` on Windows for the game's zero-initialised objects
(they are placed by the link script; `diag.c` now takes such symbols into
its table on both systems, which also names them in dumps).
