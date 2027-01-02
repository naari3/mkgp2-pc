# Sanitizer build

A Linux build without graphics with AddressSanitizer and some checks of
UndefinedBehaviorSanitizer, for finding out-of-bounds reads and writes, uses
after a free and conversions that the PC does differently from the console,
while the game plays by itself.

```sh
python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --link \
    --sanitize address,array-bounds,shift-exponent,integer-divide-by-zero,float-cast-overflow,vla-bound,builtin
ASAN_OPTIONS=halt_on_error=0:detect_leaks=0 UBSAN_OPTIONS=print_stacktrace=1 \
    MKGP2_ISO=/path/to/the.iso build/pc-census-san/mkgp2-nogfx
```

The executable goes to `build/pc-census-san` and does not touch the normal
build. Needs the 32-bit sanitizer runtimes of clang (Ubuntu:
`libclang-rt-18-dev`, which has the i386 ones). The objects are compiled with
`-fsanitize-recover=all`; with `halt_on_error=0` the game goes on after a
report, and UndefinedBehaviorSanitizer reports each place once.

## What is checked

- **What a new block holds.** `MKGP2PC_HEAP_FILL=<byte>` fills every block
  the game's allocator hands out, so that code that reads before it writes
  sees something other than the zeros this host mostly has.
- **The game's heaps.** The game allocates from Dolphin OS heaps inside main
  memory (`OSAllocFromHeap`, `src/game/OSAlloc_Game.cpp`), which
  AddressSanitizer sees as one big mapping. `port/sanitize/heap_redzones.c`
  wraps the allocator (`--wrap` at the link): a heap is poisoned when it is
  created, only the bytes of a live block are not, every block has at least
  32 poisoned bytes on each side (the allocator's header in front, 32 bytes
  asked for more behind), and a freed block is poisoned and held back
  (4 MB in all) before it really goes back to the heap. A free of a pointer
  that is not a live block is reported (`==heap_redzones==`) and not passed
  on. `OSDestroyHeap` (HSD between scenes) ends every block of the heap.
  A report whose address is in a game heap gets a `==heap_redzones==` line
  after it: the live block it is in or next to, with who allocated it; the
  block it was in, freed (held back, or among the last 16384 given back),
  with who freed it; a heap `OSDestroyHeap` ended and who ended it; or a
  heap's free space (six callers each, by the frame pointers).
  `mkgp2pc_san_describe(address)` prints the same from a debugger.
  The allocator's own unit is compiled without instrumentation. In this
  build the arena ends 16 MB higher (`port/nogfx/os_min.c`); the game is
  still told it has 48 MB.
- **The stack**: locals of every function, the game's included.
- **Not checked**: global variables. The game's data is laid out at the
  console's distances (`mwcc_data_layout.py`), which red zones would move, so
  game units are compiled with `-asan-globals=0`. Reading past one global into the next does the same
  here as on the console. HSD's object pools (`HSD_ObjAlloc`) hand out and
  take back pieces of larger blocks without the heap seeing them, so a use
  of a freed JObj or the like is not found.
- (`address` always has to be in the list: without it the control port cannot
  write the course into the game, and `sanitize_play.py` says so.)
- **UndefinedBehaviorSanitizer**: `array-bounds` (an index outside an array
  of known size, also when only the address is taken: many reports are a
  pointer that is formed and not used), `shift-exponent` (a count
  of 32 or more; since 2026-12-31 the port gives the console's result there,
  [`undefined.md`](undefined.md)), `integer-divide-by-zero`,
  `float-cast-overflow` (a float outside the range of the integer type it is
  converted to: MWCC converts to `unsigned int` with `__cvt_fp2unsigned`,
  which gives 0 for a negative value, the PC gives the two's complement of
  the truncated value), `vla-bound`, `builtin`. Left out: `return` (a
  function that runs off its end without a value; not recoverable, and
  `-Wreturn-type` lists them at compile time), `null` and `alignment`
  (everywhere in the decompiled code), signed overflow (wraps the same way
  on both).

## The control port

The executable without graphics has no `port/gfx/diag.c`; in this build
`port/sanitize/control_host.c` answers `sym`, `read`, `u32` ... from the
executable's symbol table and `/proc/self/maps`. `w32 <name[+off]|addr>
<value>` (docs/port/control.md) writes a word: a play-through script sets
`g_cupId`, `g_roundIndex` and what `SetCourseParams` would set from
`g_cupCourseEntries` (`g_longRoundFlag`, `g_courseVariantIdx`,
`g_reverseRoundFlag`; the round alone does not change the course) on the
screen before the race
(`MKGP2PC_SCENE_GP_PLEASE` 37, `MKGP2PC_SCENE_TA_PLEASE` 38) to race every
course, the reverse ones too, without a card that opens them.

## With graphics

The graphics build (Linux, `port/docker/build-linux32.sh` done once) has a
sanitizer copy too, `mkgp2-gfx-san`, for the port's own graphics code
(`port/gfx`: the GX shim, wide screen, anti-aliasing, high-resolution
textures, the dumps, the window), the sound and the in-game menu. Aurora,
Dawn, SDL and the other libraries are not instrumented (their code is
compiled with the target's flags, but their libraries were built before).

```sh
SAN=address,array-bounds,shift-exponent,integer-divide-by-zero,float-cast-overflow,vla-bound,builtin
python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --gfx --link --sanitize $SAN
cmake -S port/gfx -B build/pc-gfx/cmake -DMKGP2_SANITIZE=$SAN
cmake --build build/pc-gfx/cmake --target mkgp2-gfx-san
ASAN_OPTIONS=halt_on_error=0:detect_leaks=0:alloc_dealloc_mismatch=0:quarantine_size_mb=16:thread_local_quarantine_size_kb=256:malloc_context_size=8 \
    MKGP2_ISO=/path/to/the.iso build/pc-gfx/cmake/mkgp2-gfx-san
```

The game's link inputs go to `build/pc-gfx-san/gfx_link.rsp`; the normal
`mkgp2-gfx` does not change. Its `OSAllocFromHeap` wrapper (the vertex
array extents of `gx_shim.cpp`) calls the red zones' allocator when that is
linked in.

- The smaller quarantine is needed: with the default one the 32-bit address
  space runs out within minutes (Dawn and llvmpipe map a lot).
- `alloc_dealloc_mismatch=0`: Aurora frees ImGui's draw lists with
  `delete` (a `std::unique_ptr<ImDrawList>`) that ImGui allocated with its
  `MallocWrapper`; reported every frame (`aurora/lib/imgui.cpp`), harmless
  with the same heap underneath.
- Start the copy of `mkgp2-gfx-san` from a folder without
  `initial_pipeline_cache.db` (since PR 367 the build puts the shipped
  pipeline list beside the executable, and Aurora compiles all of its 1,400
  rows at the start): under ASan llvmpipe then runs out of the 32-bit
  address space before the title, as with an old user pipeline list
  (2027-01-02: `mkdir build/gfx-san-nolist; cp
  build/pc-gfx/cmake/mkgp2-gfx-san build/gfx-san-nolist/`). A fresh
  `XDG_DATA_HOME` for the same reason.
- Under the software renderer a race takes about 9 minutes.
- The attract loop does not fit: the copy runs out of memory in the first
  play demo, even started on it. `extra_plays.py attractparts` runs it in six
  short copies (the steps before the play demo twice, the second with
  `firstLoop` cleared; then each of the four play demos, started by setting
  the step index), with `quarantine_size_mb=4:malloc_context_size=2`.
  2026-12-30: all six passed, only reports already listed below.

## Findings (2026-12-29, mkgp2-pc main d3f83295 + this build)

Played: GP on all 55 distinct courses (8 cups, short / long / variants /
reverse), time attack on 16, one linked versus race (`sync_smoke.py
versus --exe build/pc-census-san/mkgp2-nogfx`), a play that bought a card
and one with that card inserted. Every play went round to the attract loop;
nothing crashed. No heap overflow and no use after a free of a heap block
was reported in the game's code. Uninitialised values: only where a garbage
float reached a conversion (below); valgrind does not start here (the
32-bit libc's debug symbols do not match), MemorySanitizer has no i386
runtime.

Errors in the restoration (fixed in mkgp2-decomp, main.dol unchanged):

- `JvsCmd.req` is three banks per node, not two plus padding
  (`include/triforce/jvsio_private.h`; `JvsReq_Begin` cycles 0 to 2).
  Fixed in mkgp2-decomp 19dcba2c0; arrives with the next upstream sync.

The game's own faults. The data around them is laid out as on the console,
so the PC reads and writes the same neighbours unless noted. mkgp2-decomp
docs/notes/original_bugs.md ("Reads and writes outside an array") lists
them with the console address and the value main.dol has there:

| Where | What |
|---|---|
| `ClStream_PlayStereo` (ClStream.cpp) | with no free stream (`i` or `j` is -1) it writes `g_ClStreams[-1].state`: 0x78 bytes in front of the array, the byte `g_soundVoices[28].category` (result and accolade music) |
| `ItemClass_LookupBounded` (KartItem.cpp `ItemStateMachine`) | with no item (`-1`) reads `g_itemClassTable[-1].targetPick` every frame |
| `ResourceTable_Find` | the cache key starts at -1, so id -1 gives `&kResourceTableMain[-1]`; `ResourceTable_GetSizeXY` reads it (`ResCtrl::IsOnScreen`, the coin mileage item window) |
| `HitMessageOverlay_Show` | `g_hitCharaSE` has 11 entries; characters 11 and 12 read the next table's floats (1.3f, 1.0f) as sound ids |
| `clDNFlash::clDNFlash` | clears 20 entries of `counts[9]`, i.e. the first 11 words of `points` (filled afterwards) |
| `sRankKeys` (FaceEffect.cpp) | the static initializer copies `sRankKeys[26].value`, one past the end. On the console that is the word after the table (0); since the data are laid out at the console's distances (`mwcc_data_layout.py`) the PC reads the same 0 there (rechecked 2027-01-02) |
| `clFaceEffect::UpdateSpecial` | `kModeRes[-1]` for mode -1 |
| `TextManager::ApplyAlign` | `glyphs[-1]` for an empty text |
| `OjamaScreen_Render` (DrawEffectSpriteFx.cpp) | binds its local `m34` to the sprite's model; the next frame's `SpriteSlot::TickAnim` reads the dead stack frame through it (Render binds again before drawing) |
| `ChoicePanel::PlaceTexts` | `Sprite::Sample` leaves the sample untouched when the animation has no joint 0x23E5 / 0x1ECD (the card read panel): the label alpha comes from an uninitialised stack value |
| `TaPassword_Build` | the seed `(unsigned)(1000 * ms of OSGetTime())`: the time base counts from 2000-01-01, so the console always saturates to 0xFFFFFFFF (the port too since PR 131 and 133) |
| `course_update::PeerCourse` (flow_course.cpp, versus) | a peer's round 127 (all bits of the host snapshot's track field) indexes `g_courseRowLayouts[127]`. A cabinet does send 127: it is the course of a cabinet that has not chosen yet (seen in every linked run since, 2027-01-02). The row's `x` and `y` (2540 bytes past the table, in the same data, laid out as on the console) only place that cabinet's icon, which is hidden in the same frame: its page (127 / 8) is never the one shown |

Faults of the PC port:

| Where | What |
|---|---|
| float to `unsigned int` | MWCC calls `__cvt_fp2unsigned` (negative: 0, from 2^32 on: 0xFFFFFFFF); clang's conversion gives the two's complement or wraps. 26 places in the game's IR (`fptoui float ... to i32`); seen: `TransitionIris::Tick` alpha (console 0 at the end of the wipe, PC 0xFFFFFFE4), the time attack password seed. Float to `int` from 2^31 on: the PowerPC saturates, x86 gives 0x80000000. Conversions to 8 and 16 bits agree (both convert to a 32-bit int and keep the low bits). **Fixed**: `port/tools/mwcc_fp_conv.py` sends every one of the 27 conversions to the port's `__cvt_fp2unsigned`, which follows MWCC's branches (NaN gives 0xFFFFFFFF too). In 16 GP and time attack plays, a versus race and two card plays only two of them gave another value than before: the iris wipe's `alpha` (nothing draws it) and the password seed |
| `OSGetTime` (`port/nogfx/os_min.c`) | counted from the host's boot (`CLOCK_MONOTONIC`); the console's time base counts from 2000-01-01 00:00 local time (the IPL sets it from the real-time clock, which is why the game passes `OSGetTime()` to `OSTicksToCalendarTime` for today's date). **Fixed**: the same epoch, from the local wall clock at start and a steady clock after it. The calendar was already right (the old `OSTicksToCalendarTime` added the difference to the wall clock); what changed: the password seed is now 0xFFFFFFFF as on the console (1000 × milliseconds since 2000 is far above 2^32; before, a host up for less than 71.6 minutes gave other seeds), and the stamp the backup file keeps (`g_backupData.time`, the card printer's one-week cleaning check) now survives a host reboot |
| `goods_lists` (`port/platform/data/data_loaded.c`) | reads six ids of every sprite animation's resource list without stopping at its end marker: reads past the loaded file. **Fixed**: the comparison stops at 0xFFFF or once the list matches neither popup |
| `auto_tick` (`port/platform/debug/control.c`, the automatic driver) | reads `g_carObjects[own]` and the path managers after the race has freed them, while the flow is still the race's. **Fixed**: the control port reads the karts and the path managers only while frame hook 0 (`g_frameHooks.begin`) is set: every race sets it before it makes them and clears it first when it frees them, and the pointers are cleared only after the loading frames of that teardown |
| `memcpy` between overlapping ranges (`TCPConn::PollRecv`, the link's receive buffer) | the game's own memcpy (decomp `src/init/__mem.c`) copies from the end when the source lies below the destination, so the game may move data within a buffer with it; glibc's 32-bit memcpy corrupts such a move from 33 bytes on. Seen as memcpy-param-overlap in a linked race with 10 % of the datagrams lost (more unread bytes left in the buffer). **Fixed**: `port/tools/mwcc_memcpy.py` turns every memcpy of the game units (the intrinsic and direct calls) into memmove |
| vertex buffers the game allocates (`port/gfx/gx_shim.cpp` `GXSetArray`, graphics build) | `clSea` (the waves of the Mario courses' sea) and `clRipple` copy a model's vertices into blocks of their own (`HSD_MemAlloc`, 516 to 1504 bytes); the archive conversion does not know them, and the shim handed Aurora 64 KB from each, which Aurora copies at every draw: read past the block into whatever follows (seen as use-after-poison in Aurora's GX worker thread, `push_storage`). **Fixed**: an array that starts at a heap block ends with that block (the allocator's header in front of it, its links checked both ways; in the sanitizer build the red zones give the size)

Reports that are not faults: pointers formed past an array and not used
(`BaseSpeedEntry` picks the race table afterwards; `acsocket.c`'s
`Buf + off - base`), whole-matrix copies through the first row
(`car.cpp` `PerFrameStep`, `Matrix4_Copy`), float to `unsigned char`
outside 0..255 (same result on both; the wheel vibration levels of
`StrPcb::StartShake`/`StartPulse` are signed, a typing error corrected in
mkgp2-decomp 03af97be4, which ends those two at the next upstream sync), `rand() % counts[...]` with an empty
entry in `clDNFlash` (`mwcc_int_div.py` gives the console's result already).

### The known reports, rechecked (2027-01-02)

Linked races on the new automatic driver (items and hops), the sanitizer
build: two copies with cards, six races, and four copies with cards and
`MKGP2PC_LINK_HITS=owner`, five races, with copies leaving and sitting out
(`link_soak.py --card`). Every report came from a place below; none is new.
For each, whether the PC does what the console does:

| Report | Same as the console? |
|---|---|
| `FaceEffect.cpp` `sRankKeys[26]` | yes: the word after the table is 0 on both (above) |
| `KartItem.cpp` `GetItemDataEntry(-1)` (`ItemStateMachine`) | yes: `g_itemClassTable[-1]` is the object in front of the table, laid out as on the console; only read |
| `SpriteHandle.cpp` `GetHandle(-2)` (`ItemSelectState` hides `sprites[2..4]`, original_bugs.md) | yes: writes the visible flag into the object in front of `g_spriteHandles`, at the console's distance |
| `TextRenderer_Draw.cpp` `ApplyAlign` `glyphs[-1]` | yes: the low half of `color` in the same object |
| `ResourceTable.cpp` `kResourceTableMain[-1]`, and `LUT_Trig.cpp` float to int of -inf from it (`ResCtrl::IsOnScreen`) | yes: the entry in front is the same data; -inf gives 0x80000000 on both (the PowerPC saturates, x86 gives the "integer indefinite", the same value) |
| `ClStream.cpp` `g_ClStreams[-1]` | yes: the byte written is `g_soundVoices[28].category` on both |
| `flow_course.cpp` `g_courseRowLayouts[127]` | yes, and hidden (above) |
| `clDNFlash.cpp` `counts[9]` cleared 20 long, `rand() %` an empty count | yes (`mwcc_int_div.py` gives the console's quotient) |
| `ChoicePanelInline.h` `PlaceTexts`, float to int | partly. On the card read panel the two sprites have no joint 0x23E5, `Sprite::Sample` leaves the sample as it was: label 0 gets the stack's leftovers (place, scale, alpha), label 2 the sample of label 1 (RES_BLANK), which is the same on both. The leftovers were -3.3e22 here: alpha byte 0 (hidden) and the place far off; on the console other leftovers. Not made fixed: the function is inline in a header (the port's patches are for the units) and a `Sample` that clears its result when the joint is missing would change label 2, which is right now |
| `MathLib.cpp` `Matrix4_Copy`, `car.cpp` `PerFrameStep` (whole matrices through the first row) | yes: the rows follow each other |
| `acsocket.c` `Buf + off - base` | not read (a pointer formed only) |
| `clEnemyParam.cpp` `BaseSpeedEntry` | not read (the race table is picked afterwards) |
| float to `unsigned char` (`SpriteAnimData.cpp` 65025 and -255, `StrPcbDevice.cpp` -88) | yes: both convert to a 32-bit integer and keep the low byte (the colour is the screen fade's, original_bugs.md `clFlow::Draw`) |

Two stack reads the sanitizer does not report by default (stack use after
return or scope) and that are also the console's: `OjamaScreen_Render`
leaves the sprite bound to its local matrices and the next
`SpriteSlot::TickAnim` computes the joints from that dead frame, and
`KartDriver::FollowShadow` binds the shadow to a local `Mtx` while the kart
is invisible. In both the joints computed from it are computed again from a
live source before anything is drawn (Render binds again; FollowShadow
drives the shadow's matrices right away, in the scope of the local), so
nothing drawn comes from the dead frame.

The save block of a restart (`Game_Shutdown` after TEST or the service
button: 256 bytes at the end of the arena, then copied to
0x81200000 - 256 by `AmBoot_Reboot`) lies in free space of a heap that
still exists; the console runs nothing else by then. The heap red zones
reported it as use-after-poison (seen after a lost link and TEST); since
then they stop at `AcLib_Shutdown`, which only `Game_Shutdown` calls, just
before it writes the block.

Challenge games: `port/tools/sanitize_play.py ch` plays the eight of them
(cups 9 to 16, written as `g_cupId` on GP_PLEASE): the cup's demo, then the
game in flow 15, then the result screens and the attract loop. The
automatic driver steers there with goals from
`port/tools/challenge_goals.py`, which reads each game's object through the
control port (`autodrive goto` / `autodrive path`, docs/port/control.md):
the goal line driven backwards (WC), the gates (PC) and the ramp (DN) are
won by driving; the watermelon (MR), the NokoNokos (DK), the coins (YI),
the rival (RB) and Koopa (KP, no kart) are not, and there the play writes
the game's win state after 8 to 15 seconds, so that the code after a win
(the winning result, its coins, Koopa's defeat demo) runs too. All eight
were won and went round to the attract loop (2026-12-29, after PR 136) and
reported nothing new: the reports are those of the races and of the
earlier challenge plays (and `OjamaScreen_Render` when an item hits the
player in KP).

## Uninitialised reads

ASan and UBSan do not see a variable that is read before it is set, and
MemorySanitizer has no 32-bit version. Two other ways do, both on Linux and
without graphics.

Memcheck runs a build of its own, in which every new block of the game's
heaps counts as undefined (`port/valgrind/heap_undefined.c`) and which has the
control port's `w32`, so `sanitize_play.py`, `extra_plays.py` and
`sync_smoke.py` all drive it:

```sh
python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --link --valgrind
python3 port/tools/sync_smoke.py --iso "$ISO" --exe port/tools/memcheck.sh --work build/vg --limit 3000 solo
python3 port/tools/memcheck_report.py build/vg
```

- `memcheck.sh` starts the build under valgrind and leaves `memcheck.PID.txt`
  in the copy's work folder; `memcheck_report.py` groups those by the variable
  or block the value came from.
- valgrind needs the debug symbols of the 32-bit C library that is installed
  (`apt-get download libc6-dbg:i386`, then `dpkg -i`; the versions must
  match).
- It is 20 to 30 times slower than the game: a race takes about a quarter of
  an hour.
- A value is reported where it first decides something, often far from where
  it was read. `MEMCHECK_ORIGINS=yes` names the variable (twice as slow).

The compiler's own warnings cover the code no run reaches:
`port/tools/uninit_warnings.py` (about a minute) lists clang's
`-Wuninitialized`, `-Wsometimes-uninitialized` and
`-Wconditional-uninitialized` for every unit, with the port's patches in.
Most of them are correlated conditions and harmless.

What the console holds in such a variable can be worked out. A register: f14
to f31 are zero from `__OSFPRInit` on, unless a function on the way from
`main` sets them. A stack slot: whatever the last earlier call left at that
address. A heap block: the heaps and the sizes are the same as on the
console, so the port sees the same kind of leftovers.

## Coverage: which functions ran

`--coverage` (with `--sanitize`) adds SanitizerCoverage function guards to the
same build, in `build/pc-census-cov`. A copy started with
`ASAN_OPTIONS=coverage=1:coverage_dir=DIR` writes a `.sancov` file when it
ends normally (the control port's `quit` ends it with `exit(0)`; a killed copy
writes nothing), and before the TEST button's restart (`reset.c` calls
`__sanitizer_cov_dump` before `execv`). `port/tools/coverage_report.py DIR...`
merges them and lists the functions never called, by source file, counting a
function once however many inline copies of it there are
(`DIR@EXE` for files written by an older build: matched by name).

```sh
python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --link \
    --sanitize address,array-bounds,shift-exponent,integer-divide-by-zero,float-cast-overflow,vla-bound,builtin --coverage
mkdir cov; ASAN_OPTIONS=coverage=1:coverage_dir=$PWD/cov \
    python3 port/tools/sanitize_play.py --iso the.iso --exe build/pc-census-cov/mkgp2-nogfx gp ta ch
ASAN_OPTIONS=coverage=1:coverage_dir=$PWD/cov python3 port/tools/sync_smoke.py --iso the.iso \
    --exe build/pc-census-cov/mkgp2-nogfx solo timeout versus versus3 versus4
ASAN_OPTIONS=coverage=1:coverage_dir=$PWD/cov python3 port/tools/extra_plays.py --iso the.iso \
    --exe build/pc-census-cov/mkgp2-nogfx testmode attract continue items devflows
python3 port/tools/coverage_report.py cov --exe build/pc-census-cov/mkgp2-nogfx --out unreached.txt
```

`port/tools/extra_plays.py` makes the plays the races do not: the test menu
entry by entry (with a card, a new card or none, and the overseas region's
pages with `--region 1|2`; `--hidden` also opens the two card pages no menu
line leads to, 24 renew and 25 card create, by setting the card menu's cursor
before TEST, so that each page gets its enter phase), the attract loop and its
demo races (`attractparts`: in short copies), a continue
after the time runs out, races in which the item button is pressed every
second or two (the automatic driver itself uses no items), and the
developers' scene list (`flow=N,0`). The
stub generator of `link_census.py` leaves the sanitizer runtimes' own
`__asan_`, `__ubsan_` and `__sanitizer_` names alone in these builds (it
used to stub the weak coverage callbacks).

2026-12-29 (cloud Linux): GP all 8 cups, time attack, the 8 challenge games,
card creation and an existing card, continue, time out, versus with 2, 3 and
4 copies, 15 minutes of attract, the test menu in every way above, the
developer flows and 36 races using items reached 5671 of 7371 functions (by
place in the source). What these plays found:

- `OperationTime_Page` (test menu, operation time) divides by the play count
  before it checks it for zero: a bug of the game, in mkgp2-decomp
  `docs/notes/original_bugs.md` (on the console `divwu` by 0 gives 0).
- `clCSScenePlayDemo` and `YamanaScene_Create` (developer flow 8, which
  returned nothing, so the PC called through a null vtable): restoration
  errors, corrected in mkgp2-decomp.
- `Game_Shutdown` / `SetSaveRegion` / `reset.c` before a restart: a
  use-after-poison at `OSGetArenaHi() - 256`. Not a fault: the game keeps the
  values for the restart in the top 256 bytes of the arena, after it is done
  with its heaps, which the heap wrapper has poisoned.
- `NameCheck_ScanBannedWords` (card name entry): `parts[part][5] = 0` after
  a run of five characters, one past the row but inside the array and on a
  0 already; harmless on both, in `original_bugs.md`.
- `LUT_Trig.cpp` float to int from `ChoicePanel::Draw` on the continue screen
  with 3 copies: the angle of a `ChoicePanel` field never set, the known
  `ChoicePanel` case in `original_bugs.md`.

Later the same day `extra_plays.py` got plays for what the races do not
meet by chance:

- `giveitems` hands every item (all of `ItemId` but the hit forms) in turn to
  the player through the roulette's given-item slot, the way
  `ItemSelect::PutGivenItem` does, with `w32` (nothing in the game is
  changed for it), uses it, and gives the same item to two computer karts
  (`clEnemyThink` pendingItem, as an item box does), which use it on the
  others and on the player; every eighth round the player holds a shield.
  Bowser's fire breath (`ITEM_HONOO_NO_MOTO`) goes only to Bowser's karts:
  it follows his fire joint, which the others do not have (`GetJointByIdx`
  gives 0, a null read on the console too).
  `giveversus` does the same in a linked race of two copies, which take
  turns, so that each item hits the other player, and both continue after
  every race.
- `cardfaults` runs a race with the card unit failing one kind of job
  (`cardfault` above: read, write, eject, print, dispense, the power-on
  check, no answer, busy) and with cards of the first game (versions 0 and
  1, which the game converts). A failed dispense or power-on check stops
  the game on its card error screen, as the cabinet does.
- `netplays`: two linked copies continue after the race, a third joins
  after the first race, one copy is killed in the race or on the selection
  screens. The cabinet left alone in a race shows the link error
  (`g_pcbLinkError`) until the TEST button. `bonus` turns the operator's
  VS BONUS on, so the winner races again for free (the linked next race
  screens, `clCSSceneNextRaceBT`) while a third copy puts in its coin.

They found, besides reports already known: `KartDriver::ItemStateMachine`
reads `parts[-1]` (the ponytail model, null for all but Peach) when an item
pose ends, in `original_bugs.md`; `ClStream_PlayStereo` with no free stream
(already there); and two faults of the port's own tools, fixed: the
sanitizer builds did not compile after the coverage change (#140), and the
control port's memory reads made the sanitizer report a freed block the
script looked at (#141). Its writes (`w32`) are refused on memory the game does not hold:
giveitems once wrote through a pointer it had read just before the race
ended and the block was given back (use-after-poison in `command`).

A review of the game's own faults (12-30, mkgp2-decomp
`docs/notes/original_bugs.md`) for what they can do here:

- Being laid out like the console does not make a byte write behave the same
  when the neighbour is a wider value: the byte that is the top one of an
  `int` on the console is the lowest one here. `ItemSelectState` hides sprites
  numbered -1 and so clears a byte of `g_spriteResRefCounts[540]`: nothing on
  the console, the use count itself here. Harmless all the same: slots are
  taken from 0 up, and the fullest scene seen (the result screens after a
  race) used 297 of the 600.
- `clMnCardRenew::Eject` closes the yes/no panel when the card unit fails, but
  with an empty dispenser the card comes out before that panel is made. The
  null pointer crashes; port/patches has a test for it. The way there is a
  linked race with a card that has no plays left (versus takes it and leaves
  it in the unit; a single game gives it back before the race).
  `extra_plays.py netplays --only renew_empty` plays it: without the patch the
  copy ends in `ChoicePanel::Close`, with it the renew menu closes and the
  result shows the card error screen ("call an attendant", E53 for the
  jammed eject, `clCardErrCheck::UpdateScenes`), which waits for the
  operator as the cabinet does; the play then presses TEST and passes on the
  test menu. (With #161's build the game went on to the attract loop
  instead; the card error screen is what the game's code asks for.)
- Several items write to a new effect without asking whether one was free
  (`DrawEffect_SpawnDirect` returns 0 with all 512 slots in use). `giveitems`
  used 168 slots at most over 113 of the 158 items, so nothing was changed.

The functions not reached, each with the reason, are listed in the report of
that day (kept with the project's files, not in this repository): developer
screens and debug menus, the parts of HSD and the Triforce libraries the game
or the PC port does not use, card reader errors and old card formats, the
link's error paths, and item effects that the automatic races did not meet.
