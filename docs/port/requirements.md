# What computer the game needs

For a player's own computer and for a friend's who wants to race along.
Measured on 2027-01-01; where only a stand-in was tried, it says so. Real
Windows PCs the game has run on: Windows 10 and 11 with an RTX 3060 Ti and an
RTX 5070 Ti, nothing older and nothing by Intel or AMD.

| | needed | what happens without it |
|---|---|---|
| Windows | 10, version 1903 or later, or 11; 64 bits, or 32 | before 1903 files whose names are not in the system's code page are not found ([launcher.md](launcher.md)). Windows 7 and 8 were never tried |
| Processor | any x86 with SSE2; two cores or more advised | see below |
| Graphics card | Direct3D 12 or Direct3D 11, with the maker's driver | a window says why and the game ends, or asks first |
| Its memory | 1 GB; 2 GB with the enlarged textures | a window says what to turn down |
| Display | any size and rate | the game keeps its own 59.94 frames a second |
| Language of Windows | any; the settings program and the windows are in Japanese (the menu in the game also in English) | |

## Processor

The game's floats have to come out the same on every computer, or a time
attack ghost leaves its line. All of it is SSE2, and the one faster
instruction used when the processor has it (FMA, 2013 and later) gives the same
bits as its replacement ([float_math.md](float_math.md)). Tried with qemu as a
Core 2 of 2006, which has no FMA, AVX or SSE4 and stops a program that uses
them:

- the self-test passes; 53 mathematical functions, 20,000 calls each: the
  same results as on the cloud's Xeon, with and without FMA;
- two ghosts (`ta_cup1_short`, `ta_cup1_shortR`) reach the goal in the same
  frame, with the same time;
- a linked race, that Core 2 against the Xeon, in real time: both reach the
  goal and return to the start.

Dawn, Microsoft's shader compiler, SDL and zlib hold newer instructions
too. Most of them stand visibly behind a question to the processor, the rest
look like the vector halves of Microsoft's own library, which asks as well;
SDL and zlib choose by name (`_SSE41`, `_AVX2`). Read only: these DLLs were
not run on an old processor.

**Few cores.** The graphics build, held to one core (`taskset`), races solo
to the goal at the game's own pace, with every thread running and nothing
drawn (`MKGP2PC_BACKEND=null`); with two cores the same. The work of a real
card's driver comes on top, so two cores are advised.

## Graphics card

Aurora tries Direct3D 12, Vulkan, Direct3D 11, in that order, or first what
the settings program says.

- **Direct3D 11**, for a card or driver without Direct3D 12, **and Direct3D 12
  with Windows' old shader compiler** (d3dcompiler_47.dll; what Dawn takes on
  cards without shader model 6, tried by leaving dxcompiler.dll out): the 26
  made-up pictures come out as with Direct3D 12 and as the console's formulas
  say, CI's Windows, drawn in software ([gfxtest.md](gfxtest.md)). In CI at every
  change. The game itself has not been seen with either.

- **None of them works**: before, the game went on with a black window and
  not a word. Now `display: no graphics card the game can draw with` is in the
  log, a window says it (only when the settings program started the game) and
  names the likely reasons: no driver, a virtual machine or remote session, a
  card older than Direct3D 11. Tried under Wine.
- **Windows draws with the processor** ("Microsoft Basic Render Driver",
  when the card has no driver): Direct3D 12 presents it as a card, so
  the game started, much too slow, without a word. Now a window asks whether to
  go on (`slow_graphics_card`, port/gfx/video_aurora.c). CI's Windows has just
  that, and its log has the line; the window itself was not seen.
- **The card's memory is used up**: the game cannot go on, as with a lost
  device ([interruptions.md](interruptions.md)). The window at the end now
  names the reason and what to turn down (`gfxtest.py --only full` fills the
  memory until Direct3D 12 refuses, CI's Windows). On Windows a full card usually
  becomes slow first, because Direct3D moves things to the computer's memory.

How much it takes, by Dawn's own count (Linux, a Grand Prix race, 16:9 but for the first; the
driver's own share is on top), in the log as `gpu: N MB of graphics memory`
after each race (on Windows with Direct3D only):

| | MB |
|---|---|
| 640x480 | 430 |
| 1920x1080 | 501 |
| 1920x1080, MSAA | 553 |
| the enlarged textures of a race | 250 to 600 more ([hires_textures.md](hires_textures.md)) |

## Display

The game goes by its own clock and never waits for the display: 50, 60, 120 or
144 Hz change which frames are seen, not the speed ([census.md](census.md)
section 85 has the table).

## Another language of Windows

CI's Windows is an English one: the self-test, the pictures, the saved
files, the settings program with Japanese and mixed names of folders and disc
images, and the link all run there at every change. The game's texts bring
their own font. The port's menu takes Meiryo, Yu Gothic or MS Gothic; every
Windows 10 and 11 is said to have the last two, in any language, and CI's English
one loaded Yu Gothic. Numbers
in the settings are written with a point everywhere: the program never
takes over the system's number format (no `setlocale`).

## Not covered

No Intel or AMD card, no laptop, no PC older than 2020 has run the game as far as
this page knows. The first thing to ask such a player for is `gfx.log`: its
head names the processor, the card, its driver and the back end.
