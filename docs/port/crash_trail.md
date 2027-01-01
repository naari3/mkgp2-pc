# Tracing a crash or a hang from what it left behind

Written 2027-01-01, after a rehearsal: the game was broken on purpose in a
race, in the port's menu, in a linked race and by a hang, under Wine with
the Windows build and on Linux, and each case was traced from the files the
player's folder keeps, without the running game. What those files hold in
detail: [dumps.md](dumps.md). The changes made for this are listed at the
end.

## What to ask for

From the folder of `mkgp2-launcher.exe` (the `dist` folder):

| File | Written when | Holds |
| --- | --- | --- |
| `gfx.log` | every run (the next start empties it) | the trail of screens (`where:` lines), and for a crash the `crash:` lines: the reason, the dying thread's stack with function names, `crash: where:` |
| `dumps/crash_<date>_<time>/` | the game died (exception, signal, `abort`, a fatal message of the renderer) | the stacks of every thread, the memory, `input.txt`, `state.txt`, `backup_start.bin`, `card_start.bin`, on Windows `crash.dmp` |
| `dumps/hang_f<retrace>/` | the game stood still for 10 s (once a run; not for a sleep of the computer, a minimized window or a wait for the disc: [interruptions.md](interruptions.md)) | the stacks of every thread, `input.txt`, `state.txt`, `backup_start.bin`, `card_start.bin`; no memory |
| `dumps/stall_f<retrace>/` | the game's thread was 150 ms late (at most 20 a run) | `stacks.txt` only |
| `dumps/ended_<date>_<time>_<pid>.log` | the game ended without leaving by itself and without a crash folder (killed, fast-fail), Windows only | a copy of that run's `gfx.log` |

The folders hold the game's data and the card's contents: they are read on
the developer's machine and never go into a repository.

## Step 1: the log

The `where:` lines are the trail: one line when the game starts, one at
every change of flow, of screen of the selection flow, and when the link
error screen comes up or goes away. One line holds the retrace (frame
count), the flow, the screen (the numbers and names of `enum FlowStep`,
`include/game/GameIds.h`), mode, cup and round, the race's TIME and
whether the race runs, the cabinet number and whether this copy leads a
linked race, and whether the link error screen, the port's menu or the
pause is up:

```
where: retrace 2793, attract loop and selection screens (kart2), scene 27 round, GP cup 7 round 0, time 0.00, cabinet 1
where: retrace 4484, race (GameMain), scene 42 finished, GP cup 7 round 0, time 120.00, before the start, cabinet 1
```

`scene` keeps the selection flow's last screen during the race (42).
`cabinet 0` is before the board has given the cabinet its number; `boot
screens, before the game's main loop` is the notice, logos and card check
before the flow loop starts.

A crash adds, in this order: the reason, the dying thread's registers and
call chain (`#` lines are frames of the frame-pointer chain; the game's
functions have their decompilation names, mangled), the folder's name, one
`crash: where:` line, and `complete` once the folder is written. From the
rehearsal under Wine (Windows build, race, a pointer of the game spoilt
from outside):

```
crash:   at 005b00ec HasPathLoaded__10PathCursorFv+0xc
crash:   # +00004 005b46e1 LookupCheckpointOffset__11PathManagerFii+0x21
crash:   # +00024 0070888b Update__12clGameSingleFv+0x5db
crash:   # +00108 00705ae3 Update__10clGameMainFv+0x43
crash:   # +00124 007111b5 Scene_Update__FP11clJobRunner+0x15
crash:   # +00130 004f896b MainLoop__14FlowDispatcherFv+0x16b
crash: writing dumps/crash_20270101_074704
crash: where: retrace 6006, race (GameMain), scene 42 finished, GP cup 7 round 0, time 108.71, racing, cabinet 1
crash: dumps/crash_20270101_074704 complete
```

So: `PathCursor::HasPathLoaded`, called by `PathManager::LookupCheckpointOffset`
from `clGameSingle::Update`, in the first race of a Grand Prix of cup 7,
11.3 s after the start. The Linux build names the same functions (other
offsets).

A hang shows as `stall:` lines (the game late by 150 ms and more, which
also happens in ordinary hitches: shaders, loading) and, after 10 s, one
`hang:` line; both end in the `where` of that moment:

```
stall: after retrace 1500 the game is stuck for 159 ms, stacks in dumps/stall_f1500; where: retrace 1500, ...
hang: after retrace 1000 the game is stuck for 10 s, stacks, inputs and settings in dumps/hang_f1000; where: ...
```

The main thread's stack in that folder's `stacks.txt` is where it stands
(`thread ... "Main thread"`, its `at` line and `#` lines). When the player
then closes the game from outside, the process that watches it adds
`ended: the game ended with code ...` ([dumps.md](dumps.md), "When the
program dies"); under Wine a kill ends with code 0.

No `crash:`, `hang:` or `ended:` line, and the log stops: the whole
machine stopped, or the log was emptied by a later start (ask for the
`ended_*.log` copies).

## Step 2: the folder

- `state.txt`: `where` (the same line), `build` (the commit the game was
  built from: replay with the same one), the variables the game was started
  with (`env` lines: every `MKGP2*` variable the launcher set from
  `mkgp2-pc.ini`), the backup memory file, and whether a card was read.
- `stacks.txt`: every thread, as in the log but complete.
- `mem1.bin.gz`, `image.bin.gz`, `symbols.txt.gz`: the game's memory at the
  crash, read with `port/tools/dump_inspect.py <folder>` (`view`, `heaps`,
  `words`); the symbols travel with the folder, so a Windows build's folder
  reads on Linux.
- `input.txt`: every input since the start, one line each, `<retrace>
  <command>` (coins, switches, the wheel and pedals, the test buttons, a card
  put in).
- `backup_start.bin`: the cabinet's backup memory (records, settings) as
  this run found it at its start.
- `card_start.bin`: the card as this run first read it (missing when no
  card was read). The card the game later wrote is in the player's
  `card.bin`; a playback needs this one.

## Step 3: playing it back

Build the commit of `state.txt`'s `build` line. In an empty folder:

```sh
cp <folder>/input.txt replay.txt
echo "<retrace of the crash - 2> dump" >> replay.txt     # or "pause"
cp <folder>/backup_start.bin backup.bin
cp <folder>/card_start.bin card.bin                      # when there is one
env <the env lines of state.txt, without MKGP2_ISO and paths> \
    MKGP2_ISO=<the disc image> MKGP2PC_SCRIPT_FILE=replay.txt MKGP2PC_BACKUP_FILE=backup.bin \
    [MKGP2PC_CARD=1 MKGP2PC_CARD_FILE=card.bin] <the game>
```

(`MKGP2PC_SCRIPT_FILE` wins over `MKGP2PC_SCRIPT`; the file's lines need no
order.) The dump written at that retrace has its own `state.txt` with a
`where` line to hold against the crash's; with `MKGP2PC_CONTROL=<port>` the
`where` command of the control port ([control.md](control.md)) gives the
same line at any time.

What comes back and what does not, measured on Linux (main of 2027-01-01,
a Grand Prix by script):

- The screens and choices come back at the same retraces: the `where:`
  trail of the playback had every line of the original at the same retrace,
  with the same cup, round and cabinet, with and without
  `MKGP2PC_NOLIMIT=1`.
- The race does not come back exactly. Loading the course takes real time,
  so the countdown ends some frames earlier or later: at retrace 6000 the
  race's TIME was 110.43 in the original and 110.38 in a playback at normal
  speed, 110.80 in one as fast as possible; under Wine, slower, a run with
  the same inputs had 108.71 where Linux had 111.03. The memory of the two
  at retrace 6000 differed in 194 000 bytes. Recording the clock as well
  (the time the game read at each retrace, played back in place of the wall
  clock) gave the same 110.80 in every playback but not the original's
  110.43, so it was not kept.
- So for a crash in a race, stop the playback by the race's TIME of the
  crash's `where` line rather than by its retrace, and read the state at
  the crash itself from the folder's memory (`dump_inspect.py`). A crash
  that follows from the choices and the screens (a menu, the set-up of a
  race, a card) comes back by the inputs alone.

## The rehearsal of 2027-01-01

Breaking the game on purpose: the script commands `crash`, `abort`,
`overflow` and `hang` (`MKGP2PC_SCRIPT="1500 hang"`: the game's thread spins
for good once a frame has begun), the control port's `crash` (also where
the retrace count stands still: the port's menu, the pause) and `w32 <symbol>
<value>` (a pointer of the game spoilt, so that the game's own code dies).

| Case | Where | Broken by | What the leftovers told |
| --- | --- | --- | --- |
| race | Wine (Windows build), Linux | `w32 g_pathManager 8` in the race | function chain above; `where`: race of cup 7, TIME 108.71 (Wine) / 111.03 (Linux); crash folder complete, `crash.dmp` on Windows; replay: see above |
| linked race | Wine, two copies | `w32 g_vsPathManager 8` on the leading copy (a linked race uses `g_vsPathManager`; spoiling `g_pathManager` there changed nothing) | the same chain through `clGameBattle::Update`, `where`: `race (GameMain), ..., VS cup 7 ..., time 114.72, racing, cabinet 1 (host)`; the other copy stood on the link error screen with its TIME held (its log now gets a `where:` line for that screen) |
| port's menu | Linux | script `menu`, then control `crash` | `command` in `control.c` (the control port's handler) on the main thread; `where`: `..., port menu open` |
| hang | Wine, Linux | script `hang` | `stall_f1500` and, after 10 s, `hang_f1000` with the main thread in `VIWaitForRetrace` (called from `Frame_PostDrawOverlay`, `FlowDispatcher::MainLoop`), `where` of that moment, the inputs; killed from outside: `ended:` line (Wine: code 0) |
| card | Linux | script `card` at the card screen, `crash` later | `card_start.bin` equal to the card put in; `state.txt`: `card at its first insertion=card_start.bin` |

Under Wine `frame.png` of the crash folder was black (the window's picture
cannot be read there); `gx_fifo.py <folder> --picture` draws the frame's
geometry instead ([dumps.md](dumps.md)).

## Added for this (2027-01-01)

- `where:` lines in the log (`port/gfx/video_aurora.c`, the line made by
  `mkgp2pc_where` in `port/platform/debug/control.c`), also in the crash,
  stall and hang lines and in `state.txt`.
- `state.txt`: `build`, every `MKGP2*` variable, whether a card was read.
- `card_start.bin` (`port/platform/triforce/card_reader.c`).
- The hang folder `hang_f<retrace>` after 10 s standing still (the stall
  watch's thread; none when `MKGP2PC_STALL_MS=0`, and none after the
  computer slept). A load that holds the game's thread for 10 s also
  writes one.
- The control port's `where` and `crash`; the script's `hang`.
