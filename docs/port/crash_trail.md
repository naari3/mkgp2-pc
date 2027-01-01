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

The folders hold the game's data and the card's contents, and in a linked
game the other players' photos and names: they are read on the developer's
machine and never go into a repository. A player who does not want to hand
all of that on sends a copy without the photos and names instead ("A copy
to hand on", below).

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
- `trail.bin`: the real-time trail, what the game's thread saw of the clock
  and of the sound (below); a playback needs it to get the race right.

## Step 3: playing it back

Build the commit of `state.txt`'s `build` line. In an empty folder:

```sh
cp <folder>/input.txt replay.txt
echo "<retrace of the crash - 2> dump" >> replay.txt     # or "pause"
cp <folder>/backup_start.bin backup.bin
cp <folder>/card_start.bin card.bin                      # when there is one
cp <folder>/trail.bin trail.bin
env <the env lines of state.txt, without MKGP2_ISO and paths> \
    MKGP2_ISO=<the disc image> MKGP2PC_SCRIPT_FILE=replay.txt MKGP2PC_BACKUP_FILE=backup.bin \
    MKGP2PC_TRAIL_FILE=trail.bin [MKGP2PC_CARD=1 MKGP2PC_CARD_FILE=card.bin] <the game>
```

(`MKGP2PC_SCRIPT_FILE` wins over `MKGP2PC_SCRIPT`; the file's lines need no
order.) The dump written at that retrace has its own `state.txt` with a
`where` line to hold against the crash's; with `MKGP2PC_CONTROL=<port>` the
`where` command of the control port ([control.md](control.md)) gives the
same line at any time.

A playback with the trail is silent (no sound device is opened) and may run
as fast as the machine allows (`MKGP2PC_NOLIMIT=1`): it comes out the same.

### What comes back

Measured on Linux (2027-01-01, a Grand Prix by script, steering and
accelerator changing every 45 retraces, 15 000 retraces: the race, the goal
and the results):

- With the trail, the whole run comes back exactly. `MKGP2PC_FRAME_TRACE`
  (below) of the original and of two playbacks, one at normal speed and one
  with `MKGP2PC_NOLIMIT=1`, were the same on every one of the 15 000
  retraces: flow, screen, the random number state, the race's TIME, the
  karts' positions (to the bit). The trail was 584 KB.
- A crash folder played back: the original crashed by script at retrace
  9000 in the race; the playback of its `input.txt` with its `trail.bin`
  had the same trace on all 9000 retraces and crashed at the same place
  (TIME 60.57). Of the 24 MB of the two memories 3 bytes differed, in a
  block of the game's heap that nothing points at.
- Without the trail (as before), the screens and choices come back at the
  same retraces, but the race does not: the countdown ends some frames
  earlier or later (at retrace 6000 TIME 110.43 in the original, 110.38 in a
  playback at normal speed, 110.80 in one as fast as possible; 194 000
  bytes of the memory differed).

What goes into `input.txt` and so comes back: the keys, a controller, the
script's lines and the control port's buttons, wheel, pedals and
`autodrive` (they reach the game through the same switches and pedals and
are written down there), its `coin` and `card`. What does not: the control
port's memory writes and calls (`w32`, `call`). What the other copies of a
linked race sent is in the trail (below).

A trail stops at 64 MB (some 6 hours of play, two of linked play), between two entries; the log
says `trail: <n> KB kept, the limit; ... after retrace <r>`, and a playback
goes by the wall clock from that retrace (`trail: out of step at retrace
<r>: the recorded times are used up`). `MKGP2PC_TRAIL_KB=<n>` sets a lower
limit, for trying this out: with 100 KB a Grand Prix with steering stopped
being kept at retrace 3050; its playback had the same trace to 3050, then
went on by the wall clock to the end (retrace 6000).

More plays, recorded at normal speed on Linux and played back as fast as
possible (2027-01-01): a time attack driven through the control port
(scene by scene: the cancel button held on the class screen, the
accelerator and the wheel from the port), 9000 retraces, the same trace on
all of them; a Grand Prix whose race was followed by two coins and the
continue into a second race, driven the same way, 17 000 retraces, the same
trace on all of them.

Plays with the card come back too. The card unit is not on another
thread: the game's thread talks to it through the serial port of the
steering board (`jvs_si.c` to `drive_board.c` to `card_reader.c`), in
the same call, so the card's answers are fixed by the inputs. What was
not fixed is the media board: its answers reach the game on the board's
own thread (`AmSys_IrqThread`, `src/triforce/amnet.c`), and the game's
thread asks for them in a loop or once a frame (`NetChan_HasReply`). At
the start the game waits for the board's address this way (`BootDispatcher`
until `AmSys_IsStarted`), and on the title and card screens it asks once
a frame, so a playback went out of step now and then: at retrace 3 (one
round of the start's wait more or fewer), and most likely also where the
card screen began to load in one recording (retrace 1064; that recording
was made before this change and cannot be played with it). The trail
now keeps which of the main thread's questions saw an answer; a playback
answers "not yet" to the others, and at those waits for the answer to
come (at most 10 s, then the log says `trail: out of step ... the media
board's answer did not come in 10 s`). A normal run only counts its
questions and waits for nothing new.

The card a playback starts with matters as well: a folder whose run read
a card has `card_start.bin`, and a playback without it (an empty card
file) went out of step where the card was put in (retrace 1150 of a
renewal), the game having read another card.

Measured on Linux (2027-01-01), recorded with `card_life.py` at normal
speed (dumps every 5000 retraces) and the last dump played back as fast
as possible, with `card_start.bin` as the card where the folder has one:

- eight short recordings to retrace 1500 (the start, the title, a card
  bought), each played back twice: the same trace on all 16. Before this
  change, 3 of the first 6 such playbacks went out of step at retrace 3.
- five plays: a card bought (a Grand Prix), a Grand Prix and a time
  attack with it (read and written), a Grand Prix, and a continue into a
  second race; played back to retrace 99 999, after the second race of the
  continue: the same trace on all 99 998 retraces (the trail 4.6 MB).
- a card whose plays had run out, renewed in the game (a Grand Prix of
  two races), then another play with it: 50 000 retraces, the same trace
  on all of them.

Under Wine (Windows build), a recording of the start to retrace 1500,
played back twice: the same trace both times.

Play back with the settings of `state.txt`'s `env` lines. Graphics
settings that change what the port does while loading change the callers
of the clock: a run recorded with enlarged textures (`MKGP2PC_HIRES=1`,
16:9, scale 1.25) came back on all 7000 retraces with the same settings,
and went out of step at retrace 3 without them.

The trail names its callers by their addresses in the executable, so it
plays back only on the same build for the same system: a Windows folder
with the Windows build (under Wine is fine). Under Wine (Windows build of
this change), a Grand Prix recorded at normal speed to retrace 6000 and
played back as fast as possible had the same trace on all 6000 retraces;
the same `trail.bin` on the Linux build went out of step at retrace 0
(`trail: out of step at retrace 0: another caller ...`) and the run went on
by the wall clock.

### A linked race

Since 2027-01-01 a copy of a linked race plays back alone, from its own
folder: the trail also keeps what the link gave the game (the link
journal, `port/platform/triforce/linkjournal.c`), and a playback opens no
socket and hands the game the same answers instead.

The game sees the link in two places only:

- the media board's requests (connect, accept, send, receive, select,
  close...), which the board library sends one at a time from its own
  thread in the order the game made them (`mediaboard.c` to `netlink.c`).
  The journal keeps, for request number k, its answer and result and every
  block the link wrote into the board's memory for it (what a receive
  copied in: the other cabinets' data). A request that waits
  (`mkgp2pc_mediaboard_tick`) is kept when it ends. When the game's thread
  sees the answer is the trail's part, as for every answer of the board.
- the questions the game's thread asks the link directly: which cabinet
  numbers are heard and taken, the link's clock, whether a start is due,
  the round trip, the room's state (`netlink.c`, `linkflow.c`; each has a
  letter in the journal). They come in the same order in a playback, and
  the journal keeps each answer. If a playback asks another question than
  the recorded run, the log says `link journal: out of step at retrace
  <r>: ...` and the link answers nothing from there on.

What the link does on its own (announcements, resends, the room server,
the time-outs) does not run in a playback. The parts of `netlink.c` that
only work on the game's memory (the own kart, the start) still do.

Play back as in Step 3, and leave `MKGP2PC_LINK` as `state.txt` says
(`1`, and the same room and cabinet settings): with the link off, the game
asks other questions and the playback goes out of step at once. The other
copies are not needed, nor any network.

**Measured** on Linux (2027-01-01), two copies linked on one machine by
`link_soak.py --gfx` (entry, a race on autodrive with items, the goal),
dumps every 3000 retraces, the last dump of each copy played back alone as
fast as possible:

- the host and the client each had the same trace as their recorded run on
  all 17 998 retraces (the entry, the race, the goal);
- the same with the link's test options for a bad line (80 ms round trip,
  30 ms of jitter, 5 % of the packets lost): both copies again the same on
  all 17 998 retraces. The first try went apart on the client at the
  entry: those options drew their numbers from the C library's `rand()`,
  which is the game's own random numbers (`Rand15`), so a test with loss
  changed the game's randomness (and a playback, which sends nothing,
  did not). They have their own numbers now (`wire_random` in
  `netlink.c`).

**What it holds.** Everything that came over the link is in `trail.bin`,
so a folder of a linked race carries:

- the other players' photos (the camera pictures the copies exchange at the
  entry), their names and what their cards show at the entry, their kart
  and character choices, and every frame of their karts' positions, inputs
  and items in the race;
- the room's name and the cabinets' numbers and addresses as the link saw
  them;
- this cabinet's own camera pictures: the camera is a web server reached
  through the same board requests, so its pictures are kept too, in a solo
  game as well (only when a camera source is set, `MKGP2PC_CAMERA`).

A folder was already private (the memory, the card); with this it holds
the other players' data too. It stays on the player's machine and the
developer's, and never goes into a repository or an issue. A player can
hand on a copy without the photos and names instead (next section).

**Size.** The blocks change little from one frame to the next, so each is
kept as its difference to the last block written at the same address
(runs of unchanged bytes are a count): the journal of a 5-minute linked
play was 1.0 to 1.3 MB on the host and 1.7 to 2.0 MB on the client (raw
the client's was 6.6 MB): 12 to 24 MB an hour, beside some 10 MB an hour
for the rest of the trail. A game without the link adds about 1.5 MB an
hour (the board requests the game makes anyway, one byte each). The
trail's limit of 64 MB is reached after about two hours of linked play
(some 6 hours of play without the link); after that a playback goes by the
wall clock (Step 3). A normal run only records: per frame it compares a
few hundred bytes with the last ones and appends the difference, in
memory. The linked races of the measurements above passed `link_soak.py`
(race clock 0.44 to 0.48 of real time under the software renderer, input
delay 32 to 39 ms on average); a side-by-side timing against a build
without the journal was not made.

### A copy to hand on

`mkgp2-gfx.exe --share <folder>` (in the settings program: 記録の控えを作る...
on the その他 page, or はい in the window that comes up after a crash or a
hang, `port/launcher/launcher.c`) writes `<folder>_share` next to the
folder (`port/platform/debug/share_copy.c`). What it holds, and what it
does not:

| File | In the copy |
| --- | --- |
| `stacks.txt`, `state.txt`, `input.txt`, `memory.txt`, the log (`gfx.log` of the game's folder) | as they are, but the user's folder becomes `%USERPROFILE%`, the account's name `<user>`, and network addresses (not 127.x, not the cabinets' own 192.168.29.x) `x.x.x.x` |
| `symbols.txt.gz`, `gx_fifo.bin.gz`, `gx_fifo_prev.bin.gz` | as they are (names of functions; the frame's drawing commands, which point at textures but do not hold them) |
| `card_start.bin` | the card's name replaced by letters Ａ to Ｅ in its pattern: as long as it was, with the same letter where it repeated one (テスト: ＡＢＣ; a card without a name keeps none), its sum made right. ＮＡＭＥ for テスト went out of step where the card was read: a name of another length makes the game read the disc another number of times there |
| `backup_start.bin` | every time attack record's name that is not one of the game's own, and the name of the last card the cabinet saw, replaced by ＮＡＭＥ; the records' sums and the file's CRC made right |
| `trail.bin` | everything but what the link wrote into the board's memory: the other players' photos, names, karts and driving, and the camera's pictures. The link's answers and the game's questions to it stay |
| `mem1.bin.gz`, `image.bin.gz`, `crash.dmp`, `frame.png`, `frame_small.jpg` | left out: the memory holds all of the above, the pictures may show it |

`share.txt` in the copy says what was replaced.

What is lost:

- The memory: `dump_inspect.py` has nothing to read (no heaps, no
  variables); the stacks, the `where:` lines and the log remain, which is
  where a crash is traced first (Step 1).
- A linked game no longer plays back: without the other cabinets' data the
  game goes apart where it first came in. The client of a two-copy race
  (dump at retrace 17,999, 39,430 blocks taken out) went apart at retrace
  824, in the link check at start-up, long before the entry: the
  `link journal: out of step` line says where. Up to there the playback is
  the same; the stacks, the `where:` lines and the log of the copy still say
  where the game was when it died.
- A game without the link plays back as before. A card play (card named
  テスト, the cabinet's record holding that name as the last card's; dump at
  retrace 14,999 in the grand prix race) and its copy (ＡＢＣ on the card,
  ＮＡＭＥ in the record): the copy played back the same over all 14,998
  retraces. A copy with only the record's names replaced: the same over
  14,998 too.
- The camera: with a camera source set (`MKGP2PC_CAMERA`), the camera's
  pictures are left out too, and a playback goes apart where the photo was
  taken.
- The names are only replaced, not the inputs that typed them: a playback of
  `input.txt` that includes a name entry types the same name again.

### Why the race drifted, and what the trail keeps

The countdown waits for Lakitu's voice to end (`clGameSingle::Update` asks
`RaceVoice_IsSilent`). When a voice ends depends on two things the inputs do
not fix: the times `OSGetTime` gives the game's thread (the clip's length
is held against them) and how far the sound library has got, which moves
on in 5 ms steps on the audio thread (SDL's callback runs `sndPCRender`).
The trail (`port/nogfx/os_min.c`, `port/gfx/audio_musyx.c`) keeps, for the
whole run:

- every time `OSGetTime` or `OSGetTick` gave the game's main thread, as
  runs: a loop that waits on the clock asks the same caller many times, and
  is kept as the caller, the count, the first value and the last. The
  profiling timers (`ScopedTimer`, `AccumTimer`, about 1000 reads a frame
  that only feed the timing overlay) are left out, by the name of the
  caller (`port/gfx/diag.c`), and so is the disc loader's wait between two
  reads of the same 1 KB page (`WaitIfSamePage` in `DVDLoad.cpp`: it spins
  66 µs and gives the game nothing). Which reads meet the same page depends
  on the letters of the card's name, so with it kept a copy with the name
  replaced went out of step where the card was read ("A copy to hand on").
- each time the audio thread ran the sound library's steps: how many, and
  after how many of the main thread's takings of the "interrupts" lock
  (`OSDisableInterrupts`, `port/nogfx/os_thread.c`), the lock those steps
  run under.
- which of the main thread's questions for an answer of the media board
  (`NetChan_HasReply`, `port/patches/src/triforce/amnet.c.patch`) found
  one.
- what the link gave the game: the link journal ("A linked race" above).

A playback hands the same times back to the main thread, caller by caller,
and runs the sound steps on the main thread at the same lock count, and
gives the media board's answers at the same questions. If the
game asks from another caller than in the recording, or the trail runs out,
the log says `trail: out of step at retrace <r>: ...` and the clock is the
wall clock from there on. A normal run only records: it reads the same
clock as before, a few bytes a frame (about 10 MB an hour with the link journal of a game without the link, in memory until a
dump writes it). Measured on Linux against main: boot to retrace 5400 of the
Grand Prix as fast as possible took 53.0 to 54.0 s with and without the
trail, and at normal speed the race's TIME at retrace 5400 was in the same
range (117.20 to 117.45).

### Comparing two runs: `MKGP2PC_FRAME_TRACE`

`MKGP2PC_FRAME_TRACE=<file>` writes one line a retrace:

```
<retrace> <flow> <screen> <rand state> <TIME bits> <x,y,z bits of each kart> L<lock takings> T<trail time bytes> S<trail sound bytes>
```

Two traces of the same inputs are equal up to the retrace the runs went
apart (`S` may differ in a playback, which merges sound steps). `L` is the
first to move when the game's thread took a different path.

## The motion check

`port/tools/motion_check.py` asks whether a change moved the karts. Run
with the time base and the sound following the frame counter
(`MKGP2PC_FRAME_CLOCK=1`, `MKGP2PC_AUDIO_DUMP` to nowhere), the game needs
no trail: the same inputs give the same run on any machine, at any speed.
Two runs on Linux and one of the Windows build under Wine gave the same
trace on all 7000 retraces of a Grand Prix (2027-01-01).

The check plays `port/tests/motion/gp.txt` (two coins, the menus, the
accelerator from the countdown, the wheel turned every 45 retraces: our own
inputs, no card, nothing of the disc) from a fresh cabinet to retrace 6000,
some 50 s of the race, and compares the `MKGP2PC_FRAME_TRACE` lines (flow,
screen, the random numbers, the race's TIME, every kart's position, without
`L`, `T` and `S`) with `port/tests/motion/gp.ref`: a hash of every 60
lines, so the repository holds no numbers of the game's. About two minutes
on Linux, two and a half under Wine.

```sh
python3 port/tools/motion_check.py --iso <image>            # Linux build with graphics
python3 port/tools/motion_check.py --iso <image> --wine     # Windows build under Wine
```

`windows_check.py` runs both as its check `motion`, so it runs before every
merge of a change of `port/` and in the daily sync with upstream
([upstream_sync.md](upstream_sync.md)). A change that should not alter what
the game does (names, types, the port's own code, an upstream sync) must
pass it. When it fails, the message names the first 60 retraces that
differ and where the trace is; to find the retrace itself, run the tool
with the build from before the change (`--exe <old build> --work <another
folder>`) and compare the two `trace.txt`.

A change that alters the game's motion on purpose (a fix of the game's
behaviour, a compiler change that moves the random numbers) makes a new
reference and says so in its pull request:

```sh
python3 port/tools/motion_check.py --iso <image> --update   # Linux build: writes gp.ref
python3 port/tools/windows_check.py --iso <image> --only motion   # the Windows build must agree
```

and commits `port/tests/motion/gp.ref` with the change, with a line in the
pull request on why the karts move differently now.

### The card play

`motion_check.py --play card` plays `port/tests/motion/card.txt` instead:
two coins, a new card bought, the menus, a Grand Prix race driven by the
control port's `autodrive` to the goal, the results, the card written and
taken out, and the title again (20 640 retraces). Besides the trace, the
card the game wrote has to be the reference's (`card.ref` keeps a hash of
it, not the card). The script is the `input.txt` of a dump of such a play
recorded with `card_life.py` (`MKGP2PC_FRAME_CLOCK=1`): the wheel of the
autodrive is in it line by line, as `ctl:autodrive_on` in a script steers
a little differently from the frame it starts (3 retraces later the karts
were apart). Played back by script it had the same trace as the recorded
play on all 20 640 retraces, and the same card; the Windows build under
Wine gave the same trace and card as the Linux build (2027-01-01).

It takes some 6 to 8 minutes, the Linux and the Windows build side by side
(three times the Grand Prix; `windows_check.py` took 20 minutes with it,
12 without), so a pull request's `windows_check.py` leaves it out; the daily sync runs it
(`windows_check.py --with card`, both builds), and so can a change of the
card's code (`--only card`). A new reference: `motion_check.py --play card
--update`.

## The rehearsal of 2027-01-01

Breaking the game on purpose: the script commands `crash`, `abort`,
`overflow`, `stand=<ms>` (the game's thread sleeps so long once a frame has
begun) and `hang` (`MKGP2PC_SCRIPT="1500 hang"`: it spins there for good), the control port's `crash` (also where
the retrace count stands still: the port's menu, the pause) and `w32 <symbol>
<value>` (a pointer of the game spoilt, so that the game's own code dies).

On Windows the same three on the event pump's fiber (video_aurora.c,
`modal_start`): `pumpcrash`, `pumpoverflow`, `pumphang`, inside Windows' own
loop if the window is held at that moment. A crash there is in a window's
timer called from inside the system, and Windows (and Wine: "KiUserCallbackDispatcher
ignoring exception") lets such an exception go by: the report was written and
the game ran on in whatever state the crash left. Since 2027-01-01 the game
ends at its next pump once a crash report is written (`mkgp2pc_diag_crash_check`),
with the exception's code, so that the supervisor says so. A hang in the pump,
where the game's thread waits outside its frame, is watched as well (`hang:` ...
`in the event pump`).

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
- Later the same day: `trail.bin` in every folder, `MKGP2PC_TRAIL_FILE`,
  `MKGP2PC_FRAME_TRACE` (Step 3).
- In the evening: the build without graphics writes `MKGP2PC_FRAME_TRACE`
  too, and with `MKGP2PC_RECORD=<folder>` the inputs its control port gave
  (`input.txt`, `backup_start.bin`, `card_start.bin`, `trail.bin`,
  `state.txt`; the port's command `record` writes them). A script file's
  lines are sorted by retrace when read. `reach_check.py --record` and
  `replay_check.py` use them ([reach_check.md](reach_check.md)).
