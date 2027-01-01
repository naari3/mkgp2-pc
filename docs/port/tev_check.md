# The colour of a pixel, compared with the console's calculation

[`gx_check.md`](gx_check.md) compares the commands the graphics chip gets.
This page is about the step after that: the chip makes a colour of textures,
vertex colours and constants in whole numbers of 8 to 11 bits, Aurora makes a
shader that does the same in floating point. `port/tools/tev_check.py` runs
both on the same inputs. Written 2027-01-01, Aurora at `f77492f`.

```sh
python3 port/tools/tev_check.py                        # every state of the pipeline list, random constants
python3 port/tools/gx_play.py gp ch attract --menus --iso THE.iso --jobs 3 --at 60,1200,2400
python3 port/tools/tev_check.py --seen build/gx_play   # the recorded draws, their own constants and fog
```

Needs Linux and the drawing build; the first form needs no disc image. Each
takes under a minute.

## What is compared

- **The console's side** is `port/tests/gekko/tev_ref.cpp`, written for this
  from the documented behaviour of the chip (the SDK in `src/dolphin/gx`,
  public documentation; facts, not code, from emulators): every TEV stage,
  swap tables, constants, the alpha test, fog from the raw registers, blending.
- **The port's side** is the text of the pixel shader that Aurora's own
  `build_shader_source` writes for the state. The tool compiles that text as
  C++ (clang's vector types understand it after a few replacements), so a
  shader is not rewritten by hand. Both ways a driver may work out `mix` are
  tried.
- **The inputs**: textures and vertex colours over all values, often 0, 255 and
  their neighbours, once as whole numbers and once in between, as filtering
  gives them; depths spread from the start to behind the end of the fog; any
  colour already in the picture. Compared is the pixel on the screen after
  the blending.

## How many ways there are

The list of prepared pipelines (long plays of every course and screen) has
1,281 states. They make 778 different ways to a pixel's colour and 402
different shaders: few enough to try them all, nothing was left out. None
uses indirect textures or the compare operations.

## Result

| | equal | 1 of 255 | 2 | 3 or 4 | 5 or more |
|---|---|---|---|---|---|
| every state, random constants (62 million pixels) | 37.5 % | 60.3 % | 2.0 % | 0.01 % | none |
| 736 recorded frames (all cups, the challenges, menus, attract loop), their own constants (19 million) | 35.3 % | 55.3 % | 8.1 % | 1.3 % | 0.05 %, 6 at most, in fog |

The greatest difference is 3 for nearly all states, 4 for three of them. In
0.2 % of the pixels one side's alpha test lets the pixel through and the
other's does not (see "What is left"). This is after the repair of the fog
described next.

## The fog in the distance

`GXSetFog` writes its constant B as `B * 8388638`, which is 30 more than
2^23, and the chip calculates with the register as it is:

    amount = A * 2^24 / (B - (depth >> shift)) - C

Aurora divides the register by the same 8388638 and so draws the fog the
game's arguments ask for, not the one the chip makes of them. With a near
plane of 0.1 and a far plane of 32000, `B - depth` is only a few millionths
in the distance, and the 30 counts. Which cups have fog, and how much of it
there is at some distances, before the repair and on the console:

| cup | start, end, colour | 1000 | 3000 | 5000 | 10000 |
|---|---|---|---|---|---|
| DK, DK challenge (dry) | 0, 10000, grey | 10 / 10 % | 30 / 27 % | 50 / 42 % | 100 / 72 % |
| DK (rain) | 0, 3000, grey | 33 / 32 % | 100 / 90 % | 100 / 100 % | 100 / 100 % |
| KP (Bowser's castle), inside parts | 100 to 730, 7000 to 7650, orange | 13 / 13 % | 42 / 38 % | 71 / 59 % | 100 / 100 % |
| DN (Waluigi Stadium), DN challenge | 1000, 15000, light blue | 0 / 0 % | 14 / 12 % | 29 / 23 % | 64 / 45 % |

(The KP line is its first kind; the others are alike.) **The place to see it
is the night sky of Waluigi Stadium**: it was up to 36 of 255 lighter and
bluer than now. In the DK and KP cups the pictures looked at differ by 1 to 3
of 255, in the far end of the road only.

`port/gfx/CMakeLists.txt` now compiles a copy of Aurora's `regs.cpp` with 2^23
in this place. The scene `fogfar` of [`gfxtest.md`](gfxtest.md) draws two
of these fogs at eight distances and compares them with the chip's numbers, on
Windows with Direct3D 12 too.

`tev_check.py --seen ... --fog-b 8388638` shows the difference as it was.

## What is left, and why it stays

- **1 to 3 of 255** from rounding once at the end instead of after every
  stage. In fog up to 6: the chip has 256 steps of fog, and depth there moves
  in steps of its own.
- **The alpha test's limit.** The test is `alpha > 0` nearly everywhere. Where
  the exact alpha is about half a step, the chip's rounded stages end at 0
  and the shader's at 1, or the other way round. On the edge of a cut-out
  that is under a hundredth of the way from one texel to the next.
- **Wrapping.** Stages that do not clamp and registers outside 0..255 wrap
  alike on both sides: no difference above the ones named here.

## Lighting

The states use two kinds: up to 7 lights with a diffuse angle, spot and
distance attenuation, and a highlight (the second channel). A third, without
attenuation, is set now and then, but nothing is drawn with it. Aurora's
formulas are the chip's; the chip rounds each light's share and the product with the material.

`port/tools/light_check.py build/gx_play` takes every set of lights, ambient
and material colour that a recorded draw was lit with and runs the lines
Aurora writes into the vertex shader beside `port/tests/gekko/light_ref.cpp`.
The normals are in the disc's arrays, which a recording leaves out, so every
set gets 50 vertices or more with normals of all directions, 0.1 to 1,000
around the model's place. 736 frames, 8,413 sets, 20 seconds:

| | equal | 1 of 255 | 2 | 3 | more |
|---|---|---|---|---|---|
| angle and distance, 1 to 7 lights | 72.6 % | 25.6 % | 1.8 % | 0.03 % | none |
| highlight, 1 to 4 lights | 43.8 % | 55.0 % | 1.2 % | none | none |

The game uses eight different attenuations in these frames; none divides by
zero or changes its sign. With the clamp and the distance taken out of the
formula on purpose 93 % and 67 % of the vertices were off by 5 or more, so
the check does see a mistake.

## Not covered

- Which texel is read and how it is filtered (that is the graphics card's),
  the decoding of the formats ([`gfxtest.md`](gfxtest.md)).
- The reference follows the chip's documented behaviour. Nothing here was
  compared with a cabinet's own picture.
