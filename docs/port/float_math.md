# Math functions with the console's results

A time attack ghost is a recording of the player's inputs. The game drives
the ghost's kart again from those inputs, so a difference in the last bit of
a position grows until the ghost leaves the road. The same holds for the
computer karts and for two linked cabinets of different builds. The port
therefore replaces no math function by one that is only "as good": each has
to give the console's result to the last bit.

This page covers the functions the port supplies itself, then how the game's
own C and C++ is compiled, and the two checks against `main.dol`'s code.

## The check of the math functions

    python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --link
    python3 port/tools/gekko_math_check.py --iso /path/to/the.iso [--count N] [NAME ...]

`port/tests/gekko/gekko.c` is a small interpreter for the PowerPC
instructions these functions are made of, paired singles included. It loads
`main.dol` from the disc and runs the console's own code. `math_check.c`
calls the port's function and the console's with the same random arguments
and compares every bit of what they return and write. `cases.h` lists the
functions; a new one is one line. The program ends with 1 when anything
differs. 20000 calls of each take about 4 seconds.

The interpreter rounds as the CPU does: single-precision operations and
multiply-adds round once, a result below the normal range is zero (the game
turns the CPU's non-IEEE mode on in `OSInit`), `fmuls` drops the lowest bits
of a double second operand, and `fres` / `frsqrte` give the CPU's estimates.
It has not been compared with a console directly; the two estimate tables
and the non-IEEE mode are taken from the sources below.

## The math functions before and after (20000 random calls, 2026-12-30)

Before, the matrices and vectors were Aurora's plain C versions and `sin`
and the like were the host's C library.

| Function | Results that differed |
|---|---|
| `PSMTXInverse`, `PSMTXInvXpose` | 100 % |
| `C_MTXConcat`, `PSMTXQuat`, `C_MTXLookAt`, `PSMTXConcat`, `PSMTXRotAxisRad` | 92 to 99 % |
| `C_MTXLightFrustum`, `C_MTXFrustum`, `C_MTXOrtho`, `C_MTXLightOrtho`, `C_MTXMultVec`, `C_QUATLerp`, `PSMTXMultVec` | 62 to 77 % |
| `PSMTXMultVecSR`, `C_MTXPerspective`, `PSQUATDotProduct`, `PSVECDistance` | 37 to 54 % |
| `PSVECCrossProduct`, `PSVECMag`, `PSVECDotProduct`, `PSVECSquareDistance`, `C_MTXLightPerspective` | 24 to 33 % |
| `PSVECNormalize` | 13 % |
| `PSMTXRotRad` | 3 % |
| `atan2`, `exp`, `acos`, `pow`, `asin` | 6 to 17 % |
| `sin`, `cos`, `tan`, `atan`, `log` | 2 to 4 % |

The other functions of the list already agreed. Now all 53 agree in every
call.

## How the math functions are done

- `port/compat/gekko_math.c`: the matrix, vector and quaternion functions
  with the order of operations of `src/dolphin/mtx`, on the single-precision
  operations of `gekko_float.h`. `gekko_math.h` gives them their names in the
  game's units. Compiled for SSE2, as the x87 would keep extra digits.
- `sqrtf` is inlined by the MSL header at 149 places: `frsqrte` and three
  Newton steps, each with a fused multiply-subtract.
  `mkgp2pc_sqrtf` is that sequence. The port's `math.h` and
  `game/MathInline.h` lead to it, and `PathCursor.cpp`, which has the
  sequence written out, is patched to call it.
- `sin`, `cos`, `tan`, `atan2`, `fmod`, `pow` and the rest are compiled from
  the repository's `src/MSL_C/math` (`compile_msl_math` in
  `link_census.py`). MWCC fuses a multiplication with the addition behind it.
  clang marks the same places as `llvm.fmuladd`, and each becomes a call of
  `mkgp2pc_fmadd`, an exact double multiply-add. One place in `e_pow.c`,
  which MWCC did not fuse, is split by a patch.
- `mkgp2pc_fmadd` works on any x86, with no FMA instruction: Dekker's product
  and a sum rounded to odd (Boldo and Melquiond).
- Float to integer (`port/tools/mwcc_fp_conv.py`): `fctiwz` gives 0x7FFFFFFF
  above the range and 0x80000000 below it and for a NaN; x86 gives 0x80000000
  for all of them. The 8 and 16 bit types keep the low bits of that. The
  conversion to unsigned int was right already.

Not covered: `GXProject` and other GX functions, whose results only go to
the screen, and Aurora's own use of its matrices.

## The game's own code

`port/tools/mwcc_fmadd.py`, used by `link_census.py` for every build.

- **Each operation rounds once.** The x87, which clang takes for the i686,
  keeps 64 bits between two operations. The game's units are compiled for
  SSE2 now (`-msse2 -mfpmath=sse -mstackrealign`): a float operation rounds to
  float and a double one to double, as on the console. Every thread that runs
  game code sets MXCSR to flush tiny numbers to zero
  (`mkgp2pc_ni_mode`, `gekko_math.c`), like the console's non-IEEE mode.
- **Fused multiply-adds.** MWCC makes `fmadds` of `a * b + c`, which rounds
  once. clang marks the same expressions as `llvm.fmuladd`; they become calls
  of `mkgp2pc_fmaddf` (the product of two floats is exact in a double, the
  sum is rounded to odd, then to float).
- **Not every product is fused.** MWCC decides after inlining and after common
  subexpressions are taken out, clang on the source. The rules were found by
  compiling small functions with MWCC GC/2.6 and are described at the top of
  `mwcc_fmadd.py`: `v->x * v->x + k` and `l[i] * r[i] + k` are not fused,
  `x * x + k` with a local `x` is; of two products in a sum the one that needs
  fewer registers is fused. `python3 port/tools/mwcc_fmadd.py` compares
  the script's choice with what MWCC made of the 254 functions in `port/tests/gekko/fused.cpp`.

Known gaps of the rules: an expression an inline function shares with its
caller, and a struct variable copied whole. No function of the runs below
was wrong because of them.

## The check of the game's code

    python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --link --lockstep
    python3 port/tools/lockstep_check.py table --iso /path/to/the.iso
    MKGP2PC_LOCKSTEP=$PWD/build/lockstep/table python3 port/tools/sync_smoke.py \
        --iso /path/to/the.iso --exe build/pc-census-lockstep/mkgp2-nogfx solo
    python3 port/tools/lockstep_check.py report

`port/tools/dol_check.py --iso /path/to/the.iso` does all of this with four
short plays at once ([`upstream_sync.md`](upstream_sync.md) step 7). Any play that takes `--exe` will do (`extra_plays.py giveitems`,
`sync_smoke.py versus`, `ghost_check.py`). Each copy of the game writes its
own `build/lockstep/notes.<pid>`; `report` adds them up and `table` removes
them. Linux, no graphics.

In this build every game function starts with room for a hook
(`-fpatchable-function-entry`). On a call the interpreter of the math check
runs `main.dol`'s code for that function, with the same arguments, on the
port's own memory: the 32-bit structures have the console's layout, only the
bytes of a word are the other way round. What it writes goes to a list.
Then the port's function runs, and what it returned and left in memory is
compared with the list. Each function is checked for its first 20 calls from
unchecked code and 3000 calls from checked functions; `--each` and `--inner`
change that. `notes.<pid>` has the first differences of each function
with the arguments. `table --trace REGEX` also prints the calls the function
made on both sides, which shows where the two part.

`main.dol` is read from the disc image into `build/lockstep`. Neither it nor
anything taken from it belongs in the repository.

`lockstep_check.py fused` counts the fused instructions of each function in
`main.dol` and in the port's build, without a play. A loop MWCC unrolled
counts several times there, so another number is only a hint.

What the check cannot do:

- A call that reaches the OS, GX, the disc, or a variable the port does not
  have is given up (`report --stopped` lists the reasons). `new` and `delete` are
  followed; the time they measure of themselves is not compared.
- Differences that are none (`port/tools/lockstep_known.txt`; `report` leaves them out, `--all` shows them): display lists (`DObj_*`, `DList_*`: the port
  keeps their bytes in the console's order and the console's code reads them
  as the port's), values nobody has written (`PlaceTexts`, the return value of
  `CalcEarnedCoins`), classes whose first virtual function
  comes after members (`clAreaData`, `clCSParts`: MWCC puts the virtual table
  pointer behind those members, clang first), the bit fields of
  link packets, whose bytes the port keeps in the console's order
  (`SyncSlot_ApplyCourseChoice`, `clCSPartsContPlayerBT::Update`,
  `clFlowCourse::Update` when it takes the vote), functions the port has patched (`clFlowEntry::Poll`, `Draw`), the
  port's own `<deque>` (`DriveBehavior::QueueItemReaction`), row -1 of
  `g_itemClassTable` (`KartDriver::UseItem` without an item,
  `docs/notes/original_bugs.md`), and pointers to static functions
  (`CObjInfoInit`).
- 64-bit integers in structures have their two words the other way round. The
  table names them (`WIDE` in `lockstep_check.py`); a new one looks like two
  neighbouring words swapped.

## Results (2026-12-30, Linux, without graphics)

A solo race and a linked race of two copies to the end, and races in which
the player is handed all 139 items one after another: 2,739 of the 4,700 or
so functions of the game were called, 2,102 of them compared in 7.7 million
calls. The rest are given
up, most of them because they load models or start sounds. Kart movement,
collision, the computer karts, items, camera and the race order have no
difference left; every one that `report` still lists is of the kinds above.

Time attack ghosts (`port/tools/ghost_check.py`): each of the 32 recordings
on the disc drives its kart to the goal, and the goal time fits the record
table of the game (`taNormalRecords`, `taReverseRecords`): for 30 courses the
time to beat there is the ghost's time plus 3 seconds (0 and 6 for one each),
cut to a tenth of a second. The other two (`ta_cup7_long`, `ta_cup8_long`) have
another time to beat, but as everywhere the recording is 296 to 302 frames
longer than the race, which is what the script checks. Before, the ghosts left the road after 8 to 20
seconds.

## The Windows build (2026-12-30)

Both systems compile the game with the same clang flags and the same two
scripts, and the arithmetic is SSE2, whose results the processor defines. Checked:

- `port/tools/float_ops_diff.py` compares the LLVM IR of the two builds:
  19,097 functions with 18,281 float operations, comparisons, conversions and
  calls of the port's float functions, the same ones in the same order. The
  units of the Windows build with graphics too. No unit's machine code holds
  x87 arithmetic.
- `port/tools/gekko_math_check.py --windows` runs the 53 math functions of the
  Linux and of the Windows objects on the same 20,000 random arguments each
  and compares checksums of the results: no difference (3 seconds, no disc
  needed).
- The Windows executable without graphics
  (`link_census.py ... --os windows --link`) under Wine 9: all 32 ghosts reach
  the goal, with the same frame and goal time as on Linux.

      python3 port/tools/ghost_check.py --iso /path/to/the.iso --exe wine_nogfx.sh

  where `wine_nogfx.sh` starts `wine build/pc-census-win/mkgp2-nogfx.exe` with its full path.
  The cloud container needs the packages `wine wine32:i386
  g++-mingw-w64-i686-posix libz-mingw-w64-dev`, and Wine an almost empty
  environment (`env -i` with `PATH`, `HOME`, `WINEPREFIX` and the `MKGP2*`
  variables): with the container's own it ends with `free(): invalid pointer`.
- On the game's thread `mkgp2pc_ni_mode_frame` looks once a frame whether the
  rounding mode is still the console's, sets it back if not, and writes one
  line after 600 frames.

**Not checked:** a real Windows, and the executable with graphics, where the
graphics driver runs on the game's thread. On the PC, about five minutes:

1. Start the game as usual and wait about 15 seconds after its picture
   appears. `gfx.log` has a line `float mode: 9fc0, changed by others in 0 of
   600 frames`. Another number than 0 means that a library changes the mode; the port
   sets it back each frame, but the line is worth reporting.
2. Time attack at 150cc, on a course whose ghost the card has: let your kart
   stand on the grid. The ghost has to stay on the road to the goal. If
   it runs into walls or stops, the calculation differs.
3. With Python on the PC, step 2 for four courses without playing (not tried on
   Windows yet): `python port\tools\ghost_check.py --iso <iso> --exe
   build\pc-gfx-win\dist\mkgp2-gfx.exe --jobs 1 --only ta_cup1`. All four
   lines have to say PASS.

## Sources

Facts only; no code of a GPL project was copied.

- The meaning of the instructions: IBM's PowerPC 750CL / Gekko user's manual.
- `frsqrte`: Aurora's `ppc_math.h`, see
  `port/compat/ppc_math.c`.
- `fres`: the table of 32 base and slope values that was measured on the
  hardware and is published in several emulators, Dolphin among them.
- `fmuls` with a 25-bit second operand, and tiny results in the non-IEEE
  mode: Dolphin's description of the hardware.
- S. Boldo, G. Melquiond, "Emulation of FMA and correctly rounded sums:
  proved algorithms using rounding to odd", IEEE Transactions on Computers,
  2008.
