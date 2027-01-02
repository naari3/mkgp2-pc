# Playing on and on: what the process uses

`port/tools/soak.py` plays many games in one running copy (or two linked
ones) and asks after each, back at the title, what the process uses: `usage`
on the control port ([control.md](control.md), `port/platform/debug/usage.c`).

```sh
python3 port/tools/soak.py --iso ISO --plays 70                  # two linked copies, no graphics
python3 port/tools/soak.py --iso ISO --exe build/pc-gfx/cmake/mkgp2-gfx --copies 1
python3 port/tools/soak.py --iso ISO --exe port/tools/wine_gfx.sh --copies 1
```

The program is a 32-bit one. It ends when no hole of its address space
(4 GB) is large enough for what is asked, so look at `space_used` and at
`space_largest`, the largest hole. Both are looked at in the same moment of
the attract loop (400 frames after the title was asked for); in between, the
attract loop itself loads and frees courses, 2 to 13 MB of the game's heap.

For linked races only, with 2 to 4 copies, players leaving in a race or at
the title and coming back, rooms made anew and waits at the title, and the
race speed, input delay and rank agreement of each race:
`port/tools/link_soak.py` ([census.md](census.md) section 95).

The `card` plays start from an empty card slot: the first one buys the card
in the game (a second coin), and every card play after it has to write the
card with one play less left. Before 2026-12-31 the card was a blank one
with no plays left, which the game gave back unread, so no card was written.
One card through its whole life, every write compared with the play:
`port/tools/card_life.py` ([census.md](census.md) section 97).

`full`, `renew`, `remake` and `restart` are played only when `--what` names
them. `full` switches full screen (as Alt+Enter) 2 to 4 times on the title,
a selection screen and in the race, and leaves it off; each switch must
report "changed 0 times" ([fullscreen.md](fullscreen.md); only the build
with graphics). `renew` sets the card's REMAIN to 0 first, so that the card
screen asks for the renewal (two coins); `remake` takes the card file away
and buys a new card in the game; `restart` ends the copy (`quit`, as the
window's close box) and starts it again in its folder, then plays with its
card. After a restart the numbers of that copy are compared only from its
last start. `--ini` gives each copy a settings file (MKGP2PC_INI), and
after every play that file (all but `fullscreen`) and the card
(`mkgp2card.check`) must read as before. `--desktop 1280x720` runs each copy
with graphics on an Xvfb screen of that size with openbox, so that full
screen really covers a screen. With `MKGP2PC_SPIKE_MS` the long frames of
the first and second half of the run are compared.

`vcard` is a network versus game with each copy's card: the copies must
meet (one host, all racing), and every card must be written with one play
less. `vleave` is a linked card game that one copy leaves the Esc menu's way
(back to the title) at the character select, in the race or at the goal; the
others see the link error and leave, or play on, and every card must still be
readable afterwards. Before a linked game each copy buys its card in a play
of its own; buying it with the second coin of a linked game lands on another
screen. The copies wait at the entry screen until each counts the others
(`Copies.met`), or the entry closes with one of them outside it and it plays
alone.

`slots` in each line is what the control port's `slots` says at the title,
in this order: the port's slots for the game's threads, message queues,
alarms and alarms armed (`port/nogfx/os_thread.c`), the media board's
requests waiting for an answer and answers not yet taken, the link's sockets
and connections, the socket library's numbers with a request open, and the
taken request channels of the game's network library (`g_amNetChans`,
`src/triforce/amnet.c`, 64 of them). Each must come back to where it was:
the run fails when one holds more at the end than at any time in its first
half. `link_soak.py` samples the same after every race. See "Linked card
games in a row".

`audio_frames` counts what was rendered for the sound device (32,000 a
second). The device asks and the mixer answers in the same call; there is no
queue between them that could grow.


## Results (2026-12-31)

All in the cloud: Linux, and Wine for the Windows program. Nothing here was
measured on a real Windows PC or its graphics driver.

| run | plays | address space used, start to end | threads, handles |
|---|---|---|---|
| Linux, no graphics, two linked copies, everything mixed | 70 | 89 to 90 MB, flat | flat |
| Wine, no graphics, two linked copies, everything mixed | 15 | 1133 MB, flat | 4, 43, flat |
| Wine, with graphics, everything mixed | 30 | 1316 to 1318 MB | 15 threads, flat |
| Linux, with graphics, the same course, hires on | 16 | 2321 to 2356 MB, less each time | flat |
| Linux, with graphics, the 55 courses in turn, hires off | 77 | 1759 to 2316 MB in the first round, 2316 to 2330 in the second | 15 threads, flat |
| Linux, with graphics, the courses in turn, hires on, before the fix | 17 | 1984 to 3898 MB, then a crash | flat |
| the same after the fix | 70 | between 1.7 and 3.2 GB; the largest free piece stays at 487 MB in the second round | 17 threads, 21 handles, flat |
| Linux, with graphics, the courses in turn, the whole hires folder (17,971 files, x4 courses) | 6 | 2765 to 2918 MB at the title, 2797 at the end; 875 MB free at the least, nothing refused | flat |

The game's own heap comes back to the same few values in all of them, and
the rendered sound keeps up with the clock.

The numbers with graphics are higher here than on a PC: the cloud has no
graphics card, and the software driver keeps every texture in the memory of
the process.

Since then a picture is also refused when it has no room, and `gfx.log` says
how close it came (`space:`): [hires_textures.md](hires_textures.md) "When the
address space gets short".

With the whole folder one course and its menus take 0.6 GB here, and the pictures
were given up only once: the next check compared the free space with that of the last
time and took it for no help. Now they are given up whenever space is short
and 100 MB or more of them are held.

Two faults were found:

- **hires on, course after course.** Every replacement picture shown once
  stayed loaded (100 to 300 MB for a new course with textures at four times
  the size) until the 4 GB were full. Aurora's own limit for them is 4 GB,
  which a 32-bit program never reaches. Now they are all given up between two
  flows outside a race when less than 1200 MB, or no piece of 400 MB, is left
  (`mkgp2pc_hires_flow_changed`, `gx_shim.cpp`).
- **A network game after the test menu.** The arcade program leaves the test
  menu only by starting the machine anew, and frees the link's buffers on
  the way. The port's Esc menu also leads from there to the title. After that
  the copies still connected, but this one never sent or took a byte: one
  went on alone and the other stayed in the entry screen for good.
  `FlowDispatcher::TransitionTo` now sets the link up again. (And drops the
  open requests of the old link first: without that the sanitizer build showed
  the answer to an old accept being written into the deleted listener.) `--what join`
  plays exactly this.

## With all the records on (2027-01-01)

Does what is kept for tracing a crash ([crash_trail.md](crash_trail.md): the real-time
trail, the inputs, the trail of screens) cost anything in a long play? Two builds side by side, Linux
with graphics, naari3's settings: 16:9, 1920x1080, MSAA 4x, the whole hires folder
with courses at four times the size, card unit on. 21 plays each, the same ones (card, race,
courses, races left, test menu, attract loop): 306,000 retraces, 85 minutes of play.
`b2af5f4e1` has no trail yet; the other build is main with PR 332.

| back at the title, median of the first / second half | b2af5f4e1 | with the trail |
|---|---|---|
| private memory | 1252 / 1265 MB | 1254 / 1272 MB |
| address space used | 3084 / 3110 MB | 3081 / 3092 MB |
| the game's heap | flat | flat |
| threads, handles | 20, 19 | 20, 19 |
| the copy's folder (nearly all of it the log, with every frame above 6 ms) | 3.9 MB | 3.9 MB |

The trail shows as some 7 MB more. Nothing of it is written to the disk while the game
runs; only a dump writes it.

Two copies and the software renderer share four cores there, so the long frames say
little: counts of both builds differed by half either way from one pair of runs to the next. So
one Grand Prix race by script (`port/tests/motion/gp.txt`, 2,990 frames of it) was run alone,
five times a build in turn, with one picture every 5 s. The game's own part of a frame, without the
drawing:

| | median | 99 % | longest |
|---|---|---|---|
| b2af5f4e1 | 1.9 ms | 2.7 ms | 3.0 ms |
| main with PR 324 to 329 | 2.0 ms | 2.7 ms | 3.2 ms |
| the same with PR 330 and 332 | 2.0 ms | 2.8 ms | 3.2 ms |
| b2af5f4e1, a second time | 2.0 ms | 2.8 ms | 3.4 ms |
| `470576941`, PR 334's answers of the media board in the trail too | 2.0 ms | 2.8 ms | 3.2 ms |
| `470576941`, later the same day | 2.0 ms | 2.6 ms | 3.4 ms |
| `6339552f3`, in turn with it | 1.9 ms | 2.7 ms | 3.7 ms |
| `6339552f3`, later | 2.0 ms | 2.7 ms | 3.4 ms |
| `ee0489758`, in turn with it | 2.0 ms | 2.8 ms | 3.5 ms |
| `ee0489758`, later (four runs each) | 1.6 ms | 2.2 ms | 2.9 ms |
| `4ffe073aa`, in turn with it | 1.6 ms | 2.2 ms | 3.1 ms |

(Each frame's shortest of the five runs, so that what the machine did besides is left
out: a hitch the recording made would come at the same frame every time.) No difference beyond that
between two runs of one build.

```sh
MKGP2PC_ALLOW_CPU=1 MKGP2PC_ASPECT=16:9 MKGP2PC_SCALE=2.25 MKGP2PC_MSAA=4 MKGP2PC_HIRES=1 \
MKGP2PC_HIRES_DIR=<folder> MKGP2PC_FAST_SHOW_HZ=5 MKGP2PC_SPIKE_MS=6 \
python3 port/tools/soak.py --iso ISO --exe build/pc-gfx/cmake/mkgp2-gfx --copies 1 --plays 20
```

`MKGP2PC_FAST_SHOW_HZ=0.5` is too few here: frames not shown keep what they
loaded, and the software driver has the textures in the same 4 GB, which ran out at the second
course. Not measured on real Windows.


## Linked card games in a row (2027-01-01)

Two linked copies with cards, `--what vcard,vleave`, in the cloud (Linux, and
Wine for the Windows program).

- **The 21st entry never linked.** On Linux, at the 21st network entry in one
  run (any mix of races, leaves and entries left at once), both copies
  connected but no byte went over, and the entry screen ended in the link
  error; from then on no entry linked. Every request of the game to the
  network board takes one of 64 channels until the game reads its answer.
  When the port switches the link off at the end of a network game
  (`mkgp2pc_netlink_set_active`), the listener's accept and the connects to
  the cabinets that are not there are still open; `mkgp2pc_acsock_forget`
  then took the answer when it was there and otherwise let the channel go
  unseen. The answer came a retrace later and kept the channel: three each
  time on Linux (one under Wine, which is why 24 plays there passed), so at
  the 21st entry the link's select and receive found no channel. The arcade
  program never loses its sockets that way. Now the channel is given back
  with the request, and the late answer finds nobody waiting and is dropped
  (`port/patches/parts/acsocket.inc`). Entry after entry: 45 of 45 linked,
  4 to 5 channels taken during an entry and none at the title.
- **The card after the Esc menu (PR 332).** After one copy left a linked card
  game through the Esc menu, its card stayed in the unit, was read by the next
  play and written at its end; the next linked game met as usual.

| run | plays | linked races, games left | result |
|---|---|---|---|
| Linux, unpaced, before the fix | 20 of 60 | 16, 4 (select, goal) | the 21st play's entry never linked (above) |
| Wine, unpaced, before the fix | 24 | 14, 10 (race, goal, select) | passed; handles 41 to 43, memory flat; request channels +1 a game |
| Linux, 60 frames a second, three pairs | 16 each | 30, 18 (select, race, goal) | passed |
| Linux, unpaced, after the fix | 60 | 41, 19 (select, race, goal) | passed |

Memory, threads and handles stayed flat in all of them, and every card had the
plays it should. `private` grows by about 1 MB an entry when only entries are
played, up to the 82 MB that races reach at once: memory touched for the
first time, not a leak.

### The other fixed tables (2027-01-01)

The same kind of fault was looked for in every fixed table that the port
fills for the game or that the port's own cuts can leave taken, and `slots`
now counts them (see the top of this page):

| table | size | given back when | at the title, in every run below |
|---|---|---|---|
| the port's slots for the game's threads (`port/nogfx/os_thread.c`) | 32 | never; one per OSThread address | 2 |
| message queues | 32 | never; one per queue address | 2 |
| alarms, alarms armed | 64 | OSCancelAlarm | 0, 0 |
| media board: requests waiting for an answer, answers not taken (`mediaboard.c`) | 64 each | when answered, when taken | 0, 0 |
| link sockets, connections (`netlink.c`) | 64, 48 | the game's close; the link switched off | 0, 0 |
| socket library: numbers with a request open, request channels | 64, 64 | the answer read; `mkgp2pc_acsock_forget` | 0, 0 |

The port takes sockets away under the game in one place, the link switched
off in the attract loop after a network game (`mkgp2pc_netlink_set_active`),
and what the game still held is dropped in `mkgp2pc_link_forget_old` (the
fix above) when the next network game makes its link objects anew, and when
the test menu is entered or left. The Esc menu leads to the title by the
game's own flow changes, and the link goes off there as after any game. Not looked at: the
sound library's voices, which it takes back from the oldest sound when all
are busy, so none can run out for good.

`link_soak.py` now also has `sitout`: with 3 or 4 copies, one (with four one
or two) stays at the title, so races go between 2, 3 and 4 cabinets.

### Numbers that change hands (2027-01-01)

`link_soak.py --copies 4 --card` on a LAN, race 11: one copy said "network
versus: four cabinets are already there" and played alone, while the other
three raced. A copy counts a cabinet number as taken for 3 s after it last
heard it announced (once a second). In race 9 one copy sat out and the
numbers changed hands; after race 10 the copies came back to the title one
after another and coined again at once. A copy that had given up one number
and claimed another then stood for both for up to 3 s, and a copy's own last
announcement, when it arrives after its link went to sleep, counted its own
old number as another's. With four copies the one that came last found no
number free. Now a copy whose link goes to sleep says so ("MKGP2PC0" and its
address, twice; older builds drop it), and whoever hears it forgets that
number at once, the copy itself included (`goodbye_send`, `netlink.c`).

Four copies entering and leaving the entry screen, one after another, with
the numbers changing hands each time (a scratch test, 24 rounds each): the
numbers now follow the order of the coins; before, a copy often kept a number
because the others' old ones still counted. Neither build played alone there:
it needs the last coin within those 3 s, which the soak's card screens gave.
