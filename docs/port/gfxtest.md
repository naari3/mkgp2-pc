# Pictures without the game: Direct3D 12 in CI

The port draws with Direct3D 12 on Windows, but the machines it is worked on
have only Linux, where the same code goes through Vulkan; Wine gives Vulkan
too. `MKGP2PC_GFXTEST=<folder>` makes the graphics executable draw made-up
scenes in place of the game, write a picture of each and leave. No disc image
and nothing of the game's is needed, so CI runs it on Windows, where Windows'
own software renderer (WARP, "Microsoft Basic Render Driver") stands in for a
graphics card.

```sh
python3 port/tools/gfxtest.py --exe build/pc-gfx/cmake/mkgp2-gfx           # Linux, Vulkan (llvmpipe)
python port\tools\gfxtest.py --exe build\pc-gfx-win\dist\mkgp2-gfx.exe     # Windows, Direct3D 12
```

CI also runs the sets `plain`, `msaa` and `scale` with Direct3D 11, and `plain`
with Direct3D 12 but without `dxcompiler.dll`, which is what older cards get
([`requirements.md`](requirements.md)).

The second line works on a PC with a graphics card as well and then tests
that card and its driver (`--backend vulkan` or `d3d11` for the others).

## What is drawn

`port/gfx/gfxtest.c`, through the same functions as the game's calls
(`gx_shim.cpp`, then Aurora):

| Scene | Contents |
|---|---|
| tev | 48 single stages with every kind of input, add and subtract, bias and scale; the eight compare operations; two stages past 0..255 |
| blend | 36 pairs of factors, subtraction, colour writes off, sprites' blends over a gradient |
| alpha | the eight tests below, at and above the limit, two tests joined in four ways, over a slope |
| depth | the eight tests in front, level and behind; writes off; slabs that cut through each other |
| fog | the five kinds with a perspective view |
| fogfar | the two fogs of the DK cup at eight distances, far plane 32000 ([`tev_check.md`](tev_check.md)) |
| textures | I4, I8, IA4, IA8, RGB565, RGB5A3, RGBA8, CMPR, C4 and C8 with three kinds of palette, near and linear; clamp, repeat, mirror; swap tables |
| mips | the level chosen at 8 sizes with bias -4 to +3.97, a floor without and with 4x anisotropy, levels painted by hand ([`texture_check.md`](texture_check.md)) |
| copies | the frame buffer into RGB565, RGBA8, I8, R4 and at half size, with and without clearing colour and depth |
| lights | one and two lights, distance and spot, the shine of the second channel |
| vertices | a display list by index, half words with shifts, strips and fans, culling, coordinates from normals and positions through matrices |
| flare | `GXPeekZ` at four points and marks drawn where nothing is in front: the sun's lens flare |
| edges | slanted edges and cut-out textures |

`gfxtest.py` runs them in these sets: `plain`, `msaa` (4 samples), `ssaa`
(2 x 2), `scale` (window 2.25 times as large, 1440x1080), `sizes` (the window
changes to 800x600 and back while the scenes go on), `pipelines` (all
1,267 entries of `initial_pipeline_cache.db`, which holds GX states only and
is part of this repository, are compiled) and `msaa_pipelines` (the same with
MSAA, and not twice: antialiasing.md), `window` (on Windows also the window
held by the mouse on its title bar, moved by the keyboard, its menu open:
no frame may take 700 ms while Windows' loop runs) and `lost`
([`interruptions.md`](interruptions.md)), and `pace`: 600 frames with the
frame limit on, where the rate has to be 59.94 within 0.5 %, the console
clock that of Windows within 0.1 %, fewer than one frame in ten more than
2 ms off, and a sleep of 1 ms shorter than 5 ms.

## How it is judged

- **By the formula.** For 232 points the colour (or the depth) follows from
  the console's documented formula, worked out in `gfxtest.c` and written to
  `expect.txt`.
- **By the reference pictures** in `port/tests/gfx/reference`, drawn by
  llvmpipe on Linux: a channel may differ by 3 of 255, and 0.2 % of the
  pixels by more (an edge that falls one pixel over).
- **What was shown.** On Windows the picture of the window (after presenting)
  has to be that of the frame buffer.

A wanted change of the pictures: `--write-reference` on Linux, look at them,
and commit them with the change. They are made-up shapes; pictures of the
game never go there.

## Found with it

**An image used twice in a row with different settings** (2026-12-31, every
system). The glue keeps one Aurora texture object per image, and changed its
wrapping, filters and levels at each `GXLoadTexObj`. Aurora binds a texture
anew only when the object's id or its data version changes, so when two
objects with the same image came one after the other, the second was drawn
with the first's settings: clamped instead of repeated, near instead of
linear, another choice of levels. The settings are now part of what tells
objects apart (`Key` in `gx_shim.cpp`). In
the game that order of loads came up in all of the 27 Grand Prix rounds played for
it, but hardly showed: of 41 pictures of menus, demos and courses before and after,
one had 36 pixels in another colour.

## What only a real PC can show

WARP follows Direct3D 12 exactly but is one well-behaved "driver". Not
covered, and only to be seen on Windows with a graphics card:

- the shader compiler and optimiser of the card's own driver, anisotropic
  filtering and how it mixes two levels (WARP and llvmpipe differ by up to 12
  of 255 there; the test allows 16);
- speed: how long pipelines take, frame pace, the presentation modes, full
  screen, variable refresh, more than one screen, scaling by Windows;
- memory of the card, high-resolution textures under load, a lost device
  (driver update, sleep), overlays that hook into the program;
- the size of the window changed with the mouse (the test sets it from the
  program; see `MKGP2PC_RESIZABLE` in [`build.md`](build.md));
- the game's own pictures with Direct3D 12: CI has no disc image. Its GX
  states are covered as far as the list of pipelines goes: they compile, but
  only the scenes above are looked at.

`gfxtest.py` on a real PC answers the first point in a minute, without the
game ([`next_pc_build.md`](next_pc_build.md), item 21).
