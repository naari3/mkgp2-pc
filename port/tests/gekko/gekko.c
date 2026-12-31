/* The interpreter behind math_check.c. Built for SSE2 (-msse2 -mfpmath=sse): `double` operations here must round
 * once, to double. */
#include "gekko.h"

#include <fenv.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../extern/aurora/include/dolphin/ppc_math.h"

uint32_t gk_r[32];
double gk_f[32][2];
unsigned long gk_steps;
static uint32_t cr, lr, ctr, xer_ca;
static uint8_t* mem; /* 0x80000000 .. + 24 MB */
#define MEMSIZE 0x01800000u

uint8_t* gekko_mem(uint32_t a) {
  if (a - 0x80000000u >= MEMSIZE) {
    fprintf(stderr, "gekko: address %08x\n", a);
    abort();
  }
  return mem + (a - 0x80000000u);
}
const GekkoEnv* gk_env;
static uint32_t fetch(uint32_t a) { uint8_t* p = gekko_mem(a); return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
int gk_float_load;
static uint64_t rd(uint32_t a, int n) {
  if (gk_env) return gk_env->read(a, n);
  uint8_t* p = gekko_mem(a);
  uint64_t v = 0;
  for (int i = 0; i < n; i++) v = v << 8 | p[i];
  return v;
}
static void wr(uint32_t a, int n, uint64_t v) {
  if (gk_env) { gk_env->write(a, n, v); return; }
  uint8_t* p = gekko_mem(a);
  for (int i = n; i-- > 0; v >>= 8) p[i] = v;
}
static uint32_t rd32(uint32_t a) { return rd(a, 4); }
/* a word on its way to a float register */
static uint32_t rdf(uint32_t a) {
  gk_float_load = 1;
  uint32_t v = rd(a, 4);
  gk_float_load = 0;
  return v;
}
static void wr32(uint32_t a, uint32_t v) { wr(a, 4, v); }
static float bits_f(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static uint32_t f_bits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
/* lfs and stfs keep tiny numbers whatever the processor's mode is; the
 * thread this runs in may take them for 0 */
static double widen(uint32_t u) {
  if ((u & 0x7F800000u) || !(u & 0x007FFFFFu)) return bits_f(u);
  int up = __builtin_clz(u & 0x007FFFFFu) - 8;
  uint64_t v = (uint64_t)(u >> 31) << 63 | (uint64_t)(1023 - 126 - up) << 52 | (uint64_t)((u << up) & 0x007FFFFFu) << 29;
  double d;
  memcpy(&d, &v, 8);
  return d;
}
static uint32_t narrow(double d) {
  uint64_t v;
  memcpy(&v, &d, 8);
  int e = (int)(v >> 52 & 2047) - 1023;
  if (e >= -126 || e < -149) return e < -149 ? (uint32_t)(v >> 63) << 31 : f_bits((float)d);
  uint32_t m = 0x00800000u | (uint32_t)(v >> 29 & 0x007FFFFFu);
  return (uint32_t)(v >> 63) << 31 | m >> (-126 - e);
}
static double bits_d(uint64_t u) { double f; memcpy(&f, &u, 8); return f; }
static uint64_t d_bits(double f) { uint64_t u; memcpy(&u, &f, 8); return u; }
void gekko_put_floats(uint32_t a, const float* v, int n) { for (int i = 0; i < n; i++) wr32(a + 4 * i, f_bits(v[i])); }
void gekko_get_floats(uint32_t a, float* v, int n) { for (int i = 0; i < n; i++) v[i] = bits_f(rdf(a + 4 * i)); }

int gekko_load(const char* path) {
  static uint8_t h[0x100];
  FILE* f = fopen(path, "rb");
  if (!f || fread(h, 1, sizeof h, f) != sizeof h) return -1;
  mem = calloc(1, MEMSIZE);
#define H(o) ((uint32_t)h[o] << 24 | h[o + 1] << 16 | h[o + 2] << 8 | h[o + 3])
  for (int i = 0; i < 18; i++) {
    uint32_t off = H(4 * i), at = H(0x48 + 4 * i), size = H(0x90 + 4 * i);
    if (!size) continue;
    fseek(f, off, SEEK_SET);
    if (fread(gekko_mem(at), 1, size, f) != size) return -1;
  }
  fclose(f);
  /* r2 and r13 as __init_registers sets them */
  gk_r[2] = 0x806DA260;
  gk_r[13] = 0x806D6D20;
  return 0;
}

/* ---- floating point ----
 * The game runs with FPSCR[NI] set (OSInit, PPCSetFpNonIEEEMode): a result
 * that would be denormal is zero. */
static double flush_d(double v) { return v != 0.0 && fabs(v) < 2.2250738585072014e-308 ? copysign(0.0, v) : v; }
static float flush_s(float v) { return v != 0.0f && fabsf(v) < 1.17549435e-38f ? copysignf(0.0f, v) : v; }
/* Exact a op b, rounded once to single: the double result is computed with
 * rounding to odd, which survives the second rounding. */
static double odd(double v, double (*op)(double, double, double), double a, double b, double c) {
  (void)v;
  volatile double x = a, y = b, z = c, r;
  int old = fegetround();
  fesetround(FE_TOWARDZERO);
  feclearexcept(FE_ALL_EXCEPT);
  r = op(x, y, z);
  int inexact = fetestexcept(FE_INEXACT);
  fesetround(old);
  uint64_t u = d_bits(r);
  if (inexact && isfinite(r)) u |= 1;
  return bits_d(u);
}
static double o_add(double a, double b, double c) { (void)c; volatile double r = a + b; return r; }
static double o_mul(double a, double b, double c) { (void)c; volatile double r = a * b; return r; }
static double o_div(double a, double b, double c) { (void)c; volatile double r = a / b; return r; }
static double o_fma(double a, double b, double c) { volatile double r = fma(a, b, c); return r; }
static double s1(double v) { volatile float f = (float)v; return flush_s(f); }
/* The multiplier keeps 25 bits of frC in single operations. */
static double c25(double c) {
  uint64_t u = d_bits(c);
  if (isnan(c) || isinf(c)) return c;
  return bits_d((u & 0xFFFFFFFFF8000000ull) + (u & 0x8000000ull));
}
static double adds_(double a, double b) { return s1(odd(0, o_add, a, b, 0)); }
static double muls_(double a, double c) { return s1(odd(0, o_mul, a, c25(c), 0)); }
static double divs_(double a, double b) { return s1(odd(0, o_div, a, b, 0)); }
static double madds_(double a, double c, double b) { return s1(odd(0, o_fma, a, c25(c), b)); }
static double neg_(double v) { return isnan(v) ? v : -v; }

/* fres: 32 lines (base, slope) over the mantissa, the hardware's numbers */
static const struct { uint32_t base, dec; } kFres[32] = {
    {0x7ff800, 0x3e1}, {0x783800, 0x3a7}, {0x70ea00, 0x371}, {0x6a0800, 0x340}, {0x638800, 0x313}, {0x5d6200, 0x2ea},
    {0x579000, 0x2c4}, {0x520800, 0x2a0}, {0x4cc800, 0x27f}, {0x47ca00, 0x261}, {0x430800, 0x245}, {0x3e8000, 0x22a},
    {0x3a2c00, 0x212}, {0x360800, 0x1fb}, {0x321400, 0x1e5}, {0x2e4a00, 0x1d1}, {0x2aa800, 0x1be}, {0x272c00, 0x1ac},
    {0x23d600, 0x19b}, {0x209e00, 0x18b}, {0x1d8800, 0x17c}, {0x1a9000, 0x16e}, {0x17ae00, 0x15b}, {0x14f800, 0x15b},
    {0x124400, 0x143}, {0x0fbe00, 0x143}, {0x0d3800, 0x12d}, {0x0ade00, 0x12d}, {0x088400, 0x11a}, {0x065000, 0x11a},
    {0x041c00, 0x108}, {0x020c00, 0x106}};
static double gekko_fres(double v) {
  uint64_t u;
  memcpy(&u, &v, 8);
  uint64_t man = u & 0xfffffffffffffull, sign = u & 1ull << 63;
  int64_t e = u >> 52 & 0x7ff;
  if (e == 0 && man == 0) return copysign(INFINITY, v);
  if (e == 0x7ff) return man ? v : copysign(0.0, v);
  if (e < 895) return copysign(3.4028234663852886e38, v);
  if (e >= 1149) return copysign(0.0, v);
  uint32_t i = man >> 37;
  uint32_t m = kFres[i / 1024].base - (kFres[i / 1024].dec * (i % 1024) + 1) / 2;
  u = sign | (uint64_t)(0x7fd - e) << 52 | (uint64_t)m << 29;
  memcpy(&v, &u, 8);
  return v;
}

static void set_crf(int f, uint32_t v) { cr = (cr & ~(0xFu << (28 - 4 * f))) | v << (28 - 4 * f); }
static void rc0(uint32_t v) { set_crf(0, (int32_t)v < 0 ? 8 : v ? 4 : 2); }
static uint32_t mask(int mb, int me) {
  uint32_t a = 0xFFFFFFFFu >> mb, b = 0xFFFFFFFFu << (31 - me);
  return mb <= me ? a & b : a | b;
}
static uint32_t rotl(uint32_t v, int n) { return n ? v << n | v >> (32 - n) : v; }
static void bad(uint32_t pc, uint32_t op) { if (gk_env) gk_env->stop("instruction", pc, op); fprintf(stderr, "gekko: %08x: %08x not known\n", pc, op); abort(); }
static uint32_t cmpf(double a, double b) { return isnan(a) || isnan(b) ? 1 : a < b ? 8 : a > b ? 4 : 2; }

static void psq(uint32_t pc, uint32_t op, uint32_t ea, int fd, int w, int store) {
  (void)pc, (void)op; /* (quantiser 0: floats) */
  if (store) {
    wr32(ea, f_bits(flush_s((float)gk_f[fd][0])));
    if (!w) wr32(ea + 4, f_bits(flush_s((float)gk_f[fd][1])));
  } else {
    gk_f[fd][0] = bits_f(rdf(ea));
    gk_f[fd][1] = w ? 1.0 : bits_f(rdf(ea + 4));
  }
}

double gekko_call(uint32_t fn) {
  uint32_t pc = fn, lr_to = 0;
  uint32_t* r = gk_r;
  lr = 0xDEAD0000;
  gk_steps = 0;
  while (pc != 0xDEAD0000) {
    if (gk_env && pc - 0x80003100u > 0x3C0000u) gk_env->stop("jump", pc, lr);
    uint32_t op = fetch(pc), next = pc + 4;
    int d = op >> 21 & 31, a = op >> 16 & 31, b = op >> 11 & 31, c = op >> 6 & 31;
    int32_t si = (int16_t)op;
    uint32_t ui = op & 0xFFFF, base = a ? r[a] : 0;
    if (gk_steps++ > 0 && gk_env && gk_steps > gk_env->max_steps) gk_env->stop("steps", pc, 0);
#define FA gk_f[a][0]
#define FB gk_f[b][0]
#define FC gk_f[c][0]
#define SETS(v) do { double q_ = (v); gk_f[d][0] = gk_f[d][1] = q_; } while (0)
#define SETD(v) (gk_f[d][0] = flush_d(v))
#define PAIR(x, y) do { double p_ = (x), q_ = (y); gk_f[d][0] = p_; gk_f[d][1] = q_; } while (0)
    switch (op >> 26) {
    case 4: {
#define A0 gk_f[a][0]
#define A1 gk_f[a][1]
#define B0 gk_f[b][0]
#define B1 gk_f[b][1]
#define C0 gk_f[c][0]
#define C1 gk_f[c][1]
      int x5 = op >> 1 & 31, x10 = op >> 1 & 1023;
      switch (x5) {
      case 10: PAIR(adds_(A0, B1), C1); break;                       /* ps_sum0 */
      case 11: PAIR(C0, adds_(A0, B1)); break;                       /* ps_sum1 */
      case 12: PAIR(muls_(A0, C0), muls_(A1, C0)); break;            /* ps_muls0 */
      case 13: PAIR(muls_(A0, C1), muls_(A1, C1)); break;
      case 14: PAIR(madds_(A0, C0, B0), madds_(A1, C0, B1)); break;  /* ps_madds0 */
      case 15: PAIR(madds_(A0, C1, B0), madds_(A1, C1, B1)); break;
      case 18: PAIR(divs_(A0, B0), divs_(A1, B1)); break;
      case 20: PAIR(adds_(A0, -B0), adds_(A1, -B1)); break;
      case 21: PAIR(adds_(A0, B0), adds_(A1, B1)); break;
      case 23: PAIR(A0 >= -0.0 ? C0 : B0, A1 >= -0.0 ? C1 : B1); break;
      case 24: PAIR(gekko_fres(B0), gekko_fres(B1)); break;
      case 25: PAIR(muls_(A0, C0), muls_(A1, C1)); break;
      case 26: PAIR(s1(frsqrte(B0)), s1(frsqrte(B1))); break;
      case 28: PAIR(madds_(A0, C0, -B0), madds_(A1, C1, -B1)); break;
      case 29: PAIR(madds_(A0, C0, B0), madds_(A1, C1, B1)); break;
      case 30: PAIR(neg_(madds_(A0, C0, -B0)), neg_(madds_(A1, C1, -B1))); break;
      case 31: PAIR(neg_(madds_(A0, C0, B0)), neg_(madds_(A1, C1, B1))); break;
      default:
        switch (x10) {
        case 32: set_crf(d >> 2, cmpf(A0, B0)); break;
        case 40: PAIR(neg_(B0), neg_(B1)); break;
        case 264: PAIR(fabs(B0), fabs(B1)); break;
        case 72: PAIR(B0, B1); break;
        case 528: PAIR(A0, B0); break;
        case 560: PAIR(A0, B1); break;
        case 592: PAIR(A1, B0); break;
        case 624: PAIR(A1, B1); break;
        default: bad(pc, op);
        }
      }
      break;
    }
    case 7: r[d] = r[a] * si; break;
    case 8: { uint64_t t = (uint64_t)(uint32_t)~r[a] + (uint32_t)si + 1; r[d] = t; xer_ca = t >> 32; break; }
    case 10: set_crf(d >> 2, r[a] < ui ? 8 : r[a] > ui ? 4 : 2); break;
    case 11: set_crf(d >> 2, (int32_t)r[a] < si ? 8 : (int32_t)r[a] > si ? 4 : 2); break;
    case 12: case 13: { uint64_t t = (uint64_t)r[a] + (uint32_t)si; r[d] = t; xer_ca = t >> 32; if (op >> 26 == 13) rc0(r[d]); break; }
    case 14: r[d] = base + si; break;
    case 15: r[d] = base + (ui << 16); break;
    case 16: {
      int take = 1;
      if (!(d & 4)) { ctr--; take = (ctr != 0) ^ (d >> 1 & 1); }
      if (!(d & 16)) take &= (cr >> (31 - a) & 1) == (unsigned)(d >> 3 & 1);
      if (op & 1) lr = pc + 4;
      if (take) next = pc + (int16_t)(op & 0xFFFC);
      break;
    }
    case 18: if (op & 1) lr = pc + 4; next = lr_to = pc + ((int32_t)(op << 6) >> 6 & ~3); break;
    case 19: {
      int x = op >> 1 & 1023;
      uint32_t p = cr >> (31 - a) & 1, q = cr >> (31 - b) & 1, v;
      if (x == 16 || x == 528) {
        int take = 1;
        uint32_t to = x == 16 ? lr : ctr;
        if (!(d & 4)) { ctr--; take = (ctr != 0) ^ (d >> 1 & 1); }
        if (!(d & 16)) take &= p == (unsigned)(0), take = (d & 4 ? 1 : take) && (cr >> (31 - a) & 1) == (unsigned)(d >> 3 & 1);
        if (op & 1) lr = pc + 4;
        if (take) next = lr_to = to & ~3u;
        break;
      }
      switch (x) {
      case 449: v = p | q; break;
      case 193: v = p ^ q; break;
      case 257: v = p & q; break;
      case 33: v = !(p | q); break;
      case 289: v = !(p ^ q); break;
      case 129: v = p & !q; break;
      case 417: v = p | !q; break;
      case 225: v = !(p & q); break;
      case 150: goto done; /* isync */
      case 0: set_crf(d >> 2, cr >> (28 - 4 * (a >> 2)) & 15); goto done;
      default: v = 0; bad(pc, op);
      }
      cr = (cr & ~(1u << (31 - d))) | v << (31 - d);
      break;
    }
    case 20: { uint32_t m = mask(c, op >> 1 & 31); r[a] = (r[a] & ~m) | (rotl(r[d], b) & m); if (op & 1) rc0(r[a]); break; }
    case 21: r[a] = rotl(r[d], b) & mask(c, op >> 1 & 31); if (op & 1) rc0(r[a]); break;
    case 23: r[a] = rotl(r[d], r[b] & 31) & mask(c, op >> 1 & 31); if (op & 1) rc0(r[a]); break;
    case 24: r[a] = r[d] | ui; break;
    case 25: r[a] = r[d] | ui << 16; break;
    case 26: r[a] = r[d] ^ ui; break;
    case 27: r[a] = r[d] ^ ui << 16; break;
    case 28: r[a] = r[d] & ui; rc0(r[a]); break;
    case 29: r[a] = r[d] & ui << 16; rc0(r[a]); break;
    case 31: {
      int x = op >> 1 & 1023, rec = op & 1;
      uint32_t s = r[d], v;
      switch (x) {
      case 0: set_crf(d >> 2, (int32_t)r[a] < (int32_t)r[b] ? 8 : (int32_t)r[a] > (int32_t)r[b] ? 4 : 2); break;
      case 32: set_crf(d >> 2, r[a] < r[b] ? 8 : r[a] > r[b] ? 4 : 2); break;
      case 24: v = r[b] & 32 ? 0 : s << (r[b] & 31); r[a] = v; if (rec) rc0(v); break;
      case 536: v = r[b] & 32 ? 0 : s >> (r[b] & 31); r[a] = v; if (rec) rc0(v); break;
      case 792: { int n = r[b] & 63; xer_ca = (int32_t)s < 0 && (n > 31 ? 1 : (s & ((1u << n) - 1)) != 0); v = (int32_t)s >> (n > 31 ? 31 : n); r[a] = v; if (rec) rc0(v); break; }
      case 824: xer_ca = (int32_t)s < 0 && (s & ((1u << b) - 1)) != 0; v = (int32_t)s >> b; r[a] = v; if (rec) rc0(v); break;
      case 26: v = s ? __builtin_clz(s) : 32; r[a] = v; if (rec) rc0(v); break;
      case 28: r[a] = s & r[b]; if (rec) rc0(r[a]); break;
      case 60: r[a] = s & ~r[b]; if (rec) rc0(r[a]); break;
      case 444: r[a] = s | r[b]; if (rec) rc0(r[a]); break;
      case 316: r[a] = s ^ r[b]; if (rec) rc0(r[a]); break;
      case 40: r[d] = r[b] - r[a]; if (rec) rc0(r[d]); break;
      case 266: r[d] = r[a] + r[b]; if (rec) rc0(r[d]); break;
      case 235: r[d] = r[a] * r[b]; if (rec) rc0(r[d]); break;
      case 75: r[d] = (int64_t)(int32_t)r[a] * (int32_t)r[b] >> 32; if (rec) rc0(r[d]); break;
      case 104: r[d] = -r[a]; if (rec) rc0(r[d]); break;
      case 10: { uint64_t t = (uint64_t)r[a] + r[b]; r[d] = t; xer_ca = t >> 32; if (rec) rc0(r[d]); break; }
      case 8: { uint64_t t = (uint64_t)(uint32_t)~r[a] + r[b] + 1; r[d] = t; xer_ca = t >> 32; if (rec) rc0(r[d]); break; }
      case 138: { uint64_t t = (uint64_t)r[a] + r[b] + xer_ca; r[d] = t; xer_ca = t >> 32; if (rec) rc0(r[d]); break; }
      case 136: { uint64_t t = (uint64_t)(uint32_t)~r[a] + r[b] + xer_ca; r[d] = t; xer_ca = t >> 32; if (rec) rc0(r[d]); break; }
      case 202: { uint64_t t = (uint64_t)r[a] + xer_ca; r[d] = t; xer_ca = t >> 32; if (rec) rc0(r[d]); break; }
      case 200: { uint64_t t = (uint64_t)(uint32_t)~r[a] + xer_ca; r[d] = t; xer_ca = t >> 32; if (rec) rc0(r[d]); break; }
      case 23: r[d] = rd32(base + r[b]); break;
      case 55: r[d] = rd32(base + r[b]); r[a] += r[b]; break;
      case 87: r[d] = rd(base + r[b], 1); break;
      case 119: r[d] = rd(base + r[b], 1); r[a] += r[b]; break;
      case 279: r[d] = rd(base + r[b], 2); break;
      case 311: r[d] = rd(base + r[b], 2); r[a] += r[b]; break;
      case 343: r[d] = (int16_t)rd(base + r[b], 2); break;
      case 534: r[d] = __builtin_bswap32(rd32(base + r[b])); break;
      case 790: r[d] = __builtin_bswap16((uint16_t)rd(base + r[b], 2)); break;
      case 662: wr32(base + r[b], __builtin_bswap32(s)); break;
      case 918: wr(base + r[b], 2, __builtin_bswap16((uint16_t)s)); break;
      case 183: wr32(base + r[b], s); r[a] += r[b]; break;
      case 215: wr(base + r[b], 1, s); break;
      case 247: wr(base + r[b], 1, s); r[a] += r[b]; break;
      case 407: wr(base + r[b], 2, s); break;
      case 439: wr(base + r[b], 2, s); r[a] += r[b]; break;
      case 567: SETS(widen(rdf(base + r[b]))); r[a] += r[b]; break;
      case 695: wr32(base + r[b], narrow(gk_f[d][0])); r[a] += r[b]; break;
      case 983: wr32(base + r[b], d_bits(gk_f[d][0])); break;
      case 11: r[d] = (uint64_t)r[a] * r[b] >> 32; if (rec) rc0(r[d]); break;
      case 491: r[d] = r[b] == 0 || (r[a] == 0x80000000u && r[b] == ~0u) ? 0 : (int32_t)r[a] / (int32_t)r[b]; if (rec) rc0(r[d]); break;
      case 459: r[d] = r[b] ? r[a] / r[b] : 0; if (rec) rc0(r[d]); break;
      case 234: { uint64_t t = (uint64_t)r[a] + 0xFFFFFFFFu + xer_ca; r[d] = t; xer_ca = t >> 32; if (rec) rc0(r[d]); break; }
      case 232: { uint64_t t = (uint64_t)(uint32_t)~r[a] + 0xFFFFFFFFu + xer_ca; r[d] = t; xer_ca = t >> 32; if (rec) rc0(r[d]); break; }
      case 954: r[a] = (int8_t)s; if (rec) rc0(r[a]); break;
      case 922: r[a] = (int16_t)s; if (rec) rc0(r[a]); break;
      case 124: r[a] = ~(s | r[b]); if (rec) rc0(r[a]); break;
      case 476: r[a] = ~(s & r[b]); if (rec) rc0(r[a]); break;
      case 284: r[a] = ~(s ^ r[b]); if (rec) rc0(r[a]); break;
      case 412: r[a] = s | ~r[b]; if (rec) rc0(r[a]); break;
      case 19: r[d] = cr; break;
      case 512: set_crf(d >> 2, xer_ca << 1); xer_ca = 0; break; /* mcrxr; overflow is not kept */
      case 144: { uint32_t m = 0; for (int i = 0; i < 8; i++) if (op >> (12 + i) & 1) m |= 0xFu << (4 * i); cr = (cr & ~m) | (s & m); break; }
      case 54: case 86: case 246: case 278: case 470: case 598: case 982: break; /* caches, sync */
      case 1014: for (int i = 0; i < 32; i += 4) wr32(((base + r[b]) & ~31u) + i, 0); break;
      case 151: wr32(base + r[b], s); break;
      case 339: r[d] = (a | b << 5) == 8 ? lr : ctr; break;
      case 467: if ((a | b << 5) == 8) lr = s; else ctr = s; break;
      case 535: SETS(widen(rdf(base + r[b]))); break;
      case 663: wr32(base + r[b], narrow(gk_f[d][0])); break;
      case 599: gk_f[d][0] = bits_d(rd(base + r[b], 8)); break;
      case 727: wr(base + r[b], 8, d_bits(gk_f[d][0])); break;
      default: bad(pc, op);
      }
      break;
    }
    case 32: case 33: r[d] = rd32(base + si); if (op >> 26 == 33) r[a] += si; break;
    case 36: case 37: wr32(base + si, r[d]); if (op >> 26 == 37) r[a] += si; break;
    case 34: case 35: r[d] = rd(base + si, 1); if (op >> 26 == 35) r[a] += si; break;
    case 38: case 39: wr(base + si, 1, r[d]); if (op >> 26 == 39) r[a] += si; break;
    case 40: case 41: r[d] = rd(base + si, 2); if (op >> 26 == 41) r[a] += si; break;
    case 42: case 43: r[d] = (int16_t)rd(base + si, 2); if (op >> 26 == 43) r[a] += si; break;
    case 44: case 45: wr(base + si, 2, r[d]); if (op >> 26 == 45) r[a] += si; break;
    case 46: for (int i = d; i < 32; i++) r[i] = rd32(base + si + 4 * (i - d)); break;
    case 47: for (int i = d; i < 32; i++) wr32(base + si + 4 * (i - d), r[i]); break;
    case 48: case 49: SETS(widen(rdf(base + si))); if (op >> 26 == 49) r[a] += si; break;
    case 50: case 51: gk_f[d][0] = bits_d(rd(base + si, 8)); if (op >> 26 == 51) r[a] += si; break;
    case 52: case 53: wr32(base + si, narrow(gk_f[d][0])); if (op >> 26 == 53) r[a] += si; break;
    case 54: case 55: wr(base + si, 8, d_bits(gk_f[d][0])); if (op >> 26 == 55) r[a] += si; break;
    case 56: case 57: case 60: case 61: {
      int32_t o = (int32_t)(op << 20) >> 20;
      psq(pc, op, base + o, d, op >> 15 & 1, op >> 26 >= 60);
      if (op >> 26 & 1) r[a] += o;
      break;
    }
    case 59:
      switch (op >> 1 & 31) {
      case 18: SETS(divs_(FA, FB)); break;
      case 20: SETS(adds_(FA, -FB)); break;
      case 21: SETS(adds_(FA, FB)); break;
      case 24: SETS(gekko_fres(FB)); break;
      case 25: SETS(muls_(FA, FC)); break;
      case 28: SETS(madds_(FA, FC, -FB)); break;
      case 29: SETS(madds_(FA, FC, FB)); break;
      case 30: SETS(neg_(madds_(FA, FC, -FB))); break;
      case 31: SETS(neg_(madds_(FA, FC, FB))); break;
      default: bad(pc, op);
      }
      break;
    case 63: {
      int x5 = op >> 1 & 31, x = op >> 1 & 1023;
      if (x5 >= 18 && x != 40 + 0 && (x5 == 18 || x5 == 20 || x5 == 21 || x5 == 23 || x5 >= 25 || x5 == 26)) {
        switch (x5) {
        case 18: SETD(FA / FB); break;
        case 20: SETD(FA - FB); break;
        case 21: SETD(FA + FB); break;
        case 23: gk_f[d][0] = FA >= -0.0 ? FC : FB; break;
        case 25: SETD(FA * FC); break;
        case 26: gk_f[d][0] = frsqrte(FB); break;
        case 28: SETD(fma(FA, FC, -FB)); break;
        case 29: SETD(fma(FA, FC, FB)); break;
        case 30: SETD(neg_(fma(FA, FC, -FB))); break;
        case 31: SETD(neg_(fma(FA, FC, FB))); break;
        default: bad(pc, op);
        }
        break;
      }
      switch (x) {
      case 0: case 32: set_crf(d >> 2, cmpf(FA, FB)); break;
      case 12: SETS(s1(FB)); break;
      case 15: {
        double v = FB;
        uint32_t i = isnan(v) ? 0x80000000u : v >= 2147483647.0 ? 0x7FFFFFFFu : v <= -2147483648.0 ? 0x80000000u : (uint32_t)(int32_t)v;
        gk_f[d][0] = bits_d(0xFFF8000000000000ull | i);
        break;
      }
      case 40: gk_f[d][0] = bits_d(d_bits(FB) ^ 1ull << 63); break;
      case 72: gk_f[d][0] = FB; break;
      case 136: gk_f[d][0] = bits_d(d_bits(FB) | 1ull << 63); break;
      case 264: gk_f[d][0] = bits_d(d_bits(FB) & ~(1ull << 63)); break;
      default: bad(pc, op);
      }
      break;
    }
    default: bad(pc, op);
    }
    if (gk_env && (op & 1) && (op >> 26 == 18 || (op >> 26 == 19 && ((op >> 1 & 1023) == 528 || (op >> 1 & 1023) == 16))) && next == lr_to) { if (gk_env->call(&next)) next = pc + 4; }
  done:
    pc = next;
  }
  return gk_f[1][0];
}
