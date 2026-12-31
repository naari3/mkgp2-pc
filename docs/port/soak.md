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

`audio_frames` counts what was rendered for the sound device (32,000 a
second). The device asks and the mixer answers in the same call; there is no
queue between them that could grow.

