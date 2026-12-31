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
