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

/* MSL float.h constants, referenced as objects by HSD. */
float __float_nan = __builtin_nanf("");
float __float_huge = __builtin_huge_valf();
float __float_min = 1.17549435e-38f;
float __float_epsilon = 1.1920929e-07f;
