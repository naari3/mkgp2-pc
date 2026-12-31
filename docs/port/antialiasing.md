# Anti-aliasing

Two options smooth the stair-step edges of the 3D picture. Both are off by
default, both use what the rendering library (Aurora) already offers, and
no game source is touched. Code: `port/gfx/video_aurora.c` ("Anti-aliasing").

| variable | launcher (表示, アンチエイリアス) | what it does |
|---|---|---|
| `MKGP2PC_MSAA=4` | MSAA 4x | Four samples per pixel along the edges of polygons (`AuroraConfig.msaa`). WebGPU has the counts 1 and 4 only; any other value is taken as 4. |
| `MKGP2PC_SSAA=F` | SSAA 2x (`F` = 2) | The frame buffer is `F` times the window's width and height (1 < F <= 4, fractions allowed; `VISetFrameBufferScale`), and each window pixel is the mean of the frame buffer pixels under it (`aurora_set_resampler(SAMPLER_AREA)`). |

The launcher's fourth choice sets both. `mkgp2-pc.ini` keeps the choice as
`aa` (0 none, 1 MSAA, 2 SSAA, 3 both).

## What each one reaches

- MSAA smooths the outlines of polygons: kart and character silhouettes,
  course geometry against the sky, guard rails. It does nothing inside a
  polygon, so cut-out textures (fences, leaves, tyre spokes drawn by alpha
  test) and shimmering texture detail far away stay as they are. Cost:
  small.
- Supersampling smooths everything, cut-out textures and texture shimmer
  included, and the 2D parts (HUD, menus, text) are drawn at the larger
  size and brought down with the rest. Cost: `F` x `F` times the pixels; at
  1920x1080 with factor 2 the game draws 3840x2160.

## What follows from the choice

- The game's copies of the frame buffer into textures (kart shadow, the
  boot screens' still picture, the camera picture) are taken from the
  resolved picture under MSAA and, as before, scaled to the size the game
  asked for; nothing in the port's handling of them changes.
- With MSAA the library cannot read the frame buffer back, so the picture
  of an F9 dump comes from the window instead (Windows: `shot_win32.c`; on
  Linux there is then no `frame.png`). With supersampling `frame.png` is
  the large frame buffer, not the window's picture.
- The library refuses depth copies from a multisampled frame buffer
  (fatal). None was met in the runs below: the copies seen in the sources
  are colour ones (RGB565 for the still pictures, a one-channel format for
  the shadow); `tobj` and the camera picture pass a format on from their
  data. `GXPeekZ` (the lens flare) reads the depth through a pass of the
  port's own, which works with either (`dawn_peek_z.cpp`, gx_features.md).
- The list of prepared pipelines (`initial_pipeline_cache.db`,
  census.md section 36) does not depend on the sample count: the entries
  are compiled for the frame buffer in force at start-up. The compiled
  results kept by Dawn (`dawn_cache.db`) do, so the first start after
  switching MSAA on or off takes as long as a first start.
- Aurora makes the whole list a second time with one sample when MSAA is on,
  for off-screen buffers (`GXCreateFrameBuffer`), which neither the game nor
  the port uses: 2,534 pipelines in place of 1,267, twice the time of a first
  start and twice the memory. The port's build compiles a copy of that file
  without it (`port/gfx/CMakeLists.txt`, `mkgp2_scene_pipelines_only`); one
  that were needed after all would be made when first drawn with.

## MSAA and the 4 GB (2026-12-31)

The Windows build under Wine died while it prepared the shaders whenever
MSAA was on, with an assertion of Wine's Vulkan and nothing in the log. The
software driver compiles every pipeline into the game's own 32-bit address
space, and the second list filled it. Address space taken, 32-bit Linux
build, start to title (Mesa's llvmpipe):

| list | none | MSAA, both lists | MSAA, one list (now) |
|---|---|---|---|
| 780 (2026-12-22) | 1.96 GB | 2.86 GB | |
| 1,267 | 2.43 GB | did not fit under Wine | 2.43 GB |

A real graphics driver keeps its compiled pipelines in the process as well,
but how much is its own affair: whether a real PC would have died is not
known, only that the work and the memory were doubled there too. On real
Windows with Direct3D 12 by software (CI) the game's process with 1,445
pipelines takes 0.95 GB, with MSAA and without: far from the 4 GB, so the
end itself was most likely Wine's and llvmpipe's alone.
`gfxtest.py`'s sets `pipelines` and `msaa_pipelines` print the address space
after the list was made and fail when it is made twice; windows_check.py
plays into a race with MSAA.

Enlarged textures are the other thing that fills it under Wine, because a
software driver keeps the textures in the process too. Yoshi Park at x4 with
some of the menu's textures, 16:9 at 2.25 times the window, went through the
loading with 3.84 GB taken, of which Windows itself counts 1.4 GB; without the
list of pipelines (then made when first drawn with) the same took 2.6 GB.
With the whole texture folder the game ended at that place, three times out of
three, with 4.17 GB taken on the Linux side. So windows_check.py compares
its round with enlarged textures without the list. Since then textures without
room stay as the game has them ([hires_textures.md](hires_textures.md) "When
the address space gets short"); its play `tight` goes into the race with the
list and enlarged textures. On a graphics card the textures lie in its own memory: 719 MB were
measured at the most on the PC with x4 courses and anti-aliasing (2026-11).

## State

2026-11-12, 32-bit Linux build under Xvfb (software OpenGL ES, so nothing
is said here about speed): the attract demo paused at the same retrace
(5000, a kart close up; 10500, the demo race) with none, MSAA, SSAA 2 and
both, window 640x480, pictures taken from the X screen. The four pictures
of a retrace show the same frame; edges are smoothed as described above;
HUD text, the card notice, the kart shadow and the dust sprites are in
place in all four. Log lines at start-up:

```
anti-aliasing: MSAA 4x, supersampling 2
anti-aliasing: frame buffer 1280x960 for a window of 640x480 (factor 2)
```

Also run the same way: 16:9 at 1280x720 (none, MSAA, SSAA 2 with a frame
buffer of 2560x1440; the centred 2D layer sits in the same place in all
three), and all four choices with Aurora's persistent display copy switched
on by hand (`AuroraConfig.emulateXfb`, which the port menu of pull request
17 uses and which was not on main at the time).

Windows 10 build 19045, RTX 5070 Ti, Direct3D 12, i686 build 8f2898e7:
start a fresh process for each settings pair and use the same controls to
reach the Mario Cup grid (retrace 8400, 640x480 client). With both options
unset, the cap, tyres and red grid markings had visible stair steps. MSAA
smoothed the polygon outlines. With SSAA, including the combined mode, the
fine detail on the distant signs and road looked smoother too. The kart,
shadow, markings and arch remained in position in all four views.

The MSAA-only run reported four samples and supersampling 1. Both SSAA
runs reported a 1280x960 frame buffer for the 640x480 client; the combined
run also reported MSAA 4x. All four games reached the grid and exited
normally with the existing pipeline cache. Cold-cache startup time and
frame-rate cost were not measured.
