# Checking docs/behavior against the running game

mkgp2-decomp's `docs/behavior/` describes what the game does, read from the
restored source. `port/tools/behavior_check.py` measures the same numbers
and rules in the running game: the build without graphics, under gdb, with
breakpoints that log the game's own variables. An entry of those documents
marked *(measured: NAME)* was checked by the check NAME here.

The port runs the decompiled code, so a check shows what that code does
when it runs (frame by frame, with real inputs, other karts and items); it
does not show the cabinet's hardware. A difference is either a misreading
in the document (fix it in mkgp2-decomp) or a fault of the port (fix it
here).

## Running it

Build the no-graphics game first (docs/port/build.md, "The game code"):
`python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --link`.
It needs gdb (`apt install gdb`).

```sh
python3 -I port/tools/behavior_check.py --list
python3 -I port/tools/behavior_check.py --iso ISO coins walls hits
```

Each check prints one line per rule: `agrees`, `DIFFERS`, `not seen` (the
play did not reach it) or `measured` (a value with nothing to compare). The
logs stay in `build/behavior_check/<run>/` (`log.jsonl`, one JSON line per
breakpoint hit; `gdb.txt`). Most checks take one to three minutes; `cpu`,
`versus` and `link` take longer. `--control N` moves the control port
(and, for the linked checks, the link ports) so that two checks can run at
once; `--work DIR` keeps their logs apart.

| Check | Document | What it measures |
| --- | --- | --- |
| coins | kart_driving.md | the coin bonus, its easing, the distance a frame; time-attack laps with 0 and 15 coins |
| walls | kart_driving.md | coins lost on wall bumps against the 30/60-frame rule; the front-bump slowdown |
| karts | kart_driving.md | coins lost on kart contacts against the 60-frame rule |
| start | kart_driving.md | the rocket start: when the accelerator must go down |
| hop | kart_driving.md | the hop input, its lift, the drift shield and the drift end |
| roulette | item_roulette.md | the spin length, the stop on the shown slot, no slot twice |
| cpuitems | cpu_karts.md | which item a computer kart draws, and from which list |
| hits | item_hits.md | items sent at the player's kart: body damage, timed lanes, cooldown, the drift shield |
| cpu | cpu_karts.md | the computer karts' pace states and speed range steps |
| versus | kart_driving.md, cpu_karts.md | the versus catch-up of the trailing human kart (two linked copies) |
| flow | screen_flow.md | the menu steps of GP and time attack without a card |
| course | course_features.md | item box radius and wait; the dash zone's auto run (Rainbow cup) |
| camera | camera.md | the course intro shots and fades; none in time attack |
| challenges | challenges.md | each challenge game's time limit at 50cc; coin loss there |
| testmode | test_mode_settings.md | the boot volumes |
| voices | voices.md | the character line for each item hit, a bump and a hop; OVERTAKE never plays |
| link | link_versus.md | the host's and the client's waits in a linked race, with one copy slowed |

## How it works

`port/tools/behavior_gdb.py` runs inside gdb. `BEHAVIOR_PROBES` names a JSON
list of breakpoints: a function or `file.cpp:LINE`, an optional condition,
the expressions to log, and gdb commands to run at each hit (for example
setting the kart's coins). A probe does not stop the game. The frame number
is control.c's frame counter.

- Line numbers go by the copy of a unit the build compiled: a unit with a
  port patch is compiled from `build/pc-census/<unit>.patched.cpp`, so
  `line_of()` and `line_after()` read that copy.
- Breakpoints must not call game functions while the game runs (gdb hangs).
  A probe marked `mailbox` instead stops at its next hit when a command is
  waiting in `<log>.cmd`; the commands run there, for example `bh-inject
  ITEM_BANANA`, which builds an item and calls
  `clCarObject::ApplyIncomingItem` on the player's kart.
- Item hits must be sent in a GP race: time attack has no item visuals set
  up, and the game stops in `clRubStar::Update`.
- `g_raceEnded` can still hold the attract race's end; `race_ended()` only
  believes it well after the race began.
- The linked checks start two copies with `MKGP2PC_LINK_MODE=network` and
  `MKGP2PC_HZ` (60, or 30 for the slowed copy); the first one up is
  cabinet 1, the host.

## Results of 2026-12-31 (main de7a73a15)

All checks agree with the documents after these corrections, made in
mkgp2-decomp the same day; no fault of the port was found.

- The hop is not a button: it is the brake pressed while the accelerator
  is held (`JUMP_INPUT_ACCEL_ADD_BRAKE`, cmd.cpp).
- The rocket start: the accelerator may go down from about 1.4 s before
  the start (the speed curve keeps rising for about 80 frames).
- Boss Galaga's grab lasts 60 frames, then the damage waits for the
  landing: 75 frames in all.
- The computer karts' pace timer stands while the kart is first; their
  speed range moves its step twice a frame (AccelInterpolate, then
  UpdateMovement).
- A dash zone's auto run lasts only while the kart is in the zone (93 to 97
  frames on the Rainbow cup), not 5 seconds.
- Time attack has no course intro (the camera is made with isPlayer 0).
- In the challenge games the coin loss stays on except in YI, but those
  courses have no coins, so a bump takes none.
- A linked client waits for the host only before the first frame comes;
  after that it runs the newest frame again when no new one has come (the
  read index never reaches the write index).
