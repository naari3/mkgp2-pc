# Math functions with the console's results

A time attack ghost is a recording of the player's inputs. The game drives
the ghost's kart again from those inputs, so a difference in the last bit of
a position grows until the ghost leaves the road. The same holds for the
computer karts and for two linked cabinets of different builds. The port
therefore replaces no math function by one that is only "as good": each has
to give the console's result to the last bit.

This page covers the functions the port supplies itself. How the game's own
C and C++ is compiled (the x87 keeps more digits than the console between
two operations) is a separate matter and unchanged by this.

## The check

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

## Before and after (20000 random calls, 2026-12-30)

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

## How it is done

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
