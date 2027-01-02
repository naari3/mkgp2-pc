# High-resolution 2D textures

An option of the PC port: the game's 2D pictures (text fonts, sprites, HUD,
menu art) are shown from enlarged copies instead of the textures on the
disc. Off by default; the original look stays what the port shows unless
asked. 3D model textures only on request (see below).

State 2026-11-12 (second version, after the user rejected the first: see
the generator section): written and tried on 32-bit Linux only (software GL under
Xvfb, window 1280x960, a recorded play replayed with and without the
option through the menus into a race: the pictures are replaced, positions
and sizes stay; also together with `MKGP2PC_ASPECT=16:9`). The glue compiles
for the Windows target. Later naari3 has played with it on Windows, the
course textures at four times the size (peak 719 MB, 2026-11-13).

One run out of eight with the option on ended in a segmentation fault
during the attract race (between retrace 4500 and 6200; three copies of the
game were running on the machine at the time, no debugger attached). Five
further runs through the same part, four of them in parallel under gdb,
went through. Whether the option had a part in it is not known.

The enlarged textures are derived from the game's data. They are made on the
user's machine from the user's own disc image and must never be committed or
uploaded.

## Using it

1. Make the folder (once; several minutes; 650 to 850 MB). In the settings
   program: 表示 page, button 作成... next to the check box. The window
   that opens offers the method (内蔵フィルタ, or AI with one of two
   Real-ESRGAN models) and the size (2 or 4 times), shows the progress and
   can stop the run. It takes the disc image named on the 基本 page and
   writes the folder `hires` next to the programs. Choosing AI asks once
   before it downloads the enlarger (see "An outside enlarger").

   The window only starts `mkgp2-hires.exe`, which sits next to the game
   and can be used alone:

   ```
   mkgp2-hires.exe --iso <image> --out hires [--scale 4]
   mkgp2-hires.exe --iso <image> --out hires --index-only     (brings an older folder up to date)
   mkgp2-hires.exe --restore hires                            (puts back what that replaced)
   mkgp2-hires.exe --iso <image> --check hires [--pictures <folder>]   (what an enlarger changed)
   mkgp2-hires.exe --iso <image> --out hires --ai realesrgan-x4plus-anime --work hires-ai --download
   ```

   On Linux build it with
   `g++ -std=c++17 -O2 -pthread -o mkgp2-hires port/hires/mkgp2_hires.cpp`.
   `port/hires/make_hires.py` (numpy, Pillow) is the same work in Python,
   the version the filters were developed in; `port\docker\wsl-hires.ps1`
   runs that one through WSL and docker.

2. Switch it on: the check box on the settings program's 表示 page, or
   `MKGP2PC_HIRES=1`. The game reads the folder `hires` under the folder it
   is started from; `MKGP2PC_HIRES_DIR=<folder>` names another. Without the
   folder the game says so in the log (`hires: no folder ...`) and runs with
   the original textures.

3. `F8` (key action `hires` of `MKGP2PC_KEYS`) switches the textures off and
   on while the game runs, for comparing.

The difference only shows when the window is larger than 640x480
(`MKGP2PC_SCALE` 2 and up): at 640x480 one texel of the original already
covers one pixel.

## How it works

### In the game (port/gfx/gx_shim.cpp)

Aurora has texture replacement built in (`port/extern/aurora/include/aurora/texture.hpp`,
`lib/gfx/texture_replacement.cpp`), with the file naming of Dolphin's custom
textures: `tex1_<width>x<height>_<hash of the texels>[_<hash of the
palette>]_<GX format>.png`, hashes XXH64 of the texture's first level and of
the part of the palette the texture uses. `MKGP2PC_HIRES` calls
`aurora::texture::load_replacement_directory`; the key toggles with
`unregister_replacements`. A replacement may be any size: texture
coordinates are relative, so nothing in the game's drawing changes. Files
are read on worker threads when a texture is first used; until one has
arrived the original is shown.

Loading ahead (census.md 76): Aurora hands a loaded picture to the GPU in
the frame after (up to 12 MB a frame), which for a course's textures used to
be in the race, frames of 20 to 700 ms in the cloud. The generator writes
`sources.txt` into the folder: one line `<disc file name> <texture name>` for
every texture of every file. The game reads it when the textures are
switched on; `port/nogfx/dvd_min.c` tells it every file the game opens
(`mkgp2pc_dvd_open_hook`), and in the next frame Aurora is asked for all of
that file's textures. While the game is not racing (outside a race, or in
the first 120 frames of one, the course loading) it is held between two
frames until they are all on the GPU; meanwhile the last picture is shown
again (`port/gfx/video_aurora.c`, `hires_wait`). The log says
`hires: N textures of the opened files ready at retrace R, held S s`; the
title bar counts down when it takes longer than 0.3 s. In a linked play there is no hold: the other copies give up on one that sends nothing for 180 polls (census.md 72), which at full speed is much less than 3 s; the textures asked for at the file opening come over during the loading frames instead (census.md 84). The files the
race opens while it runs (the results' pictures near the goal, one set for
each place, and the attract loop's demo cuts) are read from the disc at the
race's loading instead: every file of the same families (`sp_res_no_s.tpl`,
`tpl2_sp_res_no_#...`, `at_demo_cut#.dat`), their pictures asked for and
held for like the course's, their original textures made ahead too
(`race files: N files the race opens late taken ahead ...`, census.md 129).
A file first opened in a running race is written down in the user folder
(`opened_in_races.txt`, `race <file>` or `demo <file>`), and its family is
read ahead from the next race on. Deleting the file forgets what it added. A folder without `sources.txt` loads textures when first
drawn and says so (`hires: no sources.txt ...`), and the game
starts `mkgp2-hires --iso <MKGP2_ISO> --out <folder> --index-only --follow`
from its own folder in the background (SDL_CreateProcess, no window) and uses
the list as soon as it is there. Without the program, the disc image path or a
good run nothing changes. The first line, `# mkgp2-hires sources 2`, names the
format; a file without it counts as missing.

**Bringing an older folder up to date.** Version 2 (2027-01-02) is the same
list; the number says that the pictures have the repairs of that day
(census.md 128). With a version 1 file the game uses the list as before and
starts the same program in the background. `--index-only` then repairs:

- the 1,304 characters (always this program's filter, whatever enlarged the
  rest), only those that are the picture this program made before (mean
  difference up to 4 of 255): somebody's own lettering stays;
- the 26 textures whose colour is shown without their alpha (below): the
  transparent part gets the colour the game has there, the rest of the picture,
  an outside enlarger's too, stays;
- the smaller levels of 21 model textures that had none, reduced from the
  picture that is there;
- the alpha (only that) of about 230 model textures that are cut out (below).

A picture that is not the game's texture enlarged is somebody's own: its colour
more than 16 of 255 away on average, or another outline in more than 3 % of its
texels, both taken as means over 5x5 texels, since a neural enlarger drops dots
and grain and moves thin lines (census.md 146). It is
left alone; the log counts them. Everything else stays
untouched. Pictures the game has already read keep their old form until the
next start.

*What it replaces is kept.* Before a picture is replaced the old one gets a
second name in `<folder>.before-repair` beside the folder (a hard link: no
room, and the old bytes are never written to; a checked copy where the disk
has no hard links). The new one is written beside the old one, flushed and
renamed. To put the old pictures back:

```
mkgp2-hires.exe --restore hires
```

(end the game first). Every file is then byte for byte what it was, the
levels that were added are gone, and `sources.txt` says version 2 so that the
game does not repair the folder again. When the new pictures are right,
`hires.before-repair` can be deleted; the game never reads it. Making a whole
new folder renames it to `hires.earlier-folder`, since it no longer belongs to
the folder beside it.

*When it cannot be kept or written* (disk full: 200 MB are left free; folder
or the one above it read-only), nothing more is replaced. The log says what
failed (`hires: the folder was not brought up to date: ...`), the note
under ハイレゾテクスチャ in the game's menu says it too, and the next start tries again.

*Ended half way* (game closed, crash, power cut): each file is either the old
or the new one. `sources.txt` still says version 1, so the next start goes on.
A file that differs from its kept one is done; the others are made from the
kept one, so nothing is repaired twice and the result is the same as from one
run. `hires.before-repair/unfinished.txt` is there until it is through.

*Once.* `repaired.txt` in the folder says that it is through (new folders and
restored ones have it too). A build from before 2027-01-02 does not know
version 2 of `sources.txt` and has version 1 written over it; when a newer
build comes back, `repaired.txt` keeps it from repairing the same pictures a
second time. Deleting it has the folder repaired again.

*While playing* (`--follow`): one thread at the lowest priority. The game
writes `pause` to the program's input when a race starts to load and `go` when
it is over (the attract loop's race too), and reads what it says only
outside races. The program ends when that input does, so it never outlives the
game. Two copies of the game at one folder: the second leaves it to the first
(`repair.lock`).

Mip levels: a file `<name>_mip<N>.png` beside the base picture is level N.
Aurora samples replacements through all their levels even when the game's
texture has none, so a picture four times the original does not shimmer
when drawn at a smaller size. The generator writes levels down to twice the
original size (at twice, bilinear sampling of a 2:1 reduction is already an
exact average).

Since 2027-01-01 the game's own limit holds for a picture too: the smallest
level used is the one with the size of the original's smallest. The levels of
the original's size and below are the game's own: the game puts them in the
place of the picture's when it first uses it, so a folder does not have to be
made again ([`texture_check.md`](texture_check.md)).

Because the naming is Dolphin's, a texture pack made for Dolphin from the
same disc should load as well (not tried).

### The generator (port/hires/mkgp2_hires.cpp, port/hires/make_hires.py)

Two programs that do the same. `mkgp2_hires.cpp` is the one handed out
(`mkgp2-hires.exe`, built by `port/hires/build.sh` in the Windows build): one
C++ file plus `stb_image.h` and `stb_image_write.h` (public domain) for PNG
and zlib, no Python, nothing of the game or the port linked in. The user
asked for it on 2026-11-12: the enlarged pictures may not be handed out, so
every player has to be able to make them. `make_hires.py` came first and is
kept for experiments. The description below holds for both.

Checked against each other on the whole disc (Linux, 2026-11-12): the same
10,518 file names; of 400 files compared, all but two agree to within
rounding (the two are one character, ☆ of the 16 pixel font, whose likeness
to the 24 pixel one is exactly on the threshold). The C++ program takes 6
to 7 minutes on 4 cores, as the Python one; its PNG files are larger (850 MB
against 630 MB).

`mkgp2-hires.exe` prints lines for the settings program: `stage <name>`,
`progress <0-100>`, `note <text>`, `error <text>`, `done <folder>`. It
writes into `<folder>.making` and renames at the end, so a run that is
stopped leaves the old folder untouched. It is a 32-bit program like the
game: at most 6 million source texels are in work at a time (about 100
bytes of memory each), and it is linked large-address-aware.


Reads the disc image directly: the file table, every `*.tpl` (plain, or 8
bytes followed by a zlib stream), and three tables of `main.dol` (the sprite
resource table and its path table, and the character table `sGlyphTable`:
Shift-JIS code and the resource of the 16, 24 and 64 pixel glyph).

**Sprites, HUD, menus** (about 2,400 textures, 230 million texels; formats
C8, IA4, CMPR, RGB5A3, RGBA8, RGB565, IA8):

1. Texels that are fully transparent and black get the colour of their
   neighbourhood, so that the enlargement does not draw a dark rim into
   every outline. (The original shows such rims where the game filters
   across them; this is the one place the result differs on purpose.)
   Not for a texture whose colour is shown without its alpha, because the
   empty texels are seen there and have to stay black: formats without an
   alpha of their own (I4, I8) and model textures whose material ignores it
   (TObj flags, alpha map = none; light added to the picture, such as the
   shooting stars of the Rainbow course). 26 textures. (A transparent texel
   of CMPR is not black either: the console gives it the colour half way
   between the block's two, a PC's DXT1 gives black. The program read it as
   black until 2027-01-02.)
2. Bicubic enlargement at four times, clamped to the smallest and largest
   value of the source's 3x3 neighbourhood (no ringing, no colour that was
   not there).
3. Edge tightening: where that neighbourhood spans an edge (more than 12
   levels, fully from 40) the value is pushed toward the nearer side, twice
   (smoothstep). Once and only on strong edges for CMPR and RGB565
   (rendered pictures, where it would bring the compression blocks out).
4. For `--scale 2` the result is averaged down to twice the size.

This keeps the picture's own shapes: outlines of flat-coloured art become
crisp instead of two blurred screen pixels wide, gradients stay gradients.
It cannot add detail that was never in the 640x480 art (the texture of a
rendered logo, small faces); only a neural enlarger invents that, see below.

**Text fonts** (`tpl2_sysFONT_16_*`, `tpl2_sysFONT_24_*`: one 16x16 or 32x32
IA4 texture per character, intensity = the shape, plus an `_a` texture with
the grown and offset shape that is drawn underneath as the outline; 652 and
654 characters). The characters are the game's own bitmaps enlarged, nothing
is drawn from another typeface:

- Bicubic enlargement four times, then the soft edge is narrowed around the
  half-coverage line (gain 3 for the character, 1.6 for the outline texture,
  which keeps most of its soft fall-off). The line is half way between the
  darkest and the brightest of the 3x3 neighbourhood, not a fixed 50 %: the
  gaps of dense kanji (書, 員, 置) never fall below 50 % in the original and
  were filled in. Two mip levels.
- The outline texture is always enlarged from the character's own outline
  texture, so its width and its offset to the lower right are the original's.
  (Until 2027-01-02 a 16 pixel character taken from the 24 pixel font took
  that font's outline too, which is a third thinner at this size.)
- A character of the 16 pixel font is too small to enlarge well (kanji
  strokes are one texel). Where the 24 pixel font has the same drawing, its
  bitmap is used instead, fitted ink box onto ink box so the character sits
  where and as large as the 16 pixel one: kana and kanji (574 characters;
  test: ink box proportions within 0.88 to 1.14 and overlap of the reduced
  picture with the original at least 0.80). Latin letters and digits are a
  different, narrower design in the 16 pixel font and are enlarged from
  their own bitmap, as are all characters of the 24 pixel font.
- The 64 pixel font and the atlas `gfont.tpl` are treated as sprites.

Two things of the first version (PR 15) that must not come back. It smoothed
the colour levels of the formats (RGB5A3 has 16 or 32 per channel, 8 of
alpha) by up to half a level: that erased art that is one level deep (the
faint stars of the menu background) and, on alpha, lifted transparent texels
near a shape enough to draw a box around every sprite. The code is still
there, off (`LEVEL_SMOOTHING`), colour only. And it kana and kanji from M PLUS Rounded 1c and grew
its own outline. The user rejected it the same day: the shapes and the
outline were not the game's. Do not bring a foreign typeface back.

Measured on the cloud machine (4 cores): whole disc at x2 in 7 minutes,
10,500 files, 630 MB.

### Textures of the 3D models (`--models`, C++ program only)

Off unless asked for (`mkgp2-hires --models`, the check box 3D のテクスチャも
in the settings program's window; the user asked on 2026-11-12 whether the
in-game textures can be done too). They go to `hires/models`; the game
reads the folder with its subfolders, so nothing changes on its side.

The textures are inside the model archives (`*.dat`, 1,918 files; HSD
format: 0x20 byte header, data, a table of the offsets that hold pointers;
most files are 8 bytes plus a zlib stream like the `*.tpl`). A texture is
an image record {pointer to texels, u16 width, u16 height, u32 format, u32
mip flag} that a texture object points at from offset 0x4C; the texture
object's wrap modes are at 0x34 and 0x38. The program looks at every pointer
of the table instead of walking the model tree. Found: 3,641 different
textures, 97 million texels (CMPR 2,937, RGB5A3 441, RGBA8 240, RGB565 50,
IA4 5; no palette formats), 265 with mip levels. main.dol has one such record in its own data, with absolute addresses
(the environment picture of the kart's item flash, 128x128 CMPR); it is made
with the models since 2026-12-31. It has no line in `sources.txt` (main.dol
is not opened as a file), so it is loaded when first drawn.

- Repeating and mirrored textures are extended by 4 texels of what the wrap
  mode puts beside them before enlarging, and cut back, so that no seam
  shows where two copies meet.
- A texture can be in several files with different settings (one file with
  smaller levels, another without): the picture is made for all of them
  together. Until 2027-01-02 the first file read decided, and 21 textures had
  no smaller levels.
- A texture that is cut out (every texel fully transparent or fully opaque:
  railings, wooden frames, trees) keeps the game's edge. It is drawn with an
  alpha test, writes depth even where it is nearly clear, and what is behind
  it may be drawn later, so its faint texels show as a rim in the colour of
  the background. The original has that rim too, one texel wide (Yoshi Park's
  wooden floor, green). Enlarged the usual way the alpha reached a quarter of
  a texel further, and the level with the texture's own size, reduced from
  that, a whole texel: the rim was three times as wide. Now the edge is made
  steeper with the same middle, and that level has the texture's own alpha.
- Mip levels are written only where the original has them. A first try
  gave every model texture a level of the original size: the start banner
  of Yoshi Park then came out softer than the original, without the level
  it is as sharp as the original.
- Whole disc at x2: 2 minutes on 4 cores, 5,141 files, 580 MB.

Tried on Linux (replay into a race on Yoshi Park, window 1280x960): the game
runs and nothing is misplaced. **With the built-in filter the 3D picture is
practically the same as the original**: most of these textures are CMPR
(block compressed, rendered or painted pictures), where the filter is held
back on purpose, and they are seen through perspective and motion. The
user expected these to go through the neural enlarger (2026-11-12, "AI
拡大してないの？"), see `--ai-models` below. Memory of the 32-bit game
with a whole course's textures doubled has not been measured on Windows.

### What an enlarger changed (`--check`)

```sh
mkgp2-hires --iso <image> --check hires --pictures differences
```

reduces every picture of the folder to the texture's own size and compares it
with the texture (largest difference of a 3x3 texel average, 0 to 255, of the
colour as seen and of the alpha). `check.txt` (in the folder, or in the one of `--pictures`) lists all of them,
the worst first; `--pictures` also writes the 60 worst as original | picture
side by side. An enlargement that only sharpens stays under about 24; a thinner
outline, a lost dot pattern or a picture that is another one does not. With
the built-in filter no sprite and no model texture is over 48. It changes
nothing in the folder. An outside enlarger's folder exists only on the user's
PC, so it has not been run on one.

### An outside enlarger for the sprites

A neural enlarger (Real-ESRGAN and the like) is the only way to more than
crisp edges, at the price of a redrawn look. The generator can hand the
sprites over and take the result back:

```sh
python3 port/hires/make_hires.py --iso <image> --export-sprites work
#   work/rgb/<name>.png    colour, opaque (levels smoothed, transparent texels filled)
#   work/alpha/<name>.png  alpha as a grey picture, only where it varies
# ... enlarge both folders 2, 3 or 4 times into up/rgb and up/alpha, same file names ...
python3 port/hires/make_hires.py --iso <image> --out hires --import-sprites up
```

Textures without a picture in `up` get the built-in filter; the fonts are
made as above either way.

`mkgp2-hires.exe --ai <model> --work <folder> [--download]` does all of it
on Windows, and so does `wsl-hires.ps1 -Ai` with the Python program (the
user asked for this on 2026-11-12): export into `<work>\src`, download of
`realesrgan-ncnn-vulkan` v0.2.5.0 (BSD 3-clause; a Vulkan program, no Python
or CUDA; unpacked into `<work>\tool`, nothing installed; only with
`--download`, which the settings program passes after the player said yes),
both folders enlarged four times on the GPU into `<work>\up` (several GB,
deleted afterwards), import. The enlarger runs in a job object and dies with
`mkgp2-hires.exe`. Models:

- `realesrgan-x4plus-anime` (default; 6 residual blocks, 17 MB): trained on
  illustrations; suits flat-coloured art with outlines, which is most of
  this game's 2D (logos, icons, frames).
- `-Model realesrgan-x4plus` (23 blocks, 64 MB, several times slower):
  general pictures; suits the rendered pictures, tends to invent texture.

The program works in tiles, so video memory use stays at a few GB at most
(`-Tile` sets the size). Both models redraw: small text and faces can change
shape.

Run once on the user's PC through `wsl-hires.ps1 -Ai`, 2026-11-12 (RTX 3060
Ti, default model): 586 s
in all, of which 429 s enlarging (colour 2,694 pictures, alpha 1,286);
`build\hires-ai\up` 2.4 GB; pack 10,518 files, 723 MB. The user's first verdict: quite good, some
odd places (halftone dots in logo backgrounds vanish, soft translucent
edges turn wavy, gradients flatten). The cloud machine may not run
the downloaded program, so there is no picture of it from there.

`--ai-models <model>` (C++ program only) sends the 3D models' textures
through the enlarger too, with a model of their own; the settings program
passes `--ai-models realesrgan-x4plus` when an AI method is chosen and 3D
のテクスチャも is ticked, since these are rendered and painted pictures.
`--ai` and `--ai-models` are independent (one without the other leaves the
other kind to the built-in filter). So that tiling textures still join,
each is handed over with 8 texels of its surroundings on every side, taken
the way the game addresses it (repeat, mirror or clamp), in `models-rgb`
and `models-alpha`, and the margin is cut off again on import. That is
about 1.3 times the texels of the plain textures (97 million before the
margin), so expect the general model to take a multiple of the sprites'
time. With a stand-in enlarger the
imported pictures line up with the built-in ones (Linux, whole disc) and
all four folders pass through the Windows program under Wine (which found
that the enlarger was started with relative paths: fixed).

Run on the user's PC, 2026-11-12 (RTX 3060 Ti, `--ai-models
realesrgan-x4plus`, whole disc): 699 s, of which 480 s colour and 63 s
alpha of the 3,641 model textures; generator peak 2.1 GB, enlarger 1.3 GB;
`models` 5,141 files, 784 MB. In the game (Windows, 16:9, one indoor course
raced): private bytes peak 711 MB. The user: "まあいい感じ", and course
textures could go one step further.

`--scale-courses 4` is that step: the enlarger's output is four times the
original and was being halved; textures used by a course's own archive (name
of two or three capitals and an underscore, `YIA_cake.dat`,
`MR_highway_long_A.dat`; not `AT_`, the attract film) now keep it, unless a
side would pass 2048 texels. Textures the original gives no mip levels get
one here (the picture at twice the size), so the far parts of a course do
not shimmer and nothing is softer than the x2 pack. Yoshi Park's 74 course
textures go from 46 MB to 185 MB of texels. Tried on Linux with a stand-in
enlarger only; not yet with the real one, not yet in the game.

**`mkgp2-hires.exe --ai` itself (the download, the unpacking on Windows,
starting the enlarger) has not been run anywhere yet.** Tried: the archive
reader on Linux against `unzip` (same files), export and import with a
stand-in enlarger on Linux, the rest of the program under Wine (whole disc
with the built-in filter), and the settings program's window under Wine
(start, progress, stop).

## When the address space gets short

The program is a 32-bit one with 4 GB of address space, and ends when it
finds no hole for what it asks. An enlarged picture is therefore only loaded
while there is room for it; without room the game's own texture stays
(`mkgp2pc_hires_admit`, `gx_shim.cpp`; Aurora's `texture_replacement.cpp` is
compiled from a changed copy, `mkgp2_aurora_changed` in
`port/gfx/CMakeLists.txt`):

- Before a loading thread reads a picture it sets aside its decoded size
  (from the PNG's header), twice: once for the loaded data and once for the
  texture, in case the driver keeps textures in the process. At least 600 MB
  in all and one piece of 160 MB have to stay free. The question is asked on
  Aurora's loading threads, never on the game's, so a race does not wait
  for it.
- No more than about 96 MB of loaded pictures wait for the GPU at a time.
  Before, all pictures of a course were decoded as fast as the threads could,
  while 12 MB a frame went over (Yoshi Park at x4: about 250 MB; 600 MB for a course
  and the menus before it with the whole folder).
- The limits lie below those at which everything loaded is given up between
  races (1200 MB, 400 MB in one piece), so on a computer with a graphics card
  nothing should ever be refused. What was refused is tried again at the next
  change outside a race, when there is room.
- Wine does not tell a program what the Linux libraries of the graphics
  driver take. There the Linux list of the process is read as well
  (`mkgp2pc_space`, `port/platform/debug/usage.c`; this part never runs on
  Windows). With the list of pipelines about 500 MB are left at the title
  there, so under Wine all enlarged textures are left out; without the list
  they are shown.

`gfx.log` has one line at each title and after each race:

```
space: 1715 MB left, never below 1714 MB since the start (largest piece 1231, never below 1231); hires: 1 pictures, 0 MB, 0 not loaded for lack of room
```

The lowest values are looked at before every picture and every 5 s. The
first refusal also writes `hires: ... textures without room stay as the game
has them`. To try it: `MKGP2PC_SPACE_TAKEN=<MB>` takes that much at the start.

How the 4 GB are used (cloud, 2026-12-31, from the start into the first
race, Yoshi Park at x4 and some menu pictures):

| part | Linux, software driver | Windows with a graphics card |
|---|---|---|
| program, game memory, Aurora's and Dawn's buffers (null back end, nothing drawn) | 0.87 GB | about the same or less: 0.95 GB in all with Direct3D 12 by software (CI) |
| driver with the 1,267 listed pipelines and the game's textures | 1.57 GB | not measured; the textures lie in the card's memory |
| enlarged pictures of this race | 0.25 GB (0.6 GB with the whole folder, x2 and x4 courses) | in the card's memory; at most about 120 MB on the way there |

The estimate for the user's PC: 719 MB of private memory were measured on
2026-11-13 (x4, antialiasing). Address space that is only reserved or mapped
adds about 240 MB (the difference in CI). The list has grown from 779 to
1,267 pipelines since: 50 to 490 MB, the upper end being what the software
driver needs. Loading ahead adds about 120 MB
(up to 600 MB before the limit on what waits). Together 1.1 to 1.6 GB, so
2.4 GB or more should stay free. The `space:` line will tell.

## Finding what is not replaced

`MKGP2PC_HIRES_MISSES=1` turns on Aurora's own report (`allowTextureDumps`):
every texture the game draws while the textures are on and for which the
folder has no picture is logged once a run,
`texture_replacement: missing runtime key 512x512 tex=<xxh64> fmt=0` (with
up to eight pictures of the folder that look alike), and written as DDS into
`<user folder>/texture_dumps`. `port/tools/hires_misses.py` reads any number
of such logs and sorts the keys: *made, not used* (the folder has the same
texels under another palette or size: a naming or matching fault), *not
made* (a file of the disc holds the texels; `--iso` searches every file for
them, about three minutes) and *made by the game* (no file holds them).

```
MKGP2PC_HIRES=1 MKGP2PC_HIRES_MISSES=1 python3 port/tools/screen_check.py shoot --exe build/pc-gfx/cmake/mkgp2-gfx --hires DIR --plays 'boot,gp,menus,card,test,course_*' --out shots
python3 port/tools/hires_misses.py --hires DIR --iso ISO shots/.run/*/log.txt
```

Result on 2026-12-31 (census.md section 101, Linux, a folder made with
`--scale 2 --models --scale-courses 4`, 8,942 pictures): the start, menus,
card screens, test mode, a Grand Prix race to the podium, every one of the
55 courses, every item 0x01 to 0x9E handed to the player and to computer
karts and used, the attract loop, a continue, the eight challenge games and
time attack and Grand Prix with a card. Two keys had no picture. One is
made by the game while it runs: the race's shadow texture (`clShadow`,
512x512 I4). It is a copy of what the game draws into a corner of the frame
buffer, and Aurora makes copies at the size of the picture on the screen
(at 1920x1080 in 16:9 the shadow is 1440x1080 for the game's 480x480), so it
is already as fine as the screen with or without the folder. The other, a
128x128 CMPR sphere picture of the surroundings shown on a kart under some
items (`g_kartItemFlashImageDesc`), is not in a file but in main.dol's own
data, which the generator did not read until then; it now makes it with
`--models` (the only image record in main.dol). No picture of the folder
failed to match. A texture still shows at its
original size when there is no room for its picture (`not loaded for lack
of room` in the `space:` line, see above), or before its picture has
arrived.

## Pictures that cannot be read

A picture that is broken, cut off or gone (the folder deleted while the game
runs) leaves the game's own texture in its place. Each is named once in the
log, the note of 高解像度のテクスチャ in the game's menu counts them, and the
settings program says how many in its status line after the game
([`dist_files.md`](dist_files.md)). Making the folder again (作成...) puts
them right.

## Known limits

- The boot and test-mode text (the console ROM font, for which the port has
  its own stand-in, `port/tools/gen_os_font.py`) is not covered.
- Sprites are cut out of atlases; the filters work on the whole atlas. With
  the built-in filter neighbours are too far apart to bleed; an outside
  enlarger may bleed a little across tightly packed sprites.
- Pictures the game makes itself (camera photo, frame copies) and model
  textures (`*.dat`) are not replaced.
- 2D-looking parts that are drawn as models take their textures from the
  model files and stay as they are.
- Every picture shown once stays loaded: with the course textures at four
  times the size about 100 to 300 MB for each new course. When less than
  1.2 GB of address space, or no piece of 400 MB, is left, all are given up
  at the next change outside a race (`mkgp2pc_hires_flow_changed`; the log
  says `the textures loaded so far are given up`). See [soak.md](soak.md).
