# The drawing commands compared with main.dol

What the graphics chip is told to draw goes through two pieces of code: the
game's own functions call the GX library, and the library writes the chip's
commands (registers, matrices, vertices). Both are in main.dol, so both can be
run and compared with the port, command by command. How the port's renderer
(Aurora's shaders and the PC's graphics card) then turns those commands into a
picture has no counterpart in main.dol; for that see
[`tev_check.md`](tev_check.md), [`gx_features.md`](gx_features.md) and [`gfxtest.md`](gfxtest.md).

| | from the game's data to the calls | from the calls to the commands |
|---|---|---|
| console | main.dol's functions, interpreted | main.dol's GX library, interpreted |
| port | the port's functions | `port/gfx/gx_shim.cpp` and Aurora's `lib/dolphin/gx` |
| compared by | the lockstep build (`port/lockstep/lockstep.c`, [`float_math.md`](float_math.md)) | `port/tools/gx_check.py` |
| when | at every call of every game function that is compared | at every draw and copy of the recorded frames |

Needs Linux and the disc image. Results: [`census.md`](census.md) section 103.

## 1. The calls

While a function is compared, both sides write down every GX call with its
arguments and what its pointers point to (matrices, colours, texture and light
objects, vertex formats), and every value stored to the write-gather pipe
(vertex data). The two lists must be the same at the function's end. The first
difference is reported like any other of the checker:

    Render__11clCarObjectFi: GX call 39 GXSetTevColor word 1 console 00000000 port 00000080

`port/lockstep/gx_calls.h` lists the calls and their arguments;
`port/lockstep/gx_log.c` is the port's side. A new GX function the game starts
to use must go into that table, or it is not compared. The `GX` line of
`build/lockstep/notes.*.sum` says how many entries were compared.

- The sound library's calls (`snd*`: start, key off, volume, pan, pitch, effects,
  streams) are compared the same way since 2027-01-01, with their arguments. Both
  sides get the same made-up voices (`port/lockstep/sound.c`), since this build
  has no sound: a voice number, and for one start in four an early end.
  What the library makes of the calls is `sound_check.py`'s part. The
  functions that make these calls run every frame, and the checker compares few of their
  calls unless the table says otherwise; `--each 1000000000` takes the limit off:

      python3 port/tools/lockstep_check.py table --iso ISO --each 1000000000 --inner 1000000000 \
          --only '(7clSound|8clStream|8ClStream|ClSound_|SoundQueue)'
- `GXInit*` only fills an object of the game. Both sides use the same simple
  stand-in here, so that the object holds the arguments.
- A colour of which the original never sets a member (`HSD_TExpSetReg`, the
  game's `PushChannelColors`) has the stack's old contents there. The checker
  marks its stack, and such a byte matches anything.
- `MKGP2PC_LOCKSTEP_GX=20` prints both lists around a difference, from 8 calls
  before it to 20 after it.
- Every play of `dol_check.py`, `direct_call.py` and `direct_scene.py` does
  this now without an option.

## 2. The commands

```sh
python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --link --lockstep
MKGP2PC_GX_RECORD=/tmp/race.bin MKGP2PC_GX_EVERY=120 \
    python3 port/tools/sync_smoke.py --iso THE.iso --exe build/pc-census-lockstep/mkgp2-nogfx solo
python3 port/tools/gx_check.py /tmp/race.bin.*
```

The lockstep build started without `MKGP2PC_LOCKSTEP` and with
`MKGP2PC_GX_RECORD` compares nothing and runs at full speed; it writes every
120th frame's calls to a file, headed by the last call for each register, so
that every frame can be played alone. `gx_check.py` plays them through both
libraries in one program (`port/tests/gekko/gx_bytes.cpp`; the port's half is
the object files of the drawing build, which must be there) and compares at
each draw:

- all matrices, lights, material colours, texture coordinate settings,
  viewport and projection;
- every TEV stage in use, the constants, fog, alpha test, blending, depth,
  scissor;
- for each texture a stage reads: address, size, format, filter, wrapping,
  palette;
- the vertex format, the arrays' addresses and strides, every vertex byte;
- at a copy out of the frame buffer: source, size, format, clear colour.

It also notes a draw that samples a texture with a coordinate scaled for
another one's size, which the chip and the shaders would treat differently.
None was seen.

Not told apart, because no picture can show them:

- the offset into the chip's 2048x2048 plane (342 in the console's library,
  340 in Aurora's, which takes it off again), and 2^24 against 2^24-1 for the
  greatest depth;
- texture cache places, performance counters, sample places, the bounding box;
- the console fetches a palette's 256 colours even if the game's object says
  fewer. The recording looks at each such image and prints `TOO MANY` if it
  uses a colour behind the end;
- the size of a coordinate no texture is read with (`GXSetTevOrder` with
  `GX_TEX_DISABLE`: Aurora writes the size of texture 0 there, the console
  keeps the old one). Only indirect textures would use it.

## Different on purpose

The comparison runs with these switched off or leaves them out; they are not
faults:

| | |
|---|---|
| kart shadows | the image of the shadow is magnified smoothly, the game asks for hard texels (`MKGP2PC_SHADOW_NEAREST=1` gives the game's setting; the check uses it) |
| 16:9 | projection, scissor and the places of the 2D layer ([`widescreen.md`](widescreen.md)); the check compares the 4:3 picture |
| resolution, antialiasing | set in the renderer behind the commands ([`antialiasing.md`](antialiasing.md)) |
| high resolution textures | exchanged by the renderer; the commands name the game's own ([`hires_textures.md`](hires_textures.md)) |

## Limits

- The recording comes from the build without graphics, whose game code is
  compiled from the same patched sources as the drawing build's.
- The contents of display lists, vertex arrays and textures are the disc's own
  bytes, handed on by address; only the address is compared.
- What the game does by reading the picture back (the sun's depth, the
  player's photo) is not a command and not covered here.
