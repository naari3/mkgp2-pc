# The long frames of a race

What the frames over 25 ms of a race are, which of them a real PC would show too, and
how to tell them apart in `gfx.log`. Measured 2027-01-02 in the cloud (32-bit Linux, 4 cores, no
graphics card: the processor also draws the picture), on the candidate `e37db5291`.

## Result

- The 76 frames over 25 ms in one Grand Prix race (start_time.md) are the cloud's: the processor
  that draws the picture takes the time away from the game.
- Nothing the game or the port does in a running race (files, memory, sound, records, the card)
  made a frame long.
- One thing could show on a real PC, not as one of the 76: pipelines missing from the shipped list. Repaired, see below.

| Run | Race frames | Over 25 ms | Remark |
|---|---|---|---|
| The same race twice, same inputs, software renderer | 8,203 each | 22 and 17 | no frame long in both; the work of the worst frame common to both was 8.3 ms |
| The same race twice, every frame made, no picture drawn (`MKGP2PC_BACKEND=null`) | 13,318 each | 0 and 0 | longest 12.4 and 5.4 ms, median 2.5 ms |
| Real speed, 16:9, hires, card, backup memory, trail and records written, no picture drawn | 11,500 | 0 | no running frame took 14 ms of work; `sleep` never late |
| All 55 Grand Prix courses, another character each time, items, hops, off the line now and then, no picture drawn | 877,551 | | in no frame more than 9.7 ms of work, or 9 ms for the disc or the lock |

What does take long lies at the two ends of a race, where the picture stands or changes anyway:
the first two frames (19 and 35 ms) and the two in which the results take over (19 and 48 ms:
their pictures are waited for on purpose, hires_textures.md).

## Missing pipelines

An item or a hit gives a kart a tint (`KartVisualState`), made with one more
TEV stage. So every material of every kart needs a pipeline of its own for the tint, and another with
the course's fog. The shipped list came from played races, which meet these one
by one: a sweep over the courses with another character each time still met 1 to 4 new ones in some races.
Outside loading a draw whose pipeline is not ready is left out until it is made (60 to 300 ms on D3D12),
so a part of the kart is missing for a moment, once per machine; around loading the frame waits instead.

`port/tools/pipeline_cover.py` brings them up on purpose: 13 characters with 3 karts on a course without fog and
one with it, then every Grand Prix course, all karts going through all tints while the
player is given and struck by one item after the other. It found 916 that the list of 1,400 lacked; the
courses at the end of the run added almost none. The 55 courses played afterwards with the new list met 4 more, in 3 races (added too: 2,320). Run it again after a change to how karts or items are drawn:

    python3 port/tools/pipeline_cover.py --exe build/pc-gfx/cmake/mkgp2-gfx --iso THE.iso --merge

A longer list costs time at the start and memory. Measured with 2,316 rows (`gfxtest.py` set `pipelines`, 2,495 with the made-up scenes'):

| Where | First start | Later starts | Address space taken |
|---|---|---|---|
| CI's Windows, Direct3D 12 in software | 35.0 -> 79 to 84 s | 1.4 -> 3.1 to 3.5 s | 0.95 -> 1.06 GB |
| Linux, no picture drawn | | 1.7 s | |

On the PC a row cost 17 to 61 ms (2026-11-12), so the 1,540 rows its build of 12-22 does not have are estimated at
7 to 30 s on four threads, once. Not tried there.

The software drivers of the cloud keep about 1.5 MB in the process for each, and 2,320 do not fit in 4 GB.
So the list stops when less than 1,200 MB are free (`MKGP2PC_SHADER_ROOM=<MB>`) and the log says
`shaders: N of the list not prepared`: about 1,530 of them are made on Linux and 670 under Wine, whose software
driver leaves less. The new rows come last. On Direct3D 12 a row takes about 0.1 MB and all are made.

## Reading gfx.log

Every frame longer than `MKGP2PC_SPIKE_MS` (25) has a line:

    spike: retrace 7712 frame 41.0 ms: game 38.2 end 0.3 events 0.1 sleep 0.0 (late 0.0) retrace 0.0 begin 2.4 |
    pipelines +0 (0 waiting) textures +0 (0 KB) disc 0.0 ms 0 KB lock 0.0 ms cpu 3.1 ms

| What is large | What it was |
|---|---|
| `game`, and `cpu` about as large | real work of the game or the port in this frame: worth a report, it comes again at the same place |
| `game`, but `cpu` small | the thread did not run: another program had the processor, or it waited (`disc`, `lock` and `pipelines` say for what) |
| `end` or `begin` | the graphics card or its driver is behind |
| `sleep` with a large `late` | Windows woke the program too late |
| `pipelines +N` | a pipeline the list lacks |
| `textures +N` with many KB | textures handed over for the first time |

CI's `pace` set checks `cpu` on Windows: 200 ms of work and 200 ms asleep. `cpu` is the processor time of the game's thread during `game` (-1.0: not known yet, in the first second).
Lines marked `[loading]`, and those at the start and the end of a race, are loads.
