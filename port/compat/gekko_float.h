/*
 * The Gekko's single-precision operations: each rounds once, to single, and
 * a result too small for a normal float is zero (the game sets the CPU's
 * non-IEEE mode, PPCSetFpNonIEEEMode in OSInit). For files compiled for SSE2.
 */
#ifndef MKGP2PC_GEKKO_FLOAT_H
#define MKGP2PC_GEKKO_FLOAT_H

#include <math.h>
#include <stdint.h>
#include <string.h>

#if !defined(__SSE2_MATH__)
#error "compile with -msse2 -mfpmath=sse: the x87 rounds differently"
#endif

double mkgp2pc_frsqrte(double x); /* ppc_math.c */
float gekko_fres(float x);
float mkgp2pc_sinf(float x), mkgp2pc_cosf(float x), mkgp2pc_tanf(float x);

static inline float flush(float v) { return __builtin_fabsf(v) < 1.17549435e-38f ? __builtin_copysignf(0.0f, v) : v; }
static inline float adds(float a, float b) { return flush(a + b); }
static inline float subs(float a, float b) { return flush(a - b); }
static inline float muls(float a, float b) { return flush(a * b); }
static inline float divs(float a, float b) { return flush(a / b); }

/* a * c + b, rounded once. The product is exact in a double. The sum is
 * rounded there first, which is wrong only when it lands half way between
 * two floats without being exact; then it moves off the middle, to the side
 * of the true value. */
static inline float madds(float a, float c, float b) {
  double p = (double)a * c, s = p + b;
  uint64_t u;
  memcpy(&u, &s, 8);
  if ((u & 0x1FFFFFFF) == 0x10000000) {
    double t = s - p, lost = (p - (s - t)) + (b - t);
    if (lost != 0.0) {
      u += (lost > 0.0) == (s > 0.0) ? 1 : -1;
      memcpy(&s, &u, 8);
    }
  }
  return flush((float)s);
}
static inline float msubs(float a, float c, float b) { return madds(a, c, -b); }
static inline float nmsubs(float a, float c, float b) { return -madds(a, c, -b); }
static inline float nmadds(float a, float c, float b) { return -madds(a, c, b); }

/* 1 / sqrt(x) as the vector functions work it out: the CPU's estimate and
 * one Newton step. The estimate has more than 24 bits; as the multiplier of
 * a single-precision product it is cut to 25. */
static inline float rsqrt_step(float x) {
  double e = mkgp2pc_frsqrte(x), c = e;
  uint64_t u;
  memcpy(&u, &e, 8);
  if (__builtin_isfinite(e)) {
    u = (u & 0xFFFFFFFFF8000000u) + (u & 0x8000000);
    memcpy(&c, &u, 8);
  }
  return muls(nmsubs((float)(e * c), x, 3.0f), (float)(e * 0.5));
}
#endif
