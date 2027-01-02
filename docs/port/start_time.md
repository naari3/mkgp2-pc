# From launch to the title

## Since 2027-01-02: a part before the title, the rest behind it

An update that adds rows makes the first start compile them all: with 2,320 rows 61 to 84 s in CI's
Windows, before anything was seen but a count in the title bar. Now:

1. **Before the game starts**: the 228 rows the screens before a race draw with. They are marked with
   `first_frame_used` 0 in the shipped list. `python3 port/tools/pipeline_cover.py --sets screens --mark` finds them by
   playing: the attract loop up to its demo race, the test menu, and the selection screens with each of the
   13 characters, without a card, with one, and for the time attack (41 plays, 5 minutes).
2. **Behind the title and the menus**: the others, on the added threads (`shader_threads.h`; two
   cores are left to the game). Aurora's own thread is kept for what the game itself waits for. Until the list is
   through, a picture outside a race waits for a pipeline it lacks; it does not leave it out.
3. **Before a race** (the attract loop's too): the loading is held until the whole list is there (`list_wait` in
   `video_aurora.c`), with all threads. So a race meets what it met before: everything is ready.
4. **Network versus** cannot be held once the copies have met (3 s without a word ends the link), so the
   rest is waited for when it is chosen, one frame before the copy claims a number (`mkgp2pc_linkflow_starting`).
   A copy whose link is on from the start (`MKGP2PC_LINK_MODE=arcade`) waits for everything at the start.

While the game is held, longer than half a second, a panel in the picture says what it waits for and how far it
is, and the title bar counts as before. The hold for enlarged textures shows it too.

| | Before the game, first start | Rest ready |
|---|---|---|
| Linux, software Vulkan, 4 cores, before | 6.3 s | |
| the same, now | 1.3 s | 11 s after the start, in the middle of the menus |
| CI's Windows, D3D12 in software, before | 61 to 84 s (later starts 3.0 to 3.5 s) | |
| the same, now | **4.9 s** (0.1 to 0.2 s at later starts) | at most 63.8 s more on all four threads (3.6 s at later starts); not measured in a play there |

Tried on Linux: coins and the item button at once into a race (the list was through at retrace 651, the race
came at 1,931); one thread only and no frame limit, so that the demo race came early (its loading was held 9.2 s);
network versus with one thread (held 11.0 s when chosen, then cabinet 1 as usual). While the rest is made the
menus stay smooth: on CI's Windows (D3D12, `gfxtest.py`'s set `behind`, the list of a first start being made)
600 frames came 59.94 times a second, the longest 18.0 ms. On Linux, where the four cores also draw the
picture, one frame in two runs of 900 took over 25 ms. (The ten frames of 30 to 37 ms first written here came from a
run with a second copy of the game beside it.) Tried and left out: the added threads at low priority
(Linux: 9 frames more than 2 ms late before, 0 after; D3D12: 0 and 0), one thread in place of two (not through
after 900 frames), a rest of 5 ms after each pipeline (no better, 4 to 6 s longer).

Races: `screen_check.py`'s 49 pictures are equal to the pixel, and two Grand Prix races on autodrive, entered at
once at full speed (loading held 12.2 s), made no pipeline while running.

The log: `shaders: N pipelines prepared before the game in X s, T threads; M left to the title and the menus`,
`shaders: the whole list ready at retrace R, S s after the game began`, and, if it came to that,
`shaders: race loading held S s at retrace R for the last N pipelines`. `MKGP2PC_WHOLE_LIST=1` waits for all of it
before the title.

## The list on several threads (PR 384)

Measured 2027-01-02 in the cloud (Linux, software Vulkan, 4 cores; 16:9, scale 2.25, MSAA 4x), on
the candidate `1034a437e` and after the change below. Seconds after launch.

| What | Takes |
|---|---|
| window, device, lists read, disc image opened | 1.3 |
| **pipelines of the shipped list made before the game starts** | 10 to 14 |
| the game's own start to the title | 0.4 (at full speed; it is a second or two of the game's time) |

So the time is the list, nothing else. The list grew from 780 rows (the build on the PC, `e83af8e2`)
to 1,400 as more of the game was played for it, and Aurora compiled it on one thread.

| List, threads | First start | Every later start |
|---|---|---|
| 780 rows, 1 thread | 8.3 | 5.7 |
| 1,400 rows, 1 thread | 14.2 to 14.6 | 9.9 to 10.5 |
| 1,400 rows, 3 threads | 5.0 | 3.4 |

- **Not only the first start.** The blob cache (`dawn_cache.db` in the user folder) keeps compiled
  shaders; the pipeline objects are made at every start. A software driver compiles them again, so
  the later starts are slow here. Direct3D 12 in CI: see below.
- **Not the repair of a hires folder.** With a folder being repaired 10.3 s, a repaired one 10.1 s, hires off
  9.9 s (1 thread); 3.7, 3.4, 3.3 s (3 threads). It runs at idle priority.

## What was changed

`port/gfx/shader_threads.h` and `mkgp2_aurora_changed(… gfx/pipeline_cache.cpp …)` in
`port/gfx/CMakeLists.txt`: up to four threads (cores less one) compile the list while the game is
held. The added threads take from the list only and end 5 s after it is through. A pipeline first met
while the game runs goes to Aurora's own single thread as before, so a race gets no more work
beside it. `MKGP2PC_SHADER_THREADS=N` asks for another number, 1 is the old way; the log says
`shaders: N pipelines prepared before the game in X s, T threads`.

Checked:

- Direct3D 12, CI's Windows (software card, 4 cores; `gfxtest.py`, 1,571 pipelines with the made-up scenes'):
  first start 57.3 s before, **35.0 s** now; later starts 2.4 s before, 1.2 to 1.4 s now. From this
  run on the `pipelines` set of CI deletes the compiled shaders first, so the log keeps showing a first start.
- Wine, `windows_check.py --build`: every check; the list took 6.4 s.
- Six first starts in a row with eight threads: all 1,400 made each time. Six runs ended after 3 retraces with
  the list still being made: each ended cleanly.
- One Grand Prix race of 12,800 retraces with hires, before and after: no slow frame with a pipeline made in it, 80 and 76 frames over 25 ms
  in the software renderer, lowest free address space 1,314 and 1,282 MB.
- On real Windows: not tried. The build on the PC prepared 133 rows in 0.2 s at a later start
  (2026-11-12), and a new row cost it 17 to 61 ms, so 620 new rows are 10 to 40 s on one thread at
  the first start after the update.

## What stays, and why

- The list itself: each row left out is a stall of 17 to 90 ms in some race instead
  (census.md, "Rethink"). Starting a race before it is through would bring those back.
- The first start after an update compiles the new rows' shaders. Blobs belong to one machine's
  driver and Dawn, so they cannot be shipped.
- Later the same day the list grew to 2,320 rows (long_frames.md): first start 84 s and later starts 3.5 s in CI's Windows.
