/* PowerPC floating-point helpers that the decompiled code reaches through
 * MWCC intrinsics. */
#include <math.h>
#include <stdint.h>
#include <string.h>

/*
 * frsqrte: the Gekko's estimate (its 32-entry base/decrement table), as
 * Aurora's dolphin/ppc_math.h computes it for the paired-single vector
 * functions. The callers (the inlined MSL sqrtf) refine it with three Newton
 * steps; starting from the hardware's estimate keeps their result the
 * console's to the last bit, which the time attack ghost needs (it replays
 * inputs only, so every difference moves its line).
 */
#include "../extern/aurora/include/dolphin/ppc_math.h"
double mkgp2pc_frsqrte(double x) { return frsqrte(x); }

/* fres: the estimate of 1 / x, 32 lines (base, slope) over the mantissa. The
 * numbers are the hardware's (docs/port/float_math.md); an operand too small
 * for a single result gives the largest float. */
static const struct { uint32_t base, dec; } kFres[32] = {
    {0x7ff800, 0x3e1}, {0x783800, 0x3a7}, {0x70ea00, 0x371}, {0x6a0800, 0x340}, {0x638800, 0x313}, {0x5d6200, 0x2ea},
    {0x579000, 0x2c4}, {0x520800, 0x2a0}, {0x4cc800, 0x27f}, {0x47ca00, 0x261}, {0x430800, 0x245}, {0x3e8000, 0x22a},
    {0x3a2c00, 0x212}, {0x360800, 0x1fb}, {0x321400, 0x1e5}, {0x2e4a00, 0x1d1}, {0x2aa800, 0x1be}, {0x272c00, 0x1ac},
    {0x23d600, 0x19b}, {0x209e00, 0x18b}, {0x1d8800, 0x17c}, {0x1a9000, 0x16e}, {0x17ae00, 0x15b}, {0x14f800, 0x15b},
    {0x124400, 0x143}, {0x0fbe00, 0x143}, {0x0d3800, 0x12d}, {0x0ade00, 0x12d}, {0x088400, 0x11a}, {0x065000, 0x11a},
    {0x041c00, 0x108}, {0x020c00, 0x106}};
float gekko_fres(float x) {
  double v = x;
  uint64_t u;
  memcpy(&u, &v, 8);
  uint64_t man = u & 0xfffffffffffffull, sign = u & 1ull << 63;
  int64_t e = u >> 52 & 0x7ff;
  if (e == 0 && man == 0) return copysignf(INFINITY, x);
  if (e == 0x7ff) return man ? x : copysignf(0.0f, x);
  if (e < 895) return copysignf(3.4028234663852886e38f, x);
  if (e >= 1149) return copysignf(0.0f, x);
  uint32_t i = man >> 37;
  uint32_t m = kFres[i / 1024].base - (kFres[i / 1024].dec * (i % 1024) + 1) / 2;
  u = sign | (uint64_t)(0x7fd - e) << 52 | (uint64_t)m << 29;
  memcpy(&v, &u, 8);
  return (float)v;
}

/* MSL float.h constants, referenced as objects by HSD. */
float __float_nan = __builtin_nanf("");
float __float_huge = __builtin_huge_valf();
float __float_min = 1.17549435e-38f;
float __float_epsilon = 1.1920929e-07f;
