/*
 * Compares the port's math functions with the console's own, bit for bit:
 * each is run on random arguments here and, out of main.dol, in the
 * interpreter of gekko.c. port/tools/gekko_math_check.py builds and runs it.
 *
 *   math_check main.dol symbols.txt COUNT [NAME ...]
 *
 * With `-` for main.dol nothing is interpreted: it prints a checksum of each
 * function's arguments and results, to compare the executables of two
 * systems (gekko_math_check.py --windows).
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gekko.h"

/* arguments: f float (any size), a angle, u -1..1, p above 0, d the same as
 * f but passed as double (D angle, U, P), v vector, m 3x4 matrix, r rotation
 * and place, 4 4x4 matrix, q quaternion, x an axis letter; upper case V, M, O
 * (4x4), Q: written by the function. What comes back in f1: > float, >d double, nothing. */
typedef struct {
  const char* name;
  void* fn;
  const char* sig;
} Case;
#define X(name, sig) extern void port_##name() __asm__("mkgp2pc_" #name);
#include "cases.h"
#undef X
/* MathLib.cpp: the smallest function of the game that is little more than
 * MSL's inlined sqrtf */
float mkgp2pc_sqrtf(float) __asm__("mkgp2pc_sqrtf");
float mag_xz(const float* v) __asm__("mkgp2pc_Vec3_HorizontalMagnitude__FPC3Vec");
float mag_xz(const float* v) { return mkgp2pc_sqrtf(v[0] * v[0] + v[2] * v[2]); }

static const Case kCases[] = {
#define X(name, sig) {#name, (void*)port_##name, sig},
#include "cases.h"
#undef X
};

static uint64_t s_seed = 88172645463325252ull;
static uint32_t rnd(void) {
  s_seed ^= s_seed << 13, s_seed ^= s_seed >> 7, s_seed ^= s_seed << 17;
  return (uint32_t)(s_seed >> 16);
}
static float unit(void) { return (float)((int32_t)rnd() / 2147483648.0); }
static float any(void) {
  static const float round[] = {0.0f, 1.0f, -1.0f, 0.5f, 2.0f, 100.0f, -0.0f, 10.0f};
  uint32_t k = rnd() % 16;
  if (k == 0) return round[rnd() % 8];
  return ldexpf(unit(), (int)(rnd() % 24) - 8);
}
static double port_trig(void (*f)(), double x) { return ((double (*)(double))f)(x); }
static uint64_t s_sum;
static void sum(const void* p, size_t n) {
  for (size_t i = 0; i < n; i++) s_sum = (s_sum ^ ((const uint8_t*)p)[i]) * 1099511628211ull;
}
static uint32_t bits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

static uint32_t symbol(const char* file, const char* name) {
  FILE* f = fopen(file, "r");
  char line[4096], want[128];
  uint32_t at = 0;
  if (!f) { perror(file); exit(2); }
  int n = snprintf(want, sizeof want, "%s = .text:0x", name);
  while (fgets(line, sizeof line, f))
    if (!strncmp(line, want, (size_t)n)) at = (uint32_t)strtoul(line + n, NULL, 16);
  fclose(f);
  return at;
}

static float buf[8][16];
static double arg[4];
static void fill(char t, float* o) {
  int n = t == 'v' ? 3 : t == 'q' ? 4 : t == '4' ? 16 : 12;
  for (int i = 0; i < n; i++) o[i] = any();
  if (t == 'q' && rnd() % 4) {
    float s = 0;
    for (int i = 0; i < 4; i++) o[i] = unit(), s += o[i] * o[i];
    for (int i = 0; i < 4; i++) o[i] /= sqrtf(s);
  }
  if (t == 'r') {
    double x = unit() * 3.2, y = unit() * 3.2;
    /* (the port's own: another C library may round differently) */
    double cx = port_trig(port_cos, x), sx = port_trig(port_sin, x), cy = port_trig(port_cos, y), sy = port_trig(port_sin, y);
    double m[9] = {cx, -sx, 0, sx * cy, cx * cy, -sy, sx * sy, cx * sy, cy};
    float s = rnd() % 2 ? 1.0f : fabsf(any()) + 0.01f;
    for (int i = 0; i < 9; i++) o[i / 3 * 4 + i % 3] = (float)m[i] * s;
  }
}
static double scalar(char t) {
  switch (t | 32) {
  case 'a': { double v = unit() * (rnd() % 8 ? 6.3 : 1000.0); return t == 'A' ? v : (float)v; }
  case 'u': return t == 'U' && rnd() % 2 ? unit() + (int32_t)rnd() * 0x1p-60 : unit();
  case 'p': return fabsf(any()) + 1e-3f;
  default: return any();
  }
}

int main(int argc, char** argv) {
  const int sums = argc > 1 && !strcmp(argv[1], "-");
  if (argc < 4 || (!sums && gekko_load(argv[1]))) { fprintf(stderr, "math_check main.dol symbols.txt COUNT [NAME ...]\n"); return 2; }
  long count = strtol(argv[3], NULL, 10);
  int failed = 0;
  for (unsigned k = 0; k < sizeof kCases / sizeof kCases[0]; k++) {
    const Case* c = &kCases[k];
    if (argc > 4) {
      int want = 0;
      for (int i = 4; i < argc; i++) want |= !strcmp(argv[i], c->name);
      if (!want) continue;
    }
    uint32_t at = symbol(argv[2], c->name);
    if (!at) { printf("%-24s not in symbols.txt\n", c->name); failed++; continue; }
    long bad = 0, shown = 0;
    s_seed = 88172645463325252ull, s_sum = 14695981039346656037ull;
    double worst = 0;
    for (long it = 0; it < count; it++) {
      /* arguments in the order of the C declaration; pointers go to
       * r3.., floats to f1.. on the console, all to the stack here */
      uint32_t stack[24];
      int sp = 0, nb = 0, nr = 3, nf = 1, outs[4], nout = 0, res = 0, dbl = 0;
      char outt[4];
      memset(gk_f, 0, sizeof gk_f);
      gk_r[1] = 0x817F0000;
      const char* s = c->sig;
      for (; *s && *s != '>'; s++) {
        int out = strchr("VMQO", *s) != NULL;
        if (out || strchr("vmrq4", *s)) {
          float* o = buf[nb];
          uint32_t ga = 0x81700000 + 0x100 * (uint32_t)nb;
          if (out) {
            for (int i = 0; i < 16; i++) o[i] = 7.0f;
            outt[nout] = *s, outs[nout++] = nb;
          } else fill(*s, o);
          if (sums) sum(o, 64);
          else gekko_put_floats(ga, o, 16);
          gk_r[nr++] = ga;
          stack[sp++] = (uint32_t)(uintptr_t)o;
          nb++;
        } else if (*s == 'x') {
          stack[sp++] = gk_r[nr++] = "xyz"[rnd() % 3];
        } else {
          int wide = strchr("dAUP", *s) != NULL;
          double v = scalar(*s);
          sum(&v, 8);
          arg[(nf - 1) & 3] = v;
          if (nf < 9) gk_f[nf][0] = gk_f[nf][1] = v;
          else if (!sums) { float f = (float)v; gekko_put_floats(gk_r[1] + 8, &f, 1); } /* the ninth goes to the stack */
          nf++;
          if (wide) memcpy(&stack[sp], &v, 8), sp += 2;
          else { float f = (float)v; memcpy(&stack[sp++], &f, 4); }
        }
      }
      if (*s == '>') res = 1, dbl = s[1] == 'd';
      double truth = sums ? 0 : gekko_call(at), got = 0;
      if (res && dbl) got = ((double (*)(uint32_t, uint32_t, uint32_t, uint32_t))c->fn)(stack[0], stack[1], stack[2], stack[3]);
      else if (res) got = ((float (*)(uint32_t, uint32_t, uint32_t, uint32_t))c->fn)(stack[0], stack[1], stack[2], stack[3]);
      else ((void (*)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t))c->fn)(
          stack[0], stack[1], stack[2], stack[3], stack[4], stack[5], stack[6], stack[7], stack[8], stack[9]);
      int diff = 0;
      if (fabs(got) < 2.2250738585072014e-308) got = copysign(0.0, got); /* (pow only: the console flushes it) */
      if (sums) {
        if (isnan(got)) got = 0.125;
        sum(&got, 8);
        for (int j = 0; j < nout; j++)
          for (int i = 0; i < 16; i++) {
            float v = isnan(buf[outs[j]][i]) ? 0.125f : buf[outs[j]][i];
            sum(&v, 4);
          }
        continue;
      }
      if (res && memcmp(&truth, &got, 8) && !(isnan(truth) && isnan(got))) {
        diff = 1;
        double e = fabs((got - truth) / truth);
        if (e > worst) worst = e;
        if (shown < 2) printf("  %s(%.9g, %.9g): console %.17g port %.17g\n", c->name, arg[0], arg[1], truth, got), shown++;
      }
      for (int j = 0; j < nout; j++) {
        float want[16];
        int n = outt[j] == 'V' ? 3 : outt[j] == 'M' ? 12 : outt[j] == 'O' ? 16 : 4;
        gekko_get_floats(0x81700000 + 0x100 * (uint32_t)outs[j], want, n);
        for (int i = 0; i < n; i++) {
          if (bits(want[i]) == bits(buf[outs[j]][i]) || (isnan(want[i]) && isnan(buf[outs[j]][i]))) continue;
          double e = fabs(((double)buf[outs[j]][i] - want[i]) / want[i]);
          if (e > worst) worst = e;
          if (shown < 2) printf("  %s: value %d: console %.9g port %.9g\n", c->name, i, want[i], buf[outs[j]][i]), shown++;
          diff = 1;
        }
      }
      bad += diff;
    }
    if (sums) { printf("%-24s %016llx\n", c->name, (unsigned long long)s_sum); continue; }
    printf("%-24s %s %ld of %ld differ, relative %.2g\n", c->name, bad ? "DIFFERS" : "ok     ", bad, count, worst);
    failed += bad != 0;
  }
  return failed != 0;
}
