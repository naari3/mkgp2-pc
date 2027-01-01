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
- Where the processor has FMA and the system saves its vector registers
  (cpuid and xgetbv, checked once at start), `mkgp2pc_fmadd`,
  `mkgp2pc_fmaddf` and `PSMTXConcat` use the instruction instead: it rounds
  once by IEEE 754, so the bits are the same, several times faster.
  `MKGP2PC_SOFT_FMA=1` keeps the emulation. Compared with it on 10^8 random
  operands each and on 2.8 x 10^8 operands of the game's own (two attract
  races), with no difference; this check passes either way (census.md 87).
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
  Results only: a tiny number that is read stays what it is.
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

`port/tools/dol_check.py --iso /path/to/the.iso` does all of this with six
short plays at once ([`upstream_sync.md`](upstream_sync.md) step 7);
`--more` plays by hand what the play scripts reach besides (every course of
the Grand Prix and the time attack, the challenge games, every item, the
developers' scenes, the whole attract loop, the card unit's faults; about three hours). Any play that takes `--exe` will do (`extra_plays.py giveitems`,
`sync_smoke.py versus`, `ghost_check.py`). Each copy of the game writes its
own `build/lockstep/notes.<pid>`; `report` adds them up and `table` removes
them. Linux, no graphics. What no play reaches, and what is called but cannot
be compared, with the reasons: [`checker_reach.md`](checker_reach.md).

In this build every game function starts with room for a hook
(`-fpatchable-function-entry`). On a call the interpreter of the math check
runs `main.dol`'s code for that function, with the same arguments, on the
port's own memory: the 32-bit structures have the console's layout, only the
bytes of a word are the other way round. What it writes goes to a list.
Then the port's function runs, and what it returned and left in memory is
compared with the list. Each function is checked for its first 20 calls from
unchecked code and 3000 calls from checked functions; `--each` and `--inner`
change that. A function whose console side took more than a second is
after 100 checks compared on every 16th call only (what it calls still
counts by itself); `report --slow` shows where the time went. `notes.<pid>` has the first differences of each function
with the arguments. `table --trace REGEX` also prints the calls the function
made on both sides, which shows where the two part.

`main.dol` is read from the disc image into `build/lockstep`. Neither it nor
anything taken from it belongs in the repository.

`lockstep_check.py fused` counts the fused instructions of each function in
`main.dol` and in the port's build, without a play. A loop MWCC unrolled
counts several times there, so another number is only a hint.

Constructors and destructors are compared too: the table takes the port's
own body (`mkgp2pc_ct__…`, `mkgp2pc_dt1__…`) instead of the bridge with MWCC's
calling convention, and gives the console's destructor the flag -1 (destroy,
no delete; a `K` in the signature is a constant argument for the console's
side only). The table pointers a destructor writes on the way down are not
compared: the object is dead after it and clang leaves those stores out. A
virtual call that reaches clang's wrapper for a deleting destructor
(`__mwdt._ZN…D0Ev`) or the bridge with MWCC's convention runs the console's
destructor with the flag the console's code passed (`H` lines of the table).
A word the console wrote into memory the port has given back meanwhile is
skipped with a note. MWCC guards a function's static with a byte `init$N`;
where the port has none (a constant start value) the guard reads as set.

A GX call that only sends commands (`GXSet*`, `GXLoad*`, `GXBegin`, the vertex
writes to the write-gather pipe, `GXCallDisplayList`, the copies and syncs)
is passed over on the console's side, so that the drawing functions are
compared up to what they hand to the graphics processor. What they hand over,
each call with its arguments and each vertex value, is compared too
([`gx_check.md`](gx_check.md)). `DebugPrintf` is passed over too. `rand` and
`srand` run main.dol's code on the port's state (`mkgp2pc_rand_next` stands
for `g_lcgState`), as do `__construct_array`, `__destroy_arr` and `GXProject`;
`__ctype_map` and `Unit01` are read from main.dol.

Static variables and functions of the same name in several files (`mem_cb`,
`default_class`, `current_jobj` of the HSD library, a C function's own
statics, classes in an unnamed namespace) are told apart by the source file:
`config/GNLJ82/splits.txt` says which file an address of main.dol belongs to,
the executable's symbol table which file a static symbol came from. A game
function the port has no single copy of (inlined, or static in several files)
runs on the console's side as part of its caller. An initialised object the
port does not have is read from main.dol, and what the console's code writes
there stays with that call.

What the console's side does instead of a library function:

- `OSGetTime`, `OSGetTick`: the clock stands still from the first look at it
  to the end of the comparison, for the port's side too.
- `sprintf`, `vsprintf`, `snprintf`: the C library formats one conversion at a
  time, with the arguments taken from the console's registers and stack.
- Semaphores and the cache functions (`DCFlushRange`, ...): passed over.
- `GXInitTexObj*`, `GXInitTlutObj`, `GXInitLight*`,
  `GXGet*`, the font functions, `OSTicksToCalendarTime`: the port's own
  function runs on a copy of the object (`kLibrary` in `lockstep.c`).
- Tables of bytes or 16-bit numbers, which MWCC copies to the stack word by
  word: known by their content (`small_arrays`), read in the port's order.
- `__dynamic_cast`: main.dol's code, with main.dol's type information in front
  of the virtual tables.
- `clAreaData` and its two derived classes: MWCC puts the virtual table's
  address behind the first member, clang in front of it; the interpreter
  exchanges the two words when it sees such an object (`BEHIND` in
  `lockstep_check.py`).

What the check cannot do:

- A call that reaches the disc, the cabinet's boards, most of the sound library or
  the next retrace, `new[]` of a class with a destructor (MWCC keeps 16 bytes in front
  of the array, clang fewer), or an uninitialised variable the port does not
  have is given up (`report --stopped` lists the reasons). `new` and `delete` are
  followed; the time they measure of themselves is not compared.
- Differences that are none (`port/tools/lockstep_known.txt`; `report` leaves them out, `--all` shows them): display lists (`DObj_*`, `DList_*`: the port
  keeps their bytes in the console's order and the console's code reads them
  as the port's), values nobody has written (`PlaceTexts`, the return value of
  `CalcEarnedCoins`), classes whose first virtual function
  comes after members (`clCSParts`: MWCC puts the virtual table
  pointer behind those members, clang first), the bit fields of
  link packets, whose bytes the port keeps in the console's order
  (`SyncSlot_ApplyCourseChoice`, `clCSPartsContPlayerBT::Update`,
  `clFlowCourse::Update` when it takes the vote), functions the port has patched (`clFlowEntry::Poll`, `Draw`), the
  port's own `<deque>` and `<vector>` (`DriveBehavior::QueueItemReaction`, the bits of `clCollPlayer::RunCollisionSweep`), row -1 of
  `g_itemClassTable` (`KartDriver::UseItem` without an item,
  `docs/notes/original_bugs.md`), and pointers to static functions
  (`CObjInfoInit`).
- Where symbols.txt gives a constant object of main.dol a size that covers
  the unnamed tables behind it (`g_dashSetsYI` covered `warpTable` and
  `dashTable`), the table uses the size of the port's object, so that the
  rest is read from main.dol.
- 64-bit integers have their two words the other way round. Those in
  variables are found by their type in the build's LLVM IR; those in objects
  on the heap the table names (`WIDE` in `lockstep_check.py`). A new one looks
  like two neighbouring words swapped. The words are remembered by address
  and forgotten when the block goes back to the heap (`OSFreeToHeap`) or the
  stack frame is left; before that, whatever came to lie there next was read
  the wrong way round (`TObjLoad`, `MObjLoad`).
- A word that the console's side reads is turned into main.dol's address when
  it is one of the port's (a pointer). The states of the random number
  generators (`seed`, `g_raceRandSeed`, ...) are exempt: `0x08f60c20` is a
  state like any other, and all numbers after it would differ
  (`clItemBox::TransitionToDebris`).
- The table pointer of a freed object can lie in a block that is in use again;
  it no longer counts as one once the call has written over it (`MObjMakeTExp`,
  once in about 10,000 calls).
- A function that runs past 3,000,000 steps gets 60,000,000 the next time
  it is called, then it is given up.

## Order of call arguments

MWCC works out the arguments of a call from the last to the first; clang,
for the port's targets, from the first to the last. Where two arguments
change state the other one sees, the port draws another result:
`Vec3_Set(&offset, Rand_RangeFloat(0.8f, 1.2f), Rand_RangeFloat(0.8f, 1.2f),
Rand_RangeFloat(0.8f, 1.2f))` took z from the first random number on the
console and x on the PC, so the sparks of a hit, the stars of the star item,
the electric sparks, the item smoke and the course smoke sat elsewhere and
the random numbers after them went to other things. The game's source now
draws the later arguments into locals first where MWCC compiles that to the
same code (mkgp2-decomp 40cec5ca01, `docs/thread_tips.md` there); the course
smoke of `DrawEffectBurstFx.cpp`, where the locals move a float constant in
`.sdata2`, is a port patch.

`port/tools/arg_effect_census.py` lists every call and every binary operator
of the game's sources (after the port's patches) whose arguments or operands
draw random numbers in more than one place, or where one changes a variable
another one reads (`f(i++, i)`). It reads the sources with libclang (`pip
install libclang==18.1.1`, about four minutes) and finds none now.

## Results (2026-12-30, Linux, without graphics)

A solo race and a linked race of two copies to the end, and races in which
the player is handed all 139 items one after another: 2,739 of the 4,700 or
so functions of the game were called, 2,102 of them compared in 7.7 million
calls. The rest are given
up, most of them because they load models or start sounds. Kart movement,
collision, the computer karts, items, camera and the race order have no
difference left; every one that `report` still lists is of the kinds above.
The same for the 32 time attack courses with the automatic driver and the
ghost (1,130 functions compared in 49 million calls), the eight challenge
games, the attract loop, the test menu and a continue.

2026-12-31, the four plays of `dol_check.py` (solo race, continue, attract,
test menu): with constructors, destructors, the GX commands and the rest
above, 2,195 functions are compared instead of 1,785 (2,798 called instead of
2,335). No new difference of the game's code; what came up was the tail
padding of `clMenuNode`, `clFlowCCInterface` and `clGetCoinLine` (the derived
classes' first members 2 or 3 bytes early on the host, named in the decomp
since) and the kinds listed above.

Later the same day the check was taught static names, library objects, the
clock, `sprintf` and the classes above. In the daily plays and a linked
race 2,727 of the 3,007 functions called are compared now, and of about 600
that were given up in the four plays about 200 are left. Two mistakes of the tool
itself came up on the way: the interpreter's `subfe.` and `adde.` did not set
the condition register, so every 64-bit division of the console's side was
wrong, and a pointer into the middle of the item slots was not taken for the
console's address. What the longer reach found in the game, all of it one
unit in the last place, from products MWCC does not fuse:

- `c - k * x` and `c + k * x` share the product (clang keeps the sign on the
  factor, so `mwcc_fmadd.py` saw two): `Item_UsaMimi_DropAndFade`,
  `ItemObject::AdvanceWhirl`, `WhirlInTornado`, the yes/no window.
- the second use stands in the other branch of an `if` whose first branch
  writes to memory: `SuikaBallObj::UpdatePhysics`.
- products behind `(float)` casts of floats and of a vector just changed:
  `clEnemyThink::ApplyIncomingItem`, `clItemBoxManager::Update_Inner`
  (port/patches), and a product handed to an inline function that subtracts
  it: `clLiveTest::Update` (port/patches).

A linked race compared to its end showed one fault that was no rounding: a
kart that is at the goal and runs into an item box leaves the direction for
the box's pieces unwritten (`clCarObject::Respond`). On the arcade the words
on the stack are old pointers and as good as 0; on a PC they are no numbers,
and the pieces were gone. They start at 0 now (`clItemBoxManager.cpp.patch`).
The build without graphics also keeps the projection and the viewport, so
that `clCamera::ProjectPoint` and what stands on it (name plates, faces) are
compared too.

Still given up: what opens or reads files, talks to the boards or the sound
library, allocates arrays of objects, waits for the retrace, or walks a
display list.

2026-12-31, more plays (`dol_check.py` and `--more`): the eight challenge
games, every item handed to the player and to computer karts, every Grand
Prix course, one time attack course of each cup, the developers' scenes, the
test menu with its hidden card pages, the card unit's faults with a new card
and with a card, and races with a card. Together with the four plays above,
3,248 functions were compared and 4,170 called (2,195 and 2,798 with the four
alone). One difference of the game was found, the order of random numbers
in call arguments (above); the rest are of the kinds listed under "What the
check cannot do". One is still open: `ItemObjectManager_Update` once writes
a number that is no float into the height of an item (slot 10, in the play
that hands out items 0x01 to 0x4F); nothing else in that play differs.

Time attack ghosts (`port/tools/ghost_check.py`): each of the 32 recordings
on the disc drives its kart to the goal, and the goal time fits the record
table of the game (`taNormalRecords`, `taReverseRecords`): for 30 courses the
time to beat there is the ghost's time plus 3 seconds (0 and 6 for one each),
cut to a tenth of a second. The other two (`ta_cup7_long`, `ta_cup8_long`) have
another time to beat; that is the disc's own (next paragraph). Before, the ghosts left the road after 8 to 20
seconds.

**The two times that do not fit** (settled 2027-01-01). The ghost of the long
YI course needs 131.155 s and the time to beat is 132.0, 0.8 more in place of
3; on the long DN course it is 121.400 and 125.3, 3.9 more. The table is at
fault, not the replay:

- Every recording stops 295 to 302 frames after the goal of the race it was
  made in. For these two it is 301 and 296. If the replay were wrong by what
  the table is off, 130 and 54 frames, it would not stop there.
- Both ghosts, and the two reverse ones of these courses, were driven to the
  goal under the lockstep check with its limits taken off (`lockstep_check.py
  table --each 20000 --inner 200000`): 1,356 functions compared with
  main.dol's in 105 million calls. Of the about 130 functions of the kart,
  its driver, the terrain and the collision none differs in any call; what
  `report` lists are the ten known ones.
- The time in the table is not the ghost's. It is a limit the player has to
  beat once to get the ghost (`RecordCourseResult`), typed in with the ghost's
  time in mind: 3 seconds more as a rule, 0 and 6 for one course each. The
  older rows the game no longer reads have 0.5 to 6.7 seconds more in no
  order. `ta_yi_long.bin` is also the only file with one frame more than its
  row says, so its row was not made together with the file on the disc.

What the limits were typed from cannot be told from the disc. Nothing to
repair: the cabinet has the same table.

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

      python3 port/tools/ghost_check.py --iso /path/to/the.iso --exe port/tools/wine_nogfx.sh

  (the script names the packages it needs).
- On the game's thread `mkgp2pc_ni_mode_frame` looks once a frame whether the
  rounding mode is still the console's, sets it back if not, and writes one
  line after 600 frames.

**Not checked:** a real Windows, and the executable with graphics, where the
graphics driver runs on the game's thread. On the PC, about five minutes:

1. Start the game as usual and wait about 15 seconds after its picture
   appears. `gfx.log` has a line `float mode: 9f80, changed by others in 0 of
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
- The non-IEEE mode is on in the game: `OSInit` calls `PPCSetFpNonIEEEMode`
  (`mtfsb1 29` at 0x802558EC, the only write of that bit in `main.dol`;
  `__OSFPRInit`, which clears the whole FPSCR, runs before it from
  `__init_hardware`). It changes results only, not operands: Dolphin
  stopped setting MXCSR's "denormals are zero" for it in 2014 because that
  "doesn't match the behavior of PPC NI flag" (commit d905cbfd5d), and its
  interpreter flushes results only. Not checked on a console.
- S. Boldo, G. Melquiond, "Emulation of FMA and correctly rounded sums:
  proved algorithms using rounding to odd", IEEE Transactions on Computers,
  2008.
