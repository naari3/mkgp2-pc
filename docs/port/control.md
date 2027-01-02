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
| `status` | `retrace` (frame counter), `paused`, `menu` (the port's Esc menu is open), `flow` and `scene` (numbers of `port/platform/include/mkgp2pc/nav.h`: flow 3 = attract and selection screens, 4 = race, 15 = challenge game), `flow_ticks` (counts while the main loop runs, stands still while a flow loads), `link_error` (the game's link error screen is up), `cabinet` (number in a link), `host` (1: this copy leads the linked race), `debug`, `race_started` (the countdown is over), `race_ended`, `autodrive`, `time` (the race's TIME in seconds) |
| `where` | the same in one line of words, as the `where:` lines of the log and the crash folders write it ([crash_trail.md](crash_trail.md)) |
| `karts` | one line per kart object of the race: its number, `own` for the kart this copy drives, its position `x y z`, and from the game's own ranking the path `node` it is at, its `lap` (-1 before the line is first crossed, then 0 for the first lap) and its `rank` (0 = first), and `time`, the race time this copy has counted for the laps the kart has finished (its result once it is through the goal) |
| `path` / `path <first> [count]` | during a race: how many nodes the course's path has; each node's place `x y z` and flag |
| `overlay` | the text of the game's debug overlay on the last frame (only with debugging on, see [`debug.md`](debug.md)) |
| `shot <file>` | the picture of the next frame drawn goes to the file: `.jpg` (at most 1280 wide) or `.png` (as drawn). `ok` comes when the file is written. Give a full path; a relative one is taken from the game's working directory |
| `usage` | what can run out: address space taken, free and the largest hole, private memory, threads, handles, the game's own heap (used, free, largest hole, blocks), sound frames rendered since the start ([`soak.md`](soak.md)) |
| `slots` | fixed tables that a long run must give back, how many are taken: the port's slots for the game's threads, message queues and alarms (and alarms armed), the media board's requests waiting for their answer and answers not yet taken, the link's sockets and connections, the socket library's numbers with a request open and its 64 request channels ([`soak.md`](soak.md) "Linked card games in a row") |
| `tally` | the game's own counters of this race for each of the four karts (the game keeps them only for the kart its cabinet drives, for the title after the race; `RankLog.cpp`'s patch counts them for every kart): items `used`, items of the kart that hit a kart (`hit_given`), items that hit it (`hit_taken`), items the drift's shield took (`blocked`), `hops` and item `boxes`; with `MKGP2PC_LINK_HITS=owner` also, as seen on this screen, `touched` (an item would have hit the kart, which another cabinet drives, and was left to that cabinet), `replayed` (a hit that cabinet said), `missed` (touched, no hit said within a second) and `unseen` (a hit said with no touch within a second), and for item uses `use_waits` (uses of this cabinet's own kart), `use_ms` (milliseconds from its item button to those uses, summed) and `use_dropped` (uses another cabinet said for its kart and never made here within three seconds); cleared at the start of a race. The copies of a linked race should agree ([`cabinet_link.md`](cabinet_link.md) "Items seen apart") |
| `sound [name]` | writes the sound's times since the last such line into the log as `audio: <name>: ...` ([`sound_delay.md`](sound_delay.md)); rendering executable only |
| `sym <name>` | address of a symbol of the executable (functions and data keep the decompilation's names) |
| `read <where> [count]` | bytes in hex (default 16, at most 4096). `<where>` is `name`, `name+0x10` or a number |
| `u32` / `u16` / `f32 <where> [count]` | the same as 32-bit words, 16-bit words, floats |
| `w32 <where> <value>` | writes a 32-bit word (host byte order; decimal, or hex with `0x`). For test scripts that set a choice the menus do not offer ([`sanitize.md`](sanitize.md)) |

`sym` and `read` address the PC process, not the console: a global is found
by its name, not by its `0x80......` address. They exist in the rendering
executable (it reads its own symbol table, as for dumps) and in the
sanitizer build without graphics (`port/sanitize/control_host.c`), not in
the plain build without graphics.

Controls:

| Command | Effect |
|---|---|
| `press <button> [frames]` | holds the button for that many frames (default 6), then lets go |
| `hold <button>` / `release <button>` | down until released |
| `release all` | every button up, wheel and pedals no longer set |
| `steer <-1..1>` | wheel position, -1 full left, 1 full right; stays until changed |
| `accel <0..1>`, `brake <0..1>` | pedal positions; stay until changed |
| `coin`, `card`, `back` | a coin; the card into the card unit; one selection screen back |

| `autodrive on` / `autodrive off` | this copy's kart drives itself round the course, uses its items and hops in the turns, see below |
| `autodrive on plain` / `autodrive on full` | the same with items and hops both off / both on; the choice stays until the next one |
| `autodrive items on\|off`, `autodrive hops on\|off [angle]` | the two switches one by one; `angle`: how far the kart must slide before it hops (radians, default 0.25) |
| `autodrive goto <x> <z> [pedal]` / `autodrive goto off` | in a challenge game: the kart heads for the point (x, z) with the accelerator at `pedal` (default 1), see below |
| `autodrive path <addr>` / `autodrive path off` | in a challenge game: the kart follows the path manager at `addr` (RB's rival path) |
| `clock hold` / `clock run` | the race's TIME stops counting down / counts again, see below |
| `cardfault <cmd> <status> [times]` / `cardfault off` | the card unit fails its next `times` jobs (default 1) of command `cmd` (hex, as in `port/platform/triforce/card_reader.c`: `33` read, `53` write, `7C` print, `80` eject, `B0` dispense, ...; or `any`): it does nothing and answers with the three status characters `status` (position, error, job; `-` keeps the real one, e.g. `-2-` a write error, `--5` no new cards), or with `mute` does not answer at all. `--3` (busy) is the exception: the job is done but the unit says twice that it still runs. `cardfault` alone says how many faults are left. For the game's card error screens; `MKGP2PC_CARD_FAULT="<cmd> <status> <times>"` sets one from the start, for the power-on check |

Buttons: `item` (the item button, "decide" in the selection screens),
`cancel`, `left`, `right` (the wheel to its end, as the arrow keys),
`accel`, `brake` (pedal to the floor), `test`, `service`, and the developers'
buttons `devup`, `devdown`, `devstart`, `devsub` (they do something only
with debugging on). What the port holds down is added to the keyboard and
controller: a button is down when either holds it. Everything goes into the
recording of inputs, so a dump made during a driven session replays
([`dumps.md`](dumps.md)). The build without graphics has no dump; there
`MKGP2PC_RECORD=<folder>` keeps the same recording and the command `record`
writes it out ([`crash_trail.md`](crash_trail.md)). The `w32` and `call`
steps are not in it: `reach_check.py --record` notes them with the retrace
they took effect ([`reach_check.md`](reach_check.md)).

Time:

| Command | Effect |
|---|---|
| `wait <frames>` | answers `ok` when that many frames have passed; commands sent after it on the same connection are held back until then |
| `pause` / `resume` | stops and continues the game (the P key, but saying which) |
| `pausekey` | the P key itself, with its rule: with `MKGP2PC_LINK_NOSTOP=1` it does nothing in a linked play, where `pause` still stops the game ([cabinet_link.md](cabinet_link.md) "When a cabinet leaves") |
| `step` | while paused: one frame |
| `speed full` / `speed <hz>` | full speed (F10) on, or off at that many frames a second (60 the usual); the nogfx build keeps the number as its pace. For tests of a linked game with one copy at full speed (`link_soak.py --fast`, [cabinet_link.md](cabinet_link.md) "Full speed in a linked game") |
| `quit` | the game ends as when its window is closed |
| `crash` | the game dies at once, on its own thread, by a write to address 8: to try the crash folder where the script cannot reach (the port's menu, a pause: the retrace count stands still there) |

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
(`PathCursor::GetWaypointPtr` on the race's path manager; solo race, versus and
time attack each have one, and the driver takes the one that holds this
copy's kart). Every frame the driver finds the kart's place on the line
through the nodes, aims at the point 300 units further along that line and
turns the wheel by the angle between that direction and the kart's own
(half way between the way it moves and the way its nose points). Nothing is
pushed into the game: the driver sets wheel and pedals exactly as `steer`
and `accel` do, so a linked race sees an ordinary player and the inputs are
in the recording.

What the driver has to know about this game, all measured with
`autodrive trace` (the first three cost the first version most of its
time):

- **The pedal stays down from start to finish.** Letting go of the pedal
  in a turn and pressing it again starts a slide: the kart keeps moving the
  way it was while its speed falls from about 9 units a frame to about 2
  within a second, and getting back to 9 takes four seconds or more. The
  first driver let go in every tight corner. Brake then pedal does not
  start the slide, but a kart that brakes for corners was no faster in the
  trials and is not what the driver does. With the pedal down the kart
  only runs wide: its nose turns at about 0.022 radians a frame at full
  lock, and the way it moves follows about 50 frames behind.
- **Pieces of the path that are not road.** Where the game carries the
  karts from one part of a course to another (the versus course with the
  rainbow road has two such places), the path has a few pieces thousands
  of units long that do not lie along the road. A kart that comes to one
  keeps straight on as the road was going; a kart inside one aims at the
  road beyond it. Aiming along those pieces put the kart into the side
  wall for half a minute.
- **A point behind the kart.** After a bounce off a wall the point aimed
  at can be behind the kart; the driver then keeps turning the way it
  began to, instead of flipping the wheel each time the point passes dead
  astern (which sent the kart straight back down the course).
- **Being lost or stuck.** The kart's place is looked for among the nodes
  around the one the game's ranking has it at; when none of those is
  within 500 units, in the whole path. A kart that has covered less than
  60 units in two seconds backs off for a second and a half with the
  wheel the other way.

It starts when the countdown is over and lets go when the race has ended.
Menus before and after are for the client (`press item`). It does not
avoid other karts.

### Items and hops

Since 2027-01-01 the driver also presses the item button and hops, so that
a race driven by it goes through what a player's race goes through: the
roulette stopped by the button, items thrown and hitting, hops, drifts and
the drift's shield. Both are on by default and are done with the controls a
player has (the item button, the pedals), so they are in the recording of
inputs like the rest.

- **Items** (solo race and versus; `ItemSelect`, docs/behavior/item_roulette.md).
  While the roulette spins the driver presses the button after half a
  second, which stops it on the item shown (in a linked race only the
  leading cabinet's press counts). A held item is used as soon as another
  kart is within 500 units and 0.3 radians of straight ahead, and after
  three seconds whatever is there; the pieces of a triple item go one
  after the other. The game refuses a use during a hop, so the driver
  waits for the landing. In a time attack, which has three dash mushrooms
  and no roulette, one goes every five seconds where the next 400 units of
  road are straight. Each press lasts three steps of the race, not three
  retraces: a linked copy at full speed reads the buttons only in the
  retraces in which it steps.
- **In the log**: with `MKGP2PC_HITCH_LOG=1` each use is a line
  `autodrive: item N used at retrace R` (N the item id of the roulette's
  slot; `dash mushroom used` in a time attack) and each drift's start
  `autodrive: drift (shield) begins at retrace R`, beside the `hitch:`
  lines of the same frames (census.md 123).
- **Hops** (`InputCmd`, src/game/cmd.cpp; docs/behavior/kart_driving.md).
  The hop is the pedal input the cabinet is set to
  (`InputCmd_GetJumpMode`): the brake added to the held accelerator (the
  setting a cabinet starts with), both pedals together, or the accelerator
  twice; three steps for each part. A hop's landing starts a drift, which
  adds the kart's boost speed and holds `ITEMFX_SHIELD`, but the game ends
  the drift in the very frame it begins unless the kart's nose is more
  than ten degrees off the way it moves. A hop made before the turn
  therefore gives nothing (measured: 3 hops, 0 frames of drift). The
  driver hops once the nose is 0.25 radians off the way the kart moves,
  which with the pedal down happens in every turn, and not again within a
  second and a half or while a drift lasts.

Measured on the no-graphics executable, solo race, first cup, three laps:
17 to 20 hops and 18 to 20 item uses a race, 375 to 475 frames of drift
(and shield), with each of the three hop inputs; race time 144.5 to 145.7
seconds against 147.0 and 149.1 with `autodrive on plain`. The hop does not
start the slide described above, also not where its input lets go of the
accelerator for three frames.

`autodrive on plain` is the driver as it was before: wheel and accelerator
only. The tools that measure something in a race the driver drives, or
compare two builds frame by frame, ask for it, so that what they measure is
not mixed with hops and thrown items: `behavior_check.py`, the
`bug_check*.py`, `reach_check.py`, `name_check.py`, `record_check.py`,
`ghost_check.py`, `settings_check.py`, `card_life.py`, `direct_call.py`,
`screen_check.py`, `gx_play.py`, `sound_delay.py`. A build from before the
change takes `autodrive on plain` as `autodrive on`. The tools that only
play (`sync_smoke.py`, the soaks, the fuzzers, `sanitize_play.py`,
`extra_plays.py`, the linked plays) drive with items and hops. The
references of `motion_check.py` are recordings of inputs and do not depend
on the driver.

`autodrive` alone answers with what it is doing: `driving` (1 while it
steers), the kart's `node`, `lap` and `rank`, its `speed` in units per
frame, the `angle` to its target in radians, the `target` distance and
`backing` (frames left of backing off), and in a third line the two
switches with how often an item was `used` and a hop `made`, and whether
the kart is `drifting`. `autodrive on <lookahead> <gain>
<sign> <blend>` changes the aiming distance (default 300), the wheel per
radian (default 1.6), which way the wheel turns the kart (1 or -1) and how
much of the kart's own direction is its nose's (0: only the way it moves,
1: only its nose; default 0.5).

The challenge games (cups 9 to 16, flow 15) have no course path. There
`autodrive goto` and `autodrive path` give the driver its target instead:
a point the client moves as the game goes on, or a path manager of the game
(`PathManager*`, such as RB's `participants`). Both are dropped when the
game's kart (`g_playerCarObj`) goes. In flow 15 `status` also gives
`player x y z axis ax az`: the kart's position and the direction of its
nose. `port/tools/challenge_goals.py` reads the goals of each game
(watermelon, goal lines, gates, coins, NokoNokos) and is what
`sanitize_play.py ch` drives with (sanitizer build only: it reads memory).

`autodrive trace <file>` writes one line per frame of a race to a file on
the game's machine until `autodrive trace` without a name: frame counter,
node, lap, `x y z`, speed, angle to the target, wheel, pedal minus brake,
frames of backing off left, the race's TIME, the direction of movement and
the direction of the nose (radians), whether the kart is in a hop, whether
it drifts, the item it holds (-1 none), whether the item button is down
and how much the road turns in the next 400 units (radians). It also runs with the driver off, so
the effect of `steer`, `accel` and `brake` can be measured.

### The race clock

`clock hold` keeps a started race's TIME from counting down (it never goes
below what it showed when the hold began, or below ten seconds), `clock
run` lets it count again, `clock` alone says the TIME and whether it is
held. It is for tests that must reach the goal whatever the driving; it is
off unless asked for, and in a linked race each copy has its own. (Until
2027-01-01 a kart that came to a stop under `clock hold`, struck by an item say,
was never driven on by `autodrive`: the driver tells a step of the race by this clock.)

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

The automatic driver, same day, in its second version (pedal always down):

- Solo race on the cup the selection screen starts on, no-graphics
  executable: three laps of about 47 seconds each (the first version: about
  65), finished. Cup 3 (`g_cupId`), round 1: four laps of about 36 seconds.
- Versus, two linked copies, both with `autodrive on`, on the course the
  entry screens lead to by pressing the item button only (two laps, 193
  path nodes, TIME starts at 120). The first version needed 105 to 120
  seconds a lap there and ran out of time on a Windows machine.
  No-graphics executable, four races with the final driver: laps of 83 to
  90 seconds, the winner at the goal with about 47 seconds of TIME left
  each time. In two of them the second kart reached the goal as well; in
  one it was two seconds behind when the winner's goal ended the race; in
  one the leading copy had stopped counting its laps (see below).
  Rendering executable under Xvfb, one race: laps of 88 and 91 seconds, the
  winner at the goal with 47.6 seconds left, then the award ceremony on
  both copies; the second kart crossed the line a kart's length away but
  the leading copy had stopped counting its laps.
- `clock hold` on both copies of a versus race in which the karts were
  left against a wall: after ten minutes of game time TIME still showed
  119.97 and the race was running.
- Cup 5, round 1 could not be tried: the game dies while that course loads
  (`Path_CountWaypointsAndSnapGround` under `clLineManager::SetupLines`),
  before any driving. Reported as a fault of its own.

Seen on the way, not the driver's doing:

- In a linked race a copy that is not the leader takes its karts' laps
  from the leader (`PathManager::UpdateAll`: `CommBroadcast_GetKartLap`).
  That is why, during the countdown, the leader shows its own kart at
  `lap -1 node 0` while the other copy shows the same race's karts at
  `lap 0` and the node behind the line they stand at; both agree once the
  karts are moving.
- In three of twelve versus races on that course (two with the
  no-graphics executable, one with the rendering one) the leader lost
  track of the other copy's kart at the second carried piece of the course
  on its second lap: the leader's `karts` kept that kart at node 160 while
  the kart drove on, so its last lap was never counted and its copy never
  saw its own goal, although it crossed the line. Cause and fix:
  [`cabinet_link.md`](cabinet_link.md), "Laps lost at a course's jumps".

Not tested: Windows (the code is compiled by CI there, never run), `shot`
with a picture (under Xvfb Aurora cannot read the frame back, so `shot`
answers with an error on that machine; on Windows it uses the read-back of
the F9 dump), `sym` on Windows for the game's zero-initialised objects
(they are placed by the link script; `diag.c` now takes such symbols into
its table on both systems, which also names them in dumps).

## Tools built on it

- `port/tools/shadow_watch.py`: reads the kart shadow's state several times a
  second during a race and reports the samples in which the player's kart
  has no shadow in the shadow image (`census.md` section 51).
