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
  The allocator's own unit is compiled without instrumentation. In this
  build the arena ends 16 MB higher (`port/nogfx/os_min.c`); the game is
  still told it has 48 MB.
- **The stack**: locals of every function, the game's included.
- **Not checked**: global variables. The game's data is laid out at the
  console's distances (`mwcc_data_layout.py`, `exported_literals.c`), which
  red zones would move, so game units and `exported_literals.c` are compiled
  with `-asan-globals=0`. Reading past one global into the next does the same
  here as on the console. HSD's object pools (`HSD_ObjAlloc`) hand out and
  take back pieces of larger blocks without the heap seeing them, so a use
  of a freed JObj or the like is not found.
- **UndefinedBehaviorSanitizer**: `array-bounds` (an index outside an array
  of known size, also when only the address is taken: many reports are a
  pointer that is formed and not used), `shift-exponent` (x86 shifts by the
  count modulo 32, the PowerPC gives 0 from 32 on), `integer-divide-by-zero`,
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
`g_cupId` and `g_roundIndex` on the screen before the race
(`MKGP2PC_SCENE_GP_PLEASE` 37, `MKGP2PC_SCENE_TA_PLEASE` 38) to race every
course, the reverse ones too, without a card that opens them.
