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

@@RESULT@@

## The fog in the distance

`GXSetFog` writes its constant B as `B * 8388638`, which is 30 more than
2^23, and the chip calculates with the register as it is:

    amount = A * 2^24 / (B - (depth >> shift)) - C

Aurora divides the register by the same 8388638 and so draws the fog the
game's arguments ask for, not the one the chip makes of them. With a near
plane of 0.1 and a far plane of 32000, `B - depth` is only a few millionths
in the distance, and the 30 counts. Only Donkey Kong's cup has fog in the
recorded frames: colour 192, 192, 192, start 0, end at 10000 (rounds 1, 2, 7,
8 of the list) or 3000 (rounds 3 to 6).

| distance | end 3000: before | console | end 10000: before | console |
|---|---|---|---|---|
| 300 | 10 % | 10 % | 3 % | 3 % |
| 1000 | 33 % | 32 % | 10 % | 10 % |
| 3000 | 100 % | 90 % | 30 % | 27 % |
| 10000 | 100 % | 100 % | 100 % | 72 % |

At most 54 of 255 in a channel. In the pictures taken at the start line,
where the road's far end is visible, it is 2 to 3 of 255, in the far end
only: nobody will have seen it there. `port/gfx/CMakeLists.txt` now compiles a
copy of Aurora's `regs.cpp` with 2^23 in this place. The scene `fogfar` of
[`gfxtest.md`](gfxtest.md) draws the two fogs at eight distances and compares
them with the chip's numbers, on Windows with Direct3D 12 too.

`tev_check.py --seen ... --fog-b 8388638` shows the difference as it was.

## What is left, and why it stays

- **1 to 3 of 255** from rounding once at the end instead of after every
  stage. In fog 4 or 5: the chip has 256 steps of fog, and depth there moves
  in steps of its own.
- **The alpha test's limit.** The test is `alpha > 0` nearly everywhere. Where
  the exact alpha is about half a step, the chip's rounded stages end at 0
  and the shader's at 1, or the other way round. On the edge of a cut-out
  that is under a hundredth of the way from one texel to the next.
- **Wrapping.** Stages that do not clamp and registers outside 0..255 wrap
  alike on both sides: no difference above the ones named here.

## Lighting

The states use two kinds: up to 7 lights with a diffuse angle, spot and
distance attenuation, and a highlight (the second channel). Aurora's formulas
are the chip's; the chip rounds each light's share and the product with the
material. Worked out with 400,000 random sets for each number of lights from
1 to 7: 1 of 255 at most in 99.8 % of them, 3 at the very most.

## Not covered

- Which texel is read and how it is filtered (that is the graphics card's),
  the decoding of the formats ([`gfxtest.md`](gfxtest.md)).
- The reference follows the chip's documented behaviour. Nothing here was
  compared with a cabinet's own picture.
