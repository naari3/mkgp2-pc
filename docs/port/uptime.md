# Left running for days

What happens when the game stays open for days or weeks: does a count run
over, does a sum of floats stop moving, does the sound or the clock drift?
Looked at on 2027-01-01, Linux (software drawing) unless said; nobody has
left a copy running for days on a real Windows PC.

In short: two faults of the PC version were found and repaired: the game
ended by itself after weeks, when the numbers Aurora gives to palettes were used
up, and the date stayed behind after a sleep or a pause. Nothing else
reaches a limit that matters within a year. Two faults of the original turned
up on the way (below).

## What counts up

`port/tools/uptime_census.py` copies all writable memory of a running copy
ten times and more and lists every value that rose (or fell) each time. Run
over the attract loop, 10 plays (solo, card, versus), the pause and the test menu,
the list is short, and every entry was looked up:

| Value | Size | Its limit at 60 frames a second | What happens there |
|---|---|---|---|
| The frame counts: `g_frameCounter` (the game's, used as a random seed), the retrace count, nav.c, the drive board's packets, Aurora's frame index | 32 bits | 2^31 after 414 days, 2^32 after 828 | Goes on (tried) |
| `g_texPaletteTotalLoadedSize` (the game's) | 32 bits | hours | Nobody reads it |
| `g_spriteHandleTypeCounts` (the game's; only ever counted down) | 32 bits | weeks | Nobody reads it |
| `g_spriteProfileTimes` (the game's) | float | a sum that stops growing after days | Nobody reads it |
| `HSD_PerfCurrentStat` | 32 bits | a day | Nobody reads it in play |
| The network board's packet counts `g_amNet.txCount`, `rxCount` | 32 bits | about a year | Only written to a log |
| Aurora's palette numbers (`sNextTlutObjId`; the game loads palettes anew for each sprite it draws) | 32 bits | 2^32 after about a year of the attract loop (138 a second measured), sooner where more is drawn: 41 days at 20 a frame | **Aurora ended the game on purpose** ("tlutObj ID overflow"). Repaired: the numbers start again at 1 (a changed copy of GXTexture.cpp, port/gfx/CMakeLists.txt). What had the old number was given up 600 frames after its last use |
| Aurora's texture numbers (6 a second), the port's texture epoch (only compared for equality) | 32 bits | years; 2^32 after about a year | The first would end the game like the palettes, after 20 years: left. The second goes on (tried) |
| Sound: MusyX's `macRealTime`, `synthRealTime`, `cycleTick`, the samples rendered | 64 bits | none | `macRealTime` and `synthRealTime` pass 2^32 after 4.7 hours (tried) |
| The network board's log position `g_amNetLogPos` (moves in the test menu) | 32 bits, unsigned | 2^32 after a month in the test menu | Goes on: only its low 12 bits are used |
| Bytes of drawing commands sent (Aurora's `sPublished`) | 64 bits | none | |
| Milliseconds and nanoseconds of the port (link, camera, pace, stall watch), Dawn's and the C library's own | 64 bits | none | |

No float that is drawn, heard or steered by grows without end: the
animations, the sky, the engine sound and the timers all start again with
their scene. `OSGetTick` itself starts again every 106 s, on the cabinet too,
so that is part of every play.

## Over the limit

`port/tools/uptime_check.py` sets these values just short of 2^31 or 2^32 in a
running copy (gdb) and plays on.

- **No graphics, two linked copies**, 14 plays (races, races with a card,
  versus, the attract loop), one limit after the other, each 400 to 4,000
  frames into the play: 28 times over, every play to its end and every card
  written.
- **Pictures and sound**: the plays of screen_check.py (boot, menus, a Grand
  Prix race to its goal) once as they are and once with Aurora's, the port's and
  the sound's values just short of 2^32, frame by frame on the same clock.
  All 40 pictures (8, 12, 20) are equal, and so is every sample of the sound
  (50 s of the menus, 228 s of the Grand Prix).
  Before the repair each of the three ended with "tlutObj ID overflow".

## The date

The game's clock leaves out the time the computer sleeps and the time the
game stands still (P, the Esc menu), so that no wait inside the game runs out
meanwhile ([interruptions.md](interruptions.md)). The date was made from the
same clock: a game left open over a night's sleep showed the day before in the
test menu, on records and on the card, for as long as it stayed open. Now
`OSTicksToCalendarTime` (port/nogfx/os_min.c) gives the computer's date when it
is asked about "now" and the two are more than 2 s apart; it also follows when
the computer's clock is set. The waits still go by the game's clock, and so do the
cabinet's hours of operation and the length of a play (OperationClockState.cpp),
which would otherwise count the sleep, or a day when the clock is set back.

## Faults of the original

In docs/notes/original_bugs.md, the same in the port:

- A play that goes past midnight takes a day off the test menu's TOTAL PLAY
  TIME (`uptime_check.py midnight`).
- The drive board's 60 s without an answer never come, because the seconds
  start again every 13.3 s.

## Not covered

Memory and handles over many plays: [soak.md](soak.md). A Windows driver left
running for days, and the real sleep of a computer, can only be seen on a PC.
