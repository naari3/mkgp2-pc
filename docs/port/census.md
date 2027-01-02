# Host-compiler census

How much of the decompiled source a PC compiler takes today. Re-run the two
tools after every upstream merge; numbers below are for upstream `6bfd6dd`
(2026-11-10), clang 18, 32-bit little-endian x86 target, `NON_MATCHING`
defined, `port/compat/mwcc_compat.h` force-included. Nothing here was linked
or executed: "accepted" means it parses and type-checks, not that it works.

## 1. Files accepted (`port/tools/compile_census.py`)

| Setup | Files accepted |
|---|---|
| plain clang, `.c` as C | 1993 / 2848 |
| + compat header, C++ where MWCC compiles C++, `NON_MATCHING` | 2243 / 2848 |
| + size_t = `unsigned long` (`--size-t-long`) | 2681 / 2848, `src/game` 2577 / 2664 |

What the steps fixed:

- A `.c` file is C++ for MWCC when configure.py passes `-lang=c++` or when
  `#pragma cplusplus on` appears in it or in a header it includes (468
  pragmas). The PC build has to pick the language the same way.
- `__declspec(section ...)`, `__frsqrte`, `__fabs`: macros in the compat
  header. `__frsqrte` still needs a bit-exact table implementation.
- `operator new(unsigned long)` is declared in about 460 files. PC targets
  have `size_t` = `unsigned int` (32-bit) or `unsigned long long` (Win64), and
  reject it. Right fix: spell it `size_t` upstream (same object code under
  MWCC). Requested from the decomp side 2026-11-10; until it lands the
  measurement uses a target whose `size_t` is `unsigned long`.

Still failing with all of that (167 files): 66 missing includes (mostly
`src/musyx`, `src/sysdolphin`, which need their own include paths and are not
in scope yet, plus MSL C++ headers `<list>`, `<deque>`, `<new>`), 27 PowerPC
inline asm in `include/libc/math.h`, about 20 real `asm` functions without a C
side, 14 C / C++ linkage conflicts, a handful of constructs MWCC accepts and
clang does not.

## 2. What a link would need (`port/tools/link_census.py`)

Objects for `src/game`, `sound`, `ui`, `util`, `resource` (-O0, not linked):

```
objects built: 2589 / 2684
external symbols defined: 31196; defined more than once: 3
used but not defined by these directories: 3546
   1389  game
    895  (C++ mangled, host ABI)
    576  (no split: auto unit)
    305  (not in symbols.txt)
    123  sysdolphin/baselib
     65  triforce
     60  dolphin/gx
     35  dolphin/mtx
     24  MSL_C
     23  musyx/runtime
     13  dolphin/os
      9  dolphin/dvd
      9  Runtime.PPCEABI.H
      7  thp
      3  dolphin/vi
      3  dolphin/ar
      2  init
      2  dolphin/base
      2  dolphin/ai
      1  dolphin/demo
of those, same function under the other language linkage (C vs C++): 66
```

Reading it:

- The SDK surface the game really uses is small: about 350 functions and
  objects outside the game's own directories (HSD 123, Triforce 65, GX 60,
  MTX 35, MSL 24, MusyX 23, OS 13, DVD 9, THP 7, VI 3, AR 3, AI 2). List one
  group with `--list dolphin/gx`.
- `game` and `(no split: auto unit)` are the game's own symbols: definitions
  in the files that did not compile, and objects that only exist as
  `symbols.txt` entries (mostly `.bss`) with no C definition yet.
- `(C++ mangled, host ABI)` (895) is not broken down yet: it mixes C++
  functions defined in the files that did not compile with a real problem,
  language linkage. MWCC lets a `.c` file turn C++ on half way, so the same
  function can be declared with C linkage in one file and C++ linkage in
  another; under MWCC the matching build still links (symbol names are forced
  by `symbols.txt`), on PC it cannot. The tool confirms 66 such functions by
  name; the true number is somewhere between 66 and about 900. Needs a rule
  (for example: every free function the game defines gets C linkage) and
  probably upstream header work.
- Only three symbols are defined twice, so per-TU duplicate definitions are
  not a link problem.

## 3. Not measured yet

- 64-bit. Everything above is 32-bit, where struct layouts and pointers
  stored in loaded data keep their size.
- Endianness: no loader swaps anything yet.
- Behaviour. The C sides taken through `NON_MATCHING` were never executed.
- Aurora's prebuilt Dawn exists for x86_64 and aarch64 only (checked
  2026-11-10); a 32-bit executable needs Dawn built from source.

## 4. Update, same day (port-side fixes only)

`port/compat/include/stdarg.h` and `math.h` (PC versions ahead of
`include/libc`), plus `-I.` and `-Isrc/zlib`: 2713 / 2848 files accepted
(`src/game` 2587 / 2664, `src/musyx` 23 / 27).

Reachability: starting from `main` and following symbol references between
the host objects reaches 1981 of 2589 objects. The scene and object tables
pull in nearly the whole game, so there is no small subset that boots: the
first runnable build is "everything links, missing parts stubbed".

## 5. Plan from here

1. Get the remaining game files through the compiler (77 in `src/game`; a
   long tail, each needs a look). Port-side where possible; real source
   errors go upstream.
2. Decide the C / C++ linkage rule and apply it (section 2).
3. Generate stubs for every symbol still undefined (`link_census.py` already
   has the list) so the game links as a 32-bit executable with no graphics,
   then run it and fix what breaks first: this is where 32-bit and
   big-endian assumptions show up.
4. Put Aurora underneath (needs 32-bit Dawn, or the move to 64-bit) and
   replace stubs group by group: OS, DVD, MTX, GX, HSD, then audio and the
   Triforce services.

Known traps recorded on the way:

- `std::list` / `std::deque` (three files) were matched against the MSL
  layout; host STL containers have other sizes, which matters wherever they
  sit inside objects with a fixed allocation size.
- `include/libc/math.h` declares `float sqrt(float)`; renamed `sqrt_f32` in
  the PC copy.
- `__frsqrte` must be implemented with the PowerPC estimate table.

## 6. Update: upstream `393e3ab` merged

`operator new` now takes `size_t` upstream (`include/game/types/size_t.h`), so
the plain 32-bit target gives the same result and `--size-t-long` is no
longer needed: 2713 / 2848 files accepted on `i686-pc-linux-gnu`.

## 7. First run without graphics (2026-11-10)

`python3 port/tools/link_census.py --link` (Linux, needs `gcc-multilib`)
compiles every accepted game file with `-O0 -g`, generates one stub per
missing symbol (2575 functions that log their first call and return 0, 937
zero-filled objects sized from `symbols.txt`), takes the C library from the
host, and links `build/pc-census/mkgp2-nogfx`, a 32-bit executable whose
entry is the game's own `main`.

It starts: `main` calls `BootDispatcher`, which runs through the first SDK
calls (all stubs) and then crashes at `BootDispatcher.cpp:377` copying a
`BootState` from a pointer a stub returned as 0. gdb shows source lines.

This is the loop for the next stage: run, look at the first crash or the
stub log, replace the stub that matters with a real implementation in
`port/sdk` or `port/platform`, repeat. `mkgp2pc_frsqrte` is a placeholder
(`port/compat/ppc_math.c`), accurate but not bit-exact. (Since 2026-12-30 it
is the Gekko's table estimate, from Aurora's `dolphin/ppc_math.h`: with the
exact value the time attack ghost, which replays inputs only, left its line
after about 20 seconds; `port/tools/ghost_check.py` checks every course.)

## 8. Two ways to replace the Triforce libraries (measured, not decided)

The game calls 65 functions of the `am*` / `ac*` / `jvs*` libraries.

- Replace at that API: 65 functions to write in `port/platform/triforce`,
  each from the decompiled C in `src/triforce` (boot info, coin, backup,
  JVS input, sockets, card UART).
- Or compile `src/triforce` as it is (70 of 71 files already compile; add
  `triforce` to the `link_census.py` directories) and emulate the hardware
  underneath. The missing set then becomes 12 EXI functions, `SITransfer` /
  `SIIsChanBusy`, 18 DVD functions and 37 OS functions (threads, alarms,
  semaphores, message queues, which Aurora's OS does not have). The original
  coin, backup and JVS logic is kept, at the price of emulating the baseboard
  and media board protocols on EXI and JVS frames on SI.

Both link today. The second keeps more original behaviour and has the smaller
surface; whether its state machines come up without real boards has to be
tried.

## 9. Bring-up state at the end of 2026-11-10

`python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --link`
links the game together with the decompiled Triforce libraries and HSD
(2786 of 2848 files compile; `src/sysdolphin` 45 / 53 with its own include
set). `port/nogfx/os_min.c` maps 24 MB at `0x80000000`, so console addresses
stay valid in the 32-bit process, and supplies arena, time and interrupt
no-ops.

The run now gets through the am* boot calls and stops in `Alloc(4)`
(`BootDispatcher.cpp:396`): the game heap is created by `HSD_InitComponent`,
and `sysdolphin/baselib/initialize.c` is one of the eight HSD files that do
not compile yet (see `upstream_requests.md` item 9).

Also noted: `rand` / `srand` must be the MSL ones (`src/MSL_C/rand.c`), not
the host's, or anything seeded diverges from the console.

## 10. After upstream `df21da4` (same day)

Files accepted: 2807 / 2848 (`src/game` 2633 / 2664, `src/sysdolphin`
52 / 53). The bring-up link now also

- folds the `_pN` suffixes of merged translation units back
  (`tools/merge_tus.py` upstream renames them in the MWCC objects; 2132
  names), and
- wires a call to its definition when the two only differ in C / C++
  linkage (53 left after upstream's C regions).

Missing after that: 3124 symbols, of which about 2000 functions and 1000
objects get generated stubs. Two known sources inside the game itself:
files that still do not compile (for example `SetCourseParams.c`, which
defines `g_playerData`, 74 users), and functions defined `inline` in one C++
file and called from others (`fn_80120A08` in `SpriteHandle.cpp`, 56 users):
MWCC emits them, clang does not. `-fkeep-inline-functions` is not usable (it
breaks 1900 files), so those need `inline` dropped outside MWCC or a list.

Run: `main` -> `BootDispatcher` -> am* boot -> `HSD_InitComponent`, which now
runs (arena, `GXInit`, disc ID from `port/nogfx/os_min.c`) and stops at
`initialize.c:99` because the render mode pointer is NULL: `fn_80255640`
(acLib init) reports failure, since nothing answers on EXI where the Triforce
baseboard should be. Next step is that device.

## 11. Baseboard and JVS up (2026-11-10, upstream `da0081e`)

- `port/platform/triforce/baseboard.c` replaces `src/triforce/amexi.c`
  (EXI backup store; the original reads EXI bytes as big-endian words, so it
  must not be compiled on PC). `ambackup` initialises against it.
- `port/platform/triforce/jvs_si.c` implements `SITransfer` /
  `SIIsChanBusy`: the baseboard's SI frame protocol and one JVS I/O board
  with neutral inputs, written from `src/triforce/jvsio.c`. `jvsio.c`,
  `amjvs*.c` run unchanged on top.
- `amsys` init (`fn_80294810`) now returns 0.

New class of problem found here: statics reached from other units through an
address-named extern (`upstream_requests.md` item 10). Classification of the
1025 stubbed objects: 705 are unowned `.bss` (fine as zero storage), 315 lie
inside a `src/game` unit that does not define that name, 2 in `jvsio.c`
(aliased by hand), 3 belong to dolphin libraries.

Next stop: `acLib_tail.cpp:98` spins on `fn_8028BAD0() == 5`, waiting for the
amjvs worker thread. `OSCreateThread` and friends are still stubs.

## 12. The boot sequence completes (2026-11-10, upstream `0f0bec5`)

`mkgp2-nogfx` now runs the game's whole `BootDispatcher` (about 4,200
frames of the boot screens, nothing drawn) and returns to `main`, which goes
on to build the first scene. What it took, in the order the run stopped:

| Stop | Cause | Answer |
| --- | --- | --- |
| `acLib_tail.cpp:98` spins | am* worker threads never ran | `port/nogfx/os_thread.c`: OS threads, semaphores, message queues, alarms on host threads; "interrupts disabled" is one global lock (a state, not a nesting count) |
| JVS init state 3 | sense line never reported | `jvs_si.c`: status bit 0 = a node without an address |
| `ScopedTimer` divides by zero | bus clock read at 0x800000F8 | low-memory globals filled in `os_min.c` |
| amsys state 0, later the wait for the network version | no media board; the game needs board 0x29 with network board 0xA9 | `port/platform/triforce/mediaboard.c`: registers, two mailboxes, interrupt bits; address / version / serial commands answered, every socket command answered "error". Replaces `src/triforce/dvdcmd.c` |
| `fn_80288574` reads garbage | call with fewer arguments than the definition | upstream request 11; `port/tools/arity_census.py` found 130 pairs, fixed upstream |
| write to `lbl_806D2EB8` faults | written object defined `const` (.sdata2) | image made writable at start (bring-up); the console has no read-only memory |
| 1,008 C++ names undefined | constructors / destructors / methods are C functions in other units | `link_census.py` applies `tools/extab_user_renames.json` to the host objects (`mwcc_names.py` pairs MWCC and Itanium names) and generates bridges: Itanium C1/C2, D0/D1/D2 against MWCC's one constructor returning `this` and one destructor with a flag. Function stubs 1,943 -> 460 |
| `PCBComm_Init` wrong branch | bit-field order | upstream request 12, fixed upstream (`BITFIELDS` macros) |
| `lbl_806D11B8` was a function stub | address-named leftover of a merged unit | resolved to the `symbols.txt` symbol at that address (79 names) |
| text drawing | ROM font, write-gather pipe at 0xCC008000, no disc | bring-up stand-ins in `port/nogfx`: blank font, plain memory at 0xCC000000, files read from the disc image (`MKGP2_ISO`), VI retrace and GX draw-done callbacks |

Run it: `MKGP2_ISO=/path/to/disc.iso build/pc-census/mkgp2-nogfx`.

Where it stops now: `main` -> `FlowDispatcher_Create` -> first scene
constructor -> `TEXLoadPalette("tpl2_JP_sp_joutyuu_a.tpl")` retries forever.
The file starts with a little-endian size that the game byte-swaps by hand
(correct on PowerPC, wrong here), and everything after it (TPL headers,
sprite and animation tables, HSD archives) is big-endian data that the game
reads through native structs. This is the next layer of the port: data byte
order. `MainGameLoop` is the call right after `FlowDispatcher_Create`.

Known gaps behind this run, not yet problems: vtables written by hand in C
(MWCC layout: RTTI pointer and offset first, functions from +8) against
compiler-made Itanium vtables; `throw` in two units (built with
`-fno-exceptions`); thread priorities are not modelled; the 12-byte MWCC
pointer-to-member.

## 13. MainGameLoop is reached; data byte order and the C++ object model (2026-11-10, upstream `de53dc8`)

With the load hooks upstream added (`PORT_DATA_LOADED`, kinds 1-11 in
`include/game/types/port_hooks.h`, notes in upstream
`docs/notes/byte_order.md`) and two converters in
`port/platform/data/data_loaded.c` (TPL, sprite animation), the first scene
is built (`CourseModeInit`, 27 textures and its sprite animations) and
`main` enters `MainGameLoop`. The first frame stops at its first virtual
call: `MainGameLoop.cpp:73` `Scene_Draw(self->current)` -> `scene->Draw()`
jumps to 0.

Why: the scene's vtable is `lbl_8049A734`, a table written out as data in
MWCC's layout (RTTI pointer, offset, then the functions from +8) and stored
into the object as it is. `Scene_Draw.cpp` is C++ compiled by the host
compiler, which expects the Itanium layout (the object points at the first
function). The same object is seen through both conventions.

This is one of a family. MWCC's C++ object model against the host's:

| | MWCC (CW for GC) | Itanium (clang / GCC) |
| --- | --- | --- |
| where the object's vtable pointer points | start of the table; functions from +8 | first function; RTTI and offset before it |
| where the vtable pointer sits in an object | after the data members of the class that introduces the first virtual (upstream `docs/notes/approachA-roadmap.md`) | offset 0 |
| virtual destructor | one slot, one function with a hidden flag | two slots (complete, deleting) |
| constructor | returns `this` | returns nothing |
| pointer to member function | 12 bytes | 8 bytes |

The link-time bridges of section 12 cover constructors and non-virtual
destructors. The vtable rows are not solved. They matter wherever one object
is built or called by C-style code in one unit and by C++ in another, which
this code base does all the time (hand-written tables: 315 distinct vtable
names are attached to C++ classes by the rename table alone).

Options, not yet decided:
1. Rewrite the host compiler's output to MWCC's conventions. LLVM IR shows
   virtual calls and vtable address points explicitly (`%vfn = getelementptr
   ptr %vtable, N`; `getelementptr (@_ZTV..., 0, 0, 2)`), so a pass can move
   the address point to the table start and add 2 to every slot. Destructor
   slots need the class of each call (obtainable with `-fwhole-program-vtables`
   type tests or the vtable layout dump); the position of the vtable pointer
   inside objects needs struct rewriting and is the hard part.
2. Change the sources upstream so that, off MWCC, polymorphic classes are
   plain structs with an explicit vtable pointer member and virtual calls go
   through a macro. Large (about 700 class copies), but it makes the layout
   explicit and compiler-independent, MSVC included.
3. A compiler ABI that matches better. The Microsoft ABI has the single
   destructor slot with a flag; nothing has the vtable pointer after the
   members.

Data byte order status: converters exist for kinds 1 (TPL) and 6 (sprite
animation). HSD archives (kind 3, 1,918 `.dat` files) are the big one: the
converter has to walk the object graph from the roots with the standard
sysdolphin descriptor layouts.

## 14. The main loop runs (2026-11-10, upstream `d0d86cd`)

`build/pc-census/mkgp2-nogfx` now gets through the boot sequence and keeps
running `MainGameLoop`: 300 iterations (scene draw, scene update, per-frame
state) were counted with a breakpoint at `MainGameLoop.cpp:73`, the scene
state is 4, and nothing crashes for as long as it was left running (about a
minute). Nothing is drawn: every GX call is a counted stub.

What it took after section 13:

- C++ virtual calls: `port/tools/mwcc_cxx_abi.py` rewrites the LLVM IR of
  each C++ unit so that objects point at the start of the vtable and a
  virtual destructor has one slot (frozen in this scope until the C++ ABI
  decision in `docs/port/cxx_abi_decision.md`).
- Pointers to member functions: upstream `include/game/types/pmf.h`
  (request 14).
- Once virtual calls reached their targets, the boot-time checks really ran,
  and the hardware stand-ins had to be right:
  - the baseboard's operator switch byte is active low; with it reading 0
    the game went into the test menu;
  - a JVS node's answer comes back one baseboard frame after the request
    (`jvsio.c` matches packets against the requests of the frame before);
    with same-frame answers the bus enumerated zero nodes and the steering
    check failed with E20;
  - the steering drive board on serial port 0
    (`port/platform/triforce/drive_board.c`): answers "C01" while output
    bit 0x80 is high and "C06" while it is low, which is what the power-on
    check waits for. Inferred from `src/game/StrPcb_Tick.c` only;
  - the baseboard DIP switch 0x01 is on by default: the game then skips the
    card reader, printer and camera checks (`BootDispatcher.cpp`). Without
    it the printer check waits for the test button.
  `MKGP2PC_TRACE_JVS=n` prints the first n baseboard frames with JVS
  packets.

All hardware facts so far come from the decompiled game and am* libraries;
nothing was taken from Dolphin.

Known wrong but not yet in the way: vtable pointer position for the classes
whose data members come before their first virtual function (MWCC puts the
pointer at that position, measured with GC/1.3.2; about 17 base-less classes
in `src` and `include`), data files other than TPL and sprite animation
(HSD archives first), `AnimState_Init(self, 0.0f)` (upstream
`docs/notes/port_abi.md`).

## 15. HSD archives and the simple record files are converted (2026-11-10)

`port/platform/data/hsd_archive.c` converts an HSD archive in place at the
`PORT_DATA_ARCHIVE` hook: relocation, public and extern tables, every pointer
field the relocation table names, then the typed fields found by walking the
graph from `scene_data` and the `*_joint` symbols (scene, model sets, joints,
display / material / texture / polygon objects, vertex descriptions,
envelopes, shape sets, splines, reference objects, the four animation trees,
camera, lights, fog). Layouts are the sysdolphin ones in the game tree's
`libs/melee/src/sysdolphin/baselib` headers.

Checked outside the game on all 1,917 archives of the disc (220 MB):
- a Python prototype of the walk compared the pointer fields it expects with
  the relocation tables: 506,051 of 512,437 entries are fields of reached
  blocks; the rest sit in blocks nothing points at (every archive carries an
  unreferenced copy of its scene struct, some carry unreferenced lights);
- the C converter ran over all of them under ASan and UBSan with no finding
  and met nothing it does not handle. Only these occur in the data: public
  symbols `scene_data` and `*_joint`; reference objects of the joint and
  IK-hint kinds; perspective cameras; no particle joints, no render
  animations, no expressions or bytecode. Two archives have fog.

Two layout facts the headers did not give: `scene_data`'s camera and fog
fields point at a pair { descriptor, animation list }, and a shape set's
vertex description may point into the middle of the list its polygon object
uses (lists are therefore converted element by element).

Left in console byte order on purpose, to be settled with the GX layer:
vertex buffers, display lists, texture images and palettes, shape index
lists. `pobj.c` reads display lists and vertex data on the CPU for skinned
and shape-animated meshes, so that code will need either converted buffers
or byte-wise reads. Animation track data is a byte stream; how `fobj.c`
assembles multi-byte values from it has not been checked on a little-endian
host yet.

Also converted now: course path tables (kind 4), ghost recordings (5), demo
input recordings (9). Not yet: course BGM table (7), collision files (8),
MusyX files (10), stream headers (11).

## 16. Past the card flow, into the class select (2026-11-10)

- MSL containers: `port/compat/include/{vector,list,deque}` are stand-ins
  with MSL's object layout (vector `{capacity, size, data}`, list `{size,
  end node}`, deque 28 bytes), enough for the six units written against the
  MSL headers. The real headers do not compile with clang.
- Exceptions: the units that contain `throw` or `try` (nine) are compiled
  with exceptions on and the link takes the host C++ runtime. Nothing is
  expected to throw. The IR pass passes the destructor flag on `invoke` as
  well as `call`; nothing else about it changed.
- Generated stubs went from 385 to 300 functions.
- Scripted input: entries must lie inside the repeat period
  (`"500 coin; 1000 an1=ffff; 1100 an1=0; 1500 sw=00,00,20; 1600
  sw=00,00,00; period 2000"`); entries beyond the period never fire.
- With a coin the menu goes attract -> card flow (9) at retrace 5001 ->
  class select (11) at retrace 5221. The card flow is real code now; with
  the DIP switch for "no card devices" it finishes at once.
- The class select stays in its first state. Cause: its rodata is a byte
  array and the code reads ints out of it (upstream request 15); 877 such
  objects exist.
- Layout difference found on the way: the Itanium ABI lets a derived class
  put its members into the tail padding of a non-POD base, MWCC does not.
  `GpLabelPanel` is 0x94 bytes under MWCC and smaller on the host, so
  `GpPleaseInit.cpp` fails its own size check. Not handled; belongs with the
  class layout work upstream (`docs/port/cxx_classes.md`).
- Windows target check of the IR pass, done on Linux by compiling only
  (`-target i686-w64-windows-gnu`, no link): 915 of 918 game C++ units
  compile and pass through `mwcc_cxx_abi.py`, the same three fail as for
  Linux before the exception retry. One difference mattered: that target
  passes `this` in a register for member functions (`x86_thiscallcc`), which
  cannot work with vtables written as data that hold C functions, and it
  hid all 440 destructor-slot calls from the pass. The pass now takes that
  convention off member functions, after which the counts match the Linux
  build (440 destructor calls, 35 wrappers). Still to do on a real Windows
  machine: link and run.
- Data kinds: the stream header (11) and the course collision files (8) are
  converted now. A collision file is 32-bit words throughout: header 0x2C,
  16-byte cells, 0x70-byte triangles, 0x20-byte walls; on the 35 files of
  the disc these records and their zero terminators account for every byte.
  Left: the course BGM table (7; the hook has no size and no reader of the
  records is decompiled by name yet) and the MusyX files (10; only useful
  together with a sound back end).
- HSD CPU-side reads checked: `fobj.c` assembles every value from single
  bytes, so key frame data needs no conversion. `pobj.c` reads display lists
  and index lists byte by byte; only the three shape animation helpers read
  16-bit and float vertex data directly (upstream request 17).
- Graphics in the 32-bit process: Aurora takes Dawn as a prebuilt package,
  and those exist for 64-bit targets only (`AuroraDawnProvider.cmake`).
  Building Dawn from source needs `chromium.googlesource.com`, which the
  cloud environment cannot reach. So a 32-bit Dawn has to be built somewhere
  else (GitHub Actions or the Windows machine) before real GX can be wired
  into the 32-bit game.

## 17. Through the menus to the pre-race scene (2026-11-10, upstream `55ea6d8`)

- Upstream typed the byte-array data that holds numbers (request 15) and
  fixed `TransitionEffect.cpp` (request 16).
- Data layout: the game reads some data relative to another object of the
  same unit (`Scene3D_Init` takes the string 0xBC bytes after
  `lbl_802E96B8`). `port/tools/mwcc_data_layout.py` gives arrays and structs
  MWCC's minimum alignment of 4 in every unit (C units now also go through
  LLVM IR) and keeps each generated data unit in one section, in definition
  order. `port/tools/data_layout_check.py <exe>` compares object distances
  with `symbols.txt`: 238 units, 16,257 pairs, 2 units still differ
  (`data_804EE3A8.c`, `sdata2_806DB6E0.c`).
- With the scripted input the menu now runs attract -> card (9) -> class
  (11) -> character (13) -> figure (19) -> cup (21) -> round (27) -> "GP
  please" (37), in 8,900 retraces. `select_mario.dat` and the other menu
  archives load and convert.
- Stop: flow 37 is `clFlowGpPlease`, a generated stub, because
  `GpPleaseInit.cpp` does not compile (base class tail padding, upstream
  request 18). The first draw of the uninitialised object crashes.
- Request 18 landed (`c72769e`); flow 37 then failed in `card_pack`, which
  reads strings 0x12A4 and more bytes after `lbl_8039C718`: an anchor in one
  source file, the targets two units further on. The host link now
  reproduces the original data layout as a whole instead of per unit:
  - initialised data: every object of `symbols.txt` gets an input section
    of its own (`mw.<section>.<name>`, set in the IR) and a generated linker
    script puts it at its original offset in `.mw_rodata`, `.mw_data`,
    `.mw_sdata`, `.mw_sdata2` (26,828 of 26,908 placed; the rest are larger
    on the host than the room they have, `build/pc-census/data_layout.notes`);
  - zero-initialised data: one block per original section, and the script
    assigns every object's name to its original offset in it (the game
    clears 0x1EC00 bytes of `g_itemObjectManager`, which `symbols.txt`
    gives 0x1E4CB bytes; on the host this used to wipe the neighbours).
  This only holds for the 32-bit build, where object sizes match.
- With that the attract mode goes further by itself: it starts the demo
  race, loads the item models, the course model (`dn_stadium_long_a.dat`)
  and the collision file. Stop: a `void` function whose caller uses the
  result (upstream request 19).


## 18. The demo race runs without rendering (2026-11-10, upstream `08f7eb7`)

The attract mode now builds the whole demo race (course, eight karts, HUD)
and keeps running it: update and draw paths of the race scene execute every
frame, with GX still stubbed. Checked for 1,000 frames after the race starts
(retrace 4,947 to 5,968). What it took, in the order the run stopped:

- Upstream requests 19 to 23 (`docs/port/upstream_requests.md`): results of
  `void` functions, `new[]` paired with `delete[]`, text and HSD descriptors
  typed with their real field widths, constructor argument order, arguments
  that only travelled through r3.
- `__assert` is sysdolphin's handler (file, line, expression). Its unit holds
  PowerPC assembly and is not built, so the calls bound to the C library's
  function of the same name with other parameters. Defined in
  `port/nogfx/os_min.c`.
- `GXGetTexBufferSize` returns a real size in the build without rendering
  (`port/nogfx/gx_min.c`); HSD allocates its shadow texture from it.
- Template names in `tools/extab_user_renames.json`
  (`erase__12ListImpl<Pv>F...` -> `DoublyLinkedList_EraseRange`) are now
  paired with the host's names (`port/tools/mwcc_names.py`). The shared list
  functions used by about a hundred units were stubs until then. 382 of the
  533 template keys are understood.
- Matrix, vector and quaternion maths come from Aurora's
  `lib/dolphin/mtx/*.c`. Aurora has the `C_` functions only; the link wires
  the `PS` names, and the five names this game gives them (`Vec3_Dot`, ...),
  to those. Built with `NDEBUG`: the game normalises zero vectors, which the
  console does without complaint. Still missing: `PSMTX44Copy`,
  `PSMTX44Identity`.
- A vtable whose destructors the compiler found identical lists the pair as
  D2/D0 instead of D1/D0; the destructor-slot rule of
  `port/tools/mwcc_cxx_abi.py` now takes both (22 vtables). Before, `Update()`
  of the course's map effect called its destructor.
- The game has data objects called `errno` and `time`. Exported from the
  executable they replaced the C library's symbols for the shared libraries
  as well, and libm crashed storing an error code. The link keeps them local
  (version script).
- Integer division by zero: PowerPC does not trap, x86 does. The game does
  `rand() % counts[i]` with empty entries (`DNFlash_tail.cpp:121`) and then
  discards the result. `port/tools/mwcc_int_div.py` turns every division by a
  non-constant into a call that returns what the console returns (87 units).
  A build that does not go through LLVM IR needs another answer for this.

Not converted yet and reported at run time: data kind 10 (MusyX project
files). Functions still stubbed in this build: 228, of which 100 are GX.

## 19. From a coin to the start of a real race (2026-11-10, upstream `b5862a5`)

The scripted session (section 16) now leaves the demo race, goes through the
six menu scenes and the pre-race scene, and enters the race scene (flow 42),
which starts loading its course. What that needed:

- `delete p` through a class that has no debug description in the unit: the
  destructor slot is learnt from the `delete` itself
  (`port/tools/mwcc_cxx_abi.py`).
- The slot of a virtual destructor is no longer read from the debug
  description. The compiler writes index 0 there wherever the destructor is
  declared; the slot is now the gap the other virtual functions leave. Until
  this, every class whose destructor is not its first virtual function had
  its calls shifted by one (a call of the second virtual function became a
  deleting destructor call).
- `-fno-strict-return`: `card_pack` is declared with a result and returns
  none; C++ puts a trap instruction at the end of such a function.
- Wide strings: the game's `wchar_t` has 16 bits. `wcscpy`, `wcslen`,
  `wcscmp`, `wcsncpy`, `wcschr`, `wmemset` are in `port/compat/wchar16.c`
  and stay local to the executable. `vswprintf` is still a stub.
- Upstream request 24: the card name check compares 16-bit Shift-JIS codes
  with byte functions; its patterns are 16-bit arrays now, and the calls go
  through `NAMECODE_*` macros (`include/game/types/namecode_str.h`) that a
  build may point at big-endian-view helpers: `port/compat/namecode_be.c`
  (since 2026-11-11), defined in `mwcc_compat.h`.
- `inline` is defined away for C units: a plain `inline` function that is
  called without being inlined needs an ordinary definition (C99 gives
  none, GNU89 gives none for `extern inline`, and the sources use both).
- Struct results (`port/tools/mwcc_struct_return.py`): the hidden result
  pointer is an ordinary first argument, as with MWCC. The shared list
  functions are declared both as returning an iterator and as `void` with
  an explicit result pointer; on x86 those are two conventions and the
  stack ended up 4 bytes off.
- The arena starts at 0x806ECFA0 as on the console (it started at
  0x80800000, 1.1 MB less heap).

- `wchar_t` is 16 bits (`-fshort-wchar`, with the wide string functions the
  game uses in `port/compat/wchar16.c`). With 32 bits every structure that
  holds a name was larger than the size the game allocates for it, and the
  writes past the end broke the heap; that was the "out of memory" while
  the race scene loaded `YI_land_short_a.dat`.
- Functions that MWCC folded into one share one entry of the rename table;
  only the leaf among the ones a unit defines takes the name.
- The rename table is also searched without regard to parameter order and
  to what pointers point at (NON_MATCHING sources spell some constructor
  parameters differently).

The scene change to the race (flow 42, retrace 9236) now loads the course
and constructs the player's kart. Open: `fn_802090F0` and five more
functions are declared with their float and integer parameters in another
order than they are defined (upstream request 25).

## 20. The real race runs; a 32-bit Windows build links (2026-11-10, upstream `f294028`)

The scripted session (coin, menus, section 16) now builds the whole race
scene (course, player kart, AI karts, HUD) and the race itself runs about
430 frames (retrace 9236 to 9665) before the first finish-line check stops
it.

What it took:

- Float and integer parameters declared in another order than defined
  (upstream request 25) and calls that pass fewer arguments than the
  definition takes, relying on argument registers passing through a wrapper
  (request 26). `port/tools/arg_order_census.py` lists both from the host
  IR; run it after every merge. Its second list also shows destructors
  "called with one argument": those go through the constructor / destructor
  bridges and are fine.
- `__dynamic_cast` of the MWCC runtime (`fn_80271340`) is implemented in
  `port/platform/runtime/mwcc_runtime.c`. One class can have several
  type_info objects in the image, so types are compared by name.
- `cos(double)` / `sin(double)` declared inside C++ regions were stubs that
  returned 0 (fixed; see section 62).

Open: `PathManager_UpdateAll` passes the address of one `float` to
`Math_Segment2DIntersect`, which writes three through it (request 27).

### `--os windows`

`link_census.py --os windows --link` builds the same program for
`i686-w64-windows-gnu`. Everything after compilation works on names, so
the mode makes a COFF object look like the ELF one first:

- COFF puts an underscore before every C name. It is taken off again in
  each object (`win_plain_names`); the few names the game takes from the C
  and C++ runtimes get a one-instruction bridge (`memcpy: jmp _memcpy`) in
  the generated stubs. The port's own objects are renamed only where they
  define a name or use one of the game's.
- An inline function is a COMDAT section there, and GNU ld keeps one such
  section per section name whatever its symbol is called by then. The
  rename tables are per unit, so the copy that survived could carry the
  wrong name. In the IR they become ordinary definitions and the link
  takes the first (`--allow-multiple-definition`), like the weak symbols
  of the ELF build.
- `x86_thiscallcc` is removed: member functions are called through C
  declarations all over the decompiled code.
- A name that begins with `L` is an assembler-local label in COFF assembly,
  also when it comes from an `__asm__("...")` label (clang 18 crashes on
  `LObjList_Destroy`). Generated code spells such a name
  `mkgp2pc_asmL_<name>` and the object is renamed afterwards.
- GNU ld gives every `NOLOAD` section of a PE image the same address; the
  blocks for the original `.bss` / `.sbss` / `.sbss2` layout are ordinary
  zero-filled sections there.
- COFF symbols have no size; the sizes the `.bss` layout needs come from
  the distance to the next symbol (`win_bss_sizes`).
- `-mno-ms-bitfields`, so that bit-fields are laid out as on Linux.
- Main memory at 0x80000000 needs `--large-address-aware` and
  `VirtualAlloc`; the image is made writable with `VirtualProtect`
  (`port/nogfx/os_min.c`). `pread` is replaced in `port/nogfx/dvd_min.c`.

The data layout of the executable agrees with the Linux one object for
object. Differences that remain: `double` and 64-bit integers are aligned
to 8 bytes inside structures on Windows (as on the console) and to 4 on
Linux; zlib is not linked (`inflate` is a stub). Not run yet: there is no
way to run a Windows program in the build container.


## 21. First pictures (2026-11-10, upstream `5938fbd`)

The game is linked with Aurora and draws: under Xvfb with Mesa's software
GL the boot logo screen, the attract fly-through of a course with the karts
and the character introduction screens come out as on the console. The
race of section 20 meanwhile ran 1,136 frames before the stop fixed by
upstream request 28.

How the rendering executable differs from the bring-up one
(`link_census.py --gfx`, glue in `port/gfx/`):

- **Frame and video.** `port/gfx/video_aurora.c` replaces
  `port/nogfx/video_min.c`: `VIWaitForRetrace` ends the Aurora frame, pumps
  the window events and begins the next one. `main` is wrapped
  (`--wrap=main`) so that Aurora starts after the C++ static constructors
  of the host libraries.
- **Object sizes.** With `TARGET_PC` Aurora's `GXTexObj` is 64 bytes and
  `GXTlutObj` 40; the game reserves 32 and 12. The texture and palette entry
  points are wrapped (`port/gfx/gx_shim.cpp`): the game's objects only
  record the parameters, and the real objects live in a cache keyed by data
  pointer, size, format and palette. The cache is dropped whenever file
  data is loaded (`mkgp2pc_data_generation`) and on `GXInvalidateTexAll`.
- **Array sizes.** `GXSetArray` has no size on the console; Aurora uploads
  the given size on every draw into an 8 MB frame buffer. The HSD archive
  conversion (`port/platform/data/hsd_archive.c`) notes every vertex buffer
  on its walk and takes the next relocation target as its end
  (`mkgp2pc_array_extent`). Buffers it has not seen get 64 KB. Vertex
  buffers, display lists and texture images stay big-endian, which is what
  Aurora expects.
- **Direct pipe writes.** MWCC inlines the vertex functions as stores to
  0xCC008000 (or to the `GXWGFifo` object some units declare). The game's
  headers are compiled with Aurora's `GXVert.h`
  (`port/compat/include/dolphin/gx/GXVert.h`), and the stores that are
  written out in the sources are rewritten in IR into `GXParam1*` calls
  (`port/tools/mwcc_fifo.py`).
- **operator new.** The game defines the global `operator new` and
  `delete` on top of its own heap. Linked into one program with host C++
  libraries, those would take them too, so the game's are renamed
  `mkgp2pc_game_new` and so on in every game object.

Not done: the 129 functions still stubbed in this build (`GXPeekZ`, since
done: gx_features.md;
`PSMTX44Identity` and others show up in the log), CPU-side reads of
big-endian vertex data, sound, input from the window, Windows.

## 22. A whole play, rendered (2026-11-10, upstream `8cfa617`)

With rendering the scripted session now goes once around: coin, menus, the
real race drawn (course, kart, HUD, minimap, items, coins), time-up, the
Mario coin tally, the logo, the attract demo and the character select of the
next play. Without rendering the same session runs to the script limit.
What stood in the way after the first pictures:

- **Data read wider than defined** (request 29) and **float results declared
  void** (request 30): the second left a value on the x87 register stack at
  every call, until every float load gave NaN and the kart's position with
  it. Both fixed upstream with a census tool each.
- **Inline functions other units call.** MWCC emits an inline C++ function
  whose address the exception tables take; the host needs
  `-fkeep-inline-functions` for C++ units.
- **Vtables with two groups written as data** (CarObject): the constructor
  stored Itanium address points. `mwcc_cxx_abi.py` step 2b maps group 0 to
  the table start and group 1 to its MWCC offset.
- **std::deque members called by address name** (`fn_801E2C40`,
  `fn_801E2DF0`, `fn_801E2F28`, `fn_801E2FD4`, `fn_801E3260`,
  `fn_801E40C0`): the AI waypoint queue. As stubs they left the queue
  uninitialised and the scene teardown freed a stale pointer.
  `port/compat/deque_bridge.c` implements them on the layout of
  `port/compat/include/deque`.
- **Deleting destructors of abstract classes.** clang emits a trap; some
  instantiated classes are modelled with a pure virtual slot (clFAllDisp).
  `mwcc_cxx_abi.py` gives them the real body.
- **Struct arguments** (request 31): MWCC passes the address of a copy, so
  the sources spell the same parameter `T` in one place and `T *` in
  another. `port/tools/mwcc_byvalue.py` drops `byval` on game definitions,
  declarations and calls; a definition copies on entry. Aurora's GX
  functions (GXColor by value) keep the host convention.
- Aurora: vertex array extents come from the archive conversion
  (`mkgp2pc_array_extent`), the texture cache is dropped when data is
  reloaded, `PSMTX44Copy` / `PSMTX44Identity` are in `port/compat`.

Still open: sound, window input, data kinds 7 and 10, zlib on Windows, the
remaining stubs, and the Windows executables have not been run.

## 23. Names that did not meet, sound survey (2026-11-10, upstream `b210d84`)

Stubs that the rendered play actually called, and what they were:

- **Non-virtual thunks.** A host compiler emits `this -= N` thunks only in
  the unit that defines the virtual functions; the sources often model the
  class there without its second base. `link_census.py` generates the 16
  missing ones at link time; the AI controller's five, which a vtable written
  as data names by address, were in `port/compat/ai_thunks.c` (removed 2026-12-03: `clEnemyThink` is a class upstream now and the host compiler emits them).
- **C names in the rename table.** `tools/extab_user_renames.json` also maps
  descriptive C names to address names (`SceneListInsert` -> `fn_801F4DF0`,
  the menu task list's insert); those entries are applied now.
- **Other spellings**: `name_extN` private prototypes, member functions named
  the MWCC way in data vtables (`Draw__10MinimapHudFv`), weak plain
  definitions, and two explicit aliases (`PORT_ALIASES`).
- **C-linkage inline functions**: clang has no `-fkeep-inline-functions`
  (section 22 was wrong about that); such units are compiled through a
  wrapper that takes the functions' addresses.

Generated stub functions: 207 -> 173 (no-graphics build). Several whole plays
in a row run in the scripted session.

Keyboard controls are in `port/gfx/video_aurora.c` (docs/port/build.md).

Sound, not started: all 27 units of `src/musyx` compile on the host (request
32). On the console the DSP mixes; github.com/AxioDL/musyx (CC0, the project
our MusyX sources come from) has a PC target for MusyX 2.0.2 with a software
mixer, raw GC asset loading and an optional SDL adapter
(`include/musyx/pc.h`: `sndPCConfigure`, `sndPCRender`). Plan: build it as a
library (`MUSYX_ENABLE_SDL=OFF`, `MUSYX_VERSION_PATCH=2`), leave `snd*`
unstubbed, wrap `sndInit` in `port/gfx` and feed an SDL audio stream from
`sndPCRender`. Adding it as a submodule waits for the owner's go-ahead.


## 24. Sound, start-up functions, pace (2026-11-11)

- **Sound**: the MusyX PC target (`port/extern/musyx`) answers `snd*`;
  build and device layer in docs/port/build.md. Effects and music are
  produced from the menus through the race.
- **Hand-registered start-up functions.** 29 functions are registered with
  `__declspec(section ".ctors") static void (*const x)() = fn;`. The compat
  header empties `__declspec`, the host compiler drops the unused pointer,
  and the functions never ran: the HUD's digit position table stayed zero and
  all digits of a time were drawn on one spot. `link_census.py` now writes
  one constructor that calls them in address order (27 found by name).
- **Pace.** The game advances once per retrace. `VIWaitForRetrace` now keeps
  59.94 frames a second itself (`MKGP2PC_NOLIMIT=1` turns that off). A
  recording made from the sound device while the game ran at 0.6 of real
  time (software rendering) sounded slowed down, with the effects spaced
  out; `MKGP2PC_AUDIO_DUMP=<file>` renders one frame's worth of sound per
  video frame instead (raw 16-bit stereo, 32 kHz).
- Text: Shift-JIS char strings were read two bytes at a time in host
  byte order (the player name read "マリI"); upstream request 33,
  `SJIS_WORD` defined in `mwcc_compat.h`.
- Data kind 7 (`PORT_DATA_COURSE_BGM`) needs no conversion: nothing reads
  the file beyond the count of leading zero records (`data_loaded.c`).
- Also since section 23: `vswprintf` for 16-bit units (`wchar16.c`),
  `OSTicksToCalendarTime` (host local time, `os_min.c`), all 28
  hand-registered start-up functions called.


## 25. Windows start-up, black models, memory size (2026-11-11)

- **Windows start-up** (details in build.md): PE sections on multiples of
  the section alignment (`mwcc_data_layout.py`, checked by `pe_check.py`),
  runtime names such as `___main` never stubbed, emulated TLS with a fixed
  image base, `-fpcc-struct-return` for the game's units (i686 Windows
  returns structs of up to 8 bytes in registers; callers that the port
  rewrote to the hidden-pointer form crashed in `ListImpl<void*>::erase`).
  The executable can be built on a Windows PC through WSL and docker
  (`port/docker`).
- **Black karts, drivers, Lakitu, item boxes.** Lit HSD materials set the
  channel's material alpha separately (`HSD_SetupChannel`, `GX_ALPHA0`,
  alpha 0). In the SDK `GX_COLORn` replaces only RGB and `GX_ALPHAn` only
  alpha (`src/dolphin/gx/GXLight.c`); Aurora's `GXSetChanMatColor` and
  `GXSetChanAmbColor` write all four components, so the material colour
  became black and every lit colour 0. The game's calls go through
  `port/gfx/gx_shim.cpp`, which keeps both registers.
  How it was found, for the next rendering bug: breakpoints with raw stack
  reads on the GX entry points (uniq by caller), forcing arguments from gdb
  (lighting off, number of TEV stages 1 or 2), Aurora's `EnableDebugPrints`
  (`lib/gx/gx.hpp`) for the generated WGSL, and finally printing
  `'aurora::gx::g_gxState'` after `finish` from `GXCallDisplayList`.
  Uninitialised-looking values in `GXSetTevKColor`/`GXSetTevColor` calls
  from `HSD_TExpSetReg` are normal (components no stage selects).
- **48 MB of main memory.** The Triforce board has 48 MB; `os_min.c`
  assumed 24. The heap was 14.6 MB and the attract mode used it up loading
  its third scene (`HSD_InitMemAlloc`, initialize.c:458, about 139 s on
  Windows; on Linux only without a coin). The arena now ends at 0x82F00000,
  a choice of this port: the real boot program's value is not known.
- Next stop in the attract mode: `GXProject` called with another argument
  order in `CObjProject.c` (upstream request 35).

## 26. Windows: the wrong class's vtable; display lists read on the CPU (2026-11-11)

**Crash at about 150 s on Windows only** (`fn_8014E618` jumps into
`lbl_806CF2D8`, which is data). The attract sequence had just built its
`DemoScene` (`Scene_8014E0C4.cpp`), and its constructor stored the vtable
`lbl_80419EF8` instead of `DemoScene_vtable_8048FF3C`. The game has two
unrelated classes called `DemoScene` (the other one is in
`include/game/DemoKartScene.h`, used by nine units), and each unit's
`_ZTV9DemoScene` is renamed to the right hand-written table per object
(`*.cxxsyms`). For MinGW, clang reaches data of another unit through a
pointer `.refptr.<name>` (support for automatic DLL import), a COMDAT the
linker keeps once per name, and that name is the one from before the rename:
both classes shared one `.refptr.__ZTV9DemoScene`. The ELF build has no such
indirection, so Linux was right. Fix: `-fno-auto-import` for the Windows
target (`port/tools/link_census.py`); no game object has a `.refptr` symbol
any more. Found on the PC with a write watchpoint on the object's first word.

**`OSPanic("miyazakishare.cpp", 259, "Unknown DLCommand")`** twice while a
course loads, on both systems, execution went on. The shadow code
(`src/game/dlistutil`) walks display lists and reads vertex positions on the
CPU; that data stays big-endian for the GX layer, so a vertex count of 3 was
read as 768 and the walk left the list. Upstream request 36: access macros
`GXDATA_U16`, `GXDATA_SET_U16`, `GXDATA_F32` (`include/game/types/gx_data.h`),
defined for the host in `port/compat/mwcc_compat.h`. Not converted: the
shape-animation path of the HSD library (`src/sysdolphin/baselib/pobj.c`),
to be asked for if a model turns out to use it.

## 27. The attract loop goes round (2026-11-11)

With section 26 the Windows build ran 8 minutes of attract mode, but stayed
on the last screen of the sequence ("ただいまカメラは使えません") for ever.
Three more places where data is seen through two views:

- **Cabinet-link header** (request 37). The scene number of a cabinet is
  written through a 32-bit bit-field and read with `word >> 15`, next to
  byte views of the same four bytes. On the host the 32-bit view fell on
  the flag bits of the next byte, the scene a cabinet read back for itself
  was garbage, and `PcbSync_AllKartsInValidSelectState()` never let the
  screen end. It only showed with the frame limiter on: unpaced, the link
  code had not yet filled the slot when the check ran. Host accessors work
  on bytes (`port/compat/mwcc_compat.h`, `PCB_*`).
- **Byte-in-word tables** (request 38). `(void *)0x8000000` in a `void *[]`
  is the byte 8 on the console and a word whose first byte is 0 here. The
  item-in-hand animation table was read without its end marker and the
  second round of the loop crashed in `AnimState_InitEntries`. Upstream
  retyped the animation tables, the item class and descriptor tables, 504
  joint animation tracks and more.

Checked on Linux: three rounds of the loop (about 150 s each unpaced), and
a scripted race, with no panic and no crash. The sequence, from the table
`fn_8014E804` walks: logo and notices, title, demo race (60 s), entry
prompt, character demo, entry prompt, how-to-play, camera screen (10.5 s).

How it was found: gdb Python breakpoints that print only on change
(scene index, kind and vtable in `fn_8014E804`; state in the scene's update).
A first attempt called a game function from the breakpoint and hung; print
variables only.

## 28. Rendering differences reported from play (2026-11-11)

- **Pure red backgrounds** (attract captions, Bowser close-up): not a
  loading problem. `lbl_806D7F70`, two RGB triples for the frame clear
  colour, was defined `int [2]` and read as bytes
  (`Scene_8014E0C4.cpp`, `fn_8002CFB8`): black read as (255,0,0).
  Upstream request 39; `port/tools/data_width_census.py` lists every
  definition / declaration pair that disagrees on element width. The same
  request fixed 22 `unsigned long long` item-effect masks whose halves were
  swapped and 7 colour constants of the item render callbacks.
- **Kart shadows: black bands across the ground.** The shadow is a 512x512
  image drawn into a corner of the frame buffer before the frame and copied
  out with `GXCopyTex` (`HSD_ShadowStartRender` / `HSD_ShadowEndRender`,
  called from `SceneRender_DrawObjectWithLights`). The console's frame
  buffer is 640x528 for every render mode; Aurora's is `efbHeight` (480)
  high, so the last 32 lines of the image, with the white border that
  clamping repeats outside the image, were never drawn. Fixed in the port
  layer: `__wrap_HSD_ShadowSetSize` keeps the image within 480x480
  (`port/gfx/gx_shim.cpp`). Tried first and dropped: telling Aurora the
  frame buffer is 528 high with `emulateXfb`; the picture is then scaled by
  480/528 and the copy rectangle no longer falls on whole pixels.
- **Tyres of the special karts**: `KartTireFX` loads
  `sp_tire_set_<name>.dat` correctly (vertices and joints read as in the
  normal set) and the game itself sets the wheel scale to 1000 for modes 2
  and 3 (`KartTireFX::KartTireFX`). Whether that hides them on the console
  too is not known; open.
- In the demo scene after the title (`DemoScene`) no shadow pass ran in
  the frames measured (`Frame_Begin` did not reach
  `SceneRender_DrawObjectWithLights`); races and the race intro run it
  every frame. Why, and whether the console does the same, is not checked.
  (2026-12-24: the demo races do run it now, section 51.)
- Reference read for the comparison: OpenGP (GPL-3, `1a6aae4`),
  `docs/architecture.md` and `runtime/gx`: it recompiles the game together
  with the SDK's GX library and emulates the graphics chip at the FIFO /
  register level (640x528 frame buffer, copies cleared over the copy
  rectangle only), so neither the byte-order class nor the GX-API class of
  difference exists there. Facts only; no code taken.

## 29. The play stopped on a black screen after the race (2026-11-11)

Reported from play on Windows (main `7941a3e`): after time-up the screen
stayed black with only the credit display, the main loop still running.
Reproduced without graphics on Linux with a blind script (coins, the item
button every 90 frames, accelerator held).

- Cause: upstream `7a73526` made `clResultType00` / `clResultType01` (the
  result flow after a race) real classes with compiler-emitted vtables.
  They have two polymorphic bases, and `mwcc_cxx_abi.py` rewrote only
  single-group vtables: the table kept Itanium's address point and two
  destructor slots while every caller used MWCC's slots, so the scene's
  `Draw` slot ran `Enter` and its `Update` slot ran `Draw`; the flow never
  advanced. Nothing to do with the card unit.
- MWCC's table for such a class (from the data the class replaced,
  `HudFlow_data_804EEB20`): first base's part, second base's part with its
  two header words, then the functions the class adds (`Enter`, `Leave`).
  The callers written against that data (`HudMethodScene`: slots at 0x24
  and 0x28) rely on it. The pass now emits that order and moves calls of
  the added functions accordingly (step 1b).
- Checked without graphics: the same script now goes through the result
  screens, writes and ejects the card (a new card bought by the script)
  and plays the next races, 330 s without a stop.
- The four other two-group tables the build emits (`AIController`,
  `RankDisp`, `RaceHudRoot`, `RaceSetupMI`) exist only because of a key
  function; nothing refers to them (their objects use the tables written
  as data).

## 30. Black screen after a finished race: units that did not compile (2026-11-11)

Second report from play (Windows, `593009c`): black screen with only the
credit display after a race the player finished, log line
`stub: fn_8014CEAC (generated:0)`.

- Cause: five units stopped compiling when upstream turned their classes
  into real classes with RTTI and spelled casts as `dynamic_cast<T *>`
  (`CSSceneGetTitle_8014ADB4.cpp`, `anon_801FEBD8.cpp`,
  `anon_80202148.cpp`, `anon_80204474.cpp`, `fn_801F9F04.cpp`; the port
  compiles with `-fno-rtti`). `link_census.py` left a failing unit out
  without a word and every function of it became a stub returning 0.
  `fn_8014CEAC` creates the scene shown first after a finished race
  (`clCSSceneAccolade`), so the result flow had no scene. The other four
  hold menu tasks and card screens. The first report (section 29) was a
  race lost on time, which takes another branch.
- `link_census.py` compiles such a unit with RTTI on, and prints
  `NOT BUILT: <path>` for every unit left out.
- The cast cannot go to the host runtime (it reads a type_info below the
  address point, which the pass moves; data-written tables carry MWCC's
  type_info instead). `mwcc_cxx_abi.py` sends it to
  `mkgp2pc_dynamic_cast` (`port/platform/runtime/mwcc_runtime.c`) with
  the plain name of the target class, and puts a description in MWCC's
  `{ name, bases }` form into the second header word of every table it
  emits (step 1c). The first word stays the offset to the complete
  object, so `fn_80271340` treats host-laid-out classes as before (cast
  succeeds); only the new function checks them. Classes in a namespace or
  with template names get no description and their casts succeed.
- Checked without graphics, with `g_raceEnded` forced to 1 from gdb when
  the result flow is constructed (the blind script cannot finish a race):
  result flow states 0 (accolade), 2, 4, 6 are entered and left, the card
  is written and ejected, the next play starts. The 32-bit Windows
  no-graphics executable links. Not checked: the rendering builds.
- Still a stub that play reaches: `dtor_801C1B78` (a folded destructor of
  `KeyVecBase<KeyGroup>` and others; called from `CardPrintOwner.cpp` and
  `anon_8021BC44_nm1.cpp`). It returns without freeing; not looked into.

## 31. Reports from play, 2026-11-11 evening

- **Name entry: empty key grid** (fixed, upstream request 45). The keyboard
  tables are Shift-JIS text read as 16-bit numbers. Script that reaches the
  screen: coins at frames 5823, 5906, 6000 and an item press every 300
  frames from 6300 to 8100, card service on.
- **Window resize or maximize on Windows ends in webgpu_dawn.dll** (worked
  around, cause unknown): see `MKGP2PC_SCALE` in build.md.
- **"coins until next prize!" popup after the coin tally, in English, digits
  on top of the text** (open; reproduced on Linux, card service on, at the
  end of the first race). What is known:
  - The popup is sprite 0x149, `sp_next_goods.bin`. Its resource list is
    0x1140, 0x1141, 0x1142, 0x114E, 0x114F: pieces of
    `tpl2_E_sp_next_goods.tpl` (English text) and the digits 0 and 1 of
    `tpl2_E_sp_rare_goods.tpl`.
  - The positions in that file fit the Japanese picture
    (`tpl2_JP_sp_next_goods.tpl`, ids 0x1924..0x1926: one line, then a short
    piece, two digits, a short piece). `E_sp_next_goods.bin` has the same
    ids and the English positions.
  - The program hides the two digit placeholders with
    `SetAnimParam(0x1931, ...)` and `(0x1932, ...)`: the Japanese digit ids.
    With the list from the disc these calls find nothing, and the
    placeholders stay visible under the real digits (seen in the picture as
    doubled outlines).
  - So the program expects the list 0x1924, 0x1925, 0x1926, 0x1931, 0x1932.
    No such list is in main.dol or anywhere on the disc (searched as bytes),
    and nothing in the load and draw chain rewrites ids:
    `Sprite_InitWithAnim`, `fn_801A1494`, `fn_801A0D90`, `fn_8019FA30`,
    `fn_801A1174`, `SpriteLayer_SetResource`, `ResourceSlot_Load`,
    `TEXLoadPalette`, the `ResourceTable_*` readers. The anim id remap
    (`lbl_806CFD00`) is empty and only used when the region byte is not 0.
  - Of the 495 animation files on the disc, five without the `E_` prefix
    point at English textures: `sp_next_goods.bin`, `sp_rare_goods.bin`,
    `tab_at_namCAM_msg.bin`, and the unused `sp_coin_mileage.bin` and
    `sp_coin_mileage_bar.bin` (the scene uses the `JP_sp_coin_mileage_*`
    files).
  - `isJapanese()` returns 0 on the arcade as well; 0 is the Japanese
    branch (comment in `GetTextureByIdAndLang.c`).
  Port side (data_loaded.c, `goods_lists`): the lists of `sp_next_goods.bin`
  and `sp_rare_goods.bin` are replaced at load by the ids the program hides
  (0x1924, 0x1925, 0x1926, 0x1931, 0x1932 and 0x1930..0x1934). Linux then
  shows the Japanese popup with the digits in their gap and no placeholder
  under them. `MKGP2PC_GOODS_DISC=1` keeps the disc's lists.
  USER 2026-11-11 20:44Z: the same wrong popup is seen in Dolphin. That fits:
  every step from the sprite id to the texture file is a constant or fixed
  data (the caller passes 0 for the alternative list, the remap table is
  empty, no table reader looks at language, region, backup or network
  state), so with this ROM and this disc no machine state can give the
  Japanese list. Only another revision of the disc or ROM could.
  The user reports this as wrong against the arcade. How the arcade gets
  the Japanese ids is not found. A run of the original in an emulator at
  this screen would settle what the list is at draw time.
  2026-12-30 (lane 3, decomp main d5fb5ba21): the decomp's code agrees
  that nothing chooses the list. `NextWnd` (csSceneCoinMilage.cpp) always
  loads `SPR_SP_NEXT_GOODS` (0x149); `SPR_E_SP_NEXT_GOODS` (0x10C) and
  `SPR_E_SP_RARE_GOODS` are used nowhere. The window's own code does follow
  the language: it puts the digits at y 295 in Japanese and y 198 in
  English, and `Sprite::Load`'s only remap (`g_spriteAnimRegionRemap`) is
  empty. So the Japanese branch of the program is drawn with an animation
  file whose resource list names English textures. The disc also holds
  `tpl2_sp_next_goods.tpl`, `tpl2_sp_next_goods_a.tpl` and
  `tpl2_sp_rare_goods.tpl` without a prefix. They are byte for byte the
  `tpl2_JP_` files, and no resource table entry names them. They look like
  what the plain `.bin` files were made against before the textures got
  their `JP_` and `E_` names. This points at the disc data of this
  release, not at anything the cabinet does at run time. This dump is
  `MK2100-1-NA-MPR0-A36`, built `Feb  6 2007 08:25:20`. The test menu's
  system information page shows both, next to CLOCK, VER and LANGUAGE
  (`clTestMode::SystemInfo_UI`: part number on the VER line, build date and
  time under it). If the cabinet shows a later date
  or another part number, its release has other data and that settles it.

## 32. Cabinet link (2026-11-11)

The network board's socket commands run on host sockets
(`port/platform/triforce/netlink.c`); two copies of the no-graphics build on
one Linux machine connect both ways and follow each other's state. Protocol,
settings and the limits of what was checked: [cabinet_link.md](cabinet_link.md).
Before this, every socket command was answered "error" and, separately,
`acConnect` was a stub (its unit did not compile, upstream request 46).
Since 2026-11-12 the connections travel in UDP datagrams and the host's
waiting rule in a linked race is the port's own
(`port/patches/src/game/clGameBattle.cpp.patch`), and every cabinet
drives its own kart and reports its position to the host (same patch), all
for play over connections with delay, jitter and loss; measurements in
cabinet_link.md.

### Special kart tyres (upstream request 49, 2026-11-11)

Tyres were missing on special karts (kart select and race). The source of
`KartTireFX`'s constructor wrote scale 1000.0f for special karts; the program
has 1.0f. The decomp build renames float literals to the original pool by code
position and never compared values, so the wrong number was invisible there and
only the port used it. All 11084 such literal uses were compared with the
original (upstream `tools/literal_value_audit.py`, `docs/notes/literal_values.md`);
the other wrong values fixed upstream at the same time: item box visibility
radii, two menu sprites' x position, a scale in Scene_801706C8, an icon depth,
the flame particle speed floor, the star effect's yaw step, and about 100
last-digit differences. Verified on Linux only. When something is the wrong
size, position or speed, suspect a source constant before the renderer.

### Linked race returns to the title after course selection

On Windows 10 build 19045 with D3D12, two 32-bit copies at `8f2898e7`
connected, voted on a course, then returned from race entry to the normal
flow. Both logged `character -1, class 1`. To reproduce, select network
play and automatic cabinet numbers on both launchers, enter a coin on each,
wait for both players in the lobby, then confirm and finish selection.
It occurred both at standard speed and in fast-forward.

The PC check in `Flow_TransitionTo.cpp.patch` expected the local character
slot before entering every race. In versus mode, `VSMode_Init` assigns those
slots from the connected players **after** the transition. The patch now
allows that initialization after the linked selection flow reaches its final
screen. The class check still applies. With the candidate on Windows,
both copies reached versus scene `0x2C` and each advanced its race clock
by 1.00 s in a measured second at 60 retraces. A direct `flow=4,-1` request
from unconfigured character selection still returned to the normal flow and
the game exited normally at 7,200 retraces.

## 33. Crash loading the Mario cup courses (2026-11-12)

Report from play on Windows (6f8f471): every Mario cup course crashed while
loading, reading address 0x6e6e7540 in `fn_8017BC24`.

- `fn_8017BC24` appends a course decoration model (`clModel`, built in
  `clModelGroup`'s constructor, `src/game/mapobject/fn_8017B75C.cpp`) to the
  end of a group's list. It is `clModel::Append`, but the source has it as a
  C function over a private struct `{ next }`, which is MWCC's layout:
  `clModel` declares its data members before its first virtual function, so
  MWCC has `next` at +0 and the vtable pointer at +0x1C. The host compiler
  puts the vtable pointer at +0 and `next` at +4 (the class is in the table
  of [cxx_classes.md](cxx_classes.md)). The function therefore followed the
  vtable pointer as `next`: into `clModelM`'s vtable, through two more
  objects, to bytes that are not an address.
- It only runs when a group gets a second model. Every Mario cup course has
  such a group (`MRA_poihana.dat`, nine models; `MRA_monte.dat`,
  `MRA_kinopio.dat`). Other cups' tables have such groups too (not listed
  here); a cup whose groups all hold one model loads.
  Tables: `lbl_80371F28 + 0x6B8` and on, chosen by cup, round length and
  course in `clModelMgr`'s constructor (`fn_8017B1C0.cpp`).
- Two more functions read the same objects through private structs:
  `fn_8017ACBC` (`clModel::Update`, a vtable slot) and `fn_8017AB28`
  (`clModel::Draw`). Without the correction they read `def` one word off;
  every cup with decoration models goes through them.
- Correction: three port patches (`port/patches/src/game/mapobject/`) give
  those private structs a leading pointer member. Derived classes
  (`clModelP`, `clModelPR`, `clModelM`) need nothing: their own members start
  at +0x20 under both compilers. The upstream form would be the three
  functions written as members of `clModel`.
- Reproduced and checked on Linux without play: `port/tools/force_cup.gdb`
  makes the attract mode's demo race load any cup's course. Before: the same
  crash with the same address. After: Mario cup short and long, courses 0, 1
  and 2 load and run their update and draw calls with the right `def`
  tables.
- Windows 10 Home (build 19045), GeForce RTX 5070 Ti, D3D12, 32-bit
  `8f2898e7`: all eight Mario Cup Grand Prix rounds reached the race.
  Insert a card with the desired round available, select Mario (one place
  right of Yoshi) and confirm the round. In each run the game loaded the
  short or long highway line data. F9 dumps at retraces 8500 and 10500
  both showed race flow 4, cup 1 and the selected round. Across the eight
  runs this exercised variants 0, 1 and 2 at both lengths.
- Second case, found by loading every cup the same way
  (`port/tools/cup_sweep.sh`): the Bowser cup (cup 5) crashed in
  `fn_8016E7E4`, the list append of the course props of `clMapEffectKP`
  (`clKPCharaData`, built in `src/game/mapeffect/CoursePropCtor.cpp`; MWCC
  has the vtable pointer at +0x10). One more patch
  (`port/patches/src/game/misc3d/fn_8016E7E4.c.patch`). The class's two
  update functions were C functions over private structs as well until
  upstream made them members (`clKPCharaData_MKoopa::Update`,
  `clKPCharaData_NokoPata::Update`, merge cc6706a); 560066a carried patches
  for the old files, made in a tree that was behind main, and did not build;
  6f362d2 put that right. Make patches in a tree at origin/main, and build
  after the last rebase.
- After both corrections the sweep (cups 1..8, short and long, course 0..3,
  one demo load each, no-graphics build on Linux) has no crash in a course
  that exists. It reports three combinations the game does not have: cup 3
  course 3 (`clWCYukinko` has cases 0..2) and cup 8 long course 3 (no
  collision file `dn_stadium__long.bin`).
- `port/tools/vptr_layout_census.py <executable>` lists every class whose
  vtable pointer MWCC does not put first, from the debug information: 30
  definitions on 2026-11-12. Members declared before the first virtual:
  `clModel`, `Obj`, `CoursePropNode`, `PropNode`, `Zone`, `SyncWaiter`,
  `clCSPartsInerface`, and two thunk helper bases. A base without virtual
  functions in front (the `Pad14` pattern, vtable pointer at +0x14 or
  +0x80): `VObj14`, `VObj14F`, `Model`, `Widget`, `OptionDrawPanel`,
  `HudGauge`, `LapItem`, `FxBase`, `CreditBase162`, `DebugModel163`.
  Looked at for C functions over private structs: `clModel`/`Obj`,
  `CoursePropNode`/`PropNode` (corrected above), `Zone` (none: all in
  `ZoneList.c` through the class). Not looked at: the others; they are
  menu, result-screen and debug-scene objects, where a mismatch would show
  as a crash or as members read one word off.

The owner's patch repository https://github.com/naari3/mkgp2-patch (Kamek
patches for the original program, not part of this project) has material
for reaching courses directly: `features/round_select/round_select.cpp`
(cup and round substitution around `clFlowRound_Init` 0x801CAF34 and
`SetCourseParams` 0x8009CBFC), `features/cup_page3/` (the per-cup course
tables it hooks, listed in `patch_map.md`), `features/debug_overlay/`,
`features/race_restart/`, and `tasks/refactor_fun_800.md` (function names,
including the debug menu `SeqMenuScene_*` at 0x8002F9B4..0x8002FC80).

## 34. Kart shadow absent inside floor grooves (2026-11-12, not a port defect)

Report from play on Windows, compared with the real cabinet: the kart's
shadow is cut at the edge of the grooves in the floor (CASTLE OF CAKE, the
plank road of the Yoshi cup) and does not show inside the groove. What was
established on 32-bit Linux (software GL under Xvfb, 6f8f471); the
port draws what the game's code and data ask for.

- The scene reproduces on Linux from the dump's `input.txt`. The race starts
  at another retrace there (11195 against about 18037 on Windows in the dump
  of 14:03), so the lines of the driving part have to be shifted by that
  difference; a `pause` line (kept in frame order, the reader does not sort)
  stops on the scene.
- How a shadow gets onto a floor: `HSD_Shadow` renders the kart into a
  texture; `HSD_MObjSetup` appends that texture (`tobj_shadows`) to every
  material whose render mode has `RENDER_SHADOW` (bit 26), as one more TEV
  stage that multiplies the previous colour, with texture coordinates from
  the position (`GX_TG_MTX3x4`, `GX_TG_POS`). The register state at the road
  draws was read back from Aurora (`aurora::gx::g_gxState`) and is as HSD
  sets it.
- The game sets `RENDER_SHADOW` in one place, `CourseScene_Load`
  (`src/game/CourseEnvironment.cpp`): `clNormal3D_SetFlags(model, 0x4000000,
  joint)` for the joints named by the course's name table, entry 0 (shared
  road) and entry 1 or 2 (short or long road). The walk covers the joint,
  its children and the siblings after it.
- Yoshi cup short (`YI_land_short_a.dat`, names checked against the file's
  public symbols): `YI_land_share_road_joint` has one polygon set,
  `YI_land_short_road_joint` five: four road pieces with render mode
  0x44003012 (cut-out alpha, a 256x512 CMPR texture with three mip levels)
  and one opaque painted lane 0x04003012. No other material of the course
  has the bit.
- The road texture has columns of 16 fully transparent texels at every mip
  level: those are the grooves. HSD's pixel setup for such a material
  compares alpha GREATER 0, so the groove pixels are discarded and what is
  seen through them is the wooden lattice of the sibling joint just before
  the road joint (render mode 0x40003012, about 60 units lower, not
  coplanar). That joint is before the road joint in the sibling list, so the
  game's walk never reaches it and it receives no shadow, on Linux as on
  Windows.
- Ruled out for this place: a wrong mip level, the joint lookup being off
  by one, early depth test (`GXSetZCompLoc`), two coplanar layers fighting.
- By the matched code and the disc data the cabinet would show the same, so
  the reporter, shown the Linux picture and this account, answered that
  the shadow may well be like this on the cabinet too. Closed without a
  change; to be reopened if a side-by-side with the cabinet shows a
  difference.

Tools: `port/docker/build-linux32.sh` (the Linux build in one step) and
`port/tools/gdb_hsd.py` (joint tree with render modes, hiding one joint's
polygons, setting render mode bits, single frame step from gdb).

## 35. Hang loading an ura round (2026-11-12)

Report from play on Windows (6f362d2): the game stopped at the course load
of an ura round (rounds 5 to 8 of a cup, the course driven in the reverse
direction). No crash log; the main loop kept running.

- `clFlowRound` takes the course of a round from a table, cup x round, of
  three words (long course, course of the cup, reverse direction) and hands
  them to `SetCourseParams`. The table,
  `GetCourseSelectEntry_data_8049A248`, was defined as byte arrays
  (`CupCourseEntry { char data[12]; }`, a type nobody had named the members
  of), so on the PC each word arrived byte-swapped: 1 became 0x01000000.
- What that did. Long course 0x01000000: `SetCourseParams` refuses values
  outside 0..1 and returns without setting anything, so the round ran with
  what the cup menu had set before: the short course, forward. Reverse
  0x01000000: not range-checked, stored in `g_reverseRoundFlag`, and
  `GetCourseModelFilename` then indexes the course table far outside it
  (segmentation fault on Linux, a hang on Windows). So before this
  correction every Grand Prix round on the PC was the cup's short forward
  course, and every reverse round stopped.
- The same file had the course menu's table of versus and time attack,
  `GetCourseSelectEntry_data_8049A5A8` (cup, long, course, three sprite
  ids; read by `clFlowCourse` and `PCBCheckRecv`), as bytes too; and
  `lbl_80495E30` kept two floats as bytes that `fn_8018D6F0` reads as
  `float[4]`.
- Correction upstream (mkgp2-decomp PR 6098, same bytes under MWCC): the
  three objects are typed as what the code reads.
- Reproduced on Linux without graphics: the blind script of section 30
  (coins, item button) reaches the round menu of the Yoshi cup; a
  breakpoint in `clFlowRound_Init` (`self->mode = g_roundIndex >= 4;`) with
  `set {int}&g_roundIndex = 4` makes the menu offer the ura rounds. Before:
  `SetCourseParams(7, 0, 0, 16777216)` and the fault. After:
  `SetCourseParams(7, 0, 0, 1)` and the race runs.
- On the Windows build above (section 33), Mario and Yoshi each loaded
  rounds 5 through 8 through the Grand Prix round menu. To unlock ura
  for this check, use a private test card with all eight cup ranks at
  least 4 in the selected class. For rounds 5, 6, 7 and 8, set the chosen
  cup rank to 4, 6, 7 or 8 respectively and accept the highlighted round.
  In both cups, rounds 5 and 6 loaded the reverse short and long line
  files; rounds 7 and 8 loaded the forward short and long files, as the
  course table specifies. Two in-race dumps per run confirmed the cup,
  round, length, variant and direction. Yoshi round 5 had cup 7, short
  course, variant 0 and reverse flag 1.
- `port/tools/force_cup.gdb` and `cup_sweep.sh` take the direction as well
  (`$rev`); the demo race loads every cup's reverse course without a crash
  (that path never went through the table).
- `port/tools/opaque_struct_census.py` lists initialised data whose type is
  a struct of byte arrays only, the pattern `data_width_census.py` skips.
  After the correction it lists string pools (`*_Pool`), three two-byte
  `StatePair`, `BootColor` and the coin table's `CoinConfig`, all really
  bytes. It does not see byte arrays inside a struct that has other members
  (the `lbl_80495E30` case was found by its first, looser version); such
  members with non-zero initialisers have not been listed yet.

## 36. Lag spikes during play (2026-11-12)

Report from Windows (main 6f362d2): the game stalls for a moment now and
then, cause unknown.

What the log of that session showed (`gfx.log`, start-up):

```
[DEBUG] aurora::gpu::cache: Using dawn cache at C:\Users\...\AppData\Roaming\mkgp2-pc\dawn_cache.db
[ERROR] aurora::gpu::cache: Failed to check schema table: database disk image is malformed
[ERROR] aurora::gpu::cache: Failed to validate schema
[ERROR] aurora::gpu::cache: SQLite DB init failed
```

Aurora keeps two SQLite files in the user directory. `pipeline_cache.db`
lists the pipeline configurations met so far; at the next start they are
compiled on the pipeline thread in the background. `dawn_cache.db` is Dawn's
blob cache: the compiled shaders and pipeline objects, so that "compiling" a
known pipeline is a load of a few milliseconds. When `dawn_cache.db` cannot
be opened, Aurora marks the cache broken for the run (`lib/webgpu/gpu_cache.cpp`,
`init_abort`) and never repairs the file: every later start compiles every
shader from source again (WGSL to HLSL to the D3D compiler, tens to hundreds
of milliseconds each).

Since d63f890 draws wait for their pipeline (`AuroraSetDrawsBlocking`, the fix
for models appearing one by one). A draw whose pipeline is still in the
background queue is moved to the front and the game thread waits for the
compilation in progress plus its own. With the blob cache gone that is a
stall for every pipeline the game reaches before the background pass does,
in every run; with a working cache it happens only the first time a pipeline
is ever seen on that machine.

How the file got damaged is not known. The earlier sessions of the same day
opened it without complaint (their logs say "SQLite cache init succeeded");
between them the process died several times inside `webgpu_dawn.dll` (the
+0xb6b58 crash, a miscompiled Dawn function, being fixed in its own thread)
and is ended with `TerminateProcess` on every normal exit. The file is in
WAL mode, which is meant to survive both.

Changes:

- `port/gfx/video_aurora.c`, `cache_check`: before Aurora starts, both files
  get `PRAGMA quick_check`; a damaged one is renamed to `<name>.broken` (the
  previous `.broken` is replaced) and Aurora creates a new one. The log says
  `cache: ... is damaged (...)`, and always `cache: <dir> checked in N ms`.
  `MKGP2PC_NO_CACHE_CHECK=1` skips the check.
- Frame-time log: every frame longer than 25 ms (`MKGP2PC_SPIKE_MS`, 0 = off)
  writes one `spike:` line with where the time went: the game's own part
  (which contains the waits for pipelines), handing over the frame, the
  limiter's sleep and how late it woke, the retrace callbacks, the wait for
  the rendering thread, plus pipelines compiled during the frame, disc reads
  (`port/nogfx/dvd_min.c`) and time spent waiting for the interrupt lock
  (`port/nogfx/os_thread.c`). The field list is above `spike_log` in
  video_aurora.c. Scene loads show up as spikes too; that is expected.

First session with the log (Windows, afe2097, 16:9 at 1920x1080): 63 spike
lines in about 20000 frames. Apart from the start-up frames and one long
`events` (the window being handled), every one of them is in `game` with
`pipelines +N`, 60 to 90 ms per pipeline, 50 to 470 ms a frame; disc, lock,
limiter and `begin` are all at zero. So the stalls are pipeline
compilations. The same log has, after the background pass,

```
[INFO] aurora::gpu::cache: Pruned 496 stale Dawn cache entries
[ERROR] aurora::gfx::pipeline_cache: Failed to upsert pipeline cache row: database disk image is malformed
```

`pipeline_cache.db` had passed `quick_check` (which leaves indexes out) and
failed on the first row written. Aurora then stops recording pipelines for
good (`pipeline_cache_abort`), and the two caches work against each other:
the background pass compiles only what the frozen list names, the prune that
follows it deletes every Dawn blob that pass did not use (496 here), and
every pipeline outside the list is compiled from source again in every run.
`dawn_cache.db` opened without complaint in this run; the "malformed" of the
earlier run did not come back.

Second change: the start-up check uses `PRAGMA integrity_check`, and when
Aurora reports "malformed" from one of its cache modules during a run, a
marker file `cache_damaged` is written in the user directory; the next start
sets both files aside whatever the check says.

Still open: what damages the files, and the cost of the first sight of a
pipeline with healthy caches (the same 60 to 90 ms, once per machine).

Earlier note: it was not established that the damaged cache explains all of the reported spikes.
The spike lines of the next session on Windows are what decides that; the
other candidates (first sight of a pipeline with a working cache, disc reads
on the game thread, the limiter waking late, the rendering thread falling
behind) each have their own field in the line.

## 37. Crash on the test button (2026-11-12)

Report from Windows (main afe2097): F1 (the test button) ended the game with
an access violation. The crash record in `gfx.log`:

```
stub: ARReset (generated:0)
stub: AIReset (generated:0)
stub: GXAbortFrame (generated:0)
stub: OSResetSystem (generated:0)
[WARNING] aurora::gfx: Buffer mapping Aborted: Buffer was destroyed before mapping was resolved.
crash: exception c0000005 in thread 37968, writing address 00000014
crash: at ntdll.dll+0x68f56
crash: stack+0d0 mkgp2-gfx.exe+0x612360   __gthr_win32_mutex_lock
crash: stack+0f0 mkgp2-gfx.exe+0x3baf46   aurora::gfx::render_worker::FrameSlotPool::release
crash: stack+104 mkgp2-gfx.exe+0x3a5a51   map_staging_buffer's map callback
crash: stack+360 mkgp2-gfx.exe+0x3a2737   destructor of aurora::gfx::g_stagingBuffers
```

(names from the executable's symbol table). Not the Dawn defect of
build.md "32-bit Dawn packages": two things of the port's own.

1. **The test mode is a restart of the program.** `ServiceButton_Handler`
   answers 1 while the test button is held; `MainGameLoop` leaves its loop and
   `Game_Shutdown` closes the devices, puts 256 bytes at the top of the arena
   with the first word 1, and calls `fn_80287EE4` (src/triforce/amboot.c):
   `OSSetSaveRegion`, then `OSResetSystem(0, 0, 0)`. After the restart
   `BootDispatcher` reads the bytes with `OSGetSavedRegion` (`fn_80287FDC`),
   and word 1 makes `main` create the flow in mode 12, the GAME TEST menu.
   `OSResetSystem` was a generated stub that returned, so `main` returned.
2. **Returning from `main` crashed.** The C runtime ran the static
   destructors; Aurora's staging buffers were destroyed, each pending map
   called back with "Aborted", and the callback locked a mutex of an object
   destroyed before it. (The window's close button never went this way: it
   ends the process at once, `quit_now`.)

What changed:

- `port/platform/runtime/reset.c`: `OSResetSystem` restarts the program and
  the saved bytes reach the next run (how, on Linux and on Windows, is at the
  top of the file; on Windows the first process only supervises and the game
  is its child). `OSSetSaveRegion` / `OSGetSavedRegion` moved there from
  os_min.c and no longer hand back in the same run what was just set.
- `__wrap_main` (video_aurora.c) ends the process with `quit_now` if the
  game's `main` ever returns.

EXIT in the GAME TEST menu calls the same `Game_Shutdown`, first word 1
again (`GameTestTopMenu_Page`): by the game's code alone the next start
would be the test mode again, and with the bytes passed on unchanged that is
what happened here. On the board the program that starts the game stands
between the two starts; it is not on the disc and what it does with the
bytes is not known. Stand-in: a run that was started with saved bytes passes
none on, so the reset after EXIT starts the game normally. A marked
assumption, to be replaced when the board's behaviour is known.

Checked on Linux (Xvfb, script `op=41` / `op=01` at retrace 600, then
`MKGP2PC_RESET_SCRIPT_FILE` with eleven service presses and one test press):
test button, restart, GAME TEST menu with the selected line blinking, OTHERS
page (clock, version `MK2100-1-NA-MPR0-A36`), EXIT, restart, the normal
start-up. The Windows path (supervising process, shared mapping) was run
only as a small test program under Wine, not with the game and not on
Windows. Not looked at: the pages of the test menu one by one, and whether
settings saved there reach the next run.

## 38. Huge pale polygons flashing across the screen on the Mario cup courses (2026-11-12)

Report from play on Windows (6f362d2, ura round of the Mario cup): something
of a wildly wrong scale crosses the screen at high speed. Seven dumps in a
row (retrace 9915 to 9922, the start grid): thin pale slivers on the road in
some of them, gone in the next.

- Reproduced on Linux with the dump's inputs on 4d8a546 (there the round is
  the night course, reverse): a pale translucent band or wedge on about one
  frame in five, each time somewhere else.
- What it is: `clRipple` (src/game/objview/fn_8018F614.cpp), the ripples on
  the water beside the Mario cup roads (`ripple.dat`, `ripple_tw.dat`,
  `ripple_ni.dat`; three pairs of meshes). Each frame
  `fn_8018F1E0` blends the positions of mesh 1 and mesh 2 of a pair into a
  buffer of its own and the model's vertex description points at that
  buffer. Vertex buffers stay big-endian in the port (the GX layer reads them
  that way), and this code read and wrote them as host floats: the blended
  numbers were garbage, so the ripple triangles reached anywhere.
- The sea of the same courses has the same construction for texture
  coordinates (`fn_8018FC24`, a wave added to the model's coordinates); its
  result was garbage too (what that looked like was not examined).
- Correction upstream (mkgp2-decomp 0023ddc, same objects under MWCC): both
  go through `GXDATA_F32` and a new `GXDATA_SET_F32`
  (include/game/types/gx_data.h); port/compat/mwcc_compat.h defines the store.
  Taken here as a cherry-pick; the next merge of upstream brings the same
  text.
- How it was found (the picture alone misleads: the airships of the night
  course have a searchlight cone and propellers scaled 31 times in the model
  file, both innocent). Under gdb, one frame per stop at
  `VIWaitForRetrace` with a screenshot each; a score per frame (blocks of
  the picture that differ slightly from the median of the run) marks the
  frames with a band; then one part of the course's effect list
  (`clMapEffectMR`, `PartsNode`) was switched off per run by clearing its
  `prio` word. Only without the ripple part were there no bands. Skipping
  single display lists (`__wrap_GXCallDisplayList`) did not find it,
  because the ripple meshes are small and spread over several lists.
- Verified on Linux only (96 consecutive frames without a band, before: 10
  to 20 with one). Not checked on Windows.
- Other CPU writers of vertex buffers: none found in src/game
  (`fn_80182ED0`/`fn_80183538`, the helpers these two use, have no other
  caller); the HSD shape animation reader in pobj.c was the last one
  open (upstream_requests.md item 36), patched 2026-12-30 (section 60).

### Compiling at the start instead of during play (2026-11-12)

Aurora already does this for every pipeline it knows: the rows of
`pipeline_cache.db` are queued at the first frame and compiled on the
pipeline thread in the background, in the order of first use, while the game
boots. What stalls play is only a pipeline that is not in the list (never
seen on this machine, or the list was lost) or one the game needs before the
background pass has reached it.

- The list no longer starts empty after damage: a list that passes the
  start-up check is copied to `pipeline_cache.db.backup` (`VACUUM INTO`), and
  a damaged list is replaced by that copy. Only the pipelines first met in
  the last run are lost.
- A list for a machine that has never run the game: Aurora merges
  `initial_pipeline_cache.db` from the executable's folder into the list at
  every start (`seed_pipeline_cache`; the file must not be in WAL mode, which
  the `.backup` copy is not). Copying a well-used `pipeline_cache.db.backup`
  there under that name is all it takes. Not shipped so far.
- Cost: with the Dawn blobs present the background pass is a load of a few
  milliseconds per pipeline. Without them (new machine, new driver, blob
  cache replaced) it is the full 60 to 90 ms each on one thread, about a
  minute for 800 pipelines, running beside the boot screens without holding
  the game up.
- What no list can cover: pipelines nobody has drawn yet, and a list written
  by another Aurora version whose configuration layout differs (rows carry a
  version and are skipped).

Seen in the same log: the `.backup`-less restart cost one full session of
first-sight stalls (about 45), and while another program used the GPU
(an upscaler) a compilation took 200 to 330 ms instead of 60 to 100.

### No waiting for pipelines during a race (2026-11-12)

Request from play: whatever else happens, no compilation stalls in a race.
A list of known pipelines cannot promise that (it only holds what has been
drawn somewhere before), so the waiting itself is limited to loading:
`begin_frame_state` in port/gfx/video_aurora.c turns blocking draws on at
the start and for 120 frames after a frame in which the game read 128 KB or
more from the disc, and off otherwise. In the Windows logs a scene load
reads 0.4 to 11 MB in a frame and a running race 0 to 26 KB. The price: a
pipeline first met in mid-race has its draws left out for the 60 to 300 ms
its compilation takes, once per machine. Spike lines of frames that waited
end in `[loading]`. `MKGP2PC_PIPELINE_WAIT=always|never` picks one behaviour
for everything. Linux check only (no pipeline thread there, so the dropping
itself was not exercised).

### Rethink: every known pipeline compiled before the game starts (2026-11-12)

Play feedback: neither the stalls nor left-out draws are acceptable; the
emulator shows no such hitches. What was measured and read:

- A stall is one shader per new GX state. The Windows list of one afternoon
  holds 306 pipelines (260 distinct shaders); with the rows recovered from
  the damaged list and a Linux replay, 367. Not thousands.
- On D3D12 one costs 60 to 100 ms: Aurora writes a specialised WGSL shader
  per `ShaderConfig` (TEV stages, channels, texgens, alpha compare, fog and
  the vertex layout), Dawn turns it into HLSL and runs the DXC compiler on
  the vertex and the fragment part (`use_dxc` is on). Render state that is
  not in `ShaderConfig` (blend, depth, cull) makes a new pipeline but reuses
  the compiled shader through Dawn's blob cache. Aurora has no general
  ("uber") shader to draw with while a specialised one is compiled; adding
  one is a change to Aurora, not to the port.
- The list is the same on every machine: of the 163 rows a Linux replay of
  a recorded Windows session produced, 145 are in the Windows list with the
  same hash and the same bytes. So a list can be made away from the player's
  PC and shipped.
- The damaged `pipeline_cache.db` (kept as `.broken`): all 244 rows read,
  `integrity_check` reports rows missing from both indexes. The table was
  written and the index pages were not, or were lost.

What the port does now:

1. `port/tools/pipeline_list.py` merges any number of lists into
   `initial_pipeline_cache.db`; `port/tools/pipeline_sweep.sh` produces
   lists without playing (the attract demo forced onto every cup and course
   under Xvfb, each run with its own user directory). Aurora merges that
   file from the executable's folder at every start.
2. `shader_wait` (port/gfx/video_aurora.c) holds the game at its first
   retraces until Aurora's queue is empty; the title bar counts down. The
   log says `shaders: N pipelines prepared before the game in X s`. On
   Linux/GLES 354 pipelines took 4.3 s without blobs and 1.1 s with them; on
   D3D12 expect about half a minute the first time (367 x 80 ms on one
   thread) and a second or so afterwards. Not measured on Windows yet.
   `MKGP2PC_NO_SHADER_WAIT=1` starts at once.
3. A pipeline that is in no list still exists: the port then behaves as
   above (waits around loading, leaves the draw out in a running race), the
   pipeline enters the user's list, and that list can be merged into the
   shipped one.
4. Two copies running at once no longer share the cache files: the first
   holds `running.lock` in the user directory, a second uses the sub-folder
   `copy2` (`cache_check`). Sharing plus `TerminateProcess` exits is the one
   circumstance the damaged files had in common; not proven to be the cause.

Not done, and what it would take: a faster first compilation (the Vulkan
backend skips DXC; `MKGP2PC_BACKEND=vulkan` is untested on Windows), several
pipeline threads in Aurora, a general shader in Aurora. Dolphin, for
comparison (its graphics settings as publicly described; no code read): it offers synchronous
specialised shaders, "ubershaders" (one general shader interpreting the
state, exclusively or while the specialised one compiles), skipping the
draw, and compiling the cached shaders before the game starts.

The shipped list is game-derived data (the render states of the game's
materials); whether it may live in this public repository is the owner's
decision. Until then it is kept outside it and copied next to the
executable.

### First Windows run with the list (2026-11-12, build f2fa4360)

- Start: `367 rows merged`, Dawn pruned 5 entries before the game, no
  `shaders:` line. The compiled blobs of the earlier run were still in
  `dawn_cache.db`, so the background pass was over before retrace 1 and the
  hold had nothing to do. The hold now says so (`shaders: nothing to prepare
  at retrace N (M pipelines ready)`), otherwise that case looks like a hold
  that never ran.
- 30836 retraces of play: no pipeline stall outside a loading window. Five
  inside one: 855 ms (+14), 328 ms (+5), 110 ms (+1), 109 ms (+1),
  172 ms (+10). All 31 were states the list had not met.
- The user's own list had grown from 306 to 546 rows in one afternoon of
  play, 174 of them missing from the 410-row list (367 + cloud cup sweep).
  Merged: 583 GX pipelines. A list made by playing does not converge fast:
  menus, card screens, items, network versus and the award scene each add
  some, and the attract demo sweep reaches none of those.
- Why so many (583 configs counted): 334 distinct TEV/channel/texgen
  set-ups (with the vertex attributes blanked), 466 distinct shader configs
  with them, 31 distinct depth/blend/cull tails. Aurora fetches vertices in
  the shader, so every attribute layout (offset, stride, frac, byte order)
  is its own WGSL text, but that only explains 466 against 334: the bulk
  is the game's own material variety. No cheap merge exists short of a
  general ("uber") shader, which Aurora does not have.
- Cost per new pipeline on D3D12: 61 ms each in the +14 batch (WGSL to
  HLSL to DXC), 17 ms each in the +10 batch (shader text already in Dawn's
  blob cache, only the pipeline object new). The Windows build has Dawn's
  Vulkan backend compiled in (`MKGP2PC_BACKEND=vulkan`, launcher field),
  which has no DXC step. Not timed yet.

### The list in the repository (2026-11-12)

- `port/gfx/package/initial_pipeline_cache.db`: 592 GX pipelines (the
  user's lists from Windows play, the rows saved from a damaged list, a
  Linux replay, 32 attract-demo runs over every cup). naari3 agreed to
  having it in the public repository. It holds render-state records only:
  one table of fixed-size configuration blobs (TEV stages, channels,
  texgens, vertex layout, blend and depth state) with a hash and the frame
  number of first use. No texture, model, file name or path is in it
  (checked: no printable string beyond the table definition).
- Builds: `build-win32.sh` puts it in the output directory, `wsl-build.sh`
  in the destination. A list already there is merged with it, never
  replaced. `build-linux32.sh` copies it next to the executable if none is
  there.
- Refreshing it: collect `pipeline_cache.db` files (the user directory,
  `%APPDATA%\mkgp2-pc` or `~/.local/share/mkgp2-pc`, after play; or
  `port/tools/pipeline_sweep.sh` for the attract demo over every cup) and
  run `python3 -I port/tools/pipeline_list.py -o
  port/gfx/package/initial_pipeline_cache.db
  port/gfx/package/initial_pipeline_cache.db LIST...`. Lists from any
  machine and either system mix. After a change of Aurora's pipeline
  config version the old rows are dropped by the tool and the list has to
  be collected again.

- 2027-01-01: 1,387 GX pipelines (section 123): every Grand Prix course
  twice and every time attack course with the automatic driver's items and
  hops, then every Grand Prix course with hires and a wandering driver.
- 2026-12-31, later: 1,282 GX pipelines (section 96): the candidate check
  with the user's settings (16:9, 2.25, MSAA 4x, hires) and real cards.
- 2026-12-31: 1,267 GX pipelines (section 84): linked versus with two
  copies on all 16 course slots, forwards and reversed.
- 2026-12-30, later: 1,201 GX pipelines (section 67): time attack on all
  courses, the eight challenge games and linked versus with two and four
  copies added.
- 2026-12-30: 1,123 GX pipelines (section 67): the lists of all 55 GP
  courses played in the cloud, each copy with only the shipped list, plus
  one row another thread met with other settings.
- 2026-11-13: 779 GX pipelines after merging the user's list of that day
  (187 new: more play, MSAA 4x and SSAA on, x4 course textures). That run
  (main 972bdd30, 13 min, 4 races) had `1310 pipelines ready` at the start
  (each config once per render-target layout) and two pipeline stalls, both
  at the entry to the first race (626 ms +5, 681 ms +10), none in races 2
  to 4. The stall watch wrote `stall_f6042` and `stall_f6152` for them,
  main thread in a condition wait (the compile), which is its first check
  on Windows.

### Second Windows run, 593 pipelines ready (2026-11-12, build 72a0266f)

- Start: `shaders: 133 pipelines prepared before the game in 0.2 s`, then
  `nothing to prepare at retrace 2 (593 pipelines ready)`. 31458 retraces:
  two pipeline stalls, both in loading windows (91 ms +3, 287 ms +3).
- In the race: one stall of 1129 ms at retrace 14716 that is none of the
  known causes (pipelines +0, disc 0.2 ms, lock 0, all of it in the game's
  part of the frame), and two frames of 38 and 40 ms spent in a 6 KB and a
  13 KB disc read (34 to 37 ms each: the read itself was slow, not big).
- The spike line cannot say where such a stall sits, so a stall watch was
  added: `MKGP2PC_STALL_MS` (150), stacks of every thread in
  `dumps/stall_f<retrace>/stacks.txt` while the game's thread is stuck.
  Linux check: the 1.5 s first frame is caught 65 ms in, main thread shown
  in `StrPcb_Init`. Not run on Windows.

## 39. A ripple strip standing in the sky on the night Mario cup course (2026-11-12)

Report from play on Windows (build 0c3e815, which has section 38's
correction; dump `002_f8686`, race start of an ura round, 16:9): a thin
crescent with the ripple texture stands in the sky at the upper right.

- Not the positions: with the race-start camera the blended buffers of
  clRipple put all three strips on the sea (`y/-z` 0.2 to 0.26 of the view,
  just under the horizon; a picture with and without the ripple part differs
  only by a thin line there). Other things looked at and found in order: the
  lighthouse beam (the white wedge that turns inside the arch), the airship
  searchlights, the moon.
- The fault: the size the port hands to Aurora with each vertex buffer.
  `mkgp2pc_array_extent` (port/platform/data/hsd_archive.c) knows where the
  vertex buffers of a converted archive end and keeps that by address. The
  entries were dropped only when another archive was loaded over them, not
  when the archive was freed. clRipple allocates its own position buffers
  from the game's heap; one of them lay where a freed archive's vertex
  buffer had been and was given that buffer's extent: on Linux
  `ripple0.0`, 69 vertices = 828 bytes, extent 352 (an unknown buffer gets
  64 KB). The vertices past the extent are then whatever Aurora reads there.
  Which buffer is hit and by how much depends on what was loaded before, so
  it differs between machines and sessions.
- Correction: `OSAllocFromHeap` (the game's own, src/game/OSAlloc_Game.c)
  is wrapped in port/gfx/gx_shim.cpp; every block it hands out has its
  address range forgotten (`mkgp2pc_array_forget`), including the tail of a
  recorded buffer that reaches into the block. No game source changed.
- Check (Linux, same replay): the six ripple buffers have extent 0 (64 KB
  default) and the model's own pool keeps its 3360; the table went from 369
  to 294 entries at the race start, the rest being live archives. The
  crescent itself never appeared on Linux, so whether this is all of the
  Windows picture is not checked until that build is rebuilt and played.
- Method worth keeping: `MKGP2PC_BOOT_CHECK=1 MKGP2PC_LINK_MODE=arcade`
  makes a build with the network-versus screens follow an input script
  recorded before them; an absolute path for `MKGP2PC_CARD_FILE` (a relative
  one silently plays without the card and lands in another cup).
- Seen on the way and left: thin red horizontal quads at the karts' grid
  places at the start of this course (Linux too).

- Windows 10 build 19045, GeForce RTX 5070 Ti, D3D12, 32-bit build
  8f2898e7: use a card with the ura Mario cup open and select the cup in
  Grand Prix. Round 6 is the reverse twilight course and round 7 is the
  forward night course. At 16:9, after all three ripple pairs updated on
  retraces 8400 through 8495, every big-endian output coordinate was finite
  and within its two indexed source coordinates (float tolerance). All six
  arrays changed on each of the 96 samples in both races. All six output
  bases had extent zero at the first sample; their source bases retained
  3360 bytes. This exercises the blend in section 38 and the heap reuse here.
- In a separate night run without the debugger, the native window at the
  grid (retraces 8400, 8495 and 8670) showed neither a pale polygon across
  the road nor a ripple crescent in the upper-right sky. Short red strips
  were visible beside the karts. The grid-quad investigation remains open.
  (Settled 2027-01-01, section 109: painted start lines.)

## 40. Guide pictures of the attract demo repeated sideways (2026-11-12)

- Seen on Windows (build f2fa4360) in the "game explanation" part of the
  attract demo: about ten steering wheels overlapping at the top, a row of
  cut-off glyphs, three wheels at the bottom right. Same picture on Linux
  with scripted `pause` lines at retraces 17200, 17500 and 17800 of an
  untouched attract loop (`MKGP2PC_FAST=1 MKGP2PC_LINK=0`).
- Cause: `SprEntry` in src/game/Scene_8014E0C4.cpp, the 80-entry table of
  attract sprites (`Scene_8014E0C4_rodata_803644D0`), held each sprite's
  origin on its texture as `char name[8]` filled with the big-endian bytes
  of two floats. `SprScene::Draw` hands that field to `fn_801F6D58`, which
  reads x, y, width, height as floats. On a little-endian host x and y came
  out as denormals, so every sprite of the table was cut from the top-left
  corner of its sheet with the right size. The steering wheel is what sits
  in that corner of the guide sheet.
- Correction: the field is `float x, y` and the table is written with float
  literals. Same bytes under MWCC (`Scene_8014E0C4.o` and `main.dol`
  unchanged), so the change went to mkgp2-decomp (PR 6180) and is carried
  here as the same edit. Checked on Linux at the three retraces: speech
  balloon with its text, the "ゲーム説明" banner, the aiming mark.
- Windows 10 Home (19045), GeForce RTX 5070 Ti, D3D12, 32-bit build
  `8f2898e7`. Start with a fresh backup, `MKGP2PC_LINK=0`,
  `MKGP2PC_FAST=1` and no player inputs. Use a script to pause at
  retraces 13571, 13871 and 14171, resuming each time with P. In the
  game window the first balloon explained the item boxes. The second
  showed the item button and a red aiming mark around the opposing kart.
  The third explained the coins. All three had legible Japanese text and
  one game-guide banner in the bottom right. The sideways repetitions
  from the original report did not appear.
- Not covered by `port/tools/data_width_census.py`, which compares the
  element types of a definition and its declarations; here the definition
  and the declaration agreed and the reader was a function taking `void *`.
  A search of `src/` for brace-enclosed byte lists that look like big-endian
  floats inside table rows found only this table. Whole pools written as
  byte arrays (`Cave16ACtor_rodata_8036CF68`, `Jungle16ACtor_rodata_8036CA00`,
  `CGameCoin_8012BF5C_rodata_80356730`, `resultscene_rodata_803682B0`,
  `lbl_803776C8`) hold floats in the same form; how each is read on the host
  was not examined here.

## 41. A bluish half-tube that stays beside the driver's hand (2026-11-12)

Report from play on Windows (build 72a0266f, dump `001_f18897`, just after
the goal, 16:9, high-resolution textures on): something bluish white stands
next to the hand the driver throws items with and never goes away.

- What it is: the model of `swing_effect.dat`, the short streak the game
  shows when an item is thrown (`KartFx_BoostChargeIconTick`,
  src/game/KartFxChargeIcon.cpp, effect model 14). In the dumped frame it is
  drawn 27 times: 23 times with the same matrix at the player's kart, 3 and 1
  times at two other karts (`gx_fifo.py <dump> --at 367,262`; three triangle
  strips of 59, 23 and 47 vertices, additive blending, so the copies add up
  to white). One copy per item thrown; none was ever removed.
- The fault: the effect model table `lbl_8041BC00` (152 rows of 20 bytes:
  archive name, `mode` byte, last frame, `loop` byte) was written as an
  array of pointers with the two bytes as `(char *)0x1000000`.
  `VfxSlot_TickAnim` reads `mode` as a byte: 1 on the console, 0 here. Mode 0
  lets the model's animation run freely and never sets the slot's state to
  "ended", and the effect frees itself only on that state. 25 rows have mode
  1 and 14 of them loop, so other play-once effects were touched as well
  (they ran on instead of stopping at their last frame).
- Correction: upstream 39d9b89, the table is `EffectModelRow[152]` with the
  two fields as bytes (main.dol unchanged). The upstream search for such
  tables (`tools/port_abi/byte_words.py`) had not looked at `char *` tables;
  with that added this table was the only new hit.
- Check (Linux, the dump's input replayed; on Linux the race runs at other
  frames, so only one item gets thrown): before, the model is drawn once in
  every sampled frame from retrace 12200 to 17000 (80 s); after, in none,
  and `DrawEffect_Free` is reached from the effect's tick (never before).
  High-resolution textures play no part: the copies are in the game's draw
  commands.
- Checked on native Windows 10 Home (19045), RTX 5070 Ti, D3D12, 32-bit
  `8f2898e7`, 4:3, original textures. In a solo Yoshi Cup race, drive
  through the item boxes and press the item button. Two throws by Mario
  were visible in a replay of the same inputs; his throwing hand was clear
  at retraces 20045 and 21305. In a debugger run, record model 14 being
  bound and the call to `DrawEffect_Free` in `KartFx_BoostChargeIconTick`.
  Match the effect address and compare its kart with `g_playerRenderObj`.
  The two player instances ran from retrace 19981 to 20010 and 21241 to
  21270. All 12 instances across the four karts reached the free call after
  29 retraces during the 32500-retrace run.
- New in `gx_fifo.py`: `--at X,Y` lists the draws whose bounding box on the
  640x480 picture holds a point, from the matrices and projection in the
  record and the vertex arrays in the dump's memory.

## 42. Following upstream after the unit merges and the class restoration (2026-12-03)

Upstream (mkgp2-decomp ac2ff06b plus pull request 8158) merged several
hundred units into the original translation units, renamed about 4000
symbols and restored the C++ classes; most C++ functions now carry the
compiler's own name in `symbols.txt` (`__ct__11clDKOstrichFv`) with no entry
in `tools/extab_user_renames.json`. What that broke here, in the order it
was met, and what was done. Linux build; the checks are at the end.

- Patches. 18 of the 47 files in `port/patches/` named units that no longer
  exist; they were moved to the unit the code now lives in (table in
  upstream_requests.md, "was ..."). Two were dropped,
  `ItemObjectManager_RenderImpl.c.patch` and
  `ItemObject_GetGroundTypeAt.c.patch`: upstream's
  `include/game/ItemGroundProbe.h` has that correction. The versus-race patch
  (`clGameBattle.cpp.patch`) now reads the link record through upstream's
  `CommKartSlot` (`slot->lag`, `slot->pos`, `slot->yaw`) instead of offsets.
- Units that no longer compiled for the host (29): missing `C_REGION`
  markers in merged mixed C / C++ units, prototypes that disagree inside one
  merged file, `operator new(size_t)` without `size_t`, and so on. Fixed
  upstream (pull request 8158, objects unchanged under MWCC), not here.
- Names (`link_census.py`, `cxx_renames`). A host symbol with no entry in
  the renames table takes the name `symbols.txt` has for the same function.
  A name that only other units' tables agree on is used for references
  only: applied to definitions too, it gave `InputMgr.c`'s own
  `InputManager::InputManager()` the name `InputManager_Init`, which is the
  course environment's constructor that scenes call through a local stand-in
  class of the same name. The attract mode's course was then never loaded
  and `CourseEnvironment_UpdateAndCullZones` read an unconstructed object.
- Arguments. Five call sites lost their host-only wrappers in the unit
  merges or were new (found by comparing the argument lists of every
  `declare` with the `define` in the other unit's IR): `Vec3` by value where
  the definition takes addresses (`AI_CheckTargetInRange` in
  `ThinkBoxCreate.cpp`: a float used as a pointer in
  `PSVECSquareDistance`; `Item_BounceOffWall` in
  `TaruItem_Tick_HeldAndHoming_25.c`; `SoundMgr_PlaySE_Positional` in
  `Item.c`), and integer and float arguments in another order than the
  definition (`Object_SetColorAlphaOnly`, `TornadoEffect_SetColorRGBLerp`).
  Structs of at most 16 bytes are passed as their members by clang, not as
  `byval`, so `mwcc_byvalue.py` does not see them; they need the wrappers.
  Fixed upstream in the same pull request.
- `__dynamic_cast` called by name. Nine units now call MWCC's runtime
  function themselves, `__dynamic_cast(p, 0, to, from, 0)` with the image's
  type_info objects. `mwcc_cxx_abi.py` renamed every `@__dynamic_cast` to
  `mkgp2pc_dynamic_cast`, whose parameters are others; the cast returned
  null and `HudManager::SetSpeed` passed it on (crash in
  `clTimDisp::SetValue` on the first frame of a race). Those calls are left
  alone now, and the runtime's `__dynamic_cast` reads both kinds of class
  table like `mkgp2pc_dynamic_cast` does.
- Class tables under two names. Eight tables were named `__vt__X` by a
  unit that has a table entry (or is C) and `_ZTVX` by the unit that emits
  them, so the first name became a zero-filled stub: `clCTaskManager`'s
  `Update` slot was 0 (crash in `HUD_FrameUpdate`). The two spellings are
  wired together at link time.
- Constants with internal linkage. `const float lbl_803BD920[258] = {...}`
  inside `namespace unit_x { extern "C" { ... } }` is internal for a C++
  compiler other than MWCC, and other parts of the same file declare the
  plain name with another type, so it cannot simply be declared `extern`.
  The units are compiled with `-fkeep-static-consts` and the one local
  definition of a name that is otherwise undefined is made global under the
  plain name: 16 objects, among them the enemy karts' speed tables in
  `clEnemyRunInterface.cpp`, which were zeros.
- Renamed data. `g_receiptDigitGlyphs` is defined as `lbl_803FFDF0_p19`;
  a current name now reaches a definition under the address name (the
  reverse of the existing rule).
- type_info records no source defines (seven, `TYPE_INFO` in
  `link_census.py`): generated with their class names instead of zeros.
  As zeros every cast to them succeeded; `fn_8023FE74` would have called
  `clMapAnim::Seek` on every task of its bucket.
- `port/compat/ai_thunks.c` is gone: `clEnemyThink` is a class upstream and
  the host compiler emits the secondary-base thunks itself.

Numbers after the change, before it in brackets: generated function stubs
34 (39), zero-filled data stubs for names that have content in the image
14 (34), stubs hit in a run to the first race 8 (9: `dtor_801C1B78` is real
now).

The Windows cross build (MinGW i686) links and passes `pe_check.py`; it was
not run. Checks (Linux, 32-bit, under Xvfb, OpenGL ES backend): attract mode for
10500 retraces without a fault; coin, menus by accelerator presses and a
race, 12000 retraces without a fault; pictures of the same retrace of this
build and the build before it side by side (title, guide screen, attract
race, own race at two points): the same screens and HUD, the karts' places
in the races differ slightly (the race begins about 0.6 s apart and enemy
data that was zero before is real now; not looked into further).

## 43. Crash when the race time runs out (2026-12-22)

Report: Windows, main f0bca635, three crashes with one stack right after
"TIME UP", in a linked versus race (both copies) and alone:
`clTimeupDisp::Finish`, the destructor of `clCTaskManager`,
`TaskListBase_KillAll`, then address 0. The same on Linux: let the time of a
race run out and the program dies when the race scene is torn down.

Cause: `mwcc_cxx_abi.py` (section 13). A class with a virtual destructor has
two destructor slots in the host's vtable and one in MWCC's, so every virtual
call past the destructor moves down one slot; the pass learns where a class's
destructor sits from the debug description, which it looked up by the class
name spelled out from its parts. That spelling gave up on template instances.
Since the class restoration (section 42) the task lists are
`clYTaskManager<clCTaskInterface>` and `clYTaskManager<clMnTaskInterface>`;
their `KillAll` (`TaskListBase_KillAll`, `MnTaskManager_KillAll`) calls the
list's own virtual `Update` and `Draw` while tasks remain. Unmoved, those
calls went to `Draw` and to the word after the table (null). `KillAll` on an
empty list calls neither, and at the end of a race the HUD's list is normally
empty, which is why finishing a race worked; when the time runs out the "TIME
UP" task is still in it. The note file of the unit said so all along
(`no debug info for _ZTS14clYTaskManagerI16clCTaskInterfaceE`).

Fix: the pass takes the mangled type name the description itself carries
(`identifier:`) and spells it out only where there is none. The rewritten IR
of every C++ unit was compared before and after: only `clTimeupDisp.cpp` and
`NamCamFlow.cpp` differ, in those calls. The other `no debug info` notes are
local stand-in classes without a destructor (`InputPlayer` and the like),
whose slots need no move.

The November build (4af15097) should not have had it: there the list was the
plain class `TaskListBase`, which the pass could name. Read from the source,
not run.

Beside it: two copies started from one folder that die in the same second
used the same `dumps/crash_<date>_<time>/`; the second now takes
`..._2` (`crash_dir` in `port/gfx/diag.c`).

## 44. Crash in a solo race, in `GroupBonusRule_GetRadius` (2026-12-22)

Report (Windows, main 0d8acdb8): one copy in a race, the kart standing
still, died about 78 s after the start reading a bad address in
`GroupBonusRule_GetRadius+0x25`, called from the AI's per-frame update. The
build before it ran the same steps to the time-out.

Cause: `src/game/ThinkBoxCreate.cpp` calls `GroupBonusRule_GetRadius()`
without its argument, in `clEnemyThinkBoxGrandPrix::Update` and
`clEnemyThinkBoxVSsvr::Update`. The definition takes the rule's index. On
the console the index is still in r3 from the `GroupBonusRule_Find()` call
just before, so the arcade program reads the right row; the PC callee reads
whatever word the caller's stack holds at that place. It is the fault class
of section 16 (upstream request 26), not the build cache and not the
virtual-slot pass of section 43.

Measured on Linux (unpatched build, breakpoint on the function, kart
standing in a race): called every frame with index -2130498240 (0x81032140,
a word left on the stack). A negative index takes the function's early
return with the default radius, so Linux does not crash and the AI merely
uses another radius than the rule's. With a positive stale word the row is
far outside the table, which is the Windows crash. Which word is there
depends on addresses and on the frame's layout, so it changes from build to
build and with where Windows loads things: that is why one build crashed
and the one before did not.

Fix: `port/patches/src/game/ThinkBoxCreate.cpp.patch` passes the index
(`mode`, `setting`). After it the breakpoint shows index 4 on the same
steps.

Why the checks after the December sync did not show it, and what else they
show now:

- `arg_order_census.py` read only `build/pc-census`; with the rendering
  build's IR in `build/pc-gfx` it found no file and printed four zeros. It
  now takes the newest of `build/pc-gfx`, `build/pc-gfx-win` and
  `build/pc-census` (or the folder given) and stops when there is no IR.
- Run on the real folder it also listed `CarObject_Init` in
  `src/game/CoinChallenge.cpp`: declared and called with the three floats
  last, defined (clCarObject's constructor) with them after the second
  integer. `port/patches/src/game/CoinChallenge.cpp.patch` puts them in the
  definition's order. Not run: the coin challenge was not played here.
- `arity_census.py` compiled the unpatched sources and matched `static`
  functions of the same name in different files (`Item_TickFallFade`). It
  now compiles the patched copy and leaves file-local functions out. What
  it still lists is `TornadoEffect_ApplyItemVisual_Primary`, called with two
  arguments in five files; the third parameter is never read.
- Left in the second list of `arg_order_census.py` (33 names): file-local
  functions of the same name (`CmdSize`, `Item_Explode`, `Item_TickFall`,
  `RankReached`, `StopStream`), the `TornadoEffect` function above, and
  destructors called with one argument, which go through the bridges
  (section 16).

Both corrections are candidates for upstream if the matching build stays
byte-identical with the argument written out (not tried).

## 45. Both copies die when the card question runs out of time (2026-12-22)

Report: Windows, main 0d8acdb8, linked versus race ended by time-out, three
runs of three: when the countdown on 「マリオカードを作りますか?」 reaches 0
both copies end at once. No crash record, the log stops in mid-play; the
Windows event log has `ntdll.dll`, exception c0000005.

Reproduced on Linux with two copies driven through the control port
(`control.md`): both end with SIGSEGV at the same place, again without a
crash record. The core files show one function calling itself until the
stack is used up:

    mkgp2pc_dt2__dtor_801C1B78 (self) { dtor_801C1B78(self, 0); }

with `dtor_801C1B78` and `mkgp2pc_dt2__dtor_801C1B78` at one address.

Cause: `dtor_801C1B78` is the destructor of the storage base of the name
entry keyboard's `std::vector<KeyGroup>`
(`std::__vector_deleter<KeyGroup, std::allocator<KeyGroup>>` in MSL). The
card question (`clRsCard`, `CardSetupFlowDraw.cpp`) owns a name entry screen
from its constructor on and models that vector as a plain struct
(`PrintKeyData`) whose destructor is declared and, by the renames table, is
`dtor_801C1B78`; `clCSSceneAccoladeTA.cpp` does the same with
`KeyVecBase<KeyGroup>`. The unit that has the real vector,
`clFlowCard.cpp`, uses the port's `<vector>` on the host, which has no such
base class, so no host object defined the function. `link_census.py` then

1. made the bridge for a destructor nobody defines
   (`mkgp2pc_dt2__X` calls `X(self, 0)`), and
2. in "current names wired to the definition under the address name" found
   `dtor_801C1B78` missing and one defined name ending in `_801C1B78`: the
   bridge. The destructor became the bridge that calls it.

So deleting the card question's scene, whatever was answered, never came
back. The time-out is merely when the scene ends if nobody answers; a single
copy has the same fault (not run: by the code, the scene is the same).

Fix (`link_census.py`):

- `cxx_renames`: a table entry for `std::__vector_deleter<T,
  std::allocator<T>>::~__vector_deleter` names the host's
  `std::vector<T>::~vector()`, which does the same work (destroy the
  elements, free the storage).
- the address-name pass does not take a constructor / destructor bridge for
  a definition;
- a bridge with nothing behind it stops the link with the list of names,
  instead of ending in a stub. There is none left.

Why no crash record: the handler ran on the overflowed stack. See
`dumps.md` ("A stack overflow"); `overflow` is the script command to try it.

Verified on Linux only: the same two-copy run goes past the question into
the next screens with both copies alive.

## 46. Crash right after the goal of a solo race (2026-12-22)

Report (Windows, main 7091e36e): a solo race driven by `autodrive on`; the
third lap ends, the "GOAL" logo comes up and about half a second later the
program dies in `clCSPartsGoal::Update+0x263`, reading address 0xb. The
record shows the instruction after the call of `Draw2D_Sprite`,
`mov eax,[ebp-4]`, with `ebp` = 0xf: the frame pointer came back from the
call overwritten.

Cause: `src/game/misc3d/Draw2D_Sprite.cpp`, `Draw2D_SpriteScaled.cpp` and
`Draw2D_SpriteRotated.cpp` each have their own cut-down `ResCtrl` that ends
at 0x54. The constructor they call is the real one (`ResCtrl_Init`,
`SpriteHandle.cpp`), which fills 0x58 bytes (`include/game/types/ResCtrl.h`)
and ends with `blendOp = 0xF` at 0x54. So every call of these three
functions writes the word 15 just past the local object. On the console that
word of the frame is unused. In the Windows build the object sits directly
under the saved frame pointer of `Draw2D_Sprite`, so its caller gets
`ebp` = 15 back; the 32-bit Linux build happens to leave a gap there, which
is why the same race finished on Linux. Who is hit depends on the caller:
one that uses `ebp` again after the call. The goal logo calls
`Draw2D_Sprite` from frame 21 of its animation on, hence the delay after the
goal. The other sprite helpers (`Draw2D_SpriteRGBA`, `..ScaledRGBA`) include
the real header and were never affected. The `shot` command that was waiting
for its answer has nothing to do with it.

Fix: three patches in `port/patches/src/game/misc3d/` add the missing word
to the local copies. Upstream has since joined these files into
`misc3d/Draw2D.cpp`, which uses the real `ResCtrl`: at the next sync the
three patches are dropped with their files.

Looking for more: `port/tools/ctor_size_census.py` (new) groups every C++
constructor by its final name and prints those whose callers see objects of
different sizes. After the fix six are left and in all of them the callers'
copy is the larger one (harmless). It does not see constructors called as
plain functions on a member; the one case looked at by hand,
`clCSAnim_ctor` in `csAnim.c` (its `clCSAnim` is 0x6C, the allocating units
use 0x70 from `game/CSParts.h`), is fine.

Verified on Linux only (a solo race with `autodrive on` to the goal and
through the result screens). Not run on Windows; there the fix rests on the
record above, which matches the overwrite word for word (15 in `ebp`), and
on the code generated for a Windows target from the unit's IR: the patched
object is at `ebp-0x58` and 0x58 long, so it ends where the saved frame
pointer begins.

## 47. Crash loading the Bowser cup's short course (2026-12-22)

Report: Linux, main fc27234, solo Grand Prix, the cup three steps to the
right of the first one (`g_cupId` 5), round 1: SIGSEGV while the course
loads, three runs of three, in `Path_CountWaypointsAndSnapGround` called
from `clLineManager::SetupLines`. Reproduced on main 95ca4de by replaying
the recorded inputs.

Cause: the course path table ("line" data: offsets to lists of waypoints)
comes from a `*_line.bin` file of the disc for every course but one. For
kp_castle short, forward direction, the program has the table built in
(`CourseData_LoadPathTable_data_80412158`, 0x7C4C bytes, the same format as
the files, kept as bytes in `clLineManager_kp_castle_short_line.inc`), and
`clLineManager::LoadMemory` copies it instead of reading a file. The port
converted the big-endian fields only on the file path
(`PORT_DATA_LOADED(PORT_DATA_PATH_TABLE, ...)` in `LoadFileData`), so the
copy of the built-in table kept big-endian offsets and the first list was
read far outside the table. Every round with that course did this: rounds 1
and 3 of the cup, and the cup's short course in versus and time attack.

Fix: `port/patches/src/game/clLineManager.cpp.patch` gives `LoadMemory` the
same conversion call, on the copy. The built-in bytes stay as they are.

Since when: not established. The table was a byte array and the conversion
was on the file path only before the upstream sync of 2026-12-03 as well.

Checked afterwards, so that the next course does not surprise:
`port/tools/round_sweep.sh` starts a solo Grand Prix through the menus (a
coin, then the item button) and, with `port/tools/force_round.gdb`,
replaces the cup and the round at the statement of `clFlowRound.c` that
looks the round up, so the course comes from the game's own table of rounds
and loads into the real race. 8 cups x 8 rounds (4 forward, 4 reverse), each
to retrace 5200 with the accelerator held, which is the load, the start and
the first seconds of the race.

Result on the fixed build (rendering executable, Linux): 64 of 64 runs
reach retrace 5200 without a signal. One run was checked by hand to load
what the table says (cup 6, round 5: `CourseData_GetOrCreate(6, 1, 1)`,
course 2 of the cup).

`force_cup.gdb` and `cup_sweep.sh` (section 33) work again: the demo's
statements moved to `clCSSceneAttract.cpp`, and the script now passes the
libraries' real-time signals, so it runs the rendering executable too.
`cup_sweep.sh` takes its list from the game's tables instead of trying
courses that do not exist (run for cup 5 here: its eight combinations
load). In an earlier run over the Mario cup, in the demo with the rendering
executable, two forced courses crashed after loading, during the demo race (cup 1 long,
course 0: `TransparentDraw_SortAndDispatch`; cup 1 long, course 1 reverse:
`TransitionEffect_Tick` from `DemoRace_Tick`). The same courses run in the
real race of the sweep above, and the demo never asks for another course
than its own, so this was not followed up.

Found on the way: 20 C++ units had no debug information in the executable
(no source lines in gdb, none for their frames in crash dumps).
`mwcc_cxx_abi.py` writes two calls into the deleting destructors of abstract
classes, without a source position; LLVM then drops the debug information
of the whole unit ("inlinable function call in a function with debug info
must have a !dbg location"). The calls now take the position of the trap
they replace.

Verified on Linux only (32-bit rendering executable under Xvfb). Windows
was not run; the fault does not depend on the system, so the crash is
expected there too before the fix.

## 48. Following upstream after the data naming and the unit joins (2026-12-23)

Upstream mkgp2-decomp f5ede4665 (base of the last sync: a73a38231). Since
then upstream joined more units, converted `.c` units to C++, gave about a
thousand data objects names, and moved data out of the generated
`src/game/autodata` files into the units that own it. Procedure:
[`upstream_sync.md`](upstream_sync.md). What broke, in the order it was met:

- Merge: 31 conflicts, all in upstream's files (20 files upstream had
  deleted, 11 edited on both sides); upstream's side taken.
- Patches: 51 before. 18 moved with their code to another file, 7 dropped
  because upstream now writes the real type or member there, 5 new (below);
  49 now. Table: upstream_requests.md, "2026-12-23".
- Six units did not compile for the host (a `Vec3` that is now `Vec`, a
  renamed function, and four units upstream keeps out of its host check
  because their prototypes disagree inside one file): patches.
- Text in included files. `link_census.py` converts the Shift-JIS string
  literals of a unit but stopped at literals in headers and `.inc` files,
  which upstream now has: converted copies behind a clang file overlay
  (`sjis_literals.py`, text_encoding.md).
- Names: 14 names the port's own code uses were renamed upstream
  (`port/tools/upstream_names.py`, new).
- Linking: `link_census.py` learned that a namespace-scope `const` in a C++
  unit is `_ZL<n>name` in the object, that MSL's vector destructor can be
  the target of a rename only, and that a name with `<` in it cannot go
  through `--defsym`. `Alloc`, `AllocArray`, `MemoryManager_Free` and
  `MemoryManager_TimedFree` are the game's `operator new` and `delete` under
  their C names now and had become stubs that return null.
- Lost data (`stub_diff.py`, new): two class-name strings and a base list of
  the type information, and the 0.0 and 1.0 of the identity matrix in
  `MathLib.c` (a zero stub made every identity matrix all zeros). They are
  compiler literals the matching build exports under a name:
  `port/platform/runtime/exported_literals.c`. A glyph table defined
  `static` in a header was dropped by the compiler as unused
  (`-fkeep-persistent-storage-variables`).
- Struct arguments (`arity_census.py`): five calls passed a `Vec` by value
  to a definition that takes its address, or the reverse, after upstream
  corrected one side (`DrawEffectCoinFx.c`, `Item_HigeMissile.c`,
  `KartItem.cpp`): patches.
- First run: crash before the first race, in `card_pack`. It takes the
  card's field names from "PlayerData's first table plus 0x1298" and the
  like. The link puts every data object `symbols.txt` names at its original
  distance from the others, but only objects with a global, unique name had
  been considered. Upstream's data is now often a namespace-scope constant
  (file-local in C++), a constant inside a namespace, a `static` with the
  same name in many units (`sSpeedCurves`, 63 of them), or a local name the
  matching build renames afterwards. `mwcc_data_layout.py` places all four
  kinds now (duplicates told apart by the unit's address range in
  `splits.txt`): 4911 objects placed before, 6992 after. The 23 field names
  themselves are plain string literals upstream: `exported_literals.c`,
  `PLACED(...)`. `anchor_census.py` (new) lists such readers; it also found
  the seven coin prompts of the yes/no window, which had been wrong since
  before this sync.
- Second run: the linked versus race died on the course name.
  `TexMgr_SetTextureW` copies its format as 16-bit words up to a zero word
  and is handed Shift-JIS char strings; the end it finds is the string's
  zero byte plus one byte of MWCC's padding to 4 bytes. As a named object
  the string had that padding here too; as a literal it did not. String
  literals are aligned to 4 now (`mwcc_data_layout.py`).

Checks (Linux, 32-bit): `port/tools/sync_smoke.py` (new) on the no-graphics
executable: solo race to the goal, a race left to run out of time, and a
linked versus race of two copies, each back to the attract loop with no
input after the goal (the card question times out on the way). The same on
the full executable under Xvfb. Not run: Windows.

## 49. Second sync with upstream, one day later (2026-12-24)

Upstream `cfd9cce87`, 551 commits after the one of section 48 (917 files;
`auto_ONKARTHIT_block.c` is `car.cpp`, three more `.c` units are C++, the
holders are `std::auto_ptr`, many free functions are members). No merge
conflict; the work was again on the port's side of the names.

- Patches: 49 before, 44 after. Five are in upstream's source now
  (`upstream_requests.md`, "2026-12-24"). Thirteen needed their edit made
  again on changed text (members instead of free functions:
  `g_carObjects[i]->GetTransformMatrix()`, `clFlowEntry::Poll()`).
- Two units did not compile after the first round of patches and the link
  went on with their objects of the day before (the tool only printed
  `NOT BUILT`). The bridge check caught it by accident (a constructor the
  old object did not have). `link_census.py --link` stops on a unit that
  does not compile now.
- `PlayCamera_Dtor`: a C function to which the renames table gives a
  destructor's name (`__dt__12clPlayCameraFv`), now called from C++ as the
  destructor. Such an entry was skipped (the value does not start with a
  letter): bridge with nothing behind it. Renamed like any other now.
- `stub_diff.py`: LOST CODE `PtrVec_At`, `PtrVec_InsertFill`. They are MSL's
  `std::vector<unsigned long>::at` and `insert`; until this sync one host
  unit instantiated that vector and the renames table gave its members the
  names. Now every user either holds a vector of its own element type or
  calls the C name: as stubs every label and sprite of the result popups
  would have been a null pointer. Written out in
  `port/compat/deque_bridge.c`.
- `stub_diff.py`, "other": `KartDriver_Render`,
  `KartDriver_SetEulerY_4Joints_LastMirrored`. The table names them with a
  part suffix (`KartDriver_Render_p26` -> `Render__10KartDriverFi`) and the
  objects have lost the suffix by then: the plain renames try the name
  without it too.
- `upstream_names.py --apply` broke three things, all fixed in the tool: it
  rewrote the file names in two patch headers and a context line of a third
  (only added lines are the port's), file names in comments
  (`VSMode_FrameUpdate.c`), and it did not see `__wrap_HudManager_DrawMasked`
  in `port/gfx/gx_shim.cpp`. The last one links without complaint and
  silently stops wrapping: the HUD of a 16:9 picture would have lost its
  placement.
- Full executable only: `clCGameMR.cpp` writes `GX_VA_POS` and includes just
  `<dolphin/gx/GXVert.h>`, whose SDK version brings in `<dolphin/os.h>`. The
  port's replacement of that header (Aurora's declarations) did not.

Checks (Linux, 32-bit): `stub_diff.py` nothing lost, `anchor_census.py` 0
missing, `arity_census.py` only the known `TornadoEffect_ApplyItemVisual_Primary`,
`sync_smoke.py` on the no-graphics and on the full executable (solo, time
out, linked versus). Not run: Windows.

## 50. "White smoke quads, cut-out edges, road colour blow-out" looked for again (2026-12-24)

The open_work.md row with this name came from one look at 60 screenshots of
the attract loop on build `149d7d3` (2026-11-11), not from a player's
report, and section 28 never described the three things. Looked for on main
`231c321` (32-bit Linux, llvmpipe, 640x480, hi-res textures off); none of
them shows any more, and what looks like them is the game's own picture:

- **Attract loop**, no coin, 36,000 retraces, a screenshot every 500 (72
  pictures): no white quads, no wrong edges. The white bracket under a kart
  at the start is the grid box painted on the road.
- **Solo race**, default cup (Yoshi Park), one lap with the automatic
  driver, 24 pictures, then three forced slides (pedal off, wheel over,
  pedal on): the slide draws its green and yellow arc under the kart, no
  quad.
- **"The road goes white near the camera"** on Yoshi Park is the start
  line: a hand-drawn green and white check (256x256 CMPR, the lower right
  quarter of the image), very large and soft when the kart stands on it.
- **Pale, washed-out floor in the Waluigi Stadium tunnel**: the floor is
  drawn three times, the base (128x128 CMPR with the shadow image), then
  two layers with blend mode `005429` (source alpha, destination one:
  added) from RGB5A3 light textures. The game adds the lights of the walls
  to the floor; the sum is what the picture shows.
- **Alpha values outside 0..1 in materials** (the guess of 2026-11-11):
  every conversion on the way is clamped in the library and behaves the
  same on the host: `HSD_TExpSetReg` (texp.c, `x > 0xFF ? 0xFF : x < 0 ? 0
  : x`), `HSD_SetMaterialColor` (state.c, `clampf`), the animated values in
  tobj.c and mobj.c. `VfxSlot_RegisterDraw` skips an effect whose alpha is
  0 or less.
- Aurora's decoders agree with the console where it matters for edges:
  CMPR's fourth colour of a 3-colour block is the midpoint with alpha 0
  (not black), I4/I8 give alpha = intensity.
- The likely end of the "white smoke blobs behind karts" of November is
  section 41 (play-once effects that never ended and added up to white).

Not looked at: Windows, the other cups, hi-res texture packs (an upscaled
cut-out texture can have its own edge faults; nothing here says so).

How the pictures were made, for the next look: the executable under Xvfb
with `MKGP2PC_CONTROL`, `MKGP2PC_FAST=1`, `SDL_AUDIODRIVER=dummy`; a loop of
`wait 500`, `pause`, `import -window root -crop 640x480+320+272`, `resume`
through `mkgp2ctl.py`; `montage` for contact sheets. A dump of the same
frame: `dump` then `step` while paused (the dump is written at the next
retrace), then `gx_fifo.py <folder> --at X,Y`. A CMPR texture named there
can be decoded from `mem1.bin.gz` in a few lines of Python to see what it
is. About 8 minutes for the whole attract loop.

## 51. "Kart shadows sometimes missing": not reproduced on main (2026-12-24)

The entry in `open_work.md` came from observations of 2026-11-11 on
Windows builds of that day (no shadow five seconds after the start, a dump
with no shadow under the player's kart, no shadow pass in the demo races).
Two changes went in after them: the shadow image kept inside 480x480
(section 28, `__wrap_HSD_ShadowSetSize`) and the smooth sampling of copied
images. Nobody reported a missing shadow afterwards; the Windows dump of
2026-11-12 17:42 (16:9, night Mario course) shows a shadow under every kart
near the player. Checked on main `231c321` (32-bit Linux, software GL under
Xvfb):

- Solo Grand Prix through the menus (Yoshi cup, round 1), three laps on the
  automatic driver with the item button pressed every second:
  `port/tools/shadow_watch.py` read the shadow state 901 times, about seven
  times a second. The player's shadow model was inside the shadow image
  every time, also while item effects were on the kart. Screenshots at 4:3
  and at 16:9 (scale 1.5) show the shadow under the kart.
- The three demo races of the attract loop each create the shadow object
  (`g_raceCamera`, `tobj_shadows` set) and show shadows; the note of
  section 28 that the demo ran no shadow pass no longer holds.
- A frame's draw commands (`MKGP2PC_DUMP_GX=1`, `gx_fifo.py`): the image is
  cleared, the shadow models of all karts are drawn, the image is copied
  out; the road materials with `RENDER_SHADOW` are drawn with the image as a
  second TEV stage, texture coordinates from the position through post
  matrix 1.

Cases in which the original game shows no shadow, so that they are not
taken for the fault again:

- A kart further than 300 units from the player's kart: `clShadow::Render`
  (`src/game/shadow.cpp`) puts only the models within 300 units of its
  centre into the image, and the centre is the player's kart
  (`clCarObject::UpdateCamera`). The image is fitted round those karts, so
  its resolution on the ground changes with how far apart they are.
- While the kart's `ItemStateGuard` holds an item object, `UpdateCamera`
  does not move the centre.
- The model is moved 100000 units up, which hides the shadow
  (`KartItem.cpp`, end of the driver's update): while item effect bit 39 is
  set (the kart is invisible: the ghost in time attack, the item that hides
  a kart), and for the player's kart while the view switch is on
  (`g_finalLapCoinJumpEnabled`; button 0x400 with a coin mileage of 4000 or
  more toggles it, `CoinJumpFlasher_Toggle`).
- Ground that is not one of the course's road joints never receives a
  shadow (section 34).

Looked at and found in order: the wide picture (a projection set before the
viewport is sent again when the viewport stops being the whole screen,
`view_changed`), full speed (a frame that is not shown drops the copy and
the draws alike), the second copy of each frame (`Frame_PostDraw_BackupBuffer`,
640x480 into its own buffer).

Not observed, but possible by construction: Aurora and `gx_shim.cpp`
remember the address of every image copied out of the frame buffer and are
never told when the game frees it. A texture the game later loads at such
an address would be drawn as the old copy. Over 30000 frames of the attract
loop (six shadow objects created and freed) no texture was loaded at an old
address.

What stays unknown is Windows with the user's settings on a current build;
`shadow_watch.py` runs there too (it needs `MKGP2PC_CONTROL`), and a dump
(F9) of a frame with a missing shadow would show which of the cases above
it is.

## 52. Crashes in races started from the developers' set-up page (2026-12-24)

Three crash sites were on the open list since the Windows build of
2026-11-12, all "in a race after the developers' Game set-up screen", none
reproduced on Linux: `Collision_RegisterSpecialFaces`+65 (null + 0x28),
`fn_801DF010` under `ApplyIncomingItem`, `clCrsDisp::UpdateMarkers`
(null + 0x24c, on `pc_land_long`). The crash logs of that day are on the
Windows PC (`dist\gfx-crash-20261112-18*.log`); they were read again
together with the merge times. All three are settings the page offers and
the normal game never uses, and all three reproduce on Linux once the
setting is known.

- `Collision_RegisterSpecialFaces` (18:11 local): a stage without course
  data. Stage 00 "TEST" names `""` as collision file in
  `g_courseParamTable`; `DVDOpen` fails, `CollisionFile::collision` stays
  null, `Collision_SetGlobalData(null)`, and the next function reads
  `grid->cells` at 0x28. The model file (`test_course_road.dat`) is on the
  disc, which is why the load gets that far. A script over the table and the
  disc's file list found one more row of the kind: stage 08 LONG, time zone
  3, names `dn_stadium__long.bin` (two underscores), not on the disc.
  Fix: `FlowDispatcher.cpp.patch` asks, where it already asks for the
  player's character, whether the collision and model files of the chosen
  course are named and on the disc (`DVDConvertPathToEntrynum`), and starts
  the normal flow instead of the race when not (`nav: flow 4 not started,
  the course of stage N has no data (...)`).
- `fn_801DF010` (18:18 local) is `SteerMgr::ApplyItemHit` today. An item
  number past the 159 entries of the AI's hit reaction table gave a garbage
  steering action number, and `actions[st]` was read far past the object.
  This is the fault PR 33 guarded ten minutes after that log
  (`EnemyItemTable.c.patch`); the log is from the build before it. Nothing
  to do.
- `clCrsDisp::UpdateMarkers` (18:22 local): more than five opponents. The
  page's "enemy max" goes to 07; the opponents take kart slots 0..n-1 and
  the player slot n, so with 6 or 7 the player starts from grid place 7 or
  8. `PathManager::RegisterCarObject` looks for the kart's first path node
  with `Waypoint_FindBestAhead(this, 0, 0, 3, ...)`: the first node among
  0..3 that the kart has not passed yet. Every course's start table has
  eight places, but not eight usable ones:
  - stage 03 reverse (`g_wcDcityRevStartPos`): places 7 and 8 continue the
    grid, (30, 1070) and (-30, 1120), where the path's first nodes all count
    as passed already;
  - stage 04 LONG, both directions (`g_pcLandLongStartPos`,
    `g_pcLandLongRevStartPos`): place 8 is (10000, 850), a point far off the
    course. The developers parked it there; the course has seven places.

  Such a kart keeps node -1, and -1 is also the mark of a free entry: the
  next kart registered takes the same entry. `clCrsDisp::SetPath` then finds
  no kart of the player, `self` stays null, and the first `UpdateMarkers`
  reads `self->lapSegment` at 0x24c. Died on Linux (all eight stages, both
  lengths and directions, 6 and 7 opponents tried): stage 03 reverse, both
  lengths, with 6 or 7; stage 04 LONG forward with 7, which is the
  `pc_land_long` of the log. Stage 04 LONG reverse with 7 did not die.
  Fix: `PathManager.cpp.patch`. A kart that finds no node is tried on the
  pieces before node 0 and stands at node 0 failing that (in the cases
  above it is node 0); `OSPanic` writes a line with the entry, the place
  and the node. The race then counts the kart: after 7000 frames with the
  automatic driver the player was on lap 1, rank 2 (stage 03 reverse, 6 and
  7 opponents) and on lap 0, rank 5, node 46 (stage 04 LONG, 7 opponents,
  from the parked place; how the kart gets from there to the road was not
  looked at).

Found on the way:

- With `MKGP2PC_DEBUG=1` the program of main `231c321c` died at start,
  inside `vsprintf`. `HeapStats_DumpForTag` prints
  `"all   %d[kb] %f[Mb] %s\n"` with the arguments `total, tag, (float)...`:
  string and float swapped. On the console the float travels in a
  floating-point register and the pointer in a general one, so the original
  order prints correctly there; on the PC the pointer became half of the
  double and the float's bits the string. `BootDispatcher.cpp.patch` passes
  them in the format's order. (The November source had the same order but
  took the format from a string pool by offset, and the logs of that time
  show no such lines; since upstream writes the literal the format is used
  as written.) Every call of `DebugPrintf` and `OSReport` in the game
  sources was then compiled once with
  `__attribute__((format(printf, 1, 2)))` on the two and `-Wformat`: no
  other mismatch. Not checked that way: 28 units that declare `OSReport`
  with another prototype, and `OverlayText`.
- "enemy max 00" died some seconds into the race in
  `RaceVoice_TickReactionCalls`: `RaceVoice_FindByRank(1)` is null with one
  kart, and several places (also the `byRank[]` tables) read it unchecked.
  `voice/RaceVoice.cpp.patch` returns at the first and fills the tables
  with an entry that takes part in nothing.

Looking for more: `port/tools/setup_page_sweep.py` (new) drives the page
through the control port, one fresh copy per line of settings, under gdb,
and says which copies died and in which function. Its built-in list has 134
lines (`debug.md`, "What the race set-up page can ask for"). Before the
fixes 8 of them died (stage 00, stage 08 LONG zone 3, enemy 00, and the five
eight-kart rows above). It runs about ten minutes; worth running after an
upstream sync that touches the race set-up.

Rules of thumb from this one:

- A crash "not reproduced on Linux" from a page that takes settings is
  first of all a crash of some setting. Ask which settings, and when nobody
  knows, enumerate them; one run costs seconds with the no-graphics
  executable. The first list of 64 lines missed the eight-kart case because
  it tried 7 opponents on one course only: cross the suspicious row with
  every course.
- Crash logs carry local time (+9 h here), commits and merges UTC. One of
  the three sites was a log of the build before a fix that already existed.
- A table of file names in the sources can be checked against the disc's
  file list without running anything.

Verified on Linux only, main `231c321c` with the patches: the built-in list
with the no-graphics executable, 134 of 134 alive; with the full executable
under Xvfb twelve lines before the path fix and six after it (the formerly
dying settings among them), all alive. Not run on Windows. The Windows logs
are explained by source reading and by the same sites dying on Linux with
the settings named above; which settings were on the page on 2026-11-12 is
not recorded.

## 53. Third sync with upstream (2026-12-24, daily run)

Upstream `014ccf8ae`, 897 commits after section 49's (941 files: units
joined into `ContinueScene.cpp`, `Item.c`, `clEnemyParam.cpp`,
`clRecDisp.cpp`; about twenty autodata files gone, their objects defined by
the units that read them; three files re-indented; real `std::map` and
`std::list` in a few units). No merge conflict.

- Patches: 46 before (other work had added five since section 49), 41
  after. Upstream took five (`upstream_requests.md`, "2026-12-24, second
  sync"). 23 did not apply; `port/tools/patch_retarget.py` (new, the
  scripts of the two syncs before made into a tool) merged six without
  help, settled eight more where the patch only added lines, and left four
  files to edit by hand: `clFlow.cpp` (re-indented: the nine port lines put
  back one by one), `DrawEffectKartFx.c` and `GabyouItemHeld.cpp` (the
  wrapped tables are plain arrays upstream; the port's two extra zero
  entries are `[13]` instead of `[11]` now), `voice/RaceVoice.cpp`.
- Link: `exported_literals.c` still wrote out the type information of
  `clGameTimeAttack` by hand and named `GameModeBase_RTTI_806CF1A0`, which
  is the compiler's own object upstream now and has no user on the host.
  Removed.
- `stub_diff.py`, "other": `cosf(float)` and `sinf(float)` under C++ names
  (`DrawEffectSpriteFx.c`), stubs that return 0. The rule that sends such
  names to the C library knew `cos` and `sin` only; the float forms added.
  One new type_info stub (`clMnCardT0Interface`, a class whose virtual
  functions have no body in the unit that casts to it): the port's cast
  goes by the class name and does not read it.
- The link reports 6212 objects placed where section 49 had 6862: the
  objects of the removed autodata files are literals or unit-owned now;
  `anchor_census.py` finds no reader left without its neighbour.

Checks (Linux, 32-bit): as in section 49. Not run: Windows.

The versus race of `sync_smoke.py` on the rendering executable failed four
times in a row ("back in the attract loop without the race having ended"),
while the executable without graphics passed seven of seven. Not the sync:

- The winner was at the goal each time; the other kart was on the last lap,
  20 to 30 path nodes short, when TIME reached zero. The game cuts TIME to
  15 seconds when the first kart is at the goal.
- Traces of both copies (`autodrive trace`): each copy steps its own kart
  once per frame of its own, and under the software renderer the two do not
  get the same number of frames. Per second of the race clock (60 steps of
  the host) the client made 49 frames in the failed run, 57 to 59 in runs
  that passed. Both processes had a full processor each; which copy gets
  fewer frames differs from run to run.
- The executable built from main before the sync, run alone, failed the
  same way (client 29 seconds behind in the second lap). Both builds side
  by side on the same machine, four processes, both passed.

So the test was asking for something the machine decides. It now tells the
two cases apart (`out_of_time` in `sync_smoke.py`): a race that is over
with one kart at the goal, TIME at zero and every other kart on the lap the
winner finished passes, with a note; a kart whose laps were not counted
(the fault of 2026-12-22, `cabinet_link.md`, "the part of the course") still fails. Open, not looked into: why the copies of
one executable on one machine get different frame counts at all.

## 54. Fourth sync with upstream (2026-12-26)

Upstream `d8ee4fc57`, 1273 commits after section 53's (two days: the run of
12-25 did not happen). 1160 files under `src`, `include`, `config` and
`tools`: ids turned into enums, prototypes moved into headers, item units
reading shared inline helpers. No merge conflict, no name the port uses
gone from `symbols.txt`, and the link went through at the first try.

- Patches: 19 of 41 did not apply; `patch_retarget.py` merged 16, three by
  hand (`upstream_requests.md`, "2026-12-26").
- `stub_diff.py`, "other": ten new stubs, `Item_SetState`, `Item_React`,
  `Item_NextStep`, `Item_Finish`, `Item_Discard`, `Item_FreeAndClear`,
  `Item_HitOff`, `Item_HitOffKeepTarget`, `Item_BeginFadeIn`,
  `Item_HideDuringCoinJump`. These are `static inline` functions in headers
  upstream now. `BoomerangItem.c` includes those headers inside an `#ifdef
  __MWERKS__`, so on the host its calls were calls of undeclared external
  functions, the link filled them with stubs that return 0, and a thrown
  boomerang would never have changed state. One patch (the includes for the
  host too). The link said nothing; a C unit calling an undeclared function
  is only a warning.
- One new type_info stub (`nsMenuUtil::clMenuNode`), as in section 53: the
  port's cast goes by name.
- Rendering build only: `clCSSceneAttract.cpp` did not compile. It reads
  `GXVert.h` (Aurora's, which declares `GXEnd`) before the SDK's
  `GXGeometry.h` (which defines `GXEnd` as an empty inline function). New
  `port/compat/include/dolphin/gx/GXGeometry.h` gives the SDK's function
  another name in that order. The link stopped by itself here (a
  constructor bridge with nothing behind it), on the object of two days
  before.

Checks (Linux, 32-bit): as in section 49. Not run: Windows.

## 55. Fifth sync with upstream (2026-12-27, daily run)

Upstream `148a05166`, 748 commits after section 54's, most of them renames:
about fifty files of `src/game` under new names (seven of them carry a
port patch), C functions turned into members, `.c` units turned into C++.
No merge conflict.

- Patches: 26 of 42 did not apply. `patch_retarget.py` follows a file
  upstream renamed now (it merges into the file under its new name, and
  `patch_edit.py save` writes the patch there); with that it merged 18,
  settled seven conflicts by hand, and `main.c` (gone into `main.cpp`) was
  redone. One patch dropped. List: `upstream_requests.md`, "2026-12-27".
- Five units did not compile after that: port lines that named a variable,
  a free function or a cast upstream had replaced. The link stops on those.
- `stub_diff.py`, "other": `clDroppedScene::Update` and `::Destroy`
  (`clRsCard.cpp`). Upstream declares a class there that the original
  linker dropped whole and defines only its destructor and `Draw`; nothing
  makes an object of it. The stubs fill its virtual table and are never
  called.
- `arity_census.py`: the known entry is called
  `TornadoEffect_ClearItemVisual` now.

**The course of a linked versus race.** Until this sync both copies of a
versus race always got the same course (193 path nodes, two laps),
whatever was highlighted on the course screen; `sync_smoke.py` has only
ever raced that one. With this sync the race is on the course the players
chose: the first cup's with no cursor movement (112 nodes, three laps),
another (181 nodes) with one press to the right on every screen. Measured
with the executable built from main before the merge and the one after it,
same inputs. So the old behaviour was a fault of the port that nobody had
reported, and it went away with upstream's rewrite of the link check unit
(`PCBCheck.cpp`, all C++ now); which of its lines did it was not looked
for.

Checks (Linux, 32-bit): as in section 49. Not run: Windows.

## 56. Sixth sync with upstream (2026-12-28, daily run)

Upstream `d006dc22b`, 2060 commits after section 55's, in one day: every
unit of `src/game` is C++ now, most C functions that took `self` are
members, the headers under `include/game` are C++ only, about 170 files
have their functions in the opposite order, units were renamed and joined.
1659 files differ. No merge conflict.

- Names: `upstream_names.py --apply` rewrote 54 names the port uses. Two
  kinds of its rewrites had to be taken back by hand: the word `dtor`
  (an old symbol of that name became `__dt__10clFlowKartFv`, and the tool
  replaced the parameter name in `mwcc_runtime.c` and `mwcc_cxx_abi.py`),
  and names with template brackets written into C source. Read its diff.
- Patches: 35 of 41 did not apply. `patch_retarget.py` merged 13; a `.c`
  that is a `.cpp` now is followed (git no longer pairs the two), and
  `<patch> --to <new source path>` names the place of a file that went
  into another. 23 files were left with conflicts, nearly all because the
  function had moved inside the file; for those the upstream text was
  taken and the port's lines put back by function. List:
  `upstream_requests.md`, "2026-12-28".
- Three units did not compile after that (port lines with `self`, a
  `float[3]` passed as `Vec *`).
- Gone from the port: `port/compat/deque_bridge.c` and the list functions
  in the `clItemBoxManager.cpp` patch. Both gave C names to MSL container
  code for units that called it by address name; every unit uses the
  containers of `port/compat/include` directly now.
- The game's allocator: no C code calls `Alloc` or `MemoryManager_TimedFree`
  any more (all `new` / `delete`), so `PORT_ALIASES` lost those entries and
  `mwcc_runtime.c` calls `mkgp2pc_game_delete` itself.
- `sGlyphTable` is a file-local object of two units now. The port's menu
  (`gameui.c`) gets the one of `TextRenderer_Draw.cpp` through
  `mkgp2pc_glyph_table()`, added in that unit's patch.
- Stale files in the build folders: `anchor_census.py` and
  `arg_order_census.py` read every object and `.ll` in `build/pc-*`, and
  those of renamed units were still there (397 units too many). They were
  deleted by hand; `link_census.py` itself only links the current units.
- `arity_census.py`: no entry left (the known one is a member call now).
- Member functions that test `this == 0` as the original does
  (`SpriteHandle.cpp`, `Item.cpp`, ...): the game units are compiled with
  `-O0`, where clang keeps such a test. A build with optimisation would
  need `-fno-delete-null-pointer-checks`.
- `sinf`, `cosf`, `atan2f`, `fabsf`: upstream's `math_fns.h` defines them
  inline with C++ linkage as the rounded double functions. The game objects
  call those (`_Z4sinff`), not the C library's float versions.

**rand().** The time-out check died eight seconds into the race, in
`KartFx_DispatchLanding` (`DrawEffectKartFx.cpp`): a "random index 0..2"
was 17607. `Rand15()` (`Rand.cpp`) returns `rand()`, and the game divides
by 32767 everywhere. MSL's `rand()` gives 15 bits; the host's gives 31 on
Linux. Until this sync upstream declared `Rand15` as `unsigned short`,
which cut the host's number to 16 bits: twice the range the game expects,
so on Linux half of all random draws came out at the top of their range
(clamped) or, for floats, up to twice too large, without a crash. Windows'
`rand()` has 15 bits, so the Windows builds were not affected.
`port/compat/msl_rand.c` now defines `rand` and `srand` as MSL does
(the arcade program's copy is `src/MSL_C/rand.c`); the link keeps the two
names out of the dynamic symbol table, as for `port/compat/wchar16.c`.

Checks (Linux, 32-bit): as in section 49. Not run: Windows (cross link
of the no-graphics executable only).

## 57. Seventh sync with upstream (2026-12-29, ahead of the daily run)

Upstream `04c5ddd64`, 1321 commits after section 56's. Headers moved
(`game/types/X.h` into `game/X.h`, private headers into their one user),
locals declared at first use, repeated steps made shared inline functions,
about 390 names changed. No merge conflict.

- Names: `upstream_names.py --apply` rewrote two names the port uses
  (`PcbComm_Shutdown`, `TextRenderer_Draw`, now a member: `gameui.c` calls
  it by its MWCC name). One proposal was wrong and was taken back: the word
  `BATTLE` in `setup_page_sweep.py` (a removed object had that name). The
  tool does not see macros: `PCB_SLOT_WINS` and `PCB_CLASS_SET_WINS` of
  `mwcc_compat.h` are `..._FRAME` upstream, renamed by hand.
- Patches: 29 of 41 did not apply. `patch_retarget.py` merged 16; the 13
  others had conflicts, nearly all of one kind: the port's lines were
  additions next to lines upstream rewrote (includes, declarations). Put
  back after upstream's lines. Three needed a look: additions that sat
  inside an `extern "C"` block upstream removed (`FlowDispatcher.cpp`: the
  block is the patch's own now), a declaration that landed inside a
  function body (`PathManager.cpp`), and `PieItem.cpp`, where upstream
  declares the table at its first use (the port's zero-padded copy moved
  there with it).
- One unit did not compile: `dnBress.cpp`, the port's replacement of
  `g_dnBressSmokeSpread` was `float[2][3]` and upstream reads it as `Vec`.
- One hunk left: the `DebugPrintf` argument order in `BootDispatcher.cpp`
  is upstream's text now.
- Checks: `stub_diff.py` LOST DATA 0, LOST CODE 0, one new stub of the
  "other" kind, `HSD_EraseRect` (called only by `HSD_CObjEraseScreen`,
  which the game never calls; the arcade program has neither). Seven names
  are no longer stubbed (`BootText.cpp` and `AccumTimer.cpp` are units
  now). `anchor_census.py` 0 missing, `arity_census.py` 0,
  `arg_order_census.py` 0. `port/tools/stubs_nogfx.txt` written again.

## 58. Eighth sync with upstream (2026-12-29, daily run)

Upstream `30fed90dd`, 179 commits after section 57's. About 450 functions
that were `extern "C"` inside C++ units are C++ functions again, so their
names in `symbols.txt` are mangled; inline helpers of items and effects
became members; one-array structs became local arrays. No merge conflict.

- Names: `upstream_names.py --apply` rewrote 18 names in the port's C code
  and tools (`PreloadResource__Fi`, `isEnglishVersion__Fv`,
  `TextDraw_ReleaseLargeGlyphs__FP11TextManager`, `AcLib_Shutdown__Fv` in
  the sanitizer's wrap list, and so on). Its two proposals inside
  `port/patches` were not taken: patch text is C++ and calls the plain
  name.
- Patches: 10 of 40 did not apply; `patch_retarget.py` merged 5, 5 were
  settled by hand. `PieItem.cpp`: the radius table is a local `float[11]`
  upstream now, the port's copy is the same initialiser with 13 entries.
  `clFlowEntry.cpp`: a hunk that only added a comment is gone.
- Checks: `stub_diff.py` no difference, `anchor_census.py` 0 missing,
  `arity_census.py` 0, `arg_order_census.py` 0. The start-up function
  registered in `.ctors` by hand (`clEnemyThinkBox.cpp`) is gone: upstream
  initialises `g_aiStartPhaseFrames` with a plain initialiser.


## 59. Ninth sync with upstream (2026-12-30, prepared ahead of the daily run)

Upstream `22136da47`, 503 commits after section 58's. Another 600 or
so `extern "C"` functions are C++ functions again, the data tables of
`src/game` have their real types and lengths, and many names changed. No
merge conflict.

- Names: 39 of the names that went are used by the port, 38 only by linkage.
  Four are called from C (`IsRaceStarted__Fv`, `CameraAvailable_Set__FUc`,
  `RingBuffer_GetKartSlot__Fi`, `TexMgr_Apply__FP11TextManager`) and
  `shadow_watch.py` reads `g_raceShadow` (was `g_raceCamera`); the others
  stand in comments and in the C++ text of patches, where the plain name is
  right, so those rewrites of `upstream_names.py --apply` were undone.
- Patches: 16 of 41 did not apply; `patch_retarget.py` merged ten, six were
  settled by hand. The four 13-entry tables (`DrawEffectKartFx.cpp`,
  `JigenBakudanItem.cpp`, `PieItem.cpp`, `TaraiItem.cpp`) carry the port's
  copy next to upstream's text; `clFlow::Update` is split into helpers and
  the port's hook sits between the child's `Update` and `OpenChild`;
  `FlowDispatcher.cpp` and `clFlowTitle.cpp` take the declarations of what
  are C++ functions now from the game's headers. `clFlowTitle.cpp` writes
  `g_backupData.listenSocket` and `options.cabinet` instead of bytes 4 and
  0x21.
- `replaced.txt`: `DebugPrintf` changed only where it declares its locals.
- A port fault found on the way: `clGameTimeAttack.cpp` passed the number of
  frames as the size in bytes of the ghost's recording
  (`PORT_DATA_GHOST`), so only the first sixteenth of it was put in host
  byte order and the ghost steered by garbage after about 8 seconds. All
  `ta_*.bin` files are frames times 16 bytes. Checked on the sanitizer build
  (150cc, Mario Highway short): steering and pedals of all 7443 frames are
  in range up to the last one.
- Checks: `stub_diff.py` no difference, `anchor_census.py` 0 missing,
  `arity_census.py` 0, `arg_order_census.py` as before. `sync_smoke.py` on
  the no-graphics build: solo, time-out and versus all pass. The graphics
  build links on Linux too and its three checks pass (llvmpipe; in versus the
  second kart runs out of TIME after the first goal, as always there). The
  Windows build was cross-linked, not run.
- Upstream's `docs/notes/original_bugs.md` against the patches: the tables
  that characters 11 and 12 overrun are padded in `PieItem`,
  `JigenBakudanItem`, `TaraiItem`, `Item_MameBlock` and `DrawEffectKartFx`.
  `Kakukaku_FollowItem` got a patch now (`DrawEffectSmokeFx.cpp`): the
  factor it never sets for a rear wheel's square-tyre effect is what f28
  holds on the console, 0 from `__OSFPRInit`, as nothing from `main` down to
  there writes that register. The port read a stack word (6e-34 in a solo
  race on Linux, so nothing showed); it is set to 0 now.
  Two need no patch. `g_hitCharaSE` (`HitMessageOverlay_Show`): the port
  keeps the original data layout, so characters 11 and 12 read the same
  1.3f and 1.0f from the next table, and `SoundMgr_Play` turns both ids down
  as on the console. `sRankKeys` (`FaceEffect.cpp`): nothing uses the table
  on either side, and the word past its end is 0 in both.

## 60. Every byte-order conversion checked (2026-12-30)

After the ghost recording of section 59 (one sixteenth converted) all places
where the port turns data into host byte order were compared with the size
and the types of the data. Linux only.

`port/tools/byte_order_census.py ISO` runs the converters over the whole
disc (8 s) and counts what each byte got. No file has a byte swapped twice or
a swap outside itself.

| Data | Files | Left as it was |
| --- | --- | --- |
| model archives (.dat) | 1917 | colours, wrap and format bytes; vertices, display lists, pictures (below) |
| texture lists (.tpl) | 5357 | the pictures (the GX layer reads them big-endian) |
| sound headers (.dsp, 0x60 bytes) | 684 | nothing |
| sprite animations | 492 | the byte fields of a frame |
| path tables | 36 | three words after the last list that nothing points at |
| collision | 33 | nothing |
| ghosts | 32 | the last 4 bytes of each frame (single bytes) |
| demo inputs | 10 | nothing |

The course's `*_Auto.bin` is only tested for zero words. Two mistakes were
found:

1. Shape-animated meshes. Vertex arrays stay big-endian for the GX layer, and
   `get_shape_vertex_xyz`, `get_shape_normal_xyz` and `get_shape_nbt_xyz` in
   sysdolphin's `pobj.c` read them on the CPU without a swap. Patched
   (`port/patches/src/sysdolphin/baselib/pobj.c.patch`, the first patch
   outside `src/game` and `src/triforce`). The first vertex of `s05.dat` was
   (-5.5e-31, -3.0e+37, -4.2e-31) and is (0.71, -0.54, 0.90) now; the first
   normal is (0, -1, 0). Seen on the graphics build: the falling basin
   covered the picture with grey shards, now it is a basin.
   Who sees it: only the old attract movie draws `s05.dat`, and only the
   developer menu ("movie old") plays that. The three `RBA_anim_aurora*.dat`
   of the Rainbow cup have shape animation too, but their rows in
   `mapobject.cpp` are empty, so they are loaded and never drawn.
2. Point lights. `light()` in `hsd_archive.c` swapped five words for
   `HSD_LightPointDesc`, which has three. The two words after it are zero in
   all 139 places on the disc, so nothing was wrong on the screen.

Checked and in order:

- Card: `bitpack` works on single bits taken from bytes, and all readers pass
  real `unsigned int`s, so the host's order does not matter. The backup RAM
  file is written and read by the port alone, in host order. The time attack
  password is built from bytes.
- Link data: the slot fields that cross a byte go through the `PCB_*`
  accessors of `mwcc_compat.h`, the rest are single bytes or bit-fields
  inside one; the media board's words are swapped the same way in both
  directions.
- Tables whose lengths or types upstream corrected on this day are linked in,
  not loaded, and the port's own declarations of game data have the same
  element sizes.

## 61. Variables read before they are set (2026-12-30)

The arcade program has places that read a register, a stack slot or a heap
block nothing has written yet. The console gives such a read a fixed answer
most of the time; here it is whatever the host's stack holds. Searched with
the two tools of `docs/port/sanitize.md`, "Uninitialised reads": clang's
warnings for every unit (77 are left; all were read, but for a few in
library code) and Memcheck on whole plays. Everything below was checked on Linux
without graphics only.

Patched, with the console's value:

| Place | Console | Here, before | Effect |
|---|---|---|---|
| `clCSSceneAccoladeTA::DrawResult`, `k` | f29 = 0 | -2.4e-38 in all 380 frames | the digits of the time restart every frame on the console and so stand still; here they pulsed |
| `clCSSceneCardBrowse::DrawBasicData`, `pulseScale`, `pulseAlpha` in frames 20 to 24 | f29, f28 = 0 | 1 and 0.7 to 1 | after a change of volume a ring flashed up again for five frames |
| `BiribiriObstacles::Update` (`clCGamePC.cpp`), `dist` with at most one gate left | f26 = 0 | 1e-16 to 1e-12, never negative in 200 frames | none seen; with a negative value the electric hum would stop |
| `PathManager::UpdateAll`, `t` on the second cabinet of a linked race | a saved pointer, about -1e-38 | 6e-34 | none seen; `t` goes into the lap time, so another value there would spoil it |

The last two gave the right result on this build by luck: the stack slot
holds something else in another build. `t` was read in a linked race before
and after: the lap times come out as whole frames in both.

Not patched:

- Heap blocks that a constructor leaves unset (`clEnemyThink`'s three item
  timers, `DriveBehavior::jump`, `ItemUseStats`, `KartDriver::gapToLeader`,
  `clEnemyFace::dist`, `RouletteReel`'s last pick, the card page's `show`).
  The heaps and the sizes are the console's, so the leftovers are of the same
  kind, and each value is set or reaches its limit soon after.
- `ChoicePanel::PlaceTexts` and `clCSPartsGetTitle::Draw` ask a panel's
  animation for the place of the text and do not look whether it has one yet.
  The first text stays invisible (alpha 0) in those frames. The title's name
  is drawn at (0, 12), the top left corner, for the first six frames of its
  fade-in. What the console has there depends on the calls before it and was
  not worked out.

## 62. Math functions to the last bit (2026-12-30)

35 of 53 math functions the port supplies in place of the console's gave
other last bits (`PSMTXInverse` in every call, `sin` in 3 %). They now give
the console's results, checked against the console's own code run by an
interpreter: `port/tools/gekko_math_check.py`, `docs/port/float_math.md`. So
does the inlined `sqrtf`, and float to integer conversions out of range.
`port/compat/cxx_math.c` is gone: `sin` and `cos` have the port's names in
every unit. Checked on Linux only.

## 63. The game's own code against main.dol (2026-12-30)

`float_math.md`, "The game's own code" and the sections behind it.

- The game's units are compiled for SSE2 and with MWCC's fused
  multiply-adds (`port/tools/mwcc_fmadd.py`). Before, the x87 kept more bits
  than the console and rounded `a * b + c` twice: 62 functions of a solo race
  gave other results, among them kart movement, collision, the computer karts
  and the item effects.
- `link_census.py --lockstep` and `port/tools/lockstep_check.py` run every
  call of the game's functions a second time with `main.dol`'s instructions
  on the same memory and compare what they return and write.
- Found with it, no matter of rounding: **19 units called the wrong virtual
  function of the input object.** `mwcc_cxx_abi.py` moves the slots behind a
  destructor and needs the class's debug description for that. clang leaves it
  out if a unit only calls through the pointer
  (`GetInputManager()->GetPlayer(0)->IsPressed(mask)`), and the script only
  wrote a note. `IsPressed` became `IsHeld` (yes/no windows, message windows,
  the skip button of the challenge demos, time attack results), and `GetHeld`
  on the course screen became `Read`, which returns nothing: whether a course
  was driven in reverse went by what happened to be in the register, not by the
  cancel button. Since the sync of 2026-12-28 (#125). Such a unit is compiled
  with the descriptions of all types now, and the build stops if one is still
  missing.
- All 32 time attack ghosts reach the goal, 30 of them in the time the
  game's record table gives, to the tenth of a second.

Checked on Linux, without graphics unless `float_math.md` says otherwise.

## 64. main.dol against the build without a play (2026-12-30)

- `port/tools/dol_census.py` reads for each of 5,999 functions the calls,
  virtual slots, variables and structure offsets from `main.dol` and from the
  port's IR and machine code, and compares them (15 seconds). Tried on the
  main of before section 63: 53 lines for the wrong slot of the input class
  in 19 units. On today's main 194 lines are left, each with its reason in
  `port/tools/dol_census_known.txt`; none is a fault.
- `port/tools/dol_check.py` runs that and the lockstep check of section 63 on
  four plays at once (five with `--versus`). The attract loop, the test menu
  and a continue are new there, the functions `HSD_M*`, `HSD_Q*` and
  `HSD_F*` of the library too.
- Two differences in the last digit, both in the choice of the fused product
  (`mwcc_fmadd.py`): `HSD_MtxInverseConcat` (models with a skeleton; MWCC
  calculates a product once also when its second place stands behind an `if`)
  and `Hinoko::MoveEmber` (the dinosaur's embers; MWCC calculates a product
  with a function call in it first). 39 new test functions in `fused.cpp`.
- `clFlowEntry`'s patch asked for the button with `IsPressed(0x2000)` where
  the game has `GetPressed(INPUT_ITEM)`: the same answer, now the same call.

- `ghost_check.py` took the old sanitizer executable unless told otherwise; it
  takes the lockstep one now (32 ghosts in about four minutes). 32 of 32 pass
  with the change to `mwcc_fmadd.py`.
- The eight challenge games under the lockstep check: 1,799 functions called,
  1,342 compared in 8.6 million calls, no fault. New known differences: four
  more readers of display lists, and the rival of the robot game, whose
  random number is the clock.

Linux only.

## 65. The Windows build calculates the same (2026-12-30)

[`float_math.md`](float_math.md), "The Windows build". One difference found:
the thread that calls alarm handlers did not have the console's mode for tiny
numbers on Windows, where a new thread does not get its creator's. No handler
of the game calculates with floats, so nothing was wrong to see.

## 66. The Windows executable played under Wine (2026-12-30)

`port/tools/wine_nogfx.sh` as the `--exe` of the play scripts: the no-graphics
Windows build under Wine 9 in the cloud. **This is not a real Windows**, and
the graphics, sound and window code are not in it.

| Play | Result under Wine |
| --- | --- |
| `sync_smoke.py` solo, timeout, versus | pass |
| versus of a Windows and a Linux copy, each as the host once (`--realtime`) | pass; both show the karts at the same places |
| `sync_smoke.py` versus3, versus4 | pass |
| `extra_plays.py continue`, `items` (three races in one process) | pass |
| `extra_plays.py testmode --newcard` | pass |
| `extra_plays.py netplays`: continue, join, drop_race, drop_entry, bonus, renew_empty | pass |
| `extra_plays.py cardfaults`: a new card, a race with a card, cards of the first game, ten faults of the card unit | no copy ended; the same screens in the same order as on Linux |
| `setup_page_sweep.py`, 134 lines: races left for another race, other modes, classes, karts | one died, below; after the fix all 134 are alive |

- **Fixed:** more than six computer karts. `clEnemyParam::itemListIds` has six
  entries; with "enemy max" 07 on the developers' set-up page the seventh kart
  took the word behind the object as a list number and `UpdateKart` read far
  outside. A fault of the game, on Linux too, and by chance: the word is what
  the heap held before. The normal game never has more than five. The kart
  gets list 0 now (`clEnemyParam.cpp.patch`), and ranks 6 and 7 the last
  column of the distance bonus table.
- **Fixed:** two copies on one PC put in the coin at the same moment and each
  raced alone ("four cabinets are already there"; seen once, in
  renew_empty). A copy without a cabinet number finds the taken numbers by
  binding their ports (`local_probe`, netlink.c); two copies started together
  probed in step and took each other for all four cabinets. In a small test
  of only the binds, started together, this happened in about 40 % of the
  probes under Wine; on Linux a wrong cabinet in 17 %, never all four. A
  number now counts as taken after two failed probes in a row, and the pauses
  between probes vary from copy to copy. Copies on different PCs were never
  affected.
- The second-race crash seen on the Windows PC on 2026-11-12 did not come
  back in any of these; the Esc menu it started from is part of the build
  with graphics: section 68.
- Under Wine a copy runs at about 40 % of the Linux copy's speed when nothing
  holds it back (`MKGP2PC_FAST`), and each copy drives its own kart. In a
  mixed race the slower copy's kart is then lapped; `--realtime` avoids that.

## 67. What happens during a race, counted (2026-12-30)

The user wants no hitch at all while playing. Frame times from the cloud
say little (software rendering, about 25 frames a second), so the rendering
build now counts the things that make a frame long on a real machine, for
every frame in which a race's objects exist (`g_frameHooks.begin` set, from
the course loading to the results): pipelines compiled, texture data
uploaded to the GPU (`lastTextureUploadSize` of Aurora's statistics, added
when it changes: the value stays until a later frame uploads something, and
adding it every frame counted one upload hundreds of times, 12 to 53 GB a
race at full speed), new texture objects (`gx_shim.cpp`; Aurora reads the data of
each new one to find a texture it has made already), files converted after
loading (`port/platform/data`), reads from the disc with the file opened
last, and blocks of 64 KB and more taken from the game's heap. At the end of
each race one line goes to the log, the first two seconds (the race being
set up) apart from the rest:

```
race events: 9664 frames from retrace 2183 | start: pipelines +0 upload 10864 KB textures +587 (9110 KB) files +659 disc 1604 reads 3417 KB allocs 22 (1749 KB) | running: pipelines +1 upload 14211 KB textures +9944 (202623 KB) files +84 disc 2438 reads 30964 KB allocs 5 (385 KB) in 2510 frames
```

`MKGP2PC_HITCH_LOG=1` adds one `hitch:` line for each such frame
(`port/gfx/video_aurora.c`, `hitch_log`). The attract demo is a race too and
gets its own lines.

First courses (cup 1, played by `sanitize_play.py --exe` with the rendering
build under Xvfb, each copy with a user folder of its own and so only the
shipped pipeline list):

- Pipelines first met in the running race: 1 to 11 a race, spread over the
  whole race. Each is a stall (Windows: 60 to 100 ms) or a draw left out.
- The disc is read all through the race: the music and the commentator's
  lines are streamed 13 KB at a time from the game's thread
  (`clStream::updateAll`, about 2,400 reads, 30 MB a race). Fast from the
  system's file cache, slow from the drive.
- Every texture got a new texture object every frame: the kart shadow pass
  calls `GXInvalidateTexAll` once a frame and `gx_shim.cpp` started its list
  afresh on that, and again on every file the game loaded, which includes
  the header of each stream the commentator starts (about 115 objects and
  2 MB of data read again each frame).
- Texture uploads in the running race: a few MB in the seconds after the
  start (the race's display coming up), then single uploads of up to 512 KB.
- Large blocks from the heap: 5 a race after the start, 385 KB.

Linux only.

Reading ahead (`port/nogfx/dvd_min.c`, `warm_start`): at start-up a thread
of its own reads the whole disc image once, in 1 MB pieces, at the lowest
priority (Windows: `THREAD_MODE_BACKGROUND_BEGIN`, which lowers its disc
priority too), and throws the data away, so that the system's file cache
holds the image (480 MB, outside the game's memory) before the first race
and the streamed reads are served from memory. The log says
`disc: image read ahead, 480 MB in 6.7 s` (cloud, first start; 0.6 s when
the image was cached already). `MKGP2PC_DISC_WARM=0` turns it off. Whether
the 40 ms frames seen on Windows on 2026-11-12 are gone can only be seen on
Windows: the `disc` field of the `spike:` lines in a race should stay at 0.

Texture objects (`port/gfx/gx_shim.cpp`): the list of texture objects made
for Aurora is no longer started afresh on `GXInvalidateTexAll` or when a
file is loaded. Each object keeps its Aurora id; after either event its
data version goes up when it is next loaded (`GXInitTexObjData`), so Aurora
reads the data again, finds the texture it made when nothing has changed
and makes a new one when something has. Before, every texture of every
frame got a new id (about 115 a frame, about a million a race), each kept in
Aurora's object cache for 600 frames. The list itself starts afresh only
once it has more than 8,192 objects. Cup 1 round 0 with the change: 146 new
texture objects in the running race (9,944 with only the
`GXInvalidateTexAll` part, about a million before).

Time attack (55 courses), the challenge games (8) and linked versus
(`sync_smoke.py versus`, `versus4`, the default course), each copy starting
with the 1,123-row list: time attack met 0 pipelines in the running race on
47 courses and 1 on the 8 of cup 5; the challenge games 0 to 13; versus 10
and 14 with two copies, 9 to 17 with four (the versus screen draws things a
single race does not). With their lists merged (1,201 rows) replays met:
versus with four copies 2 to 5 (17 before), challenge game 10 met 1 (13),
challenge game 16 met 0 (11), time attack cup 5 0 (1); those were added
too. Versus on other courses than the default one has not been played.

## 68. Races left through the Esc menu, over and over (2026-12-30)

`port/tools/esc_repeat.py` starts a race (coin, the developers' scene list,
their set-up page, time attack, challenge game), leaves it through a row of
the Esc menu while it loads, runs or shows its result, and starts the next
one in the same process. With a window the rows are chosen with real keys.
The Windows build with graphics runs in the cloud now, under Wine, drawn by
the processor through Vulkan (`port/tools/wine_gfx.sh`; `MKGP2PC_ALLOW_CPU=1`
lets Aurora take such an adapter, else nothing is drawn). **Under Wine is not
on Windows**, and Direct3D 12 is not in it.

- **Fixed: a crash in the second result screen.** The game leaves its result
  flow (13) only through `clResult::Update`, when the scene has ended; the
  menu can delete it in the middle. The scene was then never deleted: about
  1 MB stayed taken, and the podium's trophy and flowers stayed counted as
  loaded (`g_podiumPropRefs`) while their file was purged. The next result
  screen drew them: `HSD_Panic tobj.c "imagedesc->image_ptr"` on Linux,
  whatever the freed memory holds elsewhere. Way there: race to the goal,
  Esc and any row on the result screen, another race to the goal.
  `clResult.cpp.patch` and `clResultInterface.cpp.patch` end the scene as
  Update does. (The menu flow had the same treatment already, `nav.c`.)
- Not that crash: the one of 2026-11-12, in `KartMovement_Init`, was fixed
  by PR 54 (character -1); it was asked for in the same way here and did not
  come back.
- What Windows does differently, tried on Linux:
  - what freed memory holds: the sanitizer build refuses every use of a freed
    block. Nothing new over [`sanitize.md`](sanitize.md) "Findings".
  - what new memory holds: `MKGP2PC_HEAP_FILL=0xff` or `0x7f` (new, sanitizer
    build) fills every block the game gets.
  - stack: 2 MB on Windows, 8 MB on Linux. The game's main thread uses under
    150 KB without graphics, sanitizer build included. A Direct3D driver's
    own need is not known from here.
  - address space (32 bits): with graphics the process stays level when the same
    race is left and started 15 times: 1.74 GB of address space on Linux,
    3.1 GB of 4 under Wine, where the software renderer keeps the textures in
    the same process.
- A few KB (15 to 30 in 40 rounds, of 37 MB) stay taken after some challenge
  game was left; not followed further.

| Executable | Rounds | Result after the fix |
| --- | --- | --- |
| Linux, no graphics | 2 x 60 (coin, list, page), 40 (time attack, challenge games, page), 2 x 40 (all five) | no stop; free game memory level |
| Linux, no graphics, sanitizers, new blocks filled with 0xff, and with 0x7f | 15 each | no stop |
| Linux, graphics | 10 (all five), real keys | no stop |
| Windows build under Wine, graphics, real keys | 3 times to the podium and out | no stop |
| Windows build under Wine, graphics, real keys | 20 rounds (all five) | no stop |

## 69. Sound compared with the disc and the game's own MusyX (2026-12-30)

Recordings: `MKGP2PC_AUDIO_DUMP` (one frame of sound per game frame) of a
solo race from the coin to the attract mode, and SDL's disk driver
(`SDL_AUDIO_DRIVER=disk`) for what a device gets in real time. The reference
is the disc's `.dsp` files decoded directly (standard GameCube ADPCM),
following clStream's reads: the bytes from 0x60 up to `loopEnd >> 1`, then
from `loopStart >> 1`, with the decoder's history running on. That jump
keeps the 8-byte frames in step: the last frame's header byte goes with the
first frame's data at the loop start. The console does the same, because the
game makes the jump. Linux only.

- **Music** (select screen `bgm03_sysSlt`, Yoshi Park `bgm22_stg7`, final
  lap `bgm22_stg7s`). In 0.1 s windows the left output matches the left
  file with a correlation of 0.93 to 1.00 when no effects play; the right
  output matches the right file the same way. Through the loop point of
  `bgm03_sysSlt` (43.6 s) it stays at 0.96 to 1.00.
  - Speed: the music runs 0.014 % slow. MusyX's own `sndStreamFrq` makes the
    pitch `4096 * 44100 / 32000` as an integer (5644 for 5644.8). The game's
    matched stream.c computes it the same way, so the console has this too.
  - Left and right are 640 output samples (20 ms) apart. The right half of a
    stereo pair starts one game frame before the left half:
    `clStream::updateAll` turns both slots to START while it handles the
    left slot. The right slot comes later in the same loop and starts at
    once; the left one starts in the next frame. This is the game's logic,
    so it happens on the console too.
  - Pan: the left file is only in the left output, and the right file only
    in the right output.
- **Commentary** (`live_*.dsp`, 22050 Hz mono, 27 lines in one race): each
  line plays to its end without a skip. No two lines overlap.
- **Paused or in the menu** (fixed): while the game stood still (P, or the
  port's menu) the device went on mixing. Nothing refilled the music's ring
  of four buffers, so the last 2.2 s of the music played again and again,
  and the engine and effect voices played on. Now `audio_musyx.c` stops the
  device for as long as no game frame runs (`mkgp2pc_audio_hold`, from
  `VIWaitForRetrace`), and the sound goes on from where it stopped. In the
  frame-locked dump, frames of the stopped game add no sound. Checked with
  the disk driver: 10 s of silence while paused, then the music goes on
  from the same place.
- **Full speed** (`MKGP2PC_FAST`) with a device: the sound runs in real time
  while the game runs faster. Music and commentary play at normal speed and
  each line plays to its end. Fewer lines are heard in a race (16 in the
  33 s that a race took, against 27 at normal speed). Why the game starts
  fewer lines was not looked into.
- **The library against the game's MusyX.** The port links the MusyX
  decompilation's PC target (port/extern/musyx), not the game's matched units
  in src/musyx. The two were compared with the version conditions resolved
  to 2.0.2. Apart from the hardware layer, these are the differences that
  change behaviour:
  - snd3d.c: the occlusion test reads flag 0x100, the game 0x180. The game
    sets no occlusion callback, so it makes no difference.
  - synthmacros.c: the library checks the length of a curve before ADSR,
    pitch ADSR and volume curves. This game's sound data has no curves
    (`dataCurveNum` is 0 in a race), so these checks never run.
  - stream.c: the library also turns the hardware voice off when a stream
    is cut. The game's code only marks it inactive.
  - Volume conversion (`hw_volconv.c`) is the same as the matched one. The PC
    mixer (hw_pc.c) mixes aux A and B through the game's callbacks (ReverbHI
    and Chorus on studio 0, ClSound.cpp). It also does the interaural delay,
    the low-pass filter and the volume ramps. These were read in the code,
    not measured against the console.
- Not checked against the console: how loud the music is against the
  effects and the commentary, how much reverb and chorus there is, and how
  the engine pitch follows the speed. These are on the list in
  next_pc_build.md.

Tools used (not in the repository; they read the ISO): a DSP ADPCM decoder
that follows clStream's reads, and window-by-window correlation against the
recording.

## 70. Crashes no fixed procedure finds (2026-12-30)

`port/tools/fuzz.py` plays input made from a seed, and `--sweep` leaves every
screen for the title at every age ([fuzz.md](fuzz.md)); `esc_versus.py` does
that with one of two linked copies, `launcher_check.py` works the settings
program and its file.

**Found: the character select, left before a choice, freed a file twice.**
`clFlowChara`'s destructor calls `clRom_PurgeAll`, which deletes every loaded
file, and then deletes the screen's camera and lights, which give the same
file back (`clRom::Release` on a deleted object). The game itself never gets
there: it leaves the screen only after a choice, and `Update` has deleted
both by then. The port's "one screen back" (Backspace) and the Esc menu leave
it earlier. Both objects opened the file, so the stale count is 2, or 3 if the
file was loaded while the resource loading flag was set. With 3 nothing
happens beyond the reads of freed memory; with 2 the file is deleted a second
time: seven blocks are freed twice and the list of loaded files is damaged,
which can stop the game much later. Seen in 3 of the first 8 random runs of
the sanitizer build, the double free in one (seed 101: back to the character
select, forward, back again). `port/patches/src/game/clFlowChara.cpp.patch` deletes the two first.
The other callers of `clRom_PurgeAll` were read: each gives its files back
before the call.

**Found: a cabinet left alone could not get out of the link error screen.**
When one of two linked copies goes to the title through the Esc menu, on the
selection screens after "waiting" or in the race, the other shows the arcade
program's link error and waits for the operator's TEST button, in a loop of its
own under `FlowDispatcher::MainLoop`; the Esc menu's ways out were grey there.
The loop now runs the menu, and a way out clears `g_pcbLinkError` and goes
back into the main loop (`FlowDispatcher.cpp.patch`,
`mkgp2pc_nav_link_error_hook`). The screen itself is as it was, and TEST still
works. `status` on the control port has `link_error`.

**Found: "Restart this race" and "Back one screen" in a linked play hung both
copies.** The one that restarted, or went back from the character to the class
select, waited for a signal that was not coming, and the other for it. Both
rows are grey in a linked play now, Backspace does nothing there, and
`flow=4,-1` is refused (`mkgp2pc_nav_play_linked`).

**Found: "cdemo" and "cmain" in the developers' scene list crashed.** The
challenge game and its demo make no scene when no challenge cup is set, and
the main loop drew the null pointer (seed 505, graphics build under Wine; the
same without graphics on Linux with `flow=14,0` and `flow=15,0`). The normal
flow starts instead, as with the other entries that cannot start.

The rest:

| Check | Where | Result |
| --- | --- | --- |
| `fuzz.py`, random, 12000 to 20000 frames, 18 runs | Linux, no graphics, sanitizers | the double free above, nothing else new |
| `fuzz.py --sweep 2600`, 9 runs (one-player selection screens up to the race) | the same | no stop, nothing new |
| `fuzz.py --sweep 15000`, 1 run (race, results, continue) | the same | no stop, nothing new |
| `fuzz.py`, 30000 frames, 16 runs | Windows build under Wine, no graphics | no stop |
| `fuzz.py`, 4000 frames, 2 runs | Linux, graphics, real keys | no stop |
| `fuzz.py`, 6000 to 8000 frames, 15 runs; 4 ended early at the menu's Quit | Windows build under Wine, graphics, real keys | the "cdemo" crash above (seed 505, passes since), no other stop |
| `esc_versus.py`: a copy leaves at 6 places, then one more game | Linux, no graphics | the other gets out, the next game links |
| the same at 2 places | Windows build under Wine, no graphics | the same |
| `launcher_check.py`: 106 starts from the window, 24 settings files | the settings program under Wine | no stop; a missing or unreadable file means the defaults and the message that the disc image is not found |
| `launcher_check.py --game`: 40 sets of variables | Linux, graphics | all start and end |

Not in it: test mode is entered at the end of some random runs and only the
buttons are pressed there (the Esc menu's ways out are grey in it, by design);
random input in a linked play (section 73); a real Windows.

The sanitizer build's other reports are the ones explained in
[sanitize.md](sanitize.md) (`port/tools/fuzz_known.txt`).

All 55 GP courses (`sanitize_play.py gp --exe <rendering build>`, each copy
with a user folder of its own and so only the shipped list of 780 rows):
pipelines first met in the running race, 3 to 75 a race, 1,185 in all; cups
2, 5 and 8 the most (40 to 75 a race). Disc reads in the running race,
about 1,000 a race on average. Large heap blocks: 0 to 5 a race. The table
per course is in the project folder (`lane3/hitch/gp-census-2026-12-30.md`,
not in the repository). Merged into `port/gfx/package/initial_pipeline_cache.db`
those lists give 1,123 rows. With that list, cup 2 round 1 met 0 pipelines in
the running race (62 before), cup 8 round 1 met 0 (65) and cup 5 round 5
met 5 (75), which were added too. A race with other items and other
opponents' lines can still meet a few more. Settings (MSAA, SSAA, 16:9,
scale, high-resolution textures) add none: the configuration holds neither
the sample count nor the texture format, and the start-up pass compiles
each row for the render target in use.

## 71. Tenth sync with upstream (2026-12-30, daily run)

Upstream `53a0b63b6`, 83 commits after section 59's. No merge conflict.

- Names: `g_currentSceneState` is `g_syncTarget` (`netlink.c`, followed by
  `upstream_names.py`). Three renames the tool does not list because only
  patch text uses them: `PcbSyncTable_GetMyValue` is
  `PcbSyncTable_GetMyTimeLeft`, `GetDisplayBufferIndex` is
  `GetMyCabinetIndex`, `ItemSelect::ProcessPickup` is `Update`. The port's
  added lines in `clFlowEntry.cpp` and `FlowDispatcher.cpp` were renamed by
  hand; the first sign is the unit not compiling.
- Patches: 2 of 51 did not apply (`clFlowEntry.cpp`, `clGameBattle.cpp`),
  both merged by `patch_retarget.py`.
- `dol_census_known.txt`: one line follows a rename
  (`Item_PoseItemSetHand`, `g_laidItemKinds`); one line added for the
  virtual call the port's patch puts into `clResult::~clResult`.
- Checks: stubs unchanged, `anchor_census.py` 0 missing, `arity_census.py`
  0, `arg_order_census.py` 0, `dol_check.py --static` 0 new, `dol_check.py`
  (four plays) nothing new, `float_ops_diff.py` 0. `sync_smoke.py`: all
  three pass without and with graphics on Linux; solo and versus pass on
  the Windows executable under Wine.
- The first Wine run stood still after the start-up screens: the Windows
  link had been made before `libz-mingw-w64-dev` was installed, so
  `inflate` was a stub. Install the packages first.

## 72. Network versus over a worse network (2026-12-30)

`port/tools/link_conditions.py` starts 2 to 4 copies of the no-graphics
build at 60 retraces a second (`MKGP2PC_HZ=60`) in network versus, lets every
kart drive itself through one race, and prints per copy how fast its race
clock ran, how long a change of its own pedals or wheel took to reach its kart
(`MKGP2PC_LINK_PROBE`), and what it holds as each kart's rank, laps and race
time (`karts` on the control port now says `time`). `--event` takes one copy
out during the race: `kill` (a crash), `stop K at S for D` (SIGSTOP, a PC
that hangs), `pause` (the P key, rendering build only), `title` (the Esc
menu's row). The worse network is made inside each copy where a datagram
leaves (`MKGP2PC_LINK_DELAY` = half the round trip, `MKGP2PC_LINK_JITTER`,
`MKGP2PC_LINK_LOSS`): the cloud container has no `tc netem`. Linux only;
nothing here ran on Windows or between two real PCs.

**Race speed and input delay.** One race per row (about 140 s of racing).
"Late frames" is the most retraces in which a copy's race clock did not move
(the host waited for a client, or a client for the host). "Own input" is the
worst a client waited for its own pedals or wheel; the host always 1 frame
(17 ms). "Client time" is how much later than the host a client counted a
kart's race time, before the fix below.

| copies | round trip, jitter (each way), loss | race clock, worst second | seconds under 0.95 | late frames | own input, worst | client time, before the fix |
|---|---|---|---|---|---|---|
| 2 | 20 ms | 0.98 | 0 | 25 | 5 ms | +0.11 s |
| 2 | 20 ms, 5 ms, 1 % | 0.98 | 0 | 56 | 6 ms | +0.21 s |
| 2 | 50 ms | 1.00 | 0 | 41 | 7 ms | +0.13 s |
| 2 | 50 ms, 10 ms, 1 % | 0.98 | 0 | 44 | 6 ms | +0.40 s |
| 2 | 50 ms, 10 ms, 5 % | 0.98 | 0 | 78 | 10 ms | +0.66 s |
| 2 | 100 ms | 0.98 | 0 | 24 | 19 ms | +0.22 s |
| 2 | 100 ms, 20 ms, 1 % | 0.98 | 0 | 45 | 8 ms | +0.29 s |
| 2 | 100 ms, 20 ms, 5 % | 0.98 | 0 | 66 | 17 ms | +0.69 s |
| 2 | 150 ms | 1.00 | 0 | 50 | 9 ms | +0.22 s |
| 2 | 150 ms, 30 ms, 1 % | 0.98 | 0 | 70 | 11 ms | +0.47 s |
| 2 | 150 ms, 30 ms, 5 % | 0.82 | 1 | 81 | 5 ms | +0.96 s |
| 4 | 0 | 1.00 | 0 | 0 | 7 ms | +0.09 s |
| 4 | 20 ms, 5 ms, 1 % | 0.58 | 1 | 81 | 20 ms | +0.78 s |
| 4 | 50 ms, 10 ms, 2 % | 0.95 | 0 | 76 | 15 ms | +0.88 s |
| 4 | 100 ms, 20 ms, 2 % | 0.79 | 3 | 71 | 16 ms | +1.27 s |
| 4 | 150 ms | 0.98 | 0 | 54 | 22 ms | +0.27 s |
| 4 | 150 ms, 30 ms, 5 % | 0.77 | 3 | 126 | 9 ms | +1.52 s |

Every race ran at 1.00 of real time over the whole race and ended within a
second of the others. Nothing stopped. With four copies and lost datagrams,
one to three seconds of a race ran at 0.6 to 0.8 (the host waits for the
slowest client). A client's own kart answers its pedals and wheel in the same
frame; the item button still takes the way to the host and back (not
measured; by design about the round trip plus the client's reserve of frames,
cabinet_link.md, "Every cabinet drives its own kart").

**Results.** Every copy agreed on every kart's rank and laps in all races.
The race times did not: a client counted each kart up to 1.5 s later than the
host, more the worse the network. Two causes, both of the port's making: a
client starts its countdown before the host does (the port evens out the
start, `mkgp2pc_link_start_due`), and it steps a frame again when the next
one is late. Each of those frames went into its lap times
(`PathManager::UpdateAll` adds a frame's time per step). On the cabinet both
are the host's frames. Fixed in `port/patches/src/game/PathManager.cpp.patch`:
a client of a versus race counts lap time only in a step in which the host's
race clock (which it copies from every frame) moved. Afterwards all copies
agree on every kart's time to a frame (0.011 s, 0.013 s and 0.015 s apart at
50 ms with 1 %, 100 ms with 2 % and four copies, 150 ms with 5 % and four
copies). The race itself is unchanged; only the time a client shows and keeps
as its record.

**A copy that leaves.** At 50 ms, 10 ms, 1 %, 40 s into the race:

| what | copies | the others |
|---|---|---|
| a client ends (SIGKILL) | 2 and 4 | link error screen after 3 s, all of them |
| the host ends | 2 and 4 | link error screen after 3 s, all of them |
| a client goes to the title (Esc menu) | 2 | link error screen |
| the host goes to the title | 2 | link error screen |
| a client stands still 8 s (SIGSTOP) | 2 | both get the link error screen when it goes on |
| the host stands still 2 s | 2 | the race goes on, both finish |
| P pause for 20 s on a client (rendering build) | 2 | both get the link error screen |

This is the arcade program's own rule: a connection without data for 180
polls (three seconds at 60 frames) is a link error, and the game stops with
"係員を呼んでください / 通信エラーが発生しました" until TEST. Since section 70
the Esc menu's ways out work on that screen. A pause, or the Esc menu, stands
the whole game still, so in a network game anything longer than three seconds
ends the game for everybody. (P pause for 6 s did not, but the rendering build
ran at 0.3 of real time under the cloud's software rendering, so its three
seconds were ten.)

Not changed, because each changes how a network game is played (for the
owner to choose): the remaining players go on racing when one leaves (the
host drops that cabinet instead of the link error; a lost host would need
another to take over); P and the Esc menu do not stop a network race (the
menu shows over the running game); or the link error screen goes back to the
title by itself after some seconds.

**The entry screen once split two copies.** In one of the first runs (20 ms,
5 ms jitter, 5 % loss) the two copies did not race each other: both were in
the entry screen and connected, but when it closed one took the versus role
and the other went on alone (`PCBComm_ConfirmHostLobby` saw role 0). Cause
and fix: section 74.

## 73. Random input in a linked play (2026-12-30)

`port/tools/fuzz_versus.py` ([fuzz.md](fuzz.md)), 2 to 4 copies on one
computer. For a link with delay and loss see section 72.

**Found: a copy that went to another selection screen left the others in a
race without end.** "Class selection", "Character selection", "Cup / round
selection" and the developers' scene list of the Esc menu keep the link up.
In a race of 4 one copy went to the class selection and stayed there, waiting
for the others; those reached the goal and then waited for it with the clock
at 0. The same from the entry screen: the other cabinet stayed there without
end. In a linked play only "Title" can be chosen now, which ends the link
(`mkgp2pc_nav_can_jump`; `flow=` on the control port is refused in the same
way). It counts from the entry screen to the result.

**Found: leaving the link error screen could crash.** One player leaves for
the title and puts in a coin again; its copy connects to the other one, which
still shows the link error. When that one leaves too, `PCBCheck_ProcessLinks`
finds the new connection being cut and `PCBCheck_ResetLinks` resets the
cabinet's own sending connection, which the link error had taken away (a null
pointer; the console reads low memory there without a stop, and does not get
there, since it waits for the TEST button and starts anew). The function also
closed the sending connection twice and never the receiving one when it took
all links down, so each link error kept a socket. Both are in
`port/patches/src/game/PCBCheck.cpp.patch`; `esc_versus.py` plays it.

| Check | Where | Result |
| --- | --- | --- |
| `fuzz_versus.py`, 2 copies 5 rounds, 3 copies 4 rounds, 4 copies 6 rounds, each with a linked game at the end | Linux, no graphics | all back at the title, no stop |
| the same, 2 copies 2 rounds | Linux, no graphics, sanitizers | the entry screen case of the first fault (seed 51, passes since); no new report |
| the same, 2 copies 5 rounds, 3 and 4 copies 2 rounds each | Windows build under Wine, no graphics | no stop |
| `esc_versus.py` at 4 places, with the new coin in between | Linux, no graphics | the other gets out, the next game links |

Not in it: a real Windows, the graphics build, copies on several computers.

## 74. The entry screen split two copies (2026-12-30)

Section 72 saw it once: two copies in one network entry screen, connected to
each other, and when the screen closed one raced a versus game with one kart
(it was the host) and the other raced alone. `versus_repeat.py` at real speed
with 10 ms, 5 ms jitter and 5 % loss: 1 of 20 games.

How the entry ends (`PCBCheck.cpp`): the cabinet with the lowest number that
is connected both ways runs the sync table (`g_pcbSyncReady`,
`PCBCheck_ProcessLinks`) and sends it to the others with every exchange.
`PCBComm_UpdateSyncPhase1` counts the cabinets at the wait after the entry
screen (scene `FLOW_ENTRY + 1`) and those whose messages say role 1
(`PCBROLE_ENTRY`); when both counts are the same it gives them a group
(role 2 + the first one's number), or role 0, "alone", when it is one.
Each cabinet takes its role from the table in `PCBComm_ConfirmHostLobby`
and moves on. The cabinet that runs the table takes its group at once and
leaves the wait. In its next count it is no longer at the wait, the other
one still is and its messages still say role 1 (it has not seen the group
yet), so the count is one and one: the table now gives the other cabinet
role 0. The other one reads the tables in order, the one with the group
first, and nothing went wrong as long as that one arrived in a frame of its
own. A late or lost datagram holds back the bytes behind it, and they then
come in one batch; `PCBCheck_HandleMessages` copies every table of the batch
over the last, and the cabinet saw only role 0. Over the cabinets' cable
the group comes back within a frame and this does not happen.

Made to happen with `link_conditions.py --entry-only` (stops once all copies
are in the race and says whether they are in one race together) and 120 ms
of jitter with 3 % loss, which brings datagrams in batches: 3 of 6 entries
split, all the same way.

With three or four copies the same count can also make a new group of the
ones still waiting (two of them: role 2 + the first of those two), so a
first version of the fix that only kept them from role 0 still split four
copies into three and one, once in four entries.

Fixed in `port/patches/src/game/PCBCheck.cpp.patch`: the cabinet that runs
the table remembers the group it gave each cabinet and gives that again,
instead of role 0 or a new group, while that cabinet's messages still say
role 1; it forgets once they say anything else. The same for the linked
entry after a race (`PCBComm_UpdateSyncPhase5`). A cabinet that enters alone
gets role 0 as before. After the fix, with 120 ms jitter and 3 % loss: 6 of 6
entries of two copies, 6 of 6 of three, 8 of 8 of four went into one race
together; with the first version also 8 of 8 entries of two copies with 5 ms
and 5 %, and 4 of 4 without delay. `sync_smoke.py` solo, timeout and versus
pass. Linux, no-graphics build.

## 75. The save files under rough treatment (2026-12-30)

`card.bin` and `backup_ram.bin`; what happens in each case is in
[backup_memory.md](backup_memory.md), "What can go wrong".

**Found: killing the game while it writes the card lost the card.** The file
was emptied and then written in place; in 40 of 40 kills during a loop of
writes it was left with 0 bytes. With a full disk the same, and the log still
said "written". Now the new card is written beside it, flushed, and put in
its place.

**Found: two copies of the game with the same card.** Both read it and the
later one wrote over what the first had won. A card in use is locked now.

**Found: a backup memory that could not be read was taken for a missing one**
and a new one was written over it; a read-only file was replaced; a second
damaged file replaced the first `.broken`; a write that failed was not tried
again. `mkgp2-pc.ini` was written in place like the card and now is not.

| Check | Where | Result |
| --- | --- | --- |
| `save_check.py` (30 checks, 80 kills) | Linux | pass; 16 of them fail with the code before |
| `save_check.py --wine` (29 checks, 50 kills) | Windows code under Wine | pass |
| card, records and test menu settings made by the build of 22 December (e83af8e2: a card bought and played, six settings changed in the test menu) | Linux, no graphics | read by this build byte for byte; the play goes on, play count and coins go up |
| a race with a read-only card and backup | Linux, no graphics | both unchanged; the result screen waits, TEST gets out |
| short card, random bytes as a card | Linux, no graphics | not accepted, race without it, a new card keeps the old file |
| two games at once, one card file | Linux, no graphics | the second does not get it and buys its own |
| the notice in the window's title | Linux, graphics | shown |

Not in it: a real Windows.

## 76. High-resolution textures handed to the GPU in the race (2026-12-30)

Asked for: with the high-resolution textures on (the user plays with them,
course textures at four times), no frame of a race should be long because
a texture is seen for the first time. Measured in the cloud (Linux, 32-bit
graphics build, lavapipe, so GPU memory is in the process and the times
are those of a software renderer): a pack made with the built-in filter,
`--models --scale-courses 4` (2.6 GB, 8,942 textures, the same size as the
user's AI pack), GP cup 5 round 5 with `sanitize_play.py`, the time of
`aurora_end_frame` written for every frame.

| | longest end of frame | frames over 16 ms in the race | GPU upload in the race (start / running) | peak resident memory |
|---|---|---|---|---|
| hires off | 6 ms | 0 | 11 / 13 MB | 1.60 GB |
| hires on, before | 708 ms | 27 (6 in the first 2 s) | 176 / 162 MB | 2.39 GB |
| hires on, loading ahead | under 16 ms | 0 | 13 / 2 MB | 2.41 GB |

Where the time went: all of it in Aurora's `gx::texture::end_frame`, which
hands pictures its worker threads have read and converted
(`texture_replacement::process_streaming`) to the GPU, up to 12 MB a frame;
reading the fifo took nothing. So the work was already off the game thread
and already cut into pieces; what was left is the hand-over itself, in the
race, where the course's textures are first drawn (3 to 20 MB a frame;
time not in proportion to size: 64 KB once took 35 ms). Cutting it finer is
not possible from outside Aurora (one 2048 x 2048 picture with its levels
is 21 MB, more than a frame's 12), so the hand-over is moved before the
race instead.

How (hires_textures.md "Loading ahead"): `mkgp2-hires` writes
`sources.txt`, every disc file with the textures it holds (13,752 lines;
`--index-only` makes it alone in 2 s). `DVDFastOpen` tells the graphics
side every file opened; in the next frame Aurora is asked for all its
textures (`find_source_replacement`, which queues the file reads on its
threads). Outside a race and in a race's first 120 frames the game is then
held between two frames until Aurora has nothing left to load
(`texture_stats().pendingLoads`), making frames that show the last picture
again. A first try handed the pictures over between frames and crashed:
Aurora records an upload into the current frame (`queue_texture_upload_data`
needs a frame), so the hold makes frames.

In the race above: holds of 0.01 to 0.13 s at each loading (the course:
375 textures, 0.06 s, 7 frames; the next race's 552 + 270 textures 1.2 s),
then 2 MB handed over in the running race, once, near the goal (a file
opened then). Peak memory is the same. Not measured: Windows and D3D12,
where the hand-over costs differently and the holds may be longer or
shorter; whether the GPU's memory suffices when the courses add up (Aurora
keeps replacements up to 4 GB, as before).

Later the same day: a folder without `sources.txt` gets it without the
user typing anything. The game starts `mkgp2-hires --index-only` next to
itself in the background when hires is on and the file is missing or of
an older format, and reads it once it is there (checked every 60 frames).
Tried on Linux with the file removed: made and read before the first file
with high-resolution textures was opened (retrace 608), then everything as
above.

Lane 1 pointed out (reading the diff) that the hold also stops the link:
linked copies give up on one that sends nothing for 180 polls, 3 s
(section 72), and a hold may last up to 20 s. In a linked play
(`mkgp2pc_netlink_enabled`) the hold now ends after 1 s.

2026-12-31: not even that. 180 polls are 3 s only at 60 frames a second;
at full speed (F10, or `MKGP2PC_FAST` in the cloud) they pass in a
fraction of that. In a linked play there is now no hold at all. A linked
race at real speed with the high-resolution textures still handed over
0 KB of textures while running (section 84): the textures asked for when
the course's files are opened come over during the loading frames.

## 77. A single press in the network entry screen got lost (2026-12-30)

What else besides the entry's roles (section 74) the link hands over in a
way that a batch of late datagrams can spoil, read in `PCBCheck.cpp`. The
connections deliver every message, in order (`netlink.c`); what
`PCBCheck_HandleMessages` does with a batch is to copy each message over
the one before, so only values that are a state survive it unharmed:

- the host's snapshot (`PCBMSG_HOST_SNAPSHOT`, `PcbSyncSnapshot`): the
  scene everybody waits at, the class, course and reverse votes, the random
  seed, the common item, start positions, the two random characters,
  `start.ready` and the music phase. Each is set and then kept until the
  next screen or race (`ready` goes 0 at the load of a race and 1 once the
  start voice is over; the snapshot is cleared when the menu flow starts),
  so the newest one carries all of them. Course vote, item choice, results
  and the next race wait for the scene in it, and that is a state too.
- the sync table (`PCBMSG_SYNC_TABLE`): targets, roles and timers, states
  (the roles were section 74).
- race frames (`PCBMSG_RACE_FRAME`) go into a ring and are all used; the
  display blocks and cards go to places of their own.
- the four header bytes of every cabinet's broadcast (`PCBMSG_BROADCAST`):
  states, but for two bits that are set for one broadcast only and cleared
  once it is sent (`PCBComm_Process`): `entryPressed`, the button in the
  entry screen (`PCBComm_SetEntryPressed`), and `creditChanged`, a coin
  that did not start a play. The cabinet that runs the sync table takes
  them in `TakeTimerEvents`: a press cuts the shared entry timer to whole
  seconds and a coin starts it again. When the broadcast with the bit and
  a later one without it came in one batch, the bit was gone.

On the cabinets' cable that cost at most a fraction of a second of timer.
On the PC a network game's entry screen stays open until somebody presses
the button (`linkflow.c`, the press arrives there as that cut of the
timer), so a press on any other cabinet than the one with the table did
nothing when it came in a batch: the player had to press again.

Made to happen with `link_conditions.py --press-once 2` (only copy 2
presses, once, and it says whether the entry screen closed) at 100 ms,
120 ms jitter and 3 % loss: on main the screen stayed open in
6 of 10 entries; in the other four copy 2 itself ran the table (once) or
the press came in a frame of its own.

Fixed in `port/patches/src/game/PCBCheck.cpp.patch`:
`PCBCheck_HandleMessages` keeps the two bits of every broadcast of a batch,
so the cabinet that runs the table sees them once, as it does when one
broadcast comes per frame. After the fix: 10 of 10 entries closed with the
one press. The coin bit is kept the same way; no test puts a coin in
during the entry. Linux, no-graphics build.

## 78. Room play through the launcher's network versus never met (2026-12-30)

The room (`MKGP2PC_LINK_ROOM`, internet_play.md) had been checked with the
link on from boot (`MKGP2PC_LINK_MODE=arcade`). Through the launcher a
player picks network versus at the title (`MKGP2PC_LINK_MODE=network`,
`linkflow.c`), and the link sleeps until then. Two copies behind the test
rig's two routers (`port/server/rendezvous/test/net.sh`, local STUN and
rendezvous server), each with a coin and the button:

- at boot the server gave them cabinets 1 and 2 (`mkgp2pc_boot_cabinet`);
- with the link asleep the copies stopped asking, and the server dropped
  them after 15 s;
- at the choice `mkgp2pc_linkflow_begin` took the lowest number it did not
  hear. Behind routers nobody is heard before the link is on, so both took
  1. The second one's server answer was "cabinet number 1 is another
  player's", nobody learned where the other was, and each raced alone. On
  one PC or one LAN the announcements are heard first, so it worked there.

Fixed in `linkflow.c`: with a room the choice asks the server for a number
again (`mkgp2pc_meet_boot_id`, the one it gave at boot if still free;
waits like the boot's request, five seconds at most, twice, when the server
does not answer). After the fix, same rig: numbers 1 and 2 and one race of
two karts, also with 50 ms, 60 ms jitter and 3 % loss on both, and with the
second player starting 50 s after the first was in the entry screen.
Before the fix: 2 of 2 tries raced alone. Linux, no-graphics build.

## 79. Why nobody comes: a line in the network entry screen (2026-12-30)

With a room, a wrong room name, a room server that does not answer, a full
room or players who cannot reach each other all looked the same in the
game: the entry screen with one participant, and after the button a race
alone; the reason was only in the log (`link: room: ...`). Tried behind
the test rig's routers (section 78) and on one PC: nothing hung, each copy
raced alone after its button. On one PC or LAN two copies with different
room names still meet, by the LAN announcements (internet_play.md).

The network entry screen now says why, in the game's 16 pixel font above
the button hint (`lobby_room_line` in `linkflow.c`, from
`mkgp2pc_meet_state` in `netmeet.c`):

| state | line (Japanese / English) |
|---|---|
| no answer from the room server | へやに つながりません / NO ANSWER FROM THE ROOM SERVER |
| no answer from the STUN server (after 10 s) | STUNに つながりません / NO ANSWER FROM THE STUN SERVER |
| the server says the room has four players | へやは満員です / THE ROOM IS FULL |
| the server refuses otherwise | へやに入れません / THE ROOM SERVER REFUSED THIS PLAYER |
| nobody else in the room | このへやには ほかの人がいません / NOBODY ELSE IN THIS ROOM |
| others in the room, none heard | へやの ほかの人に つながりません / CANNOT REACH THE OTHERS IN THE ROOM |

Nothing is shown without a room, or once someone is heard. The 16 pixel
font draws the long vowel mark as a dash ("サ-バ-"), so the lines do
without it. Seen in the rendering build (one copy, local servers): the
"nobody else" line, and "へやに つながりません" after the server was
stopped. Pictures are kept out of the repository. Linux only.

## 80. Copies of other builds or disc images linked without a word (2026-12-30)

Nothing checked that two linked copies run the same program or the same
disc image: the announcement (`MKGP2PC1` and the game address) and the
game's own messages are the same in every build. A copy of an older build
linked with a newer one and raced; what the port changes around the game
(census sections 72, 74, 77, 78 alone this week) could then go apart
without anybody seeing why. The operator settings (test menu) are not part
of this: the game expects each cabinet to have its own, sends the ones
that matter to the others in its broadcast header (VS bonus, card, camera)
and uses the rest only for itself (steering power, region texts, sound).

Now (`netlink.c`): after every announcement a copy sends a version
datagram, `MKGP2PCV`, its game address, its build (the commit it was built
from, 12 hex digits; `link_census.py` reads it from `.git` without the git
program, because the build container may have none, and writes
`build_id.c`; `MKGP2PC_BUILD_ID` overrides it, `unknown` without either)
and an FNV-1a hash of the disc image's file table (every file's place and
size). A difference is logged once per cabinet (`link: cabinet 2 runs
another build (otherbuild1; this one 940932c43959)`, `... has another disc
image`), and a cabinet heard for 5 s without any version datagram is an
older build (`... says nothing of its build: an older one`). The network
entry screen shows it in the line of section 79: 相手と プログラムの版が違います /
ANOTHER PLAYER RUNS ANOTHER BUILD, or 相手と ディスクが違います / ANOTHER
PLAYER HAS ANOTHER DISC IMAGE. The link is still made: whether copies of
different builds should refuse each other is the players' call. A build
`unknown` on either side is not compared. Older builds drop the new
datagram (`not understood` in the traffic line) and are unchanged.

Checked with two no-graphics copies in one room on one PC: this build with
itself, nothing said; with a copy built with `MKGP2PC_BUILD_ID=otherbuild1`,
both logged the other's build; with the build before this change, the new
copy logged "an older one". All three linked and raced. Not tried: two
different disc images. Linux only.

## 81. How late the item button is over the network (2026-12-30)

A client drives its own kart (`netlink.c`, wheel and pedals act within a
frame), but its buttons still go to the host and come back in the host's
race frame before the kart uses them: the host decides which item a kart
holds. `MKGP2PC_LINK_PROBE` now also logs, per second, how long a newly
pressed button took to show up in this cabinet's entry of the race frame
it steps with (`probe: a button press comes back after N ms`), and
`link_conditions.py --items S` presses the item button on every copy
every S seconds of the race and prints the mean and worst per copy.

One race each, two copies (four in the last row), with `--items 2`:

| round trip, jitter, loss | host | client |
|---|---|---|
| 0 | 17 ms (worst 19) | 83 ms (worst 84) |
| 50 ms, 10 ms, 1 % | 17 ms | 163 ms (worst 184) |
| 100 ms, 20 ms, 2 % | 17 ms | 225 ms (worst 250) |
| 150 ms, 30 ms, 3 % | 17 ms | 290 ms (worst 301) |
| 100 ms, 20 ms, 2 %, four copies | 17 ms | 215, 222, 227 ms (worst 249) |

So a client's item button is late by the round trip plus about 80 ms:
the frames the client keeps in hand behind the host so that its race does
not stand still when a frame is late. Making it shorter would change how
the race runs (the client would step ahead of the host's word on items),
so it is left as it is and reported. All races ran at full speed and the
copies agreed on ranks and laps. Linux, no-graphics build.

## 82. A relayed player could not come back for the next game (2026-12-31)

Two to four players in different homes, set up as the launcher sets up
network versus with a room name, some behind symmetric routers and so
going through the TURN relay (PR 178), some connected directly. The new
`port/server/rendezvous/test/homes.py` plays games in a row in the rig
(`HOMES=4 net.sh`, which now builds up to four homes): a coin, the entry
screen, the race on the automatic driver, the results, the attract loop,
and again.

The first game always linked. In the second, every relayed copy stayed
out: three copies held 2, 1 and 2 karts, four copies 2, 1, 2 and 1. When
the link goes off after a game, the relay client forgets its allocation
(`mkgp2pc_relay_reset`); the next game asks for a new one from the same
port, and the TURN server answers 437 (allocation mismatch), since the
old one is still there. The client then deletes the old one (Refresh with
lifetime 0) and asks again at once. coturn keeps the address pair taken
for a moment after the delete and answers 437 again, and every delete
starts that over: the copy sent an Allocate and a Refresh every frame
(about 60 of each a second) until it was closed, and never got an
address.

`netrelay.c` now waits after such a delete before the next Allocate, 2 s
and then twice as long each time up to 32 s, and logs `relay: an earlier
allocation of this cabinet was in the way; asking again in N s`. In the
rig the second Allocate, 2 s later, is answered.

| players | routers | before | after |
|---|---|---|---|
| 3 | 2 symmetric (relay), 1 and 3 keep ports | game 1 linked, game 2 not | 3 of 3 games linked and finished |
| 4 | 2 and 4 symmetric (relay), 1 and 3 keep ports | game 1 linked, game 2 not | with 80 ms round trip, 40 ms jitter, 2 % loss: 2 of 2 games linked and finished |

Not changed: the rendezvous Worker (it only hands out the relay; PR 211's
second number request needs nothing new from it either: a copy of today's
build and the Worker deployed on 2026-11-12, run as `src/local.js` from
that commit, got numbers 1 and 2 and raced together). Linux, no-graphics
build, coturn as the relay; Cloudflare's relay not tried.

## 83. Playing on and on (2026-12-31)

`port/tools/soak.py` plays races, versus, card, test menu and ways back to
the title in one running copy, or two linked ones, and asks after each what
the process uses (`usage` on the control port). Runs and numbers:
[soak.md](soak.md). Without hires nothing grows. Two faults, both fixed:

- With hires on, course after course filled the 4 GB address space and
  crashed at the 17th course (Linux). The replacement textures are now given
  up outside a race when less than 1200 MB is left.
- After the test menu was left for the title through the port's menu, the
  link's buffers were gone, and the next network game never got past the
  entry screen (`FlowDispatcher.cpp.patch`). Each time before, never after:
  6 of 6 entries with `soak.py --what join`, 7 of 7 with another script.

A card that cannot be written ends on the game's own error screen, E52
([backup_memory.md](backup_memory.md)); nothing to change.

Checked on Linux and under Wine only, not on real Windows.

## 84. Pipelines of linked versus on every course (2026-12-31)

Section 67 collected versus with the default course only: the course
select took the first slot each time. `sync_smoke.py --course N[r]` now
races slot N (0 to 15, two to a cup, short then long) of the versus course
select, `r` for reversed. In a linked game each cabinet votes for the slot
under its cursor and the host takes the most votes
(`PCBComm_ComputeSyncState`, `info.course.track` = `g_courseSelection`), so
writing the GP choice (`g_cupId` and so on, as `sanitize_play.py` does) does
nothing: the host's snapshot sets the course at the end of `FLOW_BT_PLEASE`.
The tool instead writes the cursor (`selection`, +0x08) and the reverse flag
(+0x1C) of each copy's `clFlowCourse` (`g_flowDispatcher` +0x08, `clFlow`
+0x08) while it is still selecting (`state` +0x0C is 1), presses nothing
until every copy's cursor is set, and the next press decides. Checked with
`MKGP2PC_TRACE_DVD=1`: the slots load YI, MR, DN, DK, WC, WA, PC, KP and RB
files as chosen.

Two more fixes to the tool: a race met before any copy was past the entry
screen is the attract loop's demonstration race and does not count, and no
press goes to a copy that is on the entry screen before the others have
reached it.

All 32 races (Linux, graphics build, MKGP2PC_FAST, two copies, each with
the 1,193-row list of section 67) went to the goal and back to the attract
loop; 5 of them needed a second try because the two copies did not meet in
the entry screen (copies out of step at full speed; the newest main, with
section 83's link change, met every time without hires). New pipelines in
the running race: 0 to 16 a copy. Merged with the shipped list: 1,201 ->
1,267 rows.

With the high-resolution textures on, at full speed the copies met in the
entry screen in only 1 of 7 tries (with or without `sources.txt`): the
copies get out of step. At real speed (`--realtime`) they met, and the
versus race handed over 0 KB of textures while running, with a build that
does not hold at all while linked (section 76), because a file's textures are asked for when it is opened and come
over during the loading frames.


## 85. Frame pacing and input latency (2026-12-31)

How one frame's time is decided at normal speed, and how many frames lie
between a wheel, pedal or button change and the picture that shows it.
Code: `frame_limit`, `pace_note`, `display_check` and `VIWaitForRetrace`
in port/gfx/video_aurora.c. Checked on Linux only (Xvfb, software
renderer); what only a real display shows is in next_pc_build.md.

**The beat.** The game advances once per call of `VIWaitForRetrace`.
`frame_limit` sleeps to a deadline that moves on by 1001/60 ms each frame
(59.94 Hz, the cabinet's video rate), counted on `SDL_GetTicksNS` (the
performance counter on Windows). It used `SDL_DelayNS`, which on Windows is
a high-resolution waitable timer where Windows 10 1803 or later has one and
otherwise a wait in whole milliseconds; it now uses `SDL_DelayPrecise`
(sleeps of 1 ms, then waits out the rest), so the frame no longer starts up
to a timer tick late. A frame late by less than a period is made up by the
next one, as before. A frame late by more than a period used to be followed
by up to four frames started at once (the deadline was reset only after 4
periods); the display shows only the last of such a burst, so frames went
missing. PR 221 gave up whole missed periods instead, as the cabinet's
retraces that pass while a frame is still being made; that slowed linked
games down, and section 87 replaces it: up to 4 periods are made up, each
frame half a period after the one before. Full speed (F10/Tab), `MKGP2PC_NOLIMIT` and the boot
fast-forward do not sleep, as before.

**The display.** Aurora's `vsync` is false (the AuroraConfig is zeroed), so
`select_present_mode` takes mailbox, else immediate: each display refresh
shows the newest finished frame, and nothing waits for the display. The
game's 59.94 frames on a display of another rate therefore give:

| display | what is seen |
|---|---|
| 60.00 Hz | one frame shows twice every 1 / 0.06 = 16.7 s; while frames finish close to a refresh (some 100 frames around each of those moments), timing noise can make a frame show twice and the next not at all |
| 59.94 Hz | in step; but if the phase settles close to a refresh, the noise above can last much longer |
| 120 Hz | each frame shows for 2 refreshes, and one for 3 about every 8 s |
| 144 Hz | frames show for 2 or 3 refreshes in turn (uneven by nature, as on any 60 Hz game) |
| 50 Hz | about 10 frames a second are never shown |

The program cannot see these repeats (the present does not wait), so the
log names the case: `pace: display 60.000 Hz (name), game 59.940 Hz,
presented without waiting for the display: one frame shows twice about
every 16.7 s, ...`, two seconds in and when the window's display or its
mode changes. `MKGP2PC_VSYNC=1` presents in step with the display instead
(fifo): no frame is left out or torn, a frame that comes early waits for
the next refresh. The game keeps its own clock either way; letting the
display drive the game (60.00 instead of 59.94 frames a second) would also
remove the 16.7 s repeat but changes the game's speed by 0.1 % and the
pace between linked cabinets, and with only two frame slots in Aurora and
the display's queue a game a hair faster than the display would pile up
frames and latency; it is not done.

**Sound.** The audio device pulls `sndPCRender` on its own thread (port/gfx/audio_musyx.c):
the synthesizer runs on the sound card's clock, the game on the performance
counter, as on the cabinet, where the DSP runs on the audio interface's
clock and the game on video retraces. Nothing sits between the two that
could fill or run dry: sounds start at the frame that starts them, and the
music streams are refilled from the synthesizer's own play position
(clStream::updateAll). The two clocks differ by parts per million, so no
correction is needed; `MKGP2PC_AUDIO_DUMP` (frame-locked) is the exception
and is for tests only.

**Input to picture, per stage** (frame k is the time between two returns of
`VIWaitForRetrace`):

1. Window events (keys, controller axes and buttons): `pump_events` in
   `VIWaitForRetrace`. It ran before the sleep only, so a change that came
   during the sleep waited a whole frame, and every input was as old as
   the sleep when the game read it (on a fast PC most of the 16.7 ms).
   Now the events are read once more after the sleep, just before
   `keyboard_tick` writes the JVS state. Saves the length of the sleep on
   every input. The cabinet's I/O board likewise samples when the game asks.
2. Frame k, `Frame_UpdatePerFrameState` -> `AcLib_Update` -> `AmJvs_Update`:
   the JVS request is answered from that state (jvs_si.c), and the answer
   comes back with the next transfer, as the baseboard does and as
   jvsio.c expects (it matches each frame's packets against the requests
   of the frame before). One frame, the same as the cabinet's.
3. Frame k+1: the answer is decoded (`JvsTx_OnTransferDone`), read
   (`JvsInput_Poll`, `InputManager::TickAndDispatch`), and the game logic
   and drawing of frame k+1 use it. The keyboard's wheel turns 0x0C00 a
   frame toward the side held (full lock in 7 frames); the first
   step comes in this frame.
4. End of frame k+1: `aurora_end_frame` hands the frame to Aurora's
   rendering thread, which submits it and presents; the display shows it at
   its next refresh (mailbox). The cabinet copies to the XFB and shows it
   from the next retrace. Aurora has two frame slots; the game waits for
   one only when the GPU is behind (`begin` in the spike log).

So a change reaches the game logic one frame after it is read, like on the
cabinet, and the picture at the next display refresh after that frame;
the stage that was longer than the cabinet's (1) is shortened. The game's
logic and the link are unchanged: the inputs are still applied at the same
point of each frame, and the recorded input script (`rec`) keeps its
retrace numbers.

**The log.** `pace:` lines count the frames whose start is more than 2 ms
off the 16.68 ms beat, at normal speed, with the longest and shortest
frame and the sleeps more than 1 ms late: one line per race (from its
121st frame on; the course loading is left out) and one for the time
outside races, written on the way back to the title. Frames of a pause,
a dump or the menu are not counted. Linux, software renderer: outside
races 2 of 603 frames off (the start-up frame of 1.1 s and the one after);
in the attract race 1,814 of 2,826, because the software renderer needs
20 to 55 ms for a race frame (`begin` waits); on the PC the race line
should read near 0.

## 86. Random numbers drawn in another order by call arguments (2026-12-31)

The lockstep check (`dol_check.py`, plays added for the challenge games,
every item and every course) put the stars of the star item, the sparks of a
hit and the electric sparks of a kart elsewhere than `main.dol` did, with
the x and z of each offset swapped. MWCC works out a call's arguments from
the last to the first, clang from the first: in `Vec3_Set(&v, Rand(..),
Rand(..), Rand(..))` the console draws z first. `port/tools/arg_effect_census.py`
(libclang) found six such calls in the game, all with random numbers, and no
call or operator where one argument changes a variable another one reads.
Five are now written with the later arguments in locals first in the game's
source (byte-identical; mkgp2-decomp 40cec5ca01), the sixth
(`DrawEffectBurstFx.cpp`'s course smoke) is a port patch because the same
form moves a constant in MWCC's `.sdata2`. [`float_math.md`](float_math.md),
"Order of call arguments".

## 87. Making up late frames in linked games; a faster frame (2026-12-31)

**Late frames and the link.** Section 85 (PR 221) made a frame late by more
than a period give up the missed periods instead of starting up to 4 frames
at once. In a linked game the copy that falls behind holds the others back,
so this was measured with `link_conditions.py` on the no-graphics build,
whose real-time pace (`MKGP2PC_HZ=60`) now takes the same rules
(`MKGP2PC_HZ_CATCHUP=gfx|221|old`, port/nogfx/video_min.c). The graphics
build cannot be used for this in the cloud: its software renderer runs a
race at 0.4 of real time.

| stop of one copy (SIGSTOP) | 221: give up | old: up to 4 at once | now: up to 4, spread |
|---|---|---|---|
| once, 0.1 / 0.5 s, client, 2 and 4 copies | 1.00, agree | 1.00, agree | 1.00, agree (0.5 s, 4 copies) |
| once, 0.3 s, host, 2 and 4 copies | 1.00, agree | 1.00, agree | |
| 60 ms every 1.5 s, client, 2 copies | 0.97, 0.97 | 1.00, 1.00, 1.00 | 1.00 |
| 60 ms every 1.5 s, host, 2 copies | | 0.98 | 0.97, 0.98 |

(race clock of the copies in s/s; "agree": ranks and laps the same in
every copy, race times within 0.015 s.) A single stop costs nothing either
way, but short stops that repeat, as a busy PC makes them, cost a linked
race 3 % of its speed when the lost periods are given up: every copy waits
for the one that lost them. So late frames are made up again, up to 4
periods (beyond that, a loading screen, the rest is given up), but not at
once: each frame of the catching up starts half a period after the one
before, so the game runs at twice its pace for a few frames instead of
jumping. Stops of the host slow the race with the old rule as well (the
host's clock is the race's); that is not changed.

**Where a frame's time goes.** perf on the game's thread (graphics build,
attract race, no frame limit, Linux): leaving out the waits for the
software renderer, the console-exact floating point (port/compat/gekko_math.c
and the game's fused operations) took about 17 % of the thread, the
sysdolphin library 18 %, the game and the rest of the port 28 %, the C
library 17 % (copies, locks), the GX calls 10 %, Aurora 3 %. The three
largest single functions were `mkgp2pc_fmadd` (the game's fused double
operations: Dekker's product and a sum rounded to odd, about 30 operations),
`PSMTXConcat` and `mkgp2pc_fmaddf`. They now use the processor's FMA
instruction when it has one (float_math.md): the same bits by IEEE 754.
Checked: `gekko_math_check.py` against the console's code (0 of 20000
differ for every function, with and without `MKGP2PC_SOFT_FMA`), 10^8
random operands each against the emulation, and 2.8 x 10^8 operands of the
game itself (two attract races, both ways computed and compared) with no
difference. The pictures cannot differ when every value is the same; a
comparison of dumps was not usable because runs at full speed are not
frame-exact between themselves. Effect, no-graphics build, 6000 frames of
the attract loop at full speed: 4.9 and 5.1 s of CPU against 5.6 and 5.4 s
(about 8 % less for the whole process).

## 88. Broken and foreign datagrams on the receiving side (2026-12-31)

Over the internet a datagram can come from anybody, and the other cabinet
can be a broken or a foreign program. What the receiving side was given, all
of it with the sanitizer build ([sanitize.md](sanitize.md)), only against
copies, the rendezvous server and relays on this machine:

- `port/tools/link_garble.py`: two copies in network versus that reach each
  other through a port of the script, which spoils a share of the datagrams
  on the way: bytes flipped, numbers set to 0, -1, the ends of their type,
  fields of the game's messages set just out of their range (cabinet,
  course, class, character, item, roulette slot, lap, rank, position,
  voice, the display block's index, floats to NaN and huge numbers), the
  messages' lengths broken, the 32-byte header's fields changed, datagrams
  cut short or made longer, held back, sent twice, and datagrams of its own
  (announcements, version datagrams, STUN answers, relay frames, random
  bytes), also from 127.0.0.2, an address the copies were never told about.
  Games in a row on the automatic driver; reports a run with nothing
  spoilt also has are listed in `port/tools/link_garble_known.txt`.
- `port/server/rendezvous/test/stranger.py` (in the `HOMES=3 net.sh` rig):
  one copy in a room alone on its public address, and from a third home
  that is not in the room every kind of datagram for every cabinet:
  announcements, version datagrams, stream datagrams of each kind, STUN
  answers, relay channel frames, random bytes.
- `src/local.js` (the rendezvous server run here, not the Worker) with
  3,000 broken requests.

Found and changed:

| what | before | now |
|---|---|---|
| a message whose length is less than its 4-byte header | the reader took the same message again every frame: the link hung until it timed out | `TCPConn` (PcbConn.cpp patch) cuts the connection, as one that went silent; the game resets the link as on any loss |
| a length larger than the receive buffer, or a backlog that fills it | `PollRecvComplete` wrote the empty header after the bytes 4 bytes past the end of the buffer (ASan: use-after-poison, seeds 1 and 2) | a receive leaves those 4 bytes free; such a length cuts the connection |
| a message of a known kind with another length than the game sends | taken anyway: the copies below take `sizeof` bytes whatever came | left out, logged |
| a display block (message 3) with an index outside the 32 KB display context | copied there | left out, logged |
| the host's snapshot with a voice number out of the 642 clips | read past `g_voiceClipTable` and crashed in `DVDConvertPathToEntrynum` (seed 3) | numbers the game uses as indexes or keeps in a range (class, item, voice, start positions, random characters; NaN or huge floats in inputs, positions, timers) are checked: a message with one out of range is left out, logged |
| a race frame with a roulette slot out of the 10 | `ItemSelect::Update` read `slots[23039]` (seed 8) | `ItemSelect` takes the host's slot and result only within `slots[10]` (ItemSelect.cpp patch). Not checked in the message: in the entries of some karts the game itself sends other bytes there (0x1DA5 and the like, four copies) |
| the cabinet's course, class or character out of range | counted into `votes[16]`, `votes[3]`, `used[13]` past their end | not counted; checked where counted, since a cabinet that has not chosen yet sends course 127 |
| a broadcast that gives another role, so that there are 3 CPU karts | `randomCharacter[2]` read past the array (the console read the next byte of the snapshot) | the same byte read as a byte; `RaceSlot_InitSlot` refuses characters out of range as before |
| with `MKGP2PC_LINK_PEERS`, a stream datagram from another address naming that cabinet | taken in | dropped and counted as not understood (in a room, `mkgp2pc_meet_allows` already kept them out) |

The log line is `link: cabinet N sent a message of type T, L bytes, with
<what>: left out` (or `connection cut`), the first three times and then at
powers of two. The values the checks allow come from what the game sends:
`link_garble.py --rate 0 --values` printed every field of three linked games;
none of them is outside. With 2 and with 4 copies over 60 ms round trip,
20 ms jitter and 2 % loss, the item button pressed every 3 s
(`link_conditions.py --items 3`), no message was left out and the copies
agreed on ranks, laps and times (to 0.016 s). A first check of the
roulette slot in the message did leave out race frames with 4 copies; it
is in `ItemSelect` now (table).

Results (Linux, sanitizer build, two copies):
| seed, modes, rate | build | games | what came out |
|---|---|---|---|
| 1, 2: all, 2 % | before | a few | use-after-poison in `PollRecvComplete` (the 4 bytes past the buffer) |
| 3: field, 5 % | before | 3 | the voice number (crash), NaN and huge floats into ints (kart movement, sines, terrain, sound, drawing) |
| 8: all, 0.3 % | with the checks | 5 | `slots[23039]` in `ItemSelect::Update` |
| 9: all, 0.5 % | with the checks | 10 | `randomCharacter[2]` |
| 10: field, frame, value, 1 % | with the checks | 45, each ending on the link error screen | nothing |
| 11: field, 0.3 % | with the checks | 4, all raced to the end, 313 datagrams spoilt | only the game's own `HitMessageOverlay.cpp:249` (sanitize.md) |
| 12: all, 0.5 % | with the checks | 17, 983 datagrams spoilt | nothing |
| 13: field, 0.3 % | final | 5, all raced to the end, 297 datagrams spoilt | nothing |

Not found: no crash and nothing taken in from outside the room (stranger.py:
920 datagrams, 880 counted as not understood, the 40 STUN answers ignored by
their transaction id); the rendezvous server gave no answer with lines it
should not have, refused names and addresses with line breaks, and kept a
room at 4. To note, not changed: a member reports its own address to the
server, so it could name somebody else's; the Worker is not changed here.

A stream that breaks (a length one more or less, a header changed) ends in
the link error screen, as a cable pulled out does: the game has no way to
find the next message again. That is on purpose: TCP-like streams over UDP
are not spoilt on the way by the internet (UDP's checksum), only by a broken
or hostile sender.

## 89. Where the drawing build's CPU time goes; start-up time (2026-12-31)

Measured on the cloud Linux machine only (Xvfb, Mesa llvmpipe: the "GPU" is
four more CPU threads there, left out below).

**Same frame every run.** At full speed (`MKGP2PC_NOLIMIT=1`) the game's
memory is the same from run to run: dumps of the 48 MB of main memory at
retraces 1800 to 4100 differed in one word only (0x80858fe0), with and
without the FMA of census 87. What differed between runs was only which
frame got drawn when frames are skipped (`MKGP2PC_FAST`). Without skipping,
the picture of a retrace is the same every run: `port/tools/frame_shots.py`
pauses the game at given retraces through the control port (`MKGP2PC_SCRIPT`
"N pause"), reads the screen from Xvfb's `-fbdir` file and compares two
folders pixel by pixel. Two runs of one build: 0 pixels differ in all five
frames (300 to 3600, title, attract race). Linux readback of the picture
(`shot`, F9's frame.png) does not work: Aurora logs "Asynchronous readback is
unavailable without core WebGPU features" on OpenGL ES, hence the screen file.

**CPU time per thread**, attract race, retraces 1700 to 2900 (1200 frames),
from /proc between two pauses:

| thread | ms per frame |
|---|---|
| llvmpipe (software GPU, 4 threads) | 41 |
| Aurora render worker (Dawn's OpenGL backend and the Mesa driver it calls) | 9.6 |
| game threads ("Main thread": the game and its OS threads) | 3.5 |
| Aurora FIFO (GX command stream to draws) | 2.0 |

perf (`-t` per thread): of the render worker's time 19 % is in libgallium and
10 % in llvmpipe's generated code, 28 % in the kernel (waits on llvmpipe),
about 9 % in Dawn and Aurora. About half of the game thread's time is the
kernel: Aurora's `wait_for_gpu_progress` polling with nanosleep for the
software GPU, and futex wakes of the FIFO thread at each display list
(`fifo::publish`). The game's own work is spread thin: HSD 9 %, float and
matrix code 8 %, GX calls 7 %, imgui 1 %. Not one function stands out.

**The largest single item: textures hashed again every frame.** Counted with
a temporary counter in Aurora: in the race 2.6 MB of texture data (about 100
textures) are hashed per frame, and all of them are found unchanged (content
cache hits, about 25 uploads in 300 frames). Cause: the game calls
GXInvalidateTexAll every frame (BootDispatcher's PostDrawOverlay and
HSD_ShadowEndRender), the GX layer (gx_shim.cpp) then raises every texture's
data version, and Aurora hashes each texture again at its next use. That
costs about 0.3 ms of the FIFO thread's 2 ms (XXH3 is 20 % of its samples).
Left as it is: to skip the hash safely the port would have to know every
write to texture memory (file reads, decompression, palette and camera
writes, the game's cache flushes); a write it missed would show an old
picture. Palettes (GXLoadTlut makes a new Aurora object each time) were
tried as well: keeping them changed nothing, the attract and race scenes
load no palettes.

**Start-up**, second start (caches warm), shipped pipeline list next to the
program:

| from | to | time |
|---|---|---|
| start | pipeline list merged into the user's list (Aurora) | 0.4 s |
| | `shaders: N pipelines prepared before the game` | 3.3 s (8.2 s on the first start) |
| game starts | StrPcb constructor | 1.0 s, busy loop |
| | NOTICE screen with its 10 s countdown | 10 s |
| | title | 14.9 s in all |

The drive board's constructor (StrPcbDevice.cpp) waits one second after
opening the board's serial port. The PC's stand-in board
(port/platform/triforce/drive_board.c) only answers packets the game sends,
and none has been sent then, so the patch
`port/patches/src/game/StrPcbDevice.cpp.patch` leaves the wait out: the
title comes 1.0 s sooner (audio starts 0.04 s after the first frame instead
of 1.04 s). frame_shots at retraces 60 (NOTICE), 300, 700 (logo), 1500,
2400, 3600 (attract race): 0 pixels differ from the build without it. The
NOTICE and its countdown are what the cabinet shows and stay. The shader
preparation is Aurora's and Dawn's work (on OpenGL its cache does not keep
the compiled programs); on Windows the `shaders:` line of gfx.log tells how
long it takes there.

**Loading a course** (GP from the title at normal speed, menu presses through
the control port): the menus run on the 16.68 ms beat; from the last menu
to the race, frames took 0.3 s longer than the beat in all, most of it one
frame where the render thread made the course's textures and pipelines (151
ms in Aurora's begin_frame). Disc reads are 0.6 ms for 1.9 MB since the disc
image is read ahead at start (census 67). Nothing on the game's side is left
to shorten there.

## 90. The rendezvous server, gone over before an update (2026-12-31)

The Worker on Cloudflare is still the version of 2026-11-12; nothing
deploys it on a merge (no workflow runs `wrangler`). Before it is
updated, perhaps together with the relay's secrets, its code was gone
over, only here: `src/local.js` under Node and the Worker itself under
`wrangler dev` (workerd, no Cloudflare), the game in the `net.sh` rig.

| what | before | now |
|---|---|---|
| a member's address | any IPv4 address the member wrote: one could name somebody else's, and the others would send datagrams there | only the address the request came from (`CF-Connecting-IP`; in `local.js` the socket's), or with `relay=1` an address of the relay (`RELAY_ADDRESSES`, by default the two IPv4 addresses Cloudflare lists for Realtime TURN; `local.js`: its test relay's). Otherwise `403 bad address: not the one this request came from`, which games of every version log as `link: room: bad address: ...`. A request over IPv6 cannot be compared with the IPv4 address and is taken as before |
| `local.js` and a request for `//x` | the test server ended (`new URL` threw) | answered 404 |
| `local.js` and rooms | every room name ever asked stayed in memory | an empty room is dropped; at 10,000 rooms the silent ones are dropped, then `503 busy` |
| logs | the Worker printed nothing, but Workers Logs could be switched on in the dashboard and would keep every request address (room name, token, addresses) | `[observability] enabled = false` in `wrangler.toml` |

Members behind one router: both name that router's outside address, which
is where both requests come from; the room hands both out, and they meet
by their LAN announcements as before (unit test). IPv6: `wrangler dev`
with `CF-Connecting-IP: 2001:db8::1` takes an IPv4 address that is not the
sender's (this machine has no IPv6 to try a real one).

`test/server_fuzz.py` (now in the linux CI job with the room tests): 3,000
to 5,000 broken requests per seed (paths, room names, tokens, numbers and
addresses broken, repeated or missing, other methods, 100 KB lines, 2,000
headers, random bytes), then 4,000 rooms from 8 threads and 16 s of
silence, after which every room is free again. `local.js` seeds 1-3 and
the Worker under `wrangler dev` seed 4: nothing but the server's own
answers, no crash. Memory of `local.js`: 58 MB to 65 MB with the 4,000
rooms.

Old and new together, in the rig: the new server with a build of
2026-12-30 (before PR 211) in two homes, one behind a symmetric router:
both got their numbers, the symmetric one a relay, connected both ways.
With today's build in four homes (2 and 4 symmetric, relayed): 2 of 2
games linked and finished. The game is not changed, so a new game with
the old Worker is as today (checked on 2026-12-31 with the 2026-11-12 `local.js`: linked).

Not changed, for the owner to decide: a Worker on the free plan answers
100,000 requests a day; a player asks every 2 s (1,800 an hour), and
somebody who floods the address can use the day up for everybody. A rate
limiting rule in Cloudflare's dashboard (per IP, e.g. 60 requests in 10 s)
would stop that; it is not in the code.

## 91. A pie on Waluigi's or Mametchi's face (2026-12-31)

Found by the sanitizer re-run after PRs 210 to 226: in a Grand Prix race
(cup 8, rounds 4 and 5) a pie's position became NaN
(`clDrawManager::Insert`, float to int of a NaN depth). The pie had hit a
kart (`Item_Pie_SplatOnFace`). Its table of distances from the head has 11
entries, but `KartDriver::GetCharaIndex` gives 11 and 12 for Waluigi and
Mametchi (mkgp2-decomp docs/notes/original_bugs.md). The port's patch had
made the two missing entries 0. The anchor then got a length of 0, and the
next frame divided by that length: the pie's position became NaN for the
rest of its time on the face.

What the arcade program reads there, from main.dol: the table is at
0x2C(r1) and the inverse matrix at 0x58(r1) of a 0x110-byte frame, so the
two entries are `inverse.m[0][0]` and `[0][1]`. Only the first frame on the
face (`ITEM_STEP_SETUP`) computes the inverse, so there the values are
known. On later frames nothing in the function writes those words before
they are read; they hold what was left there by the calls before this tick
at the same depth: the ticks and animations of the items in lower slots
(all called from `TickActiveItems`, `TickItem` is inline there), or before
them the rest of the game's frame. That depends on which items are about
and cannot be told from the code.

The port now keeps the first frame's two values for each pie
(`PieItem.cpp.patch`, a table of 16 pies) and uses them on every frame. This
is a guess for the frames after the first. The two cups' rounds 4 and 5
played again: no NaN.

## 92. Frames after a pause or a loading screen; a pause between sleep and frame (2026-12-31)

Two points of PRs 221 and 224 (`port/gfx/video_aurora.c`), found in the
review after them:

- `frame_limit`: a frame more than 4 periods late moved the pace to 4
  periods behind the clock, so after every pause, menu and loading screen
  the game ran 8 frames at twice its pace. Section 87 meant to give that
  up. Now a frame more than 4 periods late starts the pace afresh from now;
  up to 4 periods are still made up, half a period apart. The no-graphics
  build's `MKGP2PC_HZ_CATCHUP=gfx` follows the same rule.
- The window's events are read a second time after the sleep. A pause (P,
  or the plain menu) read there let one more game frame run before the game
  stopped. Now the game stops there as it does after the first reading.

Linked race, 2 copies, `link_conditions.py` with `MKGP2PC_HZ_CATCHUP=gfx`:

| stop | race clock (s/s) | copies agree |
|---|---|---|
| none | 1.00, 1.00 | yes |
| client, 60 ms every 1.5 s | 1.00, 1.00 | yes |
| host, 60 ms every 1.5 s | 0.98, 0.97 (as in section 87) | yes |
| client, once 0.5 s | 1.00, 1.00 | yes |

The graphics build was paused and resumed with the P key: the retrace
count stood still while paused.

## 93. Pictures of two builds compared frame by frame; 12-22 against today (2026-12-31)

Cloud Linux only (Xvfb, Mesa). `port/tools/screen_check.py` takes the
pictures of fixed retraces with one build, then with another, and compares
them pixel by pixel (built on frame_shots.py, census 89). Plays: `boot`
(NOTICE, logo, attract pages, demo race), `gp` (coins, every selection
screen, course intro, the race on autodrive, goal, results, podium, coin
count), `menus` (the same up to the first race seconds), `card` (card
reader on: making a card, the name entry), `test` (test menu and pages),
and `course_<cup>_<long>_<variant>_r<rev>` for each of the 55 courses the
game asks for (demo race forced by force_cup.gdb, four retraces each).
`--aspect 16:9` and `--hires DIR` change the picture; `--burst N` adds the
N frames on either side, and `compare` then says when a picture is only a
few frames away (a timing change, not a drawing one). Nothing of the game
goes into the repository: the folders stay on the machine.

**Same picture every run.** NOLIMIT alone was not enough: two runs of one
build differed in the race from about the course intro on (race end at
retrace 10820 in one, 10850 in the other). The game reads the clock in
many places (blinking, menu timers, random seeds, Stopwatch busy waits) and
SDL's dummy sound device pulls on wall time. Each play therefore sets
`MKGP2PC_FRAME_CLOCK=1` (new, os_min.c: OSGetTime is 2026-01-01 00:00 plus
one 59.94 Hz period a retrace plus one tick a call within it, per thread)
and `MKGP2PC_AUDIO_DUMP=/dev/null` (sound mixed a frame at a time, already
there). With both, two runs of today's main gave 0 differing pixels in
every picture of `boot` and of the whole `gp` play (20 pictures to the
coin count, race end at 11120 both times), and in `menus` and `card`.

**12-22 build (e83af8e2) against main (3f55c95b5).** The old build got the
same OSGetTime for the run (the starting date matters only for blinks; an
older date gave the same pictures here). Every picture except `test`
differed, so the cause of each difference was found by building 18 of the
114 merges in between (first parent) with the same clock and bisecting.

| pictures | what differs | from |
|---|---|---|
| class select | 12-22: the right arrow and the red cancel button in "対戦キャンセルボタン を押しながら" never drawn; now both | decomp merge PR 117: a 12-22 fault mended |
| character select | 12-22: the speed/weight/top speed stars stay empty (every frame of 1160-1240); now Mario's 3/3/3 | PR 117: a 12-22 fault mended |
| NOTICE at 60 | 12-22: still black at 60; now NOTICE with its count from the first frames; logo at 700 the same | decomp merge PR 123 |
| course intro | the item boxes turned a little further | decomp merge PR 125 |
| intro 2, race, camera screen, podium | other rival characters (Bowser and Mametchi for Waluigi and Peach), so a different race | decomp merge PR 126: random numbers in another order |
| title, entry, logo, attract, cup, round, items, card screens | 1 to 2,138 pixels one step of colour apart (149,183,255 to 149,182,255) or an icon a pixel turned | PR 168: maths functions with the console's results to the last bit |
| demo races, all 55 courses, GP race and results | different runs from the first race frames | PR 125, 126, 168 (as above) |
| test | not comparable: the 12-22 build kept the control port open over the test switch's restart, so the restarted copy could not open it | PR 138 (descriptors close at the exec) |

None is an unintended fault: two are faults of 12-22 that PR 117 mended,
the rest are the console-exact maths and the random number order. No
course picture showed missing or broken drawing on either build (dark
skies of cup 2 and the dust shots of cup 7 are the same in both).

`--burst 40` on today's build found no old picture within 40 frames of any
of the menu pictures: these are differences of state, not of timing.

**Daily check.** `--plays quick` (boot, menus, test) took 103 s for one
build on the four-core cloud machine, so before + after + compare is about
four minutes; it is in upstream_sync.md step 7. All plays with the
courses took about an hour a build at 4 jobs; `gp` and `course_*` are for
changes that touch races. `--aspect 16:9 --hires <pack>` was shot once (menus):
854x480 picture with the enlarged glyphs.

A build from before the frame clock needs it copied in for such a
comparison: insert at the top of OSGetTime in port/nogfx/os_min.c the
`MKGP2PC_FRAME_CLOCK` block of today's file (with the 2026-01-01 start
written as `820540800ll * 40500000ll`), and build.

## 94. The game's clock while the game stands still (2026-12-31)

The game measures some waits in time (OSGetTime), not in frames. On the
PC the game can stand still while the wall clock runs on: the P pause, the
port's Esc menu, the wait for hi-res textures (`video_aurora.c`). The
console has no such stops. Places that read the clock (`src/game`):

| where | what is measured |
|---|---|
| clGameSingle.cpp, clGameTimeAttack.cpp, clGameBattle.cpp | both pedals up for 4 s after the start: the automatic accelerator (below 150cc); idle karts in versus |
| voice/RaceVoice.cpp | when the commentary may speak again, how long a line has played, the goal fanfare |
| clFlowFigure.cpp, clFlowFigureBT.cpp | the "challenger wanted" sound every 4 s |
| clCSSceneNextRaceBT.cpp, RsContinueTaskBT.cpp, clFlowEntryBT.cpp | 0.5 s and 0.6 s before a choice is taken |
| PCBCheck.cpp | the second before a linked entry's 20 s timer starts |
| StrPcbDevice.cpp, BootDispatcher.cpp | 60 s without an answer from the drive board; the boot state refresh |
| Backup.cpp, OperationClockState.cpp, RankLog, clTestMode.cpp | the date (records, operation hours, the test menu's clock) |
| clCGameRB.cpp, clCGameKP.cpp, NokoNoko.cpp, clFlowRoulette.cpp, TaPassword.cpp | random choices and seeds |

With the wall clock, a stop used up these waits. Example: a race, the
pedals let go, P pressed for 5 s, P again: the kart drove off at once with
the automatic accelerator, where the console waits the 4 s from the moment
the pedals were let go. The commentary likewise took the pause as silence.

Now `os_min.c` takes the time the game stands still out of its clock
(`mkgp2pc_os_time_hold`, called with the sound's hold through
`stand_still` in `video_aurora.c`). While held, every thread reads the time
at which the hold began, moved on by one tick (25 ns) for each read, never
past the wall clock; afterwards the clock goes on from there. The tick a
read matters: the Esc menu draws its text with the game's text code, which
loads the menu font from the disc the first time, and
`DVDLoad_ReadFileTimed` spins on OSGetTick until 66 us have passed since
the read before (`WaitIfSamePage`). With a clock that stood quite still,
the first Esc menu of a run hung there for good (found in a review of
the day's changes; the control port's `menu` in a race shows it). The
date the game reads is therefore behind the wall clock by the time paused
since the start. Normal play does not stop, so nothing changes there; the
no-graphics build has no stops. `MKGP2PC_FRAME_CLOCK` (section 93) is not
affected.

Full speed (F10/Tab) keeps the wall clock: the sound plays at real speed
there, and the commentary's waits are about the sound. Waits in time then
take the same seconds as at normal speed, so more frames; nothing stops or
runs out early because of it.

Checked with the graphics build (Xvfb, a solo race on autodrive, control
port `pause`, 70 s, `resume`): `g_strPcbLastResponseTick` (the drive
board's last answer, OSGetTick) moved by 70 s across the pause before, by
76 ms (the frames around it) now. The race went on in both.

Later the same day, every wait on the clock was looked up (`src/game`,
`src/triforce`, `src/sysdolphin`, the port, MusyX). Only one spins on it:
`WaitIfSamePage` (66 us, above). `dvdlow.c` waits 12 us and sets a timeout
alarm, but the port does not call it (`mediaboard.c` stands in for the
media board); the alarm thread (`os_thread.c`) serves only the self-test.
The rest compare a time taken earlier with the time now, once a frame,
and nothing of the game's flow runs while it is held. Holding the clock for
the game's thread only and letting other threads see it run was weighed
and left: a time taken by one thread and compared by another would then
come out negative, and a wait on that difference would hang. The count of
reads while held stops at its top instead of turning round (which would
have turned the clock back after some 106 s of spinning).

Sleep: Linux's `CLOCK_MONOTONIC` leaves the time the computer sleeps out;
MinGW's counts it (the performance counter), so after a night's sleep on
Windows every wait in time would be over at once, and the drive board's 60
s without an answer would mark it broken (`StrPcb::InputTick`). Windows now
uses `QueryUnbiasedInterruptTimePrecise` (Windows 10, 100 ns), which leaves
the sleep out, and the performance counter where that is missing.

Checks: the self-test (`MKGP2PC_SELFTEST=1`, also in CI) holds the clock,
spins 66 us on it and lets go; `port/tools/stop_check.py` opens and closes
the pause and the Esc menu in the attract loop, at the linked entry, while
a card is written (its write commands left unanswered a few times), at the
character selection, while the course loads and in the race, about 2
minutes; `windows_check.py` runs it on the Windows build ("stops"). With
the clock of PR 240 both fail (the menu at the linked entry hung).

## 95. Linked races for two hours: leaving, coming back, rooms, waits (2026-12-31)

`port/tools/link_soak.py` (new): 2 to 4 copies of the no-graphics build in
network mode at real time (`MKGP2PC_HZ=60`), each race on autodrive to the
goal of all karts and back to the title. Between races, chosen from a seed:
nothing; `drop` (in the next race one copy is killed 15 to 60 s after the
start and started again afterwards); `rejoin` (one copy killed at the title
and started again); `room` (all copies started again with a new room name,
through `src/local.js` and `fakestun.py` on 127.0.0.1 with `--room`); `wait`
(3 minutes in the attract loop). Each race: race clock, own input delay,
item button delay and rank agreement from the link probe and `karts`; after
it, `usage` of every copy. Copies on one machine also meet by their LAN
announcement, so `room` checks leaving and making rooms on the server, not
that only one room's players meet.

Cloud Linux, 4 cores, the three runs at once:

| run | races | drop, rejoin, room, wait | race clock | own input | item button | ranks and laps |
|---|---|---|---|---|---|---|
| Linux, 2 copies, seed 3 | 24 | 1, 3, 2, 2 | 1.00 every race (worst second 0.97) | 3 to 4 ms (worst 21) | 44 ms | agree in all 23 without a drop |
| Linux, 4 copies, seed 4 | 24 | 3, 2, 1, 2 | 1.00 every race (worst second 0.97) | 1 to 2 ms (worst 34) | 43 ms | agree in all 21 without a drop |
| Wine (`--os windows` build), 2 copies, seeds 27 and 14 | 5 + 12 | 2, 2, 1, 1 | 1.00 every race (worst second 0.97) | 3 to 4 ms (worst 21) | 43 to 46 ms | agree in all 15 without a drop |

Every drop ended with all other copies on the game's link error screen
(by design, section 72), and after `flow=3,0` they and the copy started
again raced together in the next race. Every copy that came back (drop,
rejoin, room) joined the next race; the host moved to another copy at times.

What the copies use, after each race at the title, per run of a copy (the
first race left out):

- Linux: address space 100 to 101 MB, flat; 5 threads, 8 handles, game
  heap 2,055 KB at the title, all flat over up to 14 races of one copy.
  Private memory went up by 1 to 2 MB over a copy's run (16 to 18, 17 to 19
  MB), with no step per race.
- Wine: address space 1,138 MB, once 1,154 MB (one step of 16 MB in some
  copies, then flat), private 56 to 58 MB, 6 threads, 43 to 44 handles.
- Right after a drop race the copies that stayed hold 9.3 to 9.7 MB of game
  heap at the title (the race left through the error screen); after the
  next race it is 2,055 KB again.

The Wine build was linked in the cloud with MinGW's win32-thread libstdc++
(CI's Windows job builds natively); `wine_nogfx.sh` runs it. Under Wine a
copy that was killed lets its control port go some time after it ended:
`link_soak.py` waits up to 30 s for the port before starting the copy again.

## 96. The next PC build's candidate played through with the user's settings (2026-12-31)

Main `a74b071b3` and, for the start, the card and the saves, `1b9032d`
(PR 256), Linux graphics build in the cloud, one copy at a time, with the
settings of naari3's PC: `MKGP2PC_ASPECT=16:9 MKGP2PC_SCALE=2.25
MKGP2PC_MSAA=4 MKGP2PC_HIRES=1` and a hires folder made by
`mkgp2-hires --scale 2 --models --scale-courses 4`.

- soak.py, 6 plays (2 races, select, leave twice, test): PASS. Address space
  at the title 2.6 to 2.8 GB taken; the largest free piece went from 595 to
  310 MB over the races (Linux, Mesa's memory included); `not loaded for
  lack of room` 0 everywhere.
- stop_check.py (P pause and Esc menu at attract, entry, card write, select,
  loading, race): PASS.
- sanitize_play.py with the graphics build: time attack cup 1 with a beaten
  record, challenge cups 11 (WC) and 16 (DN) won by driving, GP cup 2 round
  0: all back to the attract loop.
- Closing the window (WM_DELETE through openbox) at the title and in a race:
  exit code 0 within 0.2 s.
- Cards: soak.py's card is a blank version-2 card with no plays left, so the
  game refuses it (ejects it and offers a new one); its "card" plays do not
  write a card. With a card bought in the game: read, written at entry and
  after the race; closed 30 s into a race, the card file was unchanged; after
  a restart the same card raced and was written again (1b9032d).
- Pipelines met in a running race with the shipped 1,267-row list: +1 and +6
  in the two soak races, 0 in GP cup 2 with and without MSAA. All lists of
  these runs merged into the shipped list: 1,267 -> 1,282 rows.
- `windows_check.py --build` on 1b9032d under Wine: PASS (stubs, selftest,
  solo, attract, versus, 28 pictures the same, stops).

## 97. One card from purchase to renewal, every write checked (2026-12-31)

Until now no long check wrote a card: soak.py's "card" plays used a blank
version-2 card with no plays left, which the game gives back unread
(section 96). soak.py now starts with an empty slot, buys the card in the
game in its first card play (a second coin) and, after every card play,
needs a `card: written` line and one play less on the card. Plain no-graphics
builds now link the control port's memory commands (`sym`, `u32`, `w32`...;
port/sanitize/control_host.c), so a tool can read the game's own numbers.

`port/tools/card_life.py` plays one card through its life in one folder and
compares every write with what the game did in that play: plays left, play
count, coin mileage (race by race, from the game's `g_earnedCoins` and the
mileage at race start), cup ranks (no fall, a rise only from a GP win, at
least the round reached), items (never lost), the time attack record (the
last run's time, course and class) and title, and reads the same values back
from `g_playerDataAtRaceStart` in the next race. The plays go round GP, time
attack, continue for coins after the race, restart the game, end the game
in a race (Esc menu "quit") and kill it in a race. The card file stays in the
work folder; nothing of it goes into a repository.

Results, Linux only, build `f313aa8` plus this change:
- No graphics, 62 plays (`--games 62`, about 40 minutes): bought in play 1,
  plays left 50 -> 0 in play 50, the card refused at 0 and renewed for two
  coins in play 51 (old card written once more with `update` set and kept as
  `card.bin.bak1`, new card with everything and 50 plays), 11 more plays on
  the new card; 19 starts of the game, 6 games ended in a race. 0 problems:
  every write matched its play, the card was unchanged after each game
  ended in a race, and the game read back what it wrote.
- An earlier 56-play run and a renewal run with the first version of the
  tool: the same, plus two challenge games (the race before shows no coins;
  the challenge's result adds both).
- Graphics with naari3's settings (16:9, scale 2.25, MSAA 4, hires x4
  courses), from a card with 0 plays left: renewal, then GP, time attack, GP:
  0 problems.

Original game behaviour seen on the way, written in
docs/behavior/card_and_unlocks.md (mkgp2-decomp): a continued race takes a
play, the challenge game and the time attack's second pass do not; the play
count stops at 50; the time attack record is the last run, not the best;
renewal is offered at the card screen. No PC-only fault was found, and
nothing for original_bugs.md.

```
python3 port/tools/card_life.py --iso ISO --games 62                 # no graphics, ~40 min
python3 port/tools/card_life.py --iso ISO --exe WRAPPER --games 4 --card OLD.bin
```

## 98. The next PC build's candidate moved to f8dc2413b (2026-12-31)

What changed after `004ca540` (PR 261 to 277) and could change the game:
the decomp merge of PR 273 (decomp `52368ebe1`: `KartMovement`'s ground
contact through `TransformCorner`, the shield effect's child loop,
`TextRenderer::Draw`, the socket staging buffer), the one template for the
gx_shim wrappers (PR 267), the removed bring-up skeleton and build steps
(PR 270, 272), renames (PR 268, 275) and two developer-screen patches
(PR 265). The rest is tools, lists and documents. Checked on `f8dc2413b`
(the same tree as main plus PR 273 and 275 merged locally, where the checks
started), Linux only unless said:

- `screen_check.py` boot, menus, card, test and a GP race to its goal: 49
  pictures, 0 pixels differ from `004ca540`.
- `dol_check.py --versus`: 8 plays, 41 known differences, nothing new.
- `sync_smoke.py` solo, timeout, versus, versus4: PASS.
- `card_life.py --games 12`: 0 problems.
- `windows_check.py --build` under Wine: PASS (stubs, selftest, attract, solo, versus, 28 pictures the same, stops).

`next_pc_build.md` names `f8dc2413b` as the candidate.

## 99. The sound's levels, reverb and engine against main.dol (2026-12-31)

Section 69 left the levels, the reverb and the engine to the ear. They can be
calculated: `port/tools/sound_check.py --iso THE.iso` gives the same calls
(`sndFXStartEx`, `sndFXCtrl`, streams, ...) to both sides and compares every
sample that comes out.

- **Console side**: the MusyX in main.dol runs in the PowerPC interpreter
  (`port/tests/gekko/gekko.c`). It writes the DSP's command lists, and the
  DSP's own program (`dspSlave` in main.dol, 0x1EC0 bytes) runs them in
  `port/tests/audio/dsp.c`, an interpreter of the DSP with its sample decoder
  and DMA. The reverb and chorus are main.dol's assembly.
- **This version's side**: the MusyX library the game links, plus
  `port/gfx/sound_console.c`.

**Three differences, all in the library, put right in `sound_console.c`** (the
submodule itself is unchanged):

| | console | this version before | |
|---|---|---|---|
| Filter that brings a sound to 32 kHz | the "12 kHz" table of the DSP's coefficient ROM | a windowed sinc | too bright: a loud effect 1.8 dB more from 4 to 8 kHz and 4 dB more above, the music 0.5 and 1.4 dB |
| Reverb: time before it sets in | 1 sample | 0.1 s | a gap before the echo that the cabinet does not have |
| Reverb and chorus: added to the output | the next 5 ms cycle | the same cycle | other frequencies cancel where sound and echo meet |

The game asks for the 0.1 s (`PrepareEffects` in ClSound.cpp). On the console
`HandleReverb` (0x802BC168) loads its place in the delay line from
`preDelayPtr[k]` but stores it at the same offset from the line itself, so it
never moves on. The library's version in C does what was meant.

**With that, the two agree:**

- one effect, the music, engine, grip and drift at every pitch the game sets,
  surround: every sample within 1 of 32,768;
- reverb with 1.5 s of tail: within 4;
- 32 effects with reverb over 4 streams (the most the game has slots for):
  0.03 %. The console drops voices when its estimate of the DSP's time runs
  out and the library never does. None of 72 random mixes of 32 reached that;
  one of 40 did (without the limit, `DSP_ENDLESS=1`, that one agrees too);
- each of the 488 effects of `g_soundDefs` with reverb: 1.5 % at most, 404 of
  them 0.1 % or less.

**What is left, and stays:**

- While a volume or pan changes, up to 0.5 % of full level. The console steps
  the volume by a whole number per sample and stops short of the target by up to
  159 of 32,768. The library reaches it.
- Two samples (0.06 ms) at the very end of a few one-shot sounds (203, 207,
  219): the console plays them, the library is silent already.

**The game's side of it** (distance to volume and pan, speed to engine pitch,
which voice speaks): the lockstep build over a solo race, table with
`--only 'Sound|KartAudio|clStream|RaceVoice'`: 106 functions called, 103
compared in 45,834 calls, one difference, already in `lockstep_known.txt`. The
other three are the two set-up functions and `playMono`, which open files or
the sound hardware.

**What this cannot show:**

- The DSP's two ROMs are not on the disc. The coefficients come from the
  chorus in main.dol, which has a table of the same name (`rsmpTab12khz`). The
  six mixing routines of the instruction ROM are written from how the DSP's
  program calls them. If the real ones round otherwise, that is 1 or 2 of
  32,768 per voice.
- What comes after the numbers: the cabinet's converter, amplifier, volume
  knob and speakers, and the PC's.

Linux only. The sound code is the same C on Windows.

## 100. The candidate moved to 8af9022c9; the game has no video (2026-12-31)

**Candidate.** Between `f8dc2413b` and `8af9022c9` only PR 281 changes the
executables: `port/gfx/sound_console.c` and the wrapped
`sndSetAuxProcessingCallbacks` (section 99). PR 278 to 280 are tools and
documents. Checked on the same tree:

- `screen_check.py` boot, menus, card, test and a GP race to its goal: 49
  pictures, 0 pixels differ from `f8dc2413b` (Linux).
- A solo race with graphics, its sound recorded: PASS (Linux).
- `windows_check.py` on a fresh build: PASS under Wine.

**Video.** There is nothing to compare: the game plays none.

- None of the disc's files begins with `THP`, or with the marks of MPEG, AVI
  (`RIFF`) or HVQM, and none is named so.
- Of the THP library main.dol holds only `THPDec.c`, the decoder of single
  pictures. The player and the sound decoder (`THPAudioDecode`) are not in it.
- Its one user is the camera's still (`Asset_LoadAndDecompressByType` in
  NamCam.cpp). On the PC `camera.c` passes the picture on uncompressed, so
  no JPEG is decoded there either (camera.md). The disc's three
  `camtest0N.jpg` are not opened by anything (docs/unused_content.md).
- The attract mode's race is not a film but a race run by the game.

## 101. Textures drawn without their high-resolution picture (2026-12-31)

`MKGP2PC_HIRES_MISSES=1` (new) turns on Aurora's report of texture keys it
found no picture for; `port/tools/hires_misses.py` sorts the keys of any
number of logs into made-but-not-used, not made (the texels are in a disc
file) and made by the game (in none). Linux graphics build of main
`af903820c`, 16:9, folder made by `mkgp2-hires --scale 2 --models
--scale-courses 4` (8,942 pictures), 142 logs:

- screen_check plays boot, gp (to the podium), menus, card, test and all 55
  `course_*`; extra_plays giveitems 0x01-0x9E (each item used by the player
  and by two computer karts), attract, testmode (all pages), continue;
  sanitize_play the eight challenge games, and time attack and Grand Prix of
  cup 1 with a card.
- 2 keys without a picture, both made by the game: the race's shadow texture
  (`clShadow` in clGameSingle.cpp, 512x512 I4, in 82 logs) and a 128x128
  CMPR sphere picture of the surroundings shown on an item (one log; the
  three-minute search of every disc file, raw and unpacked, finds no copy).
  0 made but not used, 0 not made.
- The check of the check: with a folder of one picture the boot play alone
  logs 209 keys, and the disc search names a file for 208 of them (the
  209th is the shadow texture).

So the folder covers everything of the disc the game drew here; what still
shows at the original size is what the game draws itself (the shadow, the
reflection, frame copies, the camera picture), a texture whose picture has
not arrived yet, and one refused for lack of address space (`space:` line).

## 102. The two textures of section 101 again (2026-12-31)

- The race's shadow texture is already as fine as the screen. Aurora makes
  every copy out of the frame buffer at the size of the picture on screen
  (`scale_copy_dst` in GXFrameBuffer.cpp, the port's viewport policy is not
  native): logged with a temporary line, at 16:9 and scale 2.25 the shadow's
  480x480 copy is 1440x1080 and the 640x480 frame copies are 1920x1080. With
  hires on or off alike; nothing to change.
- The 128x128 CMPR sphere picture is not made by the game: it is in main.dol
  at 0x803F7820 (`g_kartItemFlashImageDesc`, the environment picture of the
  kart's item flash), which neither the generator nor the disc search of
  hires_misses.py looked at. mkgp2-hires `--models` now scans main.dol's data
  for image records (this is the only one) and makes it with the model
  textures; hires_misses.py searches main.dol too. With the picture in the
  folder, items 0x15 to 0x1E handed out again: only the shadow texture is
  missing; with a folder of one picture the same items do log the sphere
  picture, so it was drawn and found (Linux).

## 103. The drawing commands compared with main.dol's (2026-12-31)

Until now the checker compared a drawing function up to its GX calls. Now
the calls themselves are compared, and what the GX library makes of them
([`gx_check.md`](gx_check.md) says how). It was tried on a few frames of one
grand prix course first and then widened.

**From the game's data to the GX calls** (lockstep build, 2026-12-31, Linux):

- one solo race to the goal, one versus race of two linked cabinets, the
  item, attract, test menu, challenge and continue plays of `dol_check.py`,
  and the functions called directly (`calls_low.txt`, `scenes_high.txt`,
  `scenes_dev.txt`): no function sends something else, apart from the known
  patches. The solo race alone compares about 54 million entries (calls and
  vertex values).

**From the calls to the chip's commands** (`gx_check.py`, Linux):

- about 6,900 frames with 560,000 draws and 910,000 display lists: a solo
  race, every item (0x01 to 0x9E), the attract mode, the test menu, eight
  challenge games, a grand prix course of each of the eight cups and a time
  attack course of each. No difference.
- of the GX functions the game names, six were never in a recorded frame:
  `GXAbortFrame`, `GXClearBoundingBox`, `GXWaitDrawDone`, `GXTexModeSync`,
  `GXSetTevColorS10`, `GXSetViewportJitter`.

**Result: nothing to repair.** No difference that a picture could show. Three
things came up that a picture does not show, and two that differ on purpose;
gx_check.md lists them. Put wrong on purpose for a test (one bit of one TEV
stage, the last bit of a vertex coordinate, a light loaded into another slot),
the tool named each.

What came up was in the checker:

- The original leaves members of some colours unset (`HSD_TExpSetReg`,
  `PushChannelColors`): the console's side now marks its stack before a call.
- Constants of the same name in several functions of one file (`color` in
  KartItemRender.cpp) are told apart by their order.
- `OSGetFontTexture` read the text from the port's memory, not the text the
  console's side had just written, so a changed line of the test menu looked
  different.
- Two constant colours (the logos of the attract mode) that only main.dol has as
  data were read in the other byte order.
- The ninth argument of a library call is on the stack.
- The list of calls grew without end while a function that is not compared
  ran for minutes (the race's end); it is kept only inside compared ones now.

**What this does not show:** the last step, from the commands to the picture
(shaders, texture decoding, the graphics card), which has no counterpart in
main.dol: [`gx_features.md`](gx_features.md) and [`gfxtest.md`](gfxtest.md).
Nothing was compared with a cabinet's picture.

## 104. Review of the sound PR, and the reverb's cost in silence (2027-01-01)

Lane 2 read PR 281 again from its diff and ran it. `port/gfx/sound_console.c`
does what section 99 says; the delay line of one sample is safe in the
library's `HandlePreDelay` (it wraps at `preDelayLine + preDelayTime`, and the
3,200 samples allocated are still freed), and holding the effects back one
cycle is three copies of 160 words.

**Under the sanitizers with sound** (gfx-san, SDL's disk driver): a grand prix
of three races with the item button pressed every 4 s, a pause of 20 s
in the first race, the result screens and the music changes between them;
then a linked versus of two copies. Only the reports already listed in
sanitize.md. The sound written: silent exactly during the pause and
while courses load, 28 clipped samples in 23 minutes. gfx-san cannot start
with the shipped `initial_pipeline_cache.db` next to it (ASan's 32-bit
allocator runs out while the 1,267 listed pipelines are built): run a copy of
the executable from a folder without that file.

**The reverb's cost.** 10 minutes of sound through the library's ReverbHI
(the game's settings) cost the same before and after PR 281 (1.18 s and
1.17 s on one core of the cloud machine). But when everything is quiet for a
while, the tail in the reverb's lines decays into denormal numbers, which
the x86 processor handles on a slow path: 10 minutes of silence after one
burst cost 98 s, 80 times as much (the console's processor counts such
numbers as 0). This was so before PR 281. Fixed in `sound_console.c`
(part 4): every 32 cycles (0.16 s) the numbers below 2^-64 in the reverb's
lines become 0, in the reverb's memory only; the game's floating-point mode
is not touched. 3 minutes of silence now cost 0.3 s instead of 18 s, and
3 minutes with a burst every 10 s 0.40 s instead of 0.26 s (under 0.1 % of
a core). `sound_check.py` with an extra
case of 200 s of silence after a reverberated effect: all 18 cases give the
same samples as before the change, byte for byte.

Linux only.

## 105. The candidate moved to e9dffe2e (2027-01-01)

Between `8af9022c9` and `e9dffe2e` three PRs change what goes to the player;
the rest are checks, tools and documents:

- PR 288, `port/gfx/sound_console.c`: the reverb's lines are cleared of
  denormal numbers every 32 cycles (section 104).
- PR 283, `port/gfx/video_aurora.c`: Aurora's report of textures without a
  picture, only with `MKGP2PC_HIRES_MISSES` set.
- PR 285, `port/hires/mkgp2_hires.cpp`: `--models` also makes the image
  record in main.dol's data (the kart's item flash).

Checked with both trees, Linux only unless said:

- `screen_check.py` boot, menus, card, test and a GP race to its goal: 49
  pictures, 0 pixels differ from `8af9022c9`.
- `sound_check.py`: all 17 sounds agree with the console's.
- `mkgp2-hires --scale 2 --models --scale-courses 4` of both trees (the
  settings of the PC at home): 17,968 files the same, byte for byte; the new
  one makes one more, `models/tex1_128x128_881d909b17c98c9e_14.png`.
- `windows_check.py --build`: stubs, selftest, solo, attract, versus and
  the 28 pictures, and the pause and Esc menu stops passed under Wine.

## 106. The colour of a pixel compared with the chip's calculation (2027-01-01)

Section 103 ended at the chip's commands. `port/tools/tev_check.py` takes the
next step: for every state of the pipeline list (778 ways to a pixel's colour,
402 shaders) it runs the pixel shader Aurora writes beside a calculation in
whole numbers written from the chip's documented behaviour. Method, numbers
and limits: [`tev_check.md`](tev_check.md).

**One difference, repaired: fog in the distance was too dense.** The SDK
writes the fog constant B with 30 more than 2^23, the chip uses it as written,
Aurora took the 30 out again. Visible in the DN cup (Waluigi Stadium): the
night sky was up to 36 of 255 lighter than the console's calculation gives. In
the DK and KP cups it was 1 to 3 of 255 in the pictures looked at.
`port/gfx/CMakeLists.txt` changes the number in a copy of `regs.cpp`, and gfxtest has a
scene for it (`fogfar`).

Everything else is rounding, 1 to 3 of 255 (up to 6 in fog): wrapping,
clamping, the alpha test, blending and the two kinds of lighting agree.

## 107. How textures are read, compared with the console (2027-01-01)

The step before section 106: unpacking, coordinates, and which smaller level a
far surface gets ([`texture_check.md`](texture_check.md),
`port/tools/texture_check.py`). Unpacking agrees in every texel, the 12 kinds
of coordinates are the chip's steps.

**Repaired, in changed copies of Aurora's files**: the far road took 8 or 16
samples where the game asks for 2 or 4; textures whose smaller levels are
painted by hand (46 of 286) took one, which turned the far grating of Bowser's
Castle into a grey sheet; high-resolution pictures had lost the painted levels.

The attract mode's demo races have no fog and seldom look down the road, so
`screen_check.py course_*` shows little of this. The pictures used here are of
Grand Prix races: the play `menus` of `screen_check.py` with the cup written at
retrace 2000 (`w32 g_cupId ...`) and the automatic driver from 2900, which
gives the same frames every run.

## 108. The candidate moved to 538ea5d2 (2027-01-01)

Two PRs between `e9dffe2e` and `538ea5d2` change the picture: 301 (fog in the
distance, section 106) and 306 (textures with levels, section 107). PR 305
changes the no-graphics build's calendar. Checked, Linux unless said:

- `screen_check.py` boot, menus, card, test and a GP race to its goal: 49
  pictures, 39 equal to `e9dffe2e` to the pixel. The other 10 are pictures of
  the race (YI cup): 3,300 to 7,100 of 1.3 million pixels, 119 to 685 of them
  by more than 16 of 255; the two looked at closely differ in the seams of
  the far road. With the fog repair alone all 49 were equal.
- The demo races of the DK, KP and DN cups (84 pictures), fog
  only: 0 pixels differ. The demo has no fog, so this says nothing about it.
- Grand Prix races, 8 cups, the short and the long first course, 13 pictures
  each, the same frames in both: 66 of 201 pictures compared are equal. The others
  were looked at by their greatest differences: DN cup's sky, the far grating
  of the KP cup, the far road of the RB cup; the rest is seams and kerbs.
- `windows_check.py --build`: all parts passed under Wine (the self-test on a
  second run, see the last point).
- Cards: `card_life.py --games 2`, 0 problems. The self-test failed at first
  only because `MKGP2_ISO` was exported in the shell that ran the check; it
  passes, and `windows_check.py` now takes the variable out for that part.

## 109. Lighting, depth and the last copy beside the chip (2027-01-01)

The steps of drawing that had only been compared on paper. Linux only, and
beside the chip's documented behaviour, not a cabinet. Nothing was repaired.

- **Lighting**: [`tev_check.md`](tev_check.md) "Lighting", with the new
  `port/tools/light_check.py`. 3 of 255 apart at most.
- **Depth**: a build for measuring only wrote each pixel's depth cut to the
  chip's 24 bits (a changed `gx/shader.cpp` with a `frag_depth`, not kept in
  the repository). The same 201 Grand Prix pictures as in section 108 (8
  cups, the short and the long first course): in the middle 16 of 1.3 million
  pixels differ by more than 16 of 255, 186 at most. The seven largest
  patches were looked at. In six of them surfaces lie almost on each other
  far away (windows of the KP cup's castle and the WC cup's tower, a beam
  there, the RB cup's road), and with 24 bits one shows through the other in
  stripes, here it does not; the seventh has nothing to see. So the cabinet
  may flicker a little there, and no place was found where this port does and
  the chip would not. Left as it is. How exactly the chip works out the depth
  inside a triangle is not known and was not imitated.
- **Alpha test, blending, filter and gamma of the last copy**: settled before
  (tev_check.md, gx_features.md). New in the table there: the cabinet's
  picture has colour only for every second pixel (4:2:2).
- **The red bars beside the karts on the night Mario course** (section 39)
  are painted start lines: nine vertices of the course's own model, flat on
  the road. The day and evening versions have them in the same places; at
  night they stand out because the road around them is dark.

## 110. The two ghosts that do not fit the record table (2027-01-01)

Settled: the table on the disc has its own time to beat for the long YI and
the long DN course, typed in by hand; the replay is the console's.
[`float_math.md`](float_math.md) "The two times that do not fit" has the
proof. Nothing to repair.

Run again on `main` 9cbf72b11 (PR 310) because of the changes to drawing and
timing since PR 299:

- All 32 ghosts reach the goal, with the same frame count and the same goal
  time to the thousandth of a second as on `main` of PR 299 (both builds run
  one after the other on the same machine, Linux, without graphics).
- `sync_smoke.py` solo, time over and versus: pass on both.
- `windows_check.py --build`: every part passed under Wine (attract, solo, versus, 28
  pictures equal to the Linux build's, stops). Not run on real Windows.
- `ghost_check.py` read the ghost's place in two commands and once took a
  ghost that drove right for one off the road; it reads it in one now.

## 111. The candidate moved to 32fe5e901 (2027-01-01)

PRs 308 to 315 since `538ea5d2`. In the shipped files: 309 (the disc image
is checked), 311 (a cabinet number is claimed before it is taken), 312 and
315 (the files next to the game and the hires pictures are checked). Checked,
Linux unless said:

- `screen_check.py` boot, menus, card, test and a GP race to its goal: 49
  pictures, all equal to `538ea5d2` to the pixel. `card_life.py --games 2`:
  0 problems. Both on a857d3920 (up to PR 314); PR 315 changes the settings
  program and two of the game's texts.
- `windows_check.py --build`: all parts passed under Wine, on a857d3920 and
  again with PR 315. Not run on real Windows.
- **Does PR 309's check disturb a race?** The check hashes the image in the
  background read-ahead (480 MB, about 0.6 s of that thread). The same Grand
  Prix race (YI cup, hires on) with `MKGP2PC_SPIKE_MS=0.01`, which logs every
  frame; 2,898 frames from before the race starts, each row two runs, the
  builds in turn. "Slow" holds each 1 MB read back by 0.33 s, so that the
  read-ahead was still going when the run ended.

  | | frame median | 99 % | longest | longest disc wait in a frame |
  |---|---|---|---|---|
  | 538ea5d2 | 28.8 / 28.7 ms | 39.5 / 39.5 | 72 / 60 | 0.8 / 0.7 ms |
  | with the check | 28.5 / 27.2 | 39.4 / 38.0 | 64 / 63 | 0.7 / 0.7 |
  | 538ea5d2, slow | 28.4 / 28.3 | 39.1 / 39.4 | 67 / 64 | 0.9 / 0.8 |
  | with the check, slow | 28.4 / 29.0 | 41.1 / 39.5 | 64 / 58 | 1.2 / 0.7 |

  No difference beyond that between two runs of one build; the loading before
  the race took 7.6 to 8.2 s in all eight. The frames are this long because
  the cloud draws in software, so a cost well below a millisecond would not
  show, and the slow case waits instead of keeping a real drive busy.
- **A main with PR 312 but without PR 315 must not be built on the PC**: `wsl-build.sh`
  merges the shader list after `mkgp2-files.txt` was written, and the settings
  program then refuses the right files. PR 315 takes the list out.

## 112. Left running for days (2027-01-01)

[uptime.md](uptime.md). `uptime_census.py` lists every value that only grows,
`uptime_check.py` puts them just short of 2^31 or 2^32 and plays on. Repaired:
Aurora ended the game when its palette numbers were used up (after weeks), and the
date stayed behind after a sleep or a pause.

## 113. Other people's computers (2027-01-01)

[requirements.md](requirements.md). No graphics card, only the processor to draw
with, or no memory left on the card: a window now says so (before: a black
window, or an unexplained end). A processor of 2006 (qemu) computes the same
and links with a new one; one core keeps the pace; Direct3D 11 and the old
shader compiler draw the same test pictures (CI's Windows, software).

Found on the way: asking DXGI for the card's memory while Vulkan draws hung
3 of 20 starts under Wine, in the line after `space:`. The game only asks when
Direct3D draws.

## 114. The candidate moved to b2af5f4e1 (2027-01-01)

PR 317 to 322 since `32fe5e901` (section 111).

- Pictures: `screen_check.py`, plays boot, menus, card, test, gp: 49 pictures,
  all equal to the last candidate's to the pixel (taken on `e05542483` with
  half of PR 322; its other half, the wait for the disc, draws nothing).
- Cards: `card_life.py --games 2`, 0 problems.
- Wine: `windows_check.py --build`, every check.
- Lane 2, on `2a6c9ffa4`: the 55 Grand Prix courses with ASan, nothing new (Linux).
- Is a game that merely stands still taken for one that hangs (PR 320's `hang:`
  lines)? `standstill_check.py`: stopped 24 times in one play, one of two linked
  copies stopped for 15 s at the entry and in a race, no answer from the disc for
  15 s (Linux); minimized for 16 s (Wine). Never. Repaired before by reading: a
  sleep that begins outside the watch's own 20 ms wait, and the wait for the disc
  without the launcher's window ([interruptions.md](interruptions.md)).
- Not tried: real Windows, a real sleep.

## 115. How late the sound is (2027-01-01)

[sound_delay.md](sound_delay.md). A sound is handed to the device 7 to 14 ms after
the game asks (the cabinet, calculated: 7.5) and waits 10 to 20 ms in it (15), so
the delay was left alone. Repaired: a slow disc image stopped the sound with the
game, and a game kept still for more than 1.6 s repeated its last 2.2 s of music.
Linux and Wine; not real Windows.

## 116. Wheel, pedals and keys against the cabinet (2027-01-01)

[controller.md](controller.md), "Measured against the cabinet"; `input_check.py`. Both
ends, the centre, left against right, the pedals' free play and the steps are the
cabinet's. Repaired: a steering key let go was felt 3 frames late, and a wheel's
pedals counted as half pressed until each had moved once. New setting `pedalrange=`.
Linux with made-up controllers.

## 117. The next player's card after a play that was left (2027-01-01)

A long soak run with graphics stopped at a card play: the card was held at the
slot and never taken in. Every build before this one does it. The reader's
"still waiting for a card" (`g_cardInsertWaiting`, `Sci2CardRW.cpp`) can stay set
when a play without a card goes past the card screen; the cabinet forgets it on the
game over screen (`CardSession_Reset`), which every play there passes. The port's
Esc menu leads from a selection screen or a race straight to the title, so the next
card screen only asked for the old reply again and never told the reader to take the
card in. That play then ended at the game over screen, and the card after it
worked. Now the title screen forgets the card session too
(`port/patches/src/game/clFlow.cpp.patch`).

Checked with `soak.py`'s plays on Linux without graphics: card, selection left at the
class screen, card: unread before, written after; the same left at the character screen; left
at the card screen and then in a race with the card in (new play `quit`), card: written.

A second way into the same fault came out of 85 minutes of play later: a card bought
for a play that is then left stays in the unit with nothing written on it. The reset
keeps the flag while a card is in, the next card screen gives the blank card back,
and again nothing asked for the player's own. The title screen clears the flag
itself now. New play `fresh` in `soak.py`; bought and left, then a card: unread before, written
after.

In the first of the two changes `input.txt`'s text in memory grows in blocks of 64 KB that stay
where they are. It was one piece that doubled: with a wheel it gains some MB an hour,
and each doubling copied all of it in the middle of a race. The dump's file is the same
to the byte (119 KB of wheel and pedals, before and after).

## 118. The candidate moved to 470576941 (2027-01-02)

PR 324 to 336 since `b2af5f4e1` (section 114).

- Pictures: `screen_check.py`, plays boot, menus, card, test, gp: 49 pictures, all
  equal to the last candidate's to the pixel.
- 85 minutes of play beside `b2af5f4e1` with naari3's settings and every record on: the same
  memory, disk and frame times ([soak.md](soak.md), "With all the records on"); on main with PR
  332. It found the two card faults of section 117.
- Cards: `card_life.py --games 2`, 0 problems; the plays of section 117.
- Wine: `windows_check.py --build`, every check. Lane 2 held the window for 75 s and made it
  crash and hang there (PR 333).
- Not tried: real Windows, except the window checks of Windows CI.

## 119. A play left through the Esc menu, everywhere (2027-01-01)

Every kind of play was left at every screen and in between, and the game's
variables, heap and sound were held against those after the program's start and after plays that
ended by themselves: `port/tools/leave_check.py`, [leave_check.md](leave_check.md). Seven
things of the play stayed for the next one, in every build so far:

- the card in the unit: the next play went on with it as the same player;
- races in a row, the kart chosen with the card, half-done printing on the card;
- 35 to 60 KB of the game's heap from the continue screen;
- the title of the race before, when going from the results to a selection screen;
- voices and music of the result screens over the silent title.

All repaired; a play that ends by itself is as before.

## 120. The candidate moved to 6339552f3 (2027-01-02)

PR 338 to 342 since `470576941` (section 118).

- Pictures: `screen_check.py`, plays boot, menus, card, test, gp: 49 pictures, all
  equal to the last candidate's to the pixel.
- The game's own part of a frame: median 1.9 ms, 99 % 2.7 ms against 2.0 and 2.6 ms, no
  difference ([soak.md](soak.md)).
- Cards: `card_life.py --games 2`, 0 problems. A linked versus left through the Esc menu
  at 8 places, and a whole versus after each: `vs_leave.py`, [leave_check.md](leave_check.md).
- Wine: `windows_check.py --build` on fresh builds of this commit, every check.
- Not tried: real Windows.

## 121. Items, hops and the drift shield, looked at and listened to (2027-01-01)

`port/tools/item_shots.py` (new) stops a race frame by frame and takes each of the 158 items
held, used and striking the player; `--hops` takes the hops, the shield a drift gives and its
smoke. Linux, software renderer.

- 16:9 without hires, all items; 16:9 with the hires folder, all items; 4:3 for the items
  with an effect on the whole screen; hops in 16:9, 4:3 and with hires.
- Repaired: in 16:9 a boost (mushrooms and every item with a dash) showed two vertical
  seams at the 4:3 edges, in every build so far ([widescreen.md](widescreen.md), "Known
  gaps"). 4:3 is as before.
- Repaired (test tool): under `clock hold` a kart that stood still was never driven
  on by `autodrive` ([control.md](control.md)).
- Sound: the lockstep build now compares the game's calls of the sound library
  ([gx_check.md](gx_check.md)). All items given and used, 239,183 frames, and races of the new
  automatic driver with items and hops, 106,947 frames: which sound starts or ends in which frame,
  its volume, pan, pitch and effects, 0 differences. An error put in on purpose (pan one
  off) was reported. What the library makes of the calls: section 99.
- Not a fault: hugging the inner wall of the course's first curve, the camera goes through
  the billboards there and one fills the picture for some frames. The same in 4:3 without
  hires, and the game's camera code equals main.dol's.
- Not tried: real Windows.

## 122. Copies of the screen and effects over the whole screen (2027-01-01)

After the boost's seams (section 121) every place where the game copies the screen or
covers it was looked up in its sources and looked at ([widescreen.md](widescreen.md), "Effects in
front of the camera").

- Repaired, in every build so far, 16:9 only: in the challenge demos and attract demos the
  sides stayed lit while the picture faded to black; the snow of Wario's colosseum (long round) and
  the embers of Bowser's castle stopped at the 4:3 edges; the rings of the kart roulette did
  not reach the corners. 4:3 is as before.
- Nothing found in the copies themselves: fade, iris, flash, shake, roulette, kart
  shadow, camera photo, the menu's backdrop, at whole and odd scales, with
  anti-aliasing, with hires, and with the window's size changed in the middle of each.
- Repaired, 16:9 only, seen on the way: the band of cup, round and course select was 4:3 wide in every
  other picture while it opened, and the first picture of some pages was; a thin upright line right of the course
  select; in the attract loop the checkerboard behind the title logo and the drivers' portraits
  ended at the 4:3 edges, and Mario's fist was cut off.
- Repaired, every shape from scale 2: a dark upright line through the logo of the first title page.
- `MKGP2PC_TRACE_WIDE=late` and `=gap` find such places without looking at pictures.
- The photo of a (made-up) camera was seen on the camera screen and in the race's portrait, 16:9 at 1.4 and 2.25, and 4:3.
- `item_shots.py` learned `--what screen`, `--only` and `--scene` (any flow on any course).
- Not tried: real Windows.

## 123. Items, shields and smoke the first time they show (2027-01-01)

Since PR 344 the automatic driver uses its items and hops in the turns (the
hop's drift holds a shield), so the races of the measuring tools now show
what earlier ones never did. Measured in the cloud (Linux, Vulkan in
software), so only counts, no times: `sanitize_play.py` on the graphics
build with `MKGP2PC_HITCH_LOG=1`, each play in a user folder of its own (no
pipeline list of its own: the first start on a new machine, with only the
shipped list).

New in the log for this: `race events:` and `hitch:` lines end with
`hires +N (KB)`, the high-resolution pictures handed to the GPU; with
`MKGP2PC_HITCH_LOG` the driver writes `autodrive: item N used`,
`autodrive: dash mushroom used` and `autodrive: drift (shield) begins`
lines with the retrace; `spike:` lines name the frame's new texture objects
(`textures +N (KB)`), so a long frame on the PC tells whether textures came
with it.

What a running race (after its first 120 frames) met, with the shipped list
of 1,282 rows:

| Plays | Races | Races with a pipeline not prepared | Pipelines |
| --- | --- | --- | --- |
| Grand Prix, every course, two races each | 109 | 51 | 134 |
| Time attack, every course, two races each (only the dash mushrooms) | 109 | 4 | 4 |

With items (the player's and the seven others', the shields, their
smoke) a race met one or two pipelines not prepared on average; without
items almost none. They come a little after items and drifts, not at the
first one of a race: the eight karts' items and effects differ from race to
race. 100 new rows from these runs went into the shipped list (1,282 ->
1,382). Then every Grand Prix course again, with hires and `--wander 20`
(the driver leaves its line now and then: grass, water, walls): 4 of 57
races met 6 pipelines, all late in the race; those 5 rows make 1,387.
A course played twice, once in a fresh user folder and once in the same
folder again: 0 in either (the list already held them). A played list keeps
growing slowly, as in section 36.

Textures: a running race makes 120 to 240 texture objects new to Aurora
(3 to 4 MB of the game's data; 2 to 16 MB handed to the GPU in the first
race, less in the next, which finds many among those Aurora has already
made). All come from the HSD archives (`.dat`) read while the course loads:
the countdown, lap and position pictures, items and effects, drawn for the
first time. Aurora makes a texture when a draw on its FIFO thread samples
it (`resolve_sampled_textures`); there is no way to make one without a draw,
and drawing the port's own triangles between the game's would change the
game's GX state, so they are left as they are. Whether such a frame is long
on a real PC shows in the `spike:` line (next_pc_build.md).

Sound: no sample or group is loaded while racing. The only files opened
are the commentator's lines and the music (`live_*.dsp`, `bgm*.dsp`, 13 KB
reads), as on the cabinet (section 67, the disc image read ahead).

Hires (`/tmp` pack of the cloud, built-in filter, courses x4): 0 pictures
handed over while driving. After the goal the result screen's pictures
(`sp_res_no_s.tpl`, `tpl2_sp_res_no_2.tpl`) arrive 1 to 4 MB at a time
over a few frames: the race is still live for the hold of section 76, so
they are not held. Left so: a hold there would stand the result screen
still for as long as the loading takes.

## 124. The candidate moved to ee0489758 (2027-01-02)

PR 343 to 356 since `6339552f3` (section 120).

- Pictures: `screen_check.py` at 4:3, plays boot, menus, card, test, gp: 49 pictures, all
  equal to the last candidate's to the pixel. At 16:9 what sections 121 and 122 repaired differs.
- The game's own part of a frame: median 2.0 ms, 99 % 2.8 ms against 2.0 and 2.7 ms, no difference ([soak.md](soak.md)).
- Cards: `card_life.py --games 2`, 0 problems.
- Wine: `windows_check.py --build` on fresh builds of this commit, every check.
- Not in it: PR 359 (first use of item effects), merged while these checks ran.
- Not tried: real Windows.

## 125. 16:9: the sides of all courses, the podium, network versus (2027-01-02)

- Things in 3D at the left and right edges: every decision not to draw
  something read, and all 32 Grand Prix courses compared with the same race
  drawn without culling. Nothing vanishes or pops in at the sides
  ([widescreen.md](widescreen.md), "Culling"). Nothing changed.
- The podium (and the challenge result, the opening demo): the confetti fell
  across the 4:3 width only, and the blurred onlookers in front were cut at
  the 4:3 edges. Repaired.
- Network versus, waiting room to result, LAN and internet room, 16:9 at
  scale 2.25: nothing wrong at the edges. Found on the way: the picture was black for a
  retrace each time a cabinet waited for another
  ([cabinet_link.md](cabinet_link.md), "Black pictures while a cabinet
  waited"). Repaired.
- Linux, software renderer. Not tried: real Windows.
## 126. Outside the race, other settings, and textures made while loading (2027-01-02)

Section 123 went on: the screens outside the race and the settings, the
textures a race draws for the first time, and the result screen's
high-resolution pictures. Measured in the cloud (Linux, Vulkan in
software): counts and bytes, not times.

Pipelines not in the shipped list (1,387 rows), each play in a user folder
of its own:

| Plays | Settings | Pipelines not in the list |
| --- | --- | --- |
| `screen_check.py shoot`: boot and the attract loop with its demo race, the card screens without a card, the menus, a Grand Prix race with its results and podium, the test mode | 4:3, 16:9, 4:3 + hires, 16:9 + hires, 16:9 + MSAA 4x | 0 in each |
| `card_life.py --real-speed` on the graphics build: a card the game made, two plays before its renewal, the renewal (two coins) and plays of the new card | 4:3 | 6, all in its races (items and effects) |
| `link_soak.py --gfx`: linked versus of 2 copies (cards, items every 5 s) | 16:9 + hires | 7, in the race |
| the same with 4 copies | 4:3 | 5 in each copy's race, all among those 13 |

Settings change no pipeline, as lane 2 found: MSAA makes every pipeline for
the sampled frame buffer, from the same list. The 13 new rows make the
shipped list 1,400. In the linked races every copy handed 0 KB to the GPU
while running (the textures of the next part). The two-copy play then
stood in the result screens longer than `link_soak.py` waits (the copies
ran at a third of the speed in software, still moving from screen to
screen), so only its first race counts; `card_life.py` at real speed said
`REMAIN 48 after the renewal and 1 game(s)` where the time attack after the
renewal was played twice (the coins grew twice): its count, not looked
into further.

### Textures made while loading

Aurora makes a texture at the first draw that samples it, on its FIFO
thread: reads the data, converts it and hands it to the GPU in that frame.
Section 123 left that as it was because a texture could not be made
without a draw. It can: after `aurora::gx::fifo::drain()` the FIFO thread is
idle, and `texture::resolve_static_texture` /
`resolve_static_palette_texture` may be called from the game's thread
inside a frame (where `hires_ask` already asks Aurora's texture code for
pictures).

- The conversion of the HSD archives (`port/platform/data/hsd_archive.c`)
  records every image it meets (TObj image and palette, every frame of a
  texture animation), and the TPL conversion (`data_loaded.c`) every TPL
  image, with what the game's texture object will hold (size, format,
  mipmaps and their last level).
- In each frame of a loading scene (not in a race: 3 ms; a race's first 120
  frames, the course loading: 8 ms) `mkgp2pc_tex_ahead` (gx_shim.cpp) makes
  them: a texture object as the game makes it, marked not to be cached by
  object, through `mkgp2pc_make_ahead`, added to Aurora's
  `lib/gx/texture.cpp` by `port/gfx/CMakeLists.txt`. Only Aurora's content
  cache (keyed by the data's hash, size, format, levels and palette) keeps
  it; the game's first draw hashes its own object, finds the texture there
  and hands nothing to the GPU.
- Later in the race what is left is dropped (made at the draw, as before).
  The log says once a race `textures: N made ahead since the last race (KB,
  ms in frames), M left to their draw`. `MKGP2PC_TEX_AHEAD=0` turns it off.

The same Grand Prix race (cup 2 round 1, autodrive), the build before and
after, each with the shipped pipeline list:

| | Before | After |
| --- | --- | --- |
| Handed to the GPU while the race runs | 16,641 KB (179 new texture objects) | 512 KB (one result screen texture, drawn in the frame its file is read) |
| Handed over in the race's first 120 frames | 7,016 KB | 8,820 KB |
| Made ahead before the race | - | 493 textures, 80,837 KB, 182 ms over 80 frames (software Vulkan) |
| Graphics memory at the results / after | 440 / 458 MB | 463 / 478 MB |
| With hires: most graphics memory seen | 998 MB | 1,043 MB |
| Loading (retraces from `scene 42` to `GameMain`) | 28 to 42 | 39 to 47 |

More is made than drawn (every image of the files, every frame of the
texture animations, the other characters'), about three times the bytes;
Aurora's content cache holds at most 128 MB and drops the oldest. The
pictures are the same: `screen_check.py compare` of 52 pictures at 4:3 and
52 at 16:9 with hires, 0 pixels differ in each. On the PC's GPU the
textures live in its memory, not in the 32-bit address space; the 20 to 45
MB more are about 3 to 5 % of what the cloud's software driver holds.

### The result screen's high-resolution pictures

The result screen opens its place pictures when it appears
(`sp_res_no_s.tpl`, `tpl2_sp_res_no_1.tpl`, `_1_a`, `_1_2`, `_1_2_a` for
the first place, other names for the others), in the running race, so they
were asked for then and handed over a few frames later (4 MB). Which ones
depends on the place, known only at the goal. Such files are now written
down in the hires folder (`opened_in_races.txt`; `hires: opened in the
race: ...` in the log) and asked for at the next race's loading, held for
as the course's are (`hires: N textures of M files opened in earlier races
asked for at the loading`). The same race again: 0 KB of hires in the
running race (4,096 KB the first time). The first time a place is met its
pictures still come late; all 22 place pictures would be 28 MB to hold in
every race. The attract loop's race opens `AT_demo_cut3.dat` in the same
way; it is written down as `demo`, asked for only at the demo's loading.

## 127. The candidate moved to 4ffe073aa (2027-01-02)

PR 357 to 365 since `ee0489758` (section 124).

- Pictures: `screen_check.py` at 4:3, plays boot, menus, card, test, gp: 49 pictures, all
  equal to the last candidate's to the pixel. At 16:9 the podium differs (section 125).
- The game's own part of a frame: median 1.6 ms, 99 % 2.2 ms for both, in turn ([soak.md](soak.md)).
- PR 365's textures made while loading, with naari3's settings (16:9, 1920x1080,
  scale 2.25, MSAA 4x, hires), menus to the end of one Grand Prix race, twice each, software Vulkan:

  | | `ee0489758` | `4ffe073aa` |
  |---|---|---|
  | Graphics memory, most seen | 874, 879 MB | 900, 910 MB |
  | Address space left at the end | 1,050, 1,073 MB | 1,061, 1,045 MB |
  | Course loading at normal speed (hires on, scale 0.5) | 1.5, 1.4 s (38 retraces) | 1.6, 1.5 s (38 retraces) |
  | Course loading at full speed | 26 retraces, 0.9 s (one run) | 43, 61 retraces, 0.9, 1.0 s |

- Cards: `card_life.py --games 2`, 0 problems. Linked versus of two copies at
  16:9, scale 2.25: one race to the results, no black picture in the race.
- Wine: `windows_check.py --build` on fresh builds of this commit, every check.
- Not tried: real Windows.

## 128. High-resolution pictures on and off, every screen (2027-01-02)

Every screen with `MKGP2PC_HIRES` on beside the same frame with it off, at
16:9 and scale 2.25: boot, menus, card screens, a Grand Prix with its
results and podium (`screen_check.py`), and the 55 courses at four places
each. The folder was the built-in filter's (sprites and models twice the
size); the pictures a neural enlarger made on the user's PC are not in the
cloud. Differences were looked at from the largest down, after a blur that
takes out what is only sharper. In software on Linux.

Found and repaired. None of these was an enlarged picture that has to be
drawn again; all were the program that makes them or the way the game uses
them:

| What was seen | Cause | Repair |
| --- | --- | --- |
| The outline of small text was a third too thin | characters of the 16 pixel font taken from the 24 pixel font took its outline too | the character's own outline (`mkgp2-hires`) |
| Dense kanji (書, 員, 置) were filled in | the edge was put at 50 % coverage, which the gaps of the original never go under | half way between the darkest and brightest neighbour |
| Distant roads flat and dark (Pac-Man's courses, the jungle and others) | the game's own smaller levels were put back only where Aurora took them for painted | always (`port/gfx/hires_levels.h`) |
| The jungle's puddle did not glow in the distance | five textures share their first level, so their picture, with another that has other smaller ones | levels told apart by their content |
| 21 textures had no smaller levels | the first disc file read decided | all files together |
| Shooting stars of the Rainbow course with a tail too long or too short, and other added light | the colour of transparent texels: filled from the neighbours, and read as black where CMPR has one | not filled where the material ignores the alpha; the console's colour |
| A rim of the background three times as wide round holes (Yoshi Park's wooden floor) | the faint outer end of the enlarged alpha still writes depth | the game's own edge for 229 cut out textures |

An older folder is brought up to date by the game in the background, in a
few seconds (`sources.txt` version 2; `hires_textures.md`). `mkgp2-hires
--check` is new and lists the pictures an enlarger changed most.

What is left is edges that are only sharper. Not faults: the lens flare that
comes some frames later after a single step (the harness), and text a little
brighter because its strokes are no longer half grey. Two long sweeps of more
than eight courses each ended with the address space full
(`std::bad_alloc`): the software driver's textures are in the same 4 GB and
frames that are skipped keep theirs; the sweep was done in groups of eight.

## 129. The race's late files read ahead, the card written aside, and a short check (2027-01-02)

Linux only, in the cloud (software Vulkan driver); not yet on Windows.

**The result screen's pictures.** The result screen opens its place
pictures in the running race, and which ones depends on the place (section
126). At each race's loading the port now reads every file of the families
a race opens late from the disc itself (`mkgp2pc_race_files_ahead` in
port/gfx/gx_shim.cpp, with `mkgp2pc_dvd_file` / `mkgp2pc_dvd_read_file` of
port/nogfx/dvd_min.c, which go round the game's open hook): the six place
pictures are known without a race (`sp_res_no_s.tpl`, `tpl2_sp_res_no_1.tpl`
and the like; a digit run stands for any number, so all places come with
them, 21 files), and the attract loop's demo cuts (`AT_demo_cut2.dat` ...,
16 files) at the demo's loading. A file a running race opens that is not in
a known family is written down in the user folder (`opened_in_races.txt`,
no longer the hires folder) and its family read from the next race on. The
disc's TPL files are zlib streams after an 8-byte header (the unpacked
size, little-endian; ZlibInflate_BufferToBuffer), unpacked with zlib's
`uncompress`; the .dat archives are converted whole
(`mkgp2pc_hsd_archive_file`). Their textures go to the content cache with
the course's (section 126), their enlarged pictures are asked for and held
for at the loading; the copies are freed, and their records forgotten, at
the next loading. The log: `race files: 21 files the race opens late taken
ahead (1797 KB of textures read, 21 textures, 21 hires pictures asked for)`.

| GP cup 2 round 1, first race, empty user folder | before | now |
|---|---|---|
| running race: texture data to the GPU, plain | 1,024 KB | 0 KB |
| the same with hires | 4,096 KB | 15 KB, no picture |
| address space taken, hires, at the most | 3,014 MB | 2,990 MB |
| GPU memory, hires, at the most | 1,043 MB | 1,043 MB |

The 28 MB of all places' enlarged pictures are held in every race now;
the address space has room for them (with the cloud's hires folder the
largest free piece at the result was 308 MB). On the PC the pictures are in the GPU's own memory.

**Long frames from anything but drawing.** A card play of six games on the
build without graphics under `strace -f -T` (file, descriptor, network,
memory and sleep calls of every thread): on the game's thread no call took
longer than 2 ms. Sound streaming and disc reads are 13 KB reads from the
image (1.6 ms at the most, section 67's read ahead), the log a few lines a
race (`stderr` unbuffered, into the file), allocations a few hundred `brk`,
the link's sockets non-blocking, the backup memory written by its own
thread. What did wait: every card write (`file_save`, command 0x53) called
`fsync` (`_commit` on Windows) on the game's thread, 0.25 ms here but up to
tens of milliseconds on a Windows disk, six or seven times a play. Now
`mkgp2pc_save_write_later` (port/platform/runtime/save_file.c) writes the
new file on the game's thread, which still catches a read-only file or a
full disk at once, and puts it on the disk and in place of the old one on a
thread of its own. As a real unit does while it writes, the next answer to the game's
question (ENQ) says the job still runs (status `--3`, as the `busy` card
fault of extra_plays.py); the game asks again some 160 ms later, and that
answer waits for the thread if it is not done yet (it always was in the
cloud) and is the same as before: an error when another program holds the file without
letting it be replaced (save_check.py, Windows CI), success otherwise. Always one such answer, whatever
the disk takes, so playbacks take the same turns; a card write now takes
the game some 160 ms longer than before (a real unit takes longer still). The card file is read or written again and
its lock given back only once that thread is done (`mkgp2pc_save_wait`).
Every way out waits for it as well: `mkgp2pc_baseboard_flush`, which a
reset (execv, TerminateProcess), closing the window and the Esc menu's end
all call past atexit, waits first. A crash in those moments leaves the old
card whole (the new one is `card.bin.new` until the rename), as a crash
just before the write would. card_life.py, 6 plays: 0 problems, no `fsync`
left on the game's thread; 8 plays with the thread held 0.7 s before each
write (a play left in the race, the game closed between plays): 0 problems.

The records of the files read ahead are forgotten with their copies
(`mkgp2pc_array_forget`, also those the graphics layer took already,
`mkgp2pc_tex_forget_hook`), and their reads are left out of the disc counts
of the `race events` / `hitch` lines.

**The check.** `sanitize_play.py --gfx` plays on the build with graphics,
each play with its own user folder, and fails when a race's `race events:`
line says the running race compiled a pipeline, handed more than 64 KB of
texture data or an enlarged picture to the GPU:

    python3 port/tools/sanitize_play.py --gfx --only gp_cup2_round1

about a minute in the cloud (`MKGP2PC_BACKEND=vulkan MKGP2PC_ALLOW_CPU=1`;
add `MKGP2PC_HIRES=1 MKGP2PC_HIRES_DIR=...` for the enlarged pictures). It
warns when the pipeline list beside the executable lacks pipelines of the
shipped one; an executable without the list failed it with `pipelines
+112`. build-linux32.sh now merges the shipped list into the one beside the
executable, which it used to leave as it was (1,387 rows against 1,400).

Pictures: screen_check.py boot, gp, menus, card, test at 4:3, 0 pixels
differ from 4ffe073aa.

## 130. The repair of an older folder of enlarged pictures made safe (2027-01-02)

Section 128's repair rewrote pictures in place of the old ones, kept nothing,
could take somebody's own picture for an old one, and ran with every core also
in a race. A folder an outside enlarger made takes its owner an hour, so now
what is replaced is kept, and the rest as in
[`hires_textures.md`](hires_textures.md) ("Bringing an older folder up to
date"). Tried on Linux, with a folder of the version before (15,659 pictures,
built-in filter); a folder made by the neural enlarger is not in the cloud:

| | |
| --- | --- |
| Whole run | 8,098 pictures replaced, 112 added, 5 s with 3 threads; the result as section 128's but for the lights: 23 keep the picture they had (less than 3 of 255 apart on average), and the three below |
| `--restore` | every file byte for byte the old one |
| Killed (SIGKILL) six times at different moments, then run through | no broken picture, result byte for byte that of one run |
| 150 MB free; read-only disk; folder above not writable | nothing replaced, said in the log and the menu |
| 164 pictures drawn over (mirrored or thickened characters, other colours, turned) | 157 untouched; 7 were so like the original that they passed: 6 got the edge of their alpha, 1 light its empty part |
| 62 pictures as an enlarger makes them (twice the size again, sharpened, noise) | repaired, opaque texels changed by at most 1 of 255 |
| Race during a repair (slowed down so that it lasts) | no file and no CPU time from the loading to the results, and in the attract loop's race; goes on in the menus |
| Frame time in the boot and title screens, normal speed, with and without the repair | median 16.7 ms, 99 % 16.9 ms for both |
| Game killed during it | the program ends too |
| The build before it at the repaired folder, then this one again | no picture changes (`repaired.txt`; without it 167 edges were cut a second time, found while the next candidate was checked) |

Also repaired: three textures of added light among the sprites (the glow of
the item choice and the count-down) were still filled in their empty part, in new
folders too.

## 131. When graphics go wrong: the crash report's time limit, memory, monitors (2027-01-02)

Linux and under Wine only; the report's limit also in CI on Windows
(Direct3D 12 by software). What was there already (docs/port/interruptions.md,
2026-12-31): a lost device, a minimized or covered window, a resize,
a standstill as after sleep.

- **The crash report stood 10 minutes** once on CI's Windows with no
  graphics memory left. It now has a time limit (port/gfx/diag.c, dumps.md
  "When the program dies"). A watch thread made at the start is woken when a
  report begins. A part taking more than 30 s, or the whole more than 120 s,
  ends the program with the crash's code. The log then says which part
  stood, and the folder keeps what came before. Tried with
  `MKGP2PC_REPORT_STAND=memory`: Linux 5 s after the crash with
  `MKGP2PC_REPORT_PART_S=5`, under Wine 24 s with 10 s (`crash.dmp` alone
  took 4 s there). `gfxtest.py --only stand` runs in CI, where a lost device
  is followed by a report that stands. A crash without it still completes
  in about 1 s.
- **The program's 4 GB.** An allocation that fails shows up as a crash
  somewhere else. With `MKGP2PC_SPACE_TAKEN=2300` it was a `std::bad_alloc`
  in Dawn's shader compiler; with 2700 it was the compiler's own error
  (SIGILL in `tint::InternalCompilerError`). The report now has `crash:
  memory: N MB of the program's 4 GB free, the largest piece M MB` (1 MB in
  both). Below 128 MB free, or with no piece of 64 MB, it adds "nearly all
  taken, most likely why it ended". The first process then shows a window
  of its own (reset.c, `mkgp2pc_reset_space_full`): the memory ran out, and
  hires textures and anti-aliasing use less when off. An ordinary crash in
  the attract loop showed 1,539 MB free and no such words.
- **The card and the records.** The last part of a report brings the backup
  memory up to date and waits for a card write still under way (census.md
  129). Tried with a temporary crash right after a card write, with the
  write's thread held 1.5 s: the new card was in `card.bin` and no
  `card.bin.new` was left. The device-lost and graphics-full ends call the
  same flush before their report. The settings (`mkgp2-pc.ini`) are written
  when they are changed, never at the end.
- **Monitors.** `port/tools/display_check.py` (Xvfb with openbox, xrandr,
  xdotool) runs the game in the attract loop. In turn it splits the screen
  into two monitors, adds a second, moves the window onto it, takes the
  first away and then both, minimizes, restores and moves the window back.
  The game ran on through each, under Linux and under Wine (retrace counts
  moving, no crash or hang). Xvfb cannot change its resolution, and the
  display scale cannot be changed in the cloud. On Windows SDL resizes the
  window's pixels and Aurora makes the surface anew, the same path as a
  resize (gfxtest `sizes`, CI). next_pc_build.md item 19 asks for another
  scale, another resolution and a monitor unplugged on the PC.

## 132. The candidate moved to c6f1430dd (2027-01-02)

PR 366 to 377 since `4ffe073aa` (section 127).

- Pictures: `screen_check.py` at 4:3, plays boot, menus, card, test, gp: 49 pictures, all
  equal to the last candidate's to the pixel (enlarged textures off; with them on the
  picture changes as section 128 says).
- The game's own part of a frame: median 1.7 ms for both, 99 % 2.3 and 2.4 ms, two runs each in turn.
- With hires, 16:9, scale 2.25, MSAA 4x, one Grand Prix, the built-in filter's folder:
  graphics memory at most 485 MB (`4ffe073aa`) and 491 MB. Lowest free address space 1,394 and 1,417 MB.
- Course loading at normal speed (hires, scale 0.5, software Vulkan): the long frames of the
  loading add up to 0.47 s before and 0.63, 0.79 s now (one and two runs): the late files of
  section 129 are read there.
- Cards: `card_life.py --games 10` (restart, closed in the race, power cut): 0 problems. Ended
  while a card is being written, with every `fsync` held 0.7 s: closed three times, the new
  card is there; SIGKILL four times, the old one is whole.
- Linked versus of two copies with cards, 16:9: one race, ranks and laps agree.
- Cards, versus, memory and times were measured at `0084da930` (PR 375). After it came PR 376
  (crash reports) and 377 (the picture program only); the pictures and the Wine check are of this commit's files.
- Wine: `windows_check.py --build` on fresh builds, every check.
- Not tried: real Windows.

## 133. The relay when direct does not get through, and a relay of one's own (2027-01-02)

Linux only (network namespaces, nogfx build), the Windows exe's code under
Wine only through net_check.py. Whether the live server uses Cloudflare's
relay or one of its own is the owner's choice; neither is set up
(internet_play.md, "After the choice").

- **When to relay.** Before, a cabinet relayed only behind a symmetric
  router. Behind a firewall that drops every datagram it did not ask for,
  direct never got through and nothing changed. Now a member of the room
  that has sent nothing for 12 s after its address came makes the cabinet
  ask for the relay (`MKGP2PC_LINK_RELAY=auto`, netmeet.c `NO_DIRECT_MS`;
  netlink.c tells netmeet.c what it heard). With no relay named anywhere,
  everything stays as before.
- **A relay of one's own.** The Worker hands out coturn credentials made
  from a shared secret (`TURN_SERVER`, `TURN_SECRET`; room.js
  `relayFromSecret`) that end after a day; `src/worker.test.js` runs
  index.js under Node with both kinds of relay, in CI.
- **A relay in the settings.** It was broken since PR 178: the user name
  and password were read into the buffers that `turn_found` copies into
  and compares with, so they ended up empty and the relay was never
  asked. And the room refused the relay's address, because the request
  left out `relay=1`. Both fixed. The launcher passes `relay`, `turn`,
  `turn_user` and `turn_pass` from `mkgp2-pc.ini`.
- **Measured** with `link_conditions.py --netns` and `net.sh
  BLOCK_DIRECT=1`:
  - 2 and 4 copies through coturn, each a whole race. The copies agree on
    ranks and laps and their times are within 0.014 s.
  - The item button comes back after 66-83 ms relayed and 65-84 ms direct
    with 4 copies, so the relay adds nothing measurable here. On real
    lines the extra is the detour to the relay.
  - With the relay from the settings over 80 ms, 10 ms jitter and 1 %
    loss: a whole race, the item button at 190 ms on the client.
  - `link_conditions.py` now fails when the copies are not in one race.
    Before, two copies racing alone passed, as "agree".
- **Secrets.** The dump folders' `state.txt` (gfx and nogfx) writes
  `hidden NAME` for the room name, the relay's user and password, and any
  MKGP2* name with PASS, SECRET or TOKEN in it. Checked with a recording
  and a crash: none of the values appear in any file written. The log
  never printed them.
- **PR 376 follow-up (lane 2's reading).** A report cut off by the time
  limit now tells the first process it is incomplete, so on Windows that
  process logs it and keeps `dumps/ended_*.log`. Before, it was marked
  complete. Cut before the folder exists, it names none. The start of the
  part is kept in 32 bits, so the watch thread always reads it whole.

## 134. The update rehearsed again, with the repair of the enlarged pictures (2027-01-02)

Under Wine, `e83af8e2` (the build on the PC) to `c6f1430dd` plus the repair below; no real Windows.

- The old Windows build, built again, played twice with a test card through the launcher, 16:9,
  scale 2.25, MSAA 4x, hires with courses x4, one dump. The stand-in for the PC's folder was made by
  the November generator with another enlarger (Lanczos, median, strong sharpening, grain): 17,968
  files, 5.3 GB, no `sources.txt`.
- The new build copied over it as `wsl-build.sh` does: no file gone, two new ones (`README.txt`,
  `mkgp2-files.txt`), ini, card, `backup_ram.bin`, logs, dumps and hires untouched. The ini was
  still the same after the first start, and the old card played on.
- First start: the repair began, stood still in the race and was cut off by the quit at 5,067 pictures. Second start: through, 8,230
  pictures, each kept original equal to the pack's. Third start: the repaired text on screen.
- Alone, in the game's way (`--follow`, one idle thread): 101 s, 218 MB more on the disk. The
  originals kept are what costs: 8,230 files.
- `--restore`: 5 s, all 17,968 files equal to the pack by md5, no folder of originals left, and the next start
  repaired nothing. Done twice.
- Repaired in the generator: in I4 and I8 the colour is the alpha, so a harsh enlarger's filled empty
  part looked like "somebody else's picture" (the item choice's glow, 512x64). There the shape alone decides now,
  unless the picture has colour. The built-in filter's folder comes out byte for byte as before.
- Wine only: with the 1,400 prepared pipelines the software renderer leaves 360 to 490 MB of the 4 GB, and below
  600 MB the game refuses enlarged pictures ("not loaded for lack of room"). The same start with one
  pipeline has 1,914 MB and loads all of them, so look at hires pictures under Wine with
  `initial_pipeline_cache.db` and the user folder's `pipeline_cache.db` moved away. On Windows
  the driver's memory is not in this count; the `space:` line of the PC's log tells.

## 135. The candidate moved to 1034a437e (2027-01-02)

PR 379 to 381 since `c6f1430dd` (section 132): full screen (off by default), the relay when direct
does not get through, the item choice's glow in the repair of a hires folder.

- Pictures: `screen_check.py` at 4:3, plays boot, menus, card, test, gp: 49 pictures, all
  equal to the last candidate's to the pixel.
- Cards: `card_life.py --games 2`: 0 problems.
- Wine: `windows_check.py --build` on fresh builds, every check (one player, demo, versus, pictures, pause and menu, motion).
- The rehearsal of section 134 was made with `c6f1430dd` and the repair of PR 381.
- Not tried: real Windows.

## 136. How much delay a linked race stands; the wheel's motor on a force feedback wheel (2027-01-02)

Linux only. The Windows build was checked under Wine only, and no real
wheel was used.

- **Delay.** `link_conditions.py` ran 2 and 4 nogfx copies, one race per
  condition:
  - round trips of 0, 50, 100, 200 and 300 ms with 10 to 60 ms jitter and
    1 to 5 % loss;
  - at 200 ms, one client held still for 2 s, and in another race for
    3.5 s.

  All races finished, and every copy agreed on ranks and laps. The only
  exception was the 3.5 s stop, which ended on the link error screen, as
  intended.
- **What the delay changes.** The wheel and pedals act at once at every
  delay. The item button on a client takes 66 ms plus one more round trip.
  The host waits a few dozen times a race, a frame or two each time.
- **Where it stops playing well.** Up to 200 ms round trip the race speed
  holds. At 300 ms with 5 % loss, a race of two still plays, but in a race
  of four the host waited 239 times and 9 to 17 seconds ran slower.
- **The margin.** A client may stay silent for 3 s less the round trip.
  The table is in internet_play.md, "How much delay a race stands".
- **Wheel force.** The game sends the cabinet's wheel board, every frame,
  a position, a spring, a damper and a vibration. The PC passed on only the
  vibration, to rumble motors. With `force=<percent>` in `MKGP2PC_PAD` (ini
  `[pad]` `force=`, default 0 = off), the rest now goes to SDL's spring and
  damper effects and a constant force (`input_pad.c`). `drive_board.c`
  keeps the last whole packet for this (`mkgp2pc_wheel_force`).
- **Checked with the test wheel** and `MKGP2PC_PAD_FORCE_TEST=1` (the
  commands go to the log), in a solo race on autodrive:
  - the spring rises to level 40 and the damper to 30 over a second at the
    start;
  - kerbs give ±88 and the end of a drift ±127;
  - everything falls back to 0 after the goal.

  The test wheel without that variable has no force feedback, so the
  program logs "nothing changes" and keeps rumble.
- **Not covered.** The direction and the strength on a real wheel are
  next_pc_build.md item 22. The table of commands is in controller.md,
  "Wheel force".

## 137. The start made shorter; the candidate moved to e37db5291 (2027-01-02)

PR 383 and 384 since `1034a437e` (section 135).

- Start: the shipped list of pipelines grew from 780 to 1,400 rows and was made on one thread at every
  start. Now on up to four (start_time.md): Direct3D 12 in CI 57.3 to 35.0 s at a first start, 2.4 to 1.4 s later;
  Linux 14.6 to 5.0 and 10.5 to 3.4 s. The repair of a hires folder adds at most 0.4 s.
- Pictures: `screen_check.py` at 4:3, plays boot, menus, card, test, gp: 49 pictures, all
  equal to the last candidate's to the pixel.
- Cards: `card_life.py --games 2`: 0 problems.
- Wine: `windows_check.py --build` on fresh builds, every check.
- Not tried: real Windows.

## 138. Four players on a long, lossy way no longer slow down together (2027-01-02)

Linux only (nogfx copies on one computer, `link_conditions.py`, one race
per condition). The Windows build was checked under Wine only.

- **Where the time went.** At 300 ms round trip and 5 % loss, four copies
  had 5 to 17 seconds a race under 0.95 of the race's pace. Each of delay,
  jitter and loss alone kept pace, and four copies without loss did too, so
  it was neither the computer nor the reordering. Logged per event: a few
  times a race, three or four datagrams in a row to one client were lost,
  more than the fill-up of the next datagram covers at that distance. The
  client stood still until the repeat, 22 frames. Then the 22 frames came
  at once, and the host's pace rule (`mkgp2pc_link_backlog`) waited a
  retrace for each of them in 1.4 s, so every copy ran at 0.75.
- **The change.** A count that has not grown since the host's last wait for
  that client makes the host wait for it at most once in 30 frames
  (netlink.c). A client that falls further behind is waited for as before.
  Sending each byte a second time as well was tried first and had nothing
  to send: the stop is the repeat's round trip, which no transport shortens.
- **Measured after** (four copies unless said; seconds under 0.95, host
  waits, all copies agreeing on ranks and laps in every race):
  - 300 ms, 0, 5 %: host 1, clients 0-2 (was 5-6 in the same build without
    the change); 81 waits (115).
  - 300 ms, 60 ms, 5 %: host 1, clients 2-3 (was 11-14); 92 waits (253).
  - 300 ms, 0, 5 %, two copies: host 2, client 5 (the client's own stops);
    72 waits.
  - 200 ms, 40 ms, 3 %: 0 on all; 52 waits. 0 ms: 0 on all; 19 waits.
- **Left as it is.** The client that lost the datagrams still stands still
  for about a third of a second (worst second 0.65). The item button on a
  client stays 66 ms plus a round trip (300 ms with jitter: 419-445 ms).
  internet_play.md, "Why four players on a long, lossy way ran slow".

## 138. The long run of 2 January: the test menu left for the title filled the game's heap (2027-01-02)

A run of many hours on main 1a7a7f469 with the build with graphics
(16:9, high-resolution pictures with course textures at x4, a card, sound,
a settings file, Linux, Xvfb with openbox), `port/tools/soak.py` with the new
plays below, stopped after 37 plays: in the attract loop the game stood for
good at the parts-sales screen. `TEXLoadPalette_Retry` (texPalette.cpp)
asked for 131,680 bytes of the game's heap again and again; the largest hole
was 43 KB, 40 MB of the heap was taken, and about 30 of the blocks were
512 KB texture palettes of the attract loop's pictures.

- **Cause.** The play before had gone into the test menu (flow 12) and back
  to the title, which the Esc menu's タイトル row does (and the control
  port's `flow=3,0`). The menu's destructor (clTestMode.cpp) ends with
  `SpriteSystem_EnsureInit`, which starts a sprite preload list for the
  start that follows on the cabinet, where the test menu always ends by
  starting the machine anew. While such a list is kept, sprites that are
  deleted keep their resources loaded (SpriteAnimData.cpp); only the
  selection flows end a list. The attract loop after it loaded every
  picture of every screen and gave none back: 15.7 MB taken at the title,
  39.7 MB a minute later, and a hang at the same frame each time (retrace
  4217 from a fresh start). The list also has room for 50 entries, which
  is not checked. Its constructor also stops the counting of coins into
  the statistics and their sound (`g_testModeActive`), which nothing set
  back.
- **Repair.** `PortTestMenuLink` (port/patches/parts/FlowDispatcher.inc),
  where the other things the test menu leaves were already put right,
  ends the list (nothing is on it: the menu's own sprite is deleted before
  it starts) and sets `g_testModeActive` back. With it the attract loop
  after the test menu takes at most 26.6 MB, as after a start (4 times
  6,000 frames, with and without high-resolution pictures).
- **New plays of soak.py**: `full` (full screen switched 2 to 4 times on the
  title, a selection screen and in the race, each switch must report
  "changed 0 times"), `renew` (REMAIN set to 0, the card renewed with two
  coins), `remake` (card file taken away, a new one bought), `restart` (the
  copy ended and started again in its folder). `--ini` gives each copy a
  settings file that must read the same after every play, and every card
  must pass `mkgp2card.check`. `--desktop WxH` runs each copy with an Xvfb
  screen of that size and openbox. The frame times are compared between
  the first and second half of the run.
- **soak.py itself.** `--varied` pressed right on the card screen, which
  there means playing without a card; the card play then found no card
  written. And a press in the frames right after the card is put in plays
  without it (the card stays at the slot, as a real unit does when the
  game does not take it in); the card plays now wait 30 frames.
- **Sanitizer build.** `mkgp2-gfx-san` ran out of the 32-bit address space
  before the title since the build puts the shipped pipeline list beside
  the executable (PR 367). Started from a folder without it (sanitize.md),
  16 plays with the new ones passed with no new report.

## 139. Over a long way every byte goes out five times: no client stands still for a few lost datagrams (2027-01-02)

Linux only (nogfx copies on one computer, `link_conditions.py`, one race
per condition). The Windows build was checked under Wine only.

- **What was left after section 138.** At 300 ms a frame's bytes, about
  415 to each client, went out in about three datagrams (each one filled
  up to 1,200 bytes with the unconfirmed bytes before). Three or four lost
  in a row stopped that client for the repeat, a round trip and more.
- **The change** (netlink.c `flush`): each new byte goes out
  `MKGP2PC_LINK_COVER` times in all, default 5, as long as it is not
  confirmed: after the filled-up datagram one or two more with the earlier
  unconfirmed bytes, at most 2,400 bytes. `MKGP2PC_LINK_LOSS_RUN=<n>` (for
  tests) loses n datagrams in a row to a cabinet each time. The link's log
  line now also tells the bytes handed to the wire and the extra datagrams.
- **Measured** (seconds under 0.95 on each copy, before → after; all copies
  agreed on ranks and laps in every race):
  - four copies, 300 ms, 5 %: 2-8 → 0;
  - four, 300 ms, 1 % losses of four in a row: 16-29 → 0-1;
  - four, 300 ms, 60 ms jitter, 5 %: 1-3 → 0;
  - two, 300 ms, 5 %: 2-5 → 0;
  - four, 0 ms: 0 → 0, and not one datagram more.
- **Cost.** The host's bytes on the wire at 300 ms with three clients, one
  run of about three minutes: 44 → 67 MB. Clients' unchanged. Tried and
  left: a fixed 1,200 or 2,400 bytes more per frame (the host 87 or 122 MB);
  one run with 1,200 and losses of four in a row ended at the entry on the
  link error (cause not found; five and six times entered in all nine runs).
- **Older builds** take the extra datagrams like any repeated bytes. Old
  host + new clients and new host + old clients both raced to the end,
  agreeing; the gain comes with a new host.
- internet_play.md, "Every byte five times over a long way".

## 140. The long frames of a race; the karts' tints prepared (2027-01-02)

Page: [`long_frames.md`](long_frames.md). The frames over 25 ms left in a race are the cloud's (the
processor also draws): none comes again at the same place, and without the drawing none is left. In 877,551
frames of all Grand Prix courses no frame had more than 9.7 ms of work. The `spike:` lines now say so
themselves (`cpu`). Found on the way: 920 pipelines the shipped list lacked, most of them a kart's
material with the tint of an item or a hit, which cost a moment without that part of the kart, once per machine.
`port/tools/pipeline_cover.py` finds them. CI's `pace` set now waits for the list, as the game does.

## 141. The candidate moved to 1ea6106eb (2027-01-02)

PR 386 to 390 since `e37db5291` (section 137).

- Pictures: `screen_check.py` at 4:3, plays boot, menus, card, test, gp: 49 pictures, all
  equal to the last candidate's to the pixel.
- Cards: `card_life.py --games 2`: 0 problems.
- Wine: `windows_check.py --build` on fresh builds, every check.
- Not tried: real Windows.

## 142. The rest of the long run of 2 January: the card unit's cleaning, the address space (2027-01-02)

With the repair of section 138, the same run (main 47cf41e4b, settings as
there) played 189 plays in 2 h 20 min: 91 races, the Esc menu's way out at
random places, 10 restarts, 76 switches of full screen, card renewals,
cards remade and the test menu. Nothing hung or crashed; the card and the
settings file read as before after every play; threads 22, handles 21 to
23, the game's heap at the title 15.3 MB throughout; the long frames of
the second half were no longer than those of the first (the game's part,
median 11.3 / 8.2 ms).

- **The card unit's cleaning.** After the 190th play the start stood at
  the boot checks: "カードR/Wのクリーニングを実行してください". The game
  asks for it when `printCount` (card writes since the last cleaning,
  backup memory) reaches 100 (clCardPrinterChecker.h), as a cabinet does,
  and waits for a choice. The item button skips it until the next start;
  cancel chooses it, and a card put in (I) is the cleaning card: the
  check then passes, the card file is not changed, and the next start
  does not ask again. Tried on that backup memory. Now in KEYS.txt and
  README.txt; soak.py's `restart` makes that choice.
- **Address space (Linux, software renderer).** Within one running copy
  the private bytes at the start of a race went up by about 100 MB over
  25 to 40 plays and came back after each restart, and the largest free
  piece of the 4 GB went from 500-900 MB to about 200 MB. The
  high-resolution pictures then give way as made for (PR 371-377: up to
  470 "not loaded for lack of room", those textures shown at the disc's
  size); nothing failed. llvmpipe keeps the textures and shader caches in
  the process, so the numbers are not those of Windows (the user's PC
  peaked at 711 MB private with the x4 pack).

## 143. The title first, the rest of the pipeline list behind it; candidate 57133bb83 (2027-01-02)

Page: [`start_time.md`](start_time.md). PR 393. Of the 2,324 listed pipelines 228 are what the screens before a race
draw with; only those are waited for before the title (CI's Windows, first start: 4.9 s in place of 61 to 84 s). The
others follow on spare threads, and the loading of a race, or the choice of network versus, waits for what is left.
Four pipelines the list lacked were found on the way (selection screens). The port's holds now show a panel
in the picture.

Checks against `1ea6106eb`: 49 pictures equal to the pixel, two races without a pipeline made while running,
`card_life.py --games 2` 0 problems, `windows_check.py --build` every check under Wine. Not tried: real Windows.

## 144. A slower PC in a linked race: everybody at its pace, and fair (2027-01-02)

Linux only (four nogfx copies on one computer, `link_conditions.py`, one
race per condition). The Windows build was checked under Wine only.

- **Measured.** `--event "rate K at S to R"` (new) makes copy K run R frames
  a second from S s after the start, through the control port's `speed`.
  Host or one client at 50, 40 and 30; one copy stopped for 2 and 4 s.
- **Two faults, both fixed in netlink.c:**
  - A client that drives its own kart played the host's newest frame again
    when the next had not come (the arcade program's rule), and each time
    its kart moved once more while the race stood. With the host at 40 the
    clients' karts went round in two thirds of the race's time (race times
    98 s against 145) and the host's kart did not reach the goal before the
    race ended. The same, less, at every wait of the host. Now such a
    client waits for the next frame (`mkgp2pc_link_client_wait`;
    `MKGP2PC_LINK_REPLAY=1` as before) and tells the host one frame less
    (`mkgp2pc_link_queued`, PCBCheck.cpp.patch `PCBComm_BuildBroadcastSlot`):
    counted, that frame made the host wait three times as often at 300 ms
    with jitter (the race at 0.97).
  - The host waited too little for a slower client: after each wait the
    count had to stay up four frames again, at most one wait in five, and
    section 138 asked for a new high besides. A client at 40 fell behind
    all race (item button 1.5 s, the race did not end); at 50 the host ran
    at 0.92 instead of 0.83. Now a count that climbs step by step to 6 gets
    a wait at every ask; a bunch (a jump of 3 or more to 6 or more) is still
    worked off once in 30 frames.
- **After.** Every copy at the slow copy's pace (0.83, 0.67, 0.50), all
  karts at the goal with race times of 143-148 s as at 60, every copy
  agreeing. The slow client's item button: 142, 208, 304 ms at 50, 40, 30.
  Unchanged: 300 ms 5 % with and without 60 ms jitter, no second under
  0.95; no delay, none. The cost: the item button on a client is one frame
  later (0 ms: 88-100 ms, before 66-83).
- **Stops** (SIGSTOP, four copies): 2 s of the host or a client, the race
  goes on and the copies agree; 4 s, every copy ends on the link error
  screen, as the arcade program's 3 s limit wants. Moving, minimizing and
  covering the window were tried before (interruptions.md).
- **Older builds** mix (no delay): an old host with new clients and a new
  host with old clients both raced to the goal, agreeing. Old clients play
  the newest frame again as before.
- internet_play.md, "A slower PC, or one that stops"; cabinet_link.md,
  "The host's waiting rule in the port".

## 145. The candidate moved to 821a11174 (2027-01-02)

PR 392 to 398 since `57133bb83` (section 143): only linked play changes (hits decided by the kart's cabinet by default,
PR 397; everybody at a slower PC's pace, PR 398, section 144).

- Pictures: `screen_check.py` at 4:3, plays boot, menus, card, test, gp: 49 pictures, all equal to the last
  candidate's to the pixel.
- Cards: `card_life.py --games 2`: 0 problems. Two linked copies with graphics (`sync_smoke.py versus`): passed.
- Wine: `windows_check.py --build` on fresh builds, every check.
- Not tried: real Windows.

## 146. The repair of an older folder, tried on pictures a neural network enlarged (2027-01-02)

The folder on the user's PC was made by Real-ESRGAN (colour and alpha apart, models with 8 texels of
surroundings, courses at four times), and sections 128 to 134 had only other filters to try the
repair on. The cloud may not run that program, so two stand-ins (`port/hires/standin_enlarger.py`) took its place
in the same steps, with the generator of that day (`40c9a997a`): export, enlarge, import. Then the
present program repaired the folder. Linux only.

- **A small network** trained from nothing for 15 minutes the way Real-ESRGAN is: undo blur, noise and JPEG,
  answer with a sharpened picture. Its pictures have the smooth, redrawn look: grain and dots gone, edges
  redrawn. It differs in being small (9 layers), in having no judging network, so it invents less texture,
  and in having seen this game's textures (half of them).
- **A harsh one**, worse than an enlarger should be: median, gradients in steps, edges moved by up to half
  a texel and more, strong ringing, a colour cast.

Pictures: all 513 textures the repair looks at (255 cut out or light, 258 with smaller levels) and 250
others (sprites, courses, skies, karts, items), besides the 1,304 characters.

| | network | harsh |
| --- | --- | --- |
| others replaced by mistake | 0 of 250 | 0 of 250 |
| taken for somebody's own drawing and left with the fault, before | 0 | 41 |
| the same, now | 0 | 7 |
| characters repaired | 1,304 | 1,304 |

The judgement compared texel by texel: what a network drops (dots, grain, thin dark lines) counted as another
picture, and the network's worst one stood at 19.5 where the limit was 24. It now compares means over 5x5 texels
(limit 16; the network's worst cut out picture 11.6). Pictures somebody drew are still told apart:
255 drawn over (mirrored, turned, other colours, thicker, another texture) leave 18 changed, 16 before; those
are so like the original that only the edge of their alpha is cut, and the old ones are kept as always. A
folder of the built-in filter is repaired to the same bytes as before.

Looked at beside the original, before and after: outlines and colours of the cut out pictures stay, the faint
rim goes. Not seen: the folder on the PC itself. `mkgp2-hires --restore hires` puts everything back.
