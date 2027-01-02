# How textures are read, compared with the console

[`tev_check.md`](tev_check.md) starts from a texture's colour. This page is
about the step before: unpacking the formats, the coordinates, and above all
which of a texture's smaller levels is taken, which decides how soft or how
restless the far road looks. Written 2027-01-01, Aurora at `f77492f`.

```sh
python3 port/tools/texture_check.py                  # every format, Aurora's unpacking beside one written from the description
python3 port/tools/texture_check.py --iso THE.iso    # the disc's textures with levels, their settings, the painted ones
```

## Result

| | what the game uses | Aurora | |
|---|---|---|---|
| Formats | CMPR, RGBA8, RGB5A3, RGB565, IA4, IA8, I4; C4 and C8 with each kind of palette | 4.7 million random texels in ten sizes, all levels, odd sizes: none differs | same |
| Coordinates | 12 ways in the 1,281 prepared pipelines: plain, one or two matrices, environment pictures (normal, normalised, second matrix, division), shadow (position, second matrix, division) | the shader's lines are the chip's steps one by one; nothing else occurs | same, read, not run |
| Wrap | clamp, repeat, mirror | the graphics card's own, the same rule at the edges | same |
| Filter | linear, two near ones | the same; the card weighs in 1/256 of a texel, the chip more coarsely | 1 or 2 of 255 |
| Level bias, highest level | bias -4 to +3.97 in 1/32, limits in 1/16 | same numbers | same |
| **Samples along the far road** | 2 or 4 (`GX_ANISO_2`, `GX_ANISO_4`), 920 of the 2,013 uses of a texture with levels | 8 or 16 | **repaired** |
| **Levels painted by hand** | 46 of the 286 textures with levels | one sample instead of 4 | **repaired** |
| **High-resolution pictures** | - | painted levels lost; read down to the last level | **repaired** |
| Level for a given slant | see "What is left" | the graphics card's rule | up to half a level |

## Samples along the far road

A road seen at a low angle shrinks far more in depth than in width. The chip
can take 2 or 4 samples along the depth and then uses a larger level, so the
road stays sharp further out. The game asks for it with `GX_ANISO_4` on its
roads and kerbs. Aurora's own default reads that as 16 samples: the far road
was sharper than on the console, by up to two levels. In the pictures the
seams of the Mario cup's road become slightly softer, no more. `video_aurora.c` now
sets 4, so the game's 2 and 4 are 2 and 4.

## Levels painted by hand

Usually level 1 is level 0 reduced to half, and so on. In 46 of the disc's
textures the smaller levels are pictures of their own: lines or light that
fade out with the distance, for instance (`texture_check.py --iso` lists
them). Aurora recognises them and moves the level by the picture's
resolution, so that at a higher resolution the fade still begins where the
console begins it. It also switched the samples along the depth off for
them, which the chip does not: on a road with such a texture, level 2 came
where the chip takes level 0. **Seen in Bowser's Castle (KP cup)**: the road is
an iron grating over lava, and its far part was a flat grey sheet; now the
grating and the lava show up to the horizon. (With high-resolution pictures on
it did not happen: their levels were reduced from the first.) A changed copy of `lib/gfx/texture.cpp` keeps the samples on
(`mkgp2_aurora_changed` in `port/gfx/CMakeLists.txt`).

## High-resolution pictures

A picture four times the original's size has the original's size at its level
2, and the graphics card finds the level from the larger size by itself: at
the same distance it takes the same detail as with the original, or more.
That part was right. Two things were not:

- `mkgp2-hires` makes every level from the first one, so painted levels were
  lost: what should fade out did not. The game now puts the original's own
  levels in their places when it first uses such a picture, and moves the
  level as for the original. Existing folders stay as they are; nothing has to
  be made again. (Since 2027-01-02 for every texture with smaller levels, not
  only those Aurora takes for painted: many roads get a flat or a lighter
  smaller level that its test does not notice. And by the content of the
  levels: five textures share their first level with another texture whose
  smaller ones differ, such as the jungle's puddle, whose far levels glow.
  census.md 128.)
- The pictures have levels down to a few texels, and all were used. About 2,000
  of the recorded draws use a texture that stops at level 1, 2 or 3. The
  game's limits now hold for the picture as well, counted from the level with
  the original's size. For a texture without levels, that size is the smallest
  used.

`port/gfx/hires_levels.h` has both; `texture.cpp`, `shader_info.cpp` and
`texture_replacement.cpp` of Aurora are changed copies that call it.

## What is left

- **The level for a given slant.** The chip finds the level from the larger of
  the two coordinates' steps (`GX_TRUE` for edge LOD: each screen direction by
  itself; otherwise both added), a graphics card from the length of the step.
  By the description that emulators agree on, the console's level is between
  half a level lower (sharper) and half a level higher, depending on how the
  texture is turned: 0.16 lower on average for the edge rule on a road, equal
  within 0.1 for the other rule on a slanted face, 0.34 higher on a face seen
  from the front. How the chip places its 2 or 4 samples is not documented.
  Without a measurement on a cabinet this is not imitated.
- **At a higher resolution** than 640x480 smaller steps mean larger levels, so
  everything but the painted textures is sharper than on the cabinet (at 1080
  lines by a little over one level). That is what the higher resolution is for.
