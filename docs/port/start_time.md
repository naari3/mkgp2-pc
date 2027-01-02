# From launch to the title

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
  (census.md, "Rethink"). Starting before it is through would bring those back.
- The first start after an update compiles the new rows' shaders. Blobs belong to one machine's
  driver and Dawn, so they cannot be shipped.
- Later the same day the list grew to 2,320 rows (long_frames.md): first start 84 s and later starts 3.5 s in CI's Windows.
