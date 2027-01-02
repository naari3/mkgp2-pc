# Dumps: memory, stacks and crash folders

Written 2026-11-12. Code: `port/gfx/diag.c` (stacks, memory, crash
handling), `port/gfx/jpeg_min.c` (the small picture), `port/gfx/video_aurora.c`
(the F9 key and the picture), `port/tools/dump_inspect.py` (reading a dump on
another machine). The keys, the picture and the input recording are described
in [build.md](build.md), "Pause, frame step and dumps".

## What a dump folder holds

`F9` (or the script command `dump`) writes `dumps/<n>_f<frame>/` under the
directory the program was started from; `MKGP2PC_DUMP_DIR` names another
place. When the program dies it writes `dumps/crash_<date>_<time>/` by
itself (`crash_<date>_<time>_2/` and so on when another copy started from
the same folder died in the same second). Both hold:

| File | What |
| --- | --- |
| `stacks.txt` | every thread: its registers, then the return addresses on its stack, each with the function it lies in |
| `memory.txt` | which address ranges are in the two memory files, which sections are code, which modules were loaded where |
| `mem1.bin.gz` | the console's main memory, 48 MB at `0x80000000`: the game's heap and everything it loaded from the disc |
| `image.bin.gz` | the executable's data sections: the game's global variables (`.mw_data`, `.mw_bss`, `.mw_sdata`, ... are the original's sections), the port's and the libraries' |
| `symbols.txt.gz` | address, kind (`T` code, `D` data) and name of every symbol of the executable that wrote the dump |
| `input.txt`, `state.txt` | as before: the inputs since the start (replayable), the frame number and settings |
| `backup_start.bin` | the cabinet's backup memory (records, settings) as this run found it at its start, in the format of `backup_ram.bin`; a playback of `input.txt` starts from it ([backup_memory.md](backup_memory.md)) |
| `card_start.bin` | the card as this run first read it, when a card was read; `state.txt` says which ([crash_trail.md](crash_trail.md)) |
| `trail.bin` | the real-time trail: the times the game's thread read, the sound library's steps, the media board's answers and, in a linked game, everything the link gave the game (the other players' photos, names and karts; the camera's pictures); `MKGP2PC_TRAIL_FILE=trail.bin` makes a playback of `input.txt` come out exactly, a linked copy's too ([crash_trail.md](crash_trail.md), "A linked race") |
| `gx_fifo.bin.gz` | the draw commands of the frame: everything the game's GX calls sent, in order (crash folders: the frame so far, and `gx_fifo_prev.bin.gz`, the frame before) |
| `frame.png`, `frame_small.jpg` | the picture, and a copy at most 640 wide (some tens of KB); in crash folders only on Windows: what the window last showed |
| `crash.dmp` | crash folders on Windows only: a minidump (all threads with their stacks, the module list, the exception) for WinDbg or Visual Studio |

Sizes in a race on Linux: `mem1.bin.gz` 22 MB (the loaded textures and
sounds do not compress), `image.bin.gz` 2.5 MB, `symbols.txt.gz` 0.8 MB,
`stacks.txt` 10 KB. Writing them holds the game for about 0.6 s.
`MKGP2PC_DUMP_MEMORY=0` leaves the three large files out of F9 dumps; crash
folders always have them. `frame.png` is now deflated (it was stored
uncompressed, about 6 MB at 1280x960).

Where the picture comes from: Aurora reads the frame buffer back (where the
graphics backend can: not with MSAA, and not on Linux without a graphics
card, where the log says "Asynchronous readback is unavailable"); otherwise,
on Windows, the window's own picture (`port/gfx/shot_win32.c`). The read
back is asked for right before the game's display copy (`GXCopyDisp`,
`port/gfx/gx_shim.cpp`): that copy clears the frame buffer, and until
2026-12-30 the picture was asked for after it, at the end of the frame, and
came out as the clear colour, black. The other files are still written at
the end of the frame, so `gx_fifo.bin.gz` keeps the copy.

Dumps hold game data and, when a card is in, the card's contents: they are
not committed (`dumps/` is in `.gitignore`). They also hold the player's
and, in a linked game, the other players' names and photos.
`mkgp2-gfx.exe --share <folder>` (the settings program: 記録の控えを作る...,
or the window it shows after a crash or a hang, [launcher.md](launcher.md))
writes `<folder>_share`, a copy without the memory, the pictures, the names
and what the link brought; what a playback of such a copy still does:
[crash_trail.md](crash_trail.md), "A copy to hand on".

## When a folder cannot be written

After each folder (F9, crash, hang) the program looks at what is there
(`mkgp2pc_dump_verify` in diag.c) and says in the log:

- `dump: dumps/001_f300 (inputs, state, stacks and memory written)` or
  `crash: … complete`: all there;
- `… NOT written: the folder could not be made (Read-only file system);
  nothing of it is kept`: a folder nothing can be written to (the reason is
  found by trying to make the folder again);
- `… INCOMPLETE: missing or empty: memory.txt input.txt; the disk is full,
  files may be cut short`: part of it; empty files are named only when the
  disk is full (an empty `input.txt` is normal).

`frame.png` is removed and reported when it could not be written whole.
Before 2027-01-01 the log said "written" in both cases. The launcher tells
the player after a crash that left no folder or a cut one (launcher.md,
"Awkward places").

## When the program dies

Handled, each with the lines `crash: ...` in the log (`gfx.log`) first and
the folder after:

- an exception (Windows: access violation, illegal or privileged
  instruction, stack overflow, integer division by zero, in-page error,
  array bounds, breakpoint; and whatever else nobody handles, a C++
  exception for one) or a signal (Linux: SIGSEGV, SIGBUS, SIGILL, SIGFPE,
  SIGABRT);
- `abort()` called by the program's own code;
- a fatal message of the rendering library (Aurora's log callback is
  called before Aurora aborts): the reason line is the message, for example
  `fatal message of aurora::gx: indexed XF load from unmapped array 21`,
  and the stack shows which function of the game issued the call. Before
  this such an end left no trace in the log.

Not caught: an `abort()` inside a DLL with its own C runtime unless it ends
in a breakpoint or an access violation, a fast-fail (`__fastfail`, heap
corruption detected by Windows), and a kill from outside.

On Windows these leave a trace too, but no folder. The process that watches
the game for resets (`port/platform/runtime/reset.c`) writes how it ended
whenever the game did not leave by itself:

```
ended: the game ended with code C0000409 (ended by a library: damaged stack or its own abort) after 312 s; it wrote no report itself
ended: 3 s before the end: address space 1298 MB taken, 2793 MB free, 1168 MB in one piece; private 1282 MB; 14 threads. Of the whole run: at most ...
ended: this log is kept as dumps/ended_20261231_125306_280.log
```

The log is copied because the next start empties `gfx.log`. After a crash
with a folder the first line names the folder and nothing is copied. The
address space is looked at every 5 s from the other process, so it costs the
game nothing; a 32-bit program has 4 GB of it. Under Wine the count leaves
out what the Linux side of the graphics driver took, which can be more than
the game (antialiasing.md), and a game that died there ends with code 0:
what counts as "by itself" is therefore not the code but
`mkgp2pc_reset_leaving`, which every intended way out goes through.

The system's own handling follows as before (Windows' error report, the
core dump on Linux). The handler runs in the dying thread and uses the C
library; if the crash was inside the C library's own locks the folder may
stay incomplete, which is why the log lines come first.

The report has a time limit (since 2027-01-02, census.md 131). A part of it
can wait for ever, inside a library or for a lock the dead thread held (on
CI's Windows, with no graphics memory left, a report once stood 10
minutes). A watch thread, made at the start because none can be made safely
while dying, is woken when a report begins; a part that takes more than 30 s
(`MKGP2PC_REPORT_PART_S`), or the whole more than 4 times that, ends the
program with the crash's code:

```
crash: the report stood 30 s in "crash.dmp" (31 s in all); the game ends here, dumps/crash_... keeps what was written before
```

The parts, in order: the lines for the log, the program's memory (`crash:
memory: N MB of the program's 4 GB free, the largest piece M MB`, with
"nearly all taken" when less than 128 MB are free or no piece of 64 MB is
left: then the window after the crash says the memory ran out), the
folder, the stacks, `crash.dmp`, the inputs with the drawing commands and
the picture, the memory files, the check of the folder, and last the backup
memory and a card write still going on. Each writes its own files, so a cut
part spoils no other. `MKGP2PC_REPORT_STAND=<part>` makes a part stand, for
a test (`gfxtest.py --only stand`, in CI).

A stack overflow (a function that calls itself without end) leaves the
dying thread nothing to run the handler on. On Linux the handler has a stack
of its own (`sigaltstack`); on Windows the game's thread keeps 64 KB in
reserve (`SetThreadStackGuarantee`) and hands the report to a new thread,
waiting for it. Both are set up for the thread that starts the game; another
thread that overflows still ends without a report.

Crash folders on Windows also get the window's picture, `frame.png` and
`frame_small.jpg` (since 2026-12-30): what the window showed last, drawn by
the system into a bitmap (`PrintWindow`, `port/gfx/shot_win32.c`), since
the dying program makes no more frames for Aurora to read back. When the
dying thread is not the window's own, another thread asks for the picture
and is given up after 3 s (the window's thread may be the stuck one); the
log then says `crash: no picture of the window`, as it always does on Linux.
There `gx_fifo.py <folder> --picture geo.png` draws the geometry of the
frame the program died in (see below).

To try it: script commands `crash` (writes to address 8), `abort` and
`overflow` (a function that calls itself), for example
`MKGP2PC_SCRIPT="600 crash"`; `hang` stops the game's thread for good (the
stall and hang folders), and the control port's `crash` works where the
script cannot reach (the port's menu). How to trace a crash or a hang from
the log and these folders, and how far a playback of `input.txt` gets:
[crash_trail.md](crash_trail.md).

## Reading `stacks.txt`

```
SIGSEGV in thread 24257, address 00000008

thread 24257: the thread this is about
  at 084402d7 script_extra+0xe7
  eax 00000000 ebx 096b8ff4 ... ebp ffd2c6a8 esp ffd2c6a0
  # +0000c 08081c93 run+0x213
  # +0004c 080817fb mkgp2pc_script_tick+0x15b
  # +0007c 084406e2 VIWaitForRetrace+0x232
  ? +00084 084f0d62 __GXSetDirtyState+0x52
  # +0033c 080a03fe _ZL11FinishFramev+0xde
  # +0037c 0809ff31 BootDispatcher+0xcc1
```

A line is: mark, offset from the stack pointer, the word found there, its
name. `#` lines are return addresses of frames on the frame-pointer chain:
the real call stack wherever the code keeps frame pointers (the game's code
and the port's; `port/gfx` is compiled with `-fno-omit-frame-pointer` for
this). `?` lines are other stack words that point just behind a call
instruction: real callers in code without frame pointers (Dawn, the C
library, drivers), or left-overs of earlier calls. At most 64 KB of each
stack and 96 lines per thread.

Names come from the executable's own symbol table (ELF `.symtab`; on
Windows the COFF symbol table the MinGW link leaves in the file), read from
the executable's file when first needed, so the text is already symbolised
on the machine that wrote it. Addresses in other modules are
`module+0xoffset`.

Other threads. Windows: each is suspended while its registers and stack
are copied; names given with `SetThreadDescription` are shown. Linux: each
is sent a signal (`SIGRTMIN+6`) and copies the same itself; threads that
block signals (Mesa's workers do) are listed as not read.

## Reading the memory on another machine

`port/tools/dump_inspect.py <folder>` needs only the folder (Python 3, no
packages): the symbols travel with the dump, so a dump made by a Windows
build reads the same on Linux without that build's executable. The typed
views below need one more file, made from a build.

```
dump_inspect.py <folder>                       regions, files, the frame chain of every thread
dump_inspect.py <folder> stacks --all          stacks.txt with the '?' lines
dump_inspect.py <folder> sym 'Kart.*Speed'     symbols by regular expression
dump_inspect.py <folder> addr 80900000 080a03fe
dump_inspect.py <folder> words lbl_802EAF10 16     32-bit words; values that are addresses are named
dump_inspect.py <folder> read 80c00000 0x100       hex dump
dump_inspect.py <folder> floats <where> 12
dump_inspect.py <folder> str <where>               Shift-JIS string
dump_inspect.py <folder> find --text course        search all regions (or hex bytes)
dump_inspect.py <folder> save mem1 mem1.bin        one region, unpacked
dump_inspect.py <folder> heaps                     the game's heaps: use, free space, damage
dump_inspect.py <folder> heap 0 --min 100000       the blocks of heap 0 (here those of 100000 bytes or more), the class of each
dump_inspect.py <folder> view g_flowDispatcher     a global variable field by field, by its type (a pointer is followed once)
dump_inspect.py <folder> view 81e31000 clFlow      memory read as a structure (`HeapDesc[2]`: an array)
dump_inspect.py <folder> type HeapDesc             a structure's layout
```

`<where>` is a hexadecimal address, a symbol or `symbol+offset`. Values are
little-endian (the port converts what it loads); `--be` reads data that is
still in the disc's byte order. On Windows the game's symbols have their
plain names and the libraries' a leading underscore.

### Heaps

The game takes its memory from its own copy of the SDK's heap
(`src/game/OSAlloc_Game.cpp`, best fit) in `mem1`: `HeapArray` holds, for
each heap, its size and two lists of cells (a cell is a 32-byte header
`prev, next, size` before the block). `heaps` walks both lists of every heap
and checks them as the game's `OSCheckHeap` would: links that do not agree,
cells outside the heap or not aligned, overlapping cells, free cells that
touch and were not joined, sizes that do not add up. A damaged heap is
printed with `!!` lines.

`heap <n>` lists the cells by address (the address shown is the block's,
after the header) and guesses what each block holds: a word in its first 64
bytes that is the start of a class's vtable names the class (`clFlow`,
`clMapAnim`); else a first word that points into the executable's data names
that (`-> hsdJObj`: an HSD object, whose first word is its class
description). A count by class closes the list. In the attract mode most of
the 12000 blocks are nameless buffers (models, textures, sounds); the
classes are a few hundred.

### Typed views

`view` and `type` read the layouts of the build's structures from
`types.json.gz`, which `port/tools/type_layouts.py <executable>` writes from
the executable's debug information (`llvm-dwarfdump`, 15 s, 0.5 MB): put it
in the dump folder, or give `--types <file>`. A file made from the Linux build
of the same commit serves a Windows dump too (the units are laid out with the
same rules). `view <symbol>` takes the variable's own type; `view <where>
<type>` any type the layouts know. Pointers are shown with what they point at:
a symbol, the class of a vtable, or the heap block and the class guessed for
it (`81e31000 (block of 32, clFlow)`), so the next `view` follows the chain
by hand. Nested structures are shown two levels deep (`--depth`), arrays to
16 elements (`--all`), `char` arrays as Shift-JIS text. Where units disagree
on a type of one name (about a hundred of 8000, mostly the same layout with
`f32` written for `float`) the first is taken.

## The frame's draw commands

Aurora's GX functions do not draw. They write the console's command stream
(BP, CP and XF register loads and vertex data, as the real GX library
does) into a buffer, with commands of Aurora's own where the console
passed an address (vertex arrays, textures, copies), and a worker thread
works through it. `port/gfx/gx_shim.cpp` copies that buffer as it grows, a
frame at a time (about 0.7 MB for a race frame of the attract mode, 5500
draws; 0.35 MB packed). `MKGP2PC_DUMP_GX=0` switches the copying off.

`port/tools/gx_fifo.py <folder>` lists it:

```
gx_fifo.py <folder> --summary          counts, and problems found
gx_fifo.py <folder>                    every command, one line each
gx_fifo.py <folder> --draw 37 --verts  draw 37 with the commands since draw 36 and its vertices
gx_fifo.py <folder> --prev             the frame before (crash folders)
gx_fifo.py <folder> --at 367,262       the draws whose vertices surround that point of the 640x480 picture
gx_fifo.py <folder> --raw              register values only, without their fields
gx_fifo.py <folder> --picture geo.png  the frame's geometry, one colour and number per draw (needs Pillow)
```

```
XF  posMtx0                  -0.000113 0.453948 -0.891028 34.8862 ...
AUR array POS                811e6140 (mem1+0x11e6140) size 1224 big-endian
CP  vcdLo                    00000400
AUR loadTexObj map0 80f3a2c0 (mem1+0xf3a2c0) 64x64 CMPR tlut 0 object 12 version 1
DRAW #2 tristrip fmt0 34 vertices  [POS:index8 TEX0:index8]
-- GXCopyTex dest 0x9cab020 clear 0
BP  zMode                    00000e  ; z test off, z write off
BP  blendMode                0004bd  ; blend srcalpha, 1-srcalpha, colour write on, alpha write on, dither
BP  tevColor0                08f8af  ; prev = zero + lerp(zero, texc, rasc)
XF  texGen0                  00000280  ; regular from tex0, 2x4 (st)
```

Addresses are named when the dump's memory files are there, and the array
or texture can then be read with `dump_inspect.py`. The tool reports an
indexed load or draw whose array address is 0, which is what the library's
"indexed XF load from unmapped array" is about.

What the record does not have: state set in earlier frames (the vertex
description and formats at the frame's start are recorded; matrices,
textures and arrays set earlier and not again are not), and the commands a
call writes just before it empties the buffer itself. For the calls known
to do that (`GXDrawDone`, `GXCopyTex`, `GXCopyDisp`) the copy is taken
around them and a note line names the call; if the buffer was emptied
anywhere else the listing says `emptied unseen`.

Register values are broken down into their fields after `;`
(`port/tools/gx_regs.py`): depth and blend modes, alpha compare, the TEV
stages written as formulas (`d + lerp(a, b, c)`, the compare modes as `a > b
? c : 0`), texture modes, sizes and formats, scissor, indirect stages,
lighting channels, texture coordinate generation, matrix indices (`pnmtx0`,
`texmtx3`, `identity`). Layouts are those of the console's graphics chip as
public documentation describes them. Registers without a decoder keep the
number alone.

`--picture` draws where each draw lands on the 640x480 picture (times
`--scale`, 2 by default) from the matrices, projection and viewport in the
record, in drawing order, one translucent colour per draw with its number
(the one `--draw` takes), without textures or depth test; `--wire` draws
outlines only, `--colours` fills with the vertex colours. It shows which draw
covers a spot, and the frame of a crash folder, which has no picture on
Linux. Draws whose positions come from an array set in an earlier frame, or
whose matrix was loaded in an earlier frame, are left out or misplaced (the
record does not have them).

## What was verified where

- Linux (cloud, Xvfb, software GL): F9 dump, `crash`, `abort` and (2026-12-22)
  `overflow` in the game; folders complete; `dump_inspect.py` on them. `gx_fifo.py` read whole
  frames of the attract mode's race to the last byte (5552 draws). `frame.png` and
  `frame_small.jpg` are not written there (no frame read-back); the JPEG
  writer was checked separately against a decoder.
- Windows code paths, with `diag.c` built alone as a test program
  (`-DMKGP2PC_DIAG_TEST -DMKGP2PC_DIAG_NO_ZLIB`, `diag_test.exe
  dump|crash|abort|fatal`) under Wine 9: COFF symbols, other threads'
  stacks, the vectored handler, `abort()`, `crash.dmp` written by
  `dbghelp.dll`, and `dump_inspect.py` on the result.
- The Windows executable itself (cross-built here) under Wine 9: it does
  not get as far as a picture there (Wine's `msvcp140.dll` lacks a function
  Dawn calls), and that end was caught: log lines with `webgpu_dawn.dll`,
  `aurora_initialize` and `__wrap_main` on the stack, a complete crash
  folder, readable with `dump_inspect.py` (87123 symbols).
- Not run at all: the Windows handling of a stack overflow (2026-12-22;
  compiled only, Wine did not start on the machine it was written on).
- Not verified: on Windows proper (real `dbghelp.dll`, D3D12 threads, an F9
  dump during play, the rendering library's fatal path, the size of
  `crash.dmp`).

A fatal message of the rendering library comes from the thread that works
through the draw commands ("Aurora FIFO processor"), not from the game's
thread: the first thread in `stacks.txt` is then that worker, and the game's
thread is further down (look for `BootDispatcher`).

## Not done

- `gx_fifo.py --picture` draws geometry only: no textures, blending or
  depth, so it is not the frame's picture.
- The heap walker knows the game's OS heaps only, not HSD's object pools
  inside them, and cannot tell who allocated a nameless block.
- The crash folder's picture is Windows only and not yet tried on Windows
  (2026-12-30: compiled; Linux writes the folder without it as before).
