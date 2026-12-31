# Code whose result depends on the compiler or the CPU

C++ leaves the result of some expressions open, and MWCC on the PowerPC and
clang on x86 then each do what suits them. This page lists every kind looked
for in the game's sources (`src/game`, `sound`, `util`, `triforce`,
`sysdolphin`; 521 files), how the port gets the console's result, and what
was found. Census of 2026-12-31. MWCC's side was read from the code GC/2.6
makes of small functions with the game's flags.

The censuses read the sources, so they cover the functions no play reaches.

| Kind | On the console | On the PC | State |
|---|---|---|---|
| Float to integer, out of range or NaN | `fctiwz` saturates; `unsigned` goes through `__cvt_fp2unsigned` | x86: 0x80000000 | same result through `mwcc_fp_conv.py`, everywhere |
| Integer division by 0, `INT_MIN / -1` | leaves a value, never traps | x86 traps | same result through `mwcc_int_div.py`, everywhere |
| Shift by 32 or more, or by a negative amount | six bits of the amount count: 32 to 63 give 0 (or the sign) | five bits count: `1 << 32` is 1 | same result through `mwcc_shift.py`, everywhere (about 100 shifts by a variable) |
| A `bool` that holds neither 0 nor 1 | a byte: not zero is true, copies pass it on, `== true` compares with 1 | clang tests bit 0 only: 2 is false | same result through `mwcc_bool.py`, everywhere |
| Sign of plain `char` | signed in the game, unsigned in the libraries | flag per directory | [`char_sign.md`](char_sign.md) |
| Sign of an enum without negative values | `int` | C++: `int` in arithmetic and comparisons, `unsigned` when converted straight to a float or 64 bits | 3 such conversions, all of positive constants: no difference |
| Sign of a plain `int` bit field | signed | signed | no signed bit fields in the game's own types |
| Fused multiply-adds, rounding, fast square root | | | [`float_math.md`](float_math.md) |
| Order of the arguments of a call | right to left | left to right | `arg_effect_census.py`: 0 left |
| Order of the two sides of an operator, of an object and its arguments, of an assignment | calls first, variables afterwards | left to right | `eval_order_census.py`: 7,537 expressions, 0 with another result (below) |
| Variadic calls | floats and other arguments travel separately | all on the stack in the written order | `varargs_census.py`: 2,037 calls, 3 found (below) |
| `%f` of an exact tie (`"%05.1f"` of 6.25) | MSL rounds to even: 006.2 | Linux to even; `msvcrt.dll` up: 006.3 | Windows: MinGW's own functions instead (`win_ir` in `link_census.py`, `wchar16.c`) |
| Function that ends without a `return` value | whatever is in r3 | whatever is in eax (`-fno-strict-return`) | 12 functions, no caller looks at the value (below) |
| Return type that differs between declaration and definition | r3 as the caller reads it | same | compared for all units: the callers use the low byte or ignore the value |
| Variable read before it is written | the register's or stack's last value | another one | 57 warnings read, no difference (below); two faults that plays had shown were fixed earlier |
| Signed overflow, use of a pointer as another type | wraps; as written | the same: the units are compiled without the optimiser | |

`python3 port/tools/mwcc_shift.py` and `mwcc_bool.py` run by themselves check
their rule with a small 32-bit program; neither needs the ISO.

How often it happens: the 55 Grand Prix courses and the 8 challenge games,
played on the sanitizer build with `--sanitize address,bool,enum,shift-exponent`
(2026-12-31, Linux, no graphics), had no shift by 32 or more and no `bool`
other than 0 and 1. The two rewriters are for what these plays did not reach.

## Order of evaluation

MWCC runs a call first and reads variables afterwards, wherever they stand:
`a + f()` is f, then a. clang reads `a` first. The result differs when `f`
writes `a`. `eval_order_census.py` follows every call through the program,
collects the variables and members it writes and lists the expressions where
the other side reads one of them (under a minute). 17 are left to read, none
is a difference:

- `RankLog.cpp` `RoundResult_GetInstance()->coinGoal == RoundResult_GetInstance()->coins`:
  the call makes the object once, on whichever side comes first.
- `clCSSceneAccoladeTA.cpp`, `card2.cpp`, `CardSaveData_Parser.cpp`: a
  function that takes a pointer and only reads through it.
- 13 in sysdolphin: `VEC...(&v, ...)` macros and helpers, the same.

Not followed: calls through function pointers (`?` for the tool) and
functions of the C++ library's templates, which only read.

`f() - g()`, `a[i] = f()`, `a[f()] = g()`, `a += f()` go the same way in both
compilers.

## Variadic calls

| Place | Fault on the PC | Done |
|---|---|---|
| `clEnemyThink.cpp`, the grid text of the computer karts (debug display) | `"%d: speed %6.2f(km/h) line %d-%d"` gets the speed last: speed and both line numbers wrong | patch: arguments in the format's order |
| `clRom.cpp`, a file that does not load, with the debug text on | `"%s retry %d\n"` gets only the number: a read at address 2 (on the console too) | patch: with the name |
| `clTestMode.cpp`, the English test menu's page of versus games | `"%08d"` gets a float. The console prints what a general register happens to hold, so there is no right number to match | left; an original fault |

## Functions without a return value

`clFlowCCDate`, `clFlowCCItem`, `clFlowCCCharaItem`, `clFlowCCGP`,
`clFlowCCBattle` (`::Update`), `clCGame::Update`, `clCGameDemo::Update`,
`CalcEarnedCoins`, `card_pack`, `PcbRole_PromoteToClientConfirmed`,
`GXChannel::PushTransform`, `ItemEffectDesc_OnApply_MushroomBoost`: every
call stands as a statement of its own or, for the two base classes, reaches
a derived class that returns one.

Four more leave with a plain `return;` in the middle, which C++ does not take:
`KartDriver::TickKlaxon`, `RaceVoice_OnItemUse`, `ItemObject::WhirlInTornado`
and `NokoNoko_CheckHitAndKill`. Outside MWCC they return what r3 holds there
on the console (`#ifdef __MWERKS__`). Only the last two are looked at: null
gives 0, and `NokoNoko_CheckHitAndKill` gives the low byte of an address,
which its caller compares with 1, never so on either side.

## Variables read before they are written

`uninit_warnings.py` lists 57. Three kinds, all without a difference:

- set and read under the same condition (`best`/`bestDist` searches, `error`
  in `acLib.cpp`, the constants of `tobj.c`);
- a `switch` over a kind that names every value the caller passes
  (`Effect_ItemHitFlash_Spawn`, `ShellPile`, `FaceWithKart`);
- read, but without use: `centerY` in `clEnemyRunInterface.cpp`
  (`KartVisual::SpawnHitEffect` ignores it), `yaw` in `clCSResultGP.cpp`
  while the kart waits outside the picture.

`float dist` in `RaceSound::Update`, `bestD` in `ClSound.cpp` and `bestDist`
in `NokoNoko_FindNearest` are declared inside the loop and carry a value from
one turn to the next. That works as long as the units are compiled without
the optimiser, which gives the variable one place on the stack for the whole
function.

The compiler does not see a variable that a function was to fill through a
pointer and did not. Those need a play: Memcheck
([`sanitize.md`](sanitize.md), "Uninitialised reads") and the check against
`main.dol` ([`float_math.md`](float_math.md)) found the direction an item box
gets from a kart after its goal, and the result scene's position.
