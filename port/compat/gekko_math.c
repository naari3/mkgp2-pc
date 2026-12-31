/*
 * The SDK's matrix, vector and quaternion functions with the console's
 * results to the last bit (game units reach them through gekko_math.h).
 *
 * Aurora has plain C versions, which round in other places: the console's
 * are written with paired-single instructions, whose multiply-add rounds
 * once, and with the CPU's estimates of 1/x and 1/sqrt(x). The order of the
 * operations here is that of src/dolphin/mtx. A time attack ghost replays
 * the player's inputs only, so its line depends on these last bits.
 *
 * Checked against the console's code by port/tools/gekko_math_check.py;
 * docs/port/float_math.md. link_census.py compiles this file for SSE2: with
 * the x87 every intermediate would keep more digits than the console's.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xmmintrin.h>

#include "gekko_float.h"
#include "gekko_math.h" /* (after <math.h>: it renames sin and the like) */

typedef float Row[4];
typedef struct { float x, y, z; } V3;
typedef struct { float x, y, z, w; } Q4;

/* ---- the processor's own fused multiply-add ----
 *
 * madds and mkgp2pc_fmadd below give the console's single rounding with
 * plain additions and multiplications. A processor with FMA (x86 since
 * about 2013, and an operating system that saves its registers) has the
 * same thing as one instruction, rounded once by IEEE 754: the same bits,
 * several times faster. The busiest users (the game's fused operations and
 * PSMTXConcat) take it when it is there; MKGP2PC_SOFT_FMA=1 keeps the
 * emulation (for comparisons, docs/port/float_math.md). Compared bit for
 * bit with the emulation on 10^8 random operands each, with the
 * flush-to-zero mode on (census.md 87), and against the console's code by
 * port/tools/gekko_math_check.py. */
#include <cpuid.h>
static int s_hwFma;
__attribute__((constructor)) static void hw_fma_detect(void) {
  unsigned a, b, c, d;
  if (!__get_cpuid(1, &a, &b, &c, &d) || !(c & (1u << 12)) || !(c & (1u << 27))) {
    return; /* no FMA, or the system does not save the vector registers */
  }
  unsigned lo, hi;
  __asm__ volatile(".byte 0x0f, 0x01, 0xd0" : "=a"(lo), "=d"(hi) : "c"(0)); /* xgetbv */
  (void)hi;
  const char* soft = getenv("MKGP2PC_SOFT_FMA");
  s_hwFma = (lo & 6) == 6 && !(soft != NULL && *soft != 0 && strcmp(soft, "0") != 0);
}
__attribute__((target("fma"))) static double hw_fmadd(double a, double c, double b) { return __builtin_fma(a, c, b); }
__attribute__((target("fma"))) static float hw_madds(float a, float c, float b) { return flush(__builtin_fmaf(a, c, b)); }

/* ---- matrices (3 rows of 4) ---- */

void PSMTXIdentity(Row* m) {
  memset(m, 0, 3 * sizeof(Row));
  m[0][0] = m[1][1] = m[2][2] = 1.0f;
}

void PSMTXCopy(const Row* src, Row* dst) { memmove(dst, src, 3 * sizeof(Row)); }

__attribute__((target("fma"))) static void concat_hw(const Row* a, const Row* b, Row* ab) {
  Row out[3];
  for (int i = 0; i < 3; i++) {
    for (int j = 0; j < 4; j++) {
      float v = hw_madds(b[2][j], a[i][2], hw_madds(b[1][j], a[i][1], muls(b[0][j], a[i][0])));
      if (j >= 2) v = hw_madds(j == 3 ? 1.0f : 0.0f, a[i][3], v);
      out[i][j] = v;
    }
  }
  memcpy(ab, out, sizeof out);
}

void PSMTXConcat(const Row* a, const Row* b, Row* ab) {
  if (s_hwFma) {
    concat_hw(a, b, ab);
    return;
  }
  Row out[3];
  for (int i = 0; i < 3; i++) {
    for (int j = 0; j < 4; j++) {
      float v = madds(b[2][j], a[i][2], madds(b[1][j], a[i][1], muls(b[0][j], a[i][0])));
      if (j >= 2) v = madds(j == 3 ? 1.0f : 0.0f, a[i][3], v);
      out[i][j] = v;
    }
  }
  memcpy(ab, out, sizeof out);
}

void PSMTXTranspose(const Row* src, Row* dst) {
  Row out[3];
  for (int i = 0; i < 3; i++) {
    for (int j = 0; j < 3; j++) out[i][j] = src[j][i];
    out[i][3] = 0.0f;
  }
  memcpy(dst, out, sizeof out);
}

/* The inverse of the 3x3 part, c[row][column]; 0 when it has none. */
static int inverse3(const Row* m, float c[3][3]) {
  c[0][0] = msubs(m[1][1], m[2][2], muls(m[2][1], m[1][2]));
  c[1][0] = msubs(m[1][2], m[2][0], muls(m[2][2], m[1][0]));
  c[2][0] = msubs(m[1][0], m[2][1], muls(m[1][1], m[2][0]));
  c[0][1] = msubs(m[2][1], m[0][2], muls(m[0][1], m[2][2]));
  c[1][1] = msubs(m[2][2], m[0][0], muls(m[0][2], m[2][0]));
  c[2][1] = msubs(m[0][1], m[2][0], muls(m[0][0], m[2][1]));
  c[0][2] = msubs(m[0][1], m[1][2], muls(m[1][1], m[0][2]));
  c[1][2] = msubs(m[0][2], m[1][0], muls(m[1][2], m[0][0]));
  c[2][2] = msubs(m[0][0], m[1][1], muls(m[0][1], m[1][0]));
  float det = madds(m[2][0], c[0][2], madds(m[1][0], c[0][1], muls(m[0][0], c[0][0])));
  if (det == 0.0f) return 0;
  float r = gekko_fres(det);
  r = nmsubs(det, muls(r, r), adds(r, r)); /* one Newton step */
  for (int i = 0; i < 9; i++) c[i / 3][i % 3] = muls(c[i / 3][i % 3], r);
  return 1;
}

unsigned int PSMTXInverse(const Row* src, Row* inv) {
  float c[3][3];
  if (!inverse3(src, c)) return 0;
  float x = src[0][3], y = src[1][3], z = src[2][3];
  for (int i = 0; i < 3; i++) {
    memcpy(inv[i], c[i], sizeof c[i]);
    inv[i][3] = nmadds(c[i][2], z, madds(c[i][1], y, muls(c[i][0], x)));
  }
  return 1;
}

unsigned int PSMTXInvXpose(const Row* src, Row* out) {
  float c[3][3];
  if (!inverse3(src, c)) return 0;
  for (int i = 0; i < 3; i++) {
    for (int j = 0; j < 3; j++) out[i][j] = c[j][i];
    out[i][3] = 0.0f;
  }
  return 1;
}

void PSMTXRotTrig(Row* m, char axis, float sinA, float cosA) {
  int i, j;
  switch (axis | 0x20) {
  case 'x': i = 1, j = 2; break;
  case 'y': i = 2, j = 0; break;
  case 'z': i = 0, j = 1; break;
  default: return;
  }
  PSMTXIdentity(m);
  m[i][i] = m[j][j] = cosA;
  m[i][j] = -sinA;
  m[j][i] = sinA;
}

void PSMTXRotRad(Row* m, char axis, float rad) { PSMTXRotTrig(m, axis, mkgp2pc_sinf(rad), mkgp2pc_cosf(rad)); }

void PSMTXRotAxisRad(Row* m, const V3* axis, float rad) {
  float s = mkgp2pc_sinf(rad), c = mkgp2pc_cosf(rad), t = subs(1.0f, c);
  float n = rsqrt_step(adds(madds(axis->z, axis->z, muls(axis->x, axis->x)), muls(axis->y, axis->y)));
  float x = muls(axis->x, n), y = muls(axis->y, n), z = muls(axis->z, n);
  float tx = muls(x, t), ty = muls(y, t), tz = muls(z, t);
  float xs = muls(x, s), ys = muls(y, s);
  float txy = muls(tx, y), txz = muls(tx, z), tyz = muls(ty, z);
  m[0][0] = adds(muls(tx, x), c);
  m[0][1] = nmsubs(z, s, txy);
  m[0][2] = adds(txz, ys);
  m[1][0] = madds(z, s, txy);
  m[1][1] = adds(muls(ty, y), c);
  m[1][2] = adds(-xs, tyz);
  m[2][0] = adds(txz, -ys);
  m[2][1] = adds(xs, tyz);
  m[2][2] = adds(muls(tz, z), c);
  m[0][3] = m[1][3] = m[2][3] = 0.0f;
}

void PSMTXTrans(Row* m, float x, float y, float z) {
  PSMTXIdentity(m);
  m[0][3] = x, m[1][3] = y, m[2][3] = z;
}

void PSMTXTransApply(const Row* src, Row* dst, float x, float y, float z) {
  PSMTXCopy(src, dst);
  dst[0][3] = adds(x, dst[0][3]);
  dst[1][3] = adds(y, dst[1][3]);
  dst[2][3] = adds(z, dst[2][3]);
}

void PSMTXScale(Row* m, float x, float y, float z) {
  memset(m, 0, 3 * sizeof(Row));
  m[0][0] = x, m[1][1] = y, m[2][2] = z;
}

void PSMTXQuat(Row* m, const Q4* q) {
  float x = q->x, y = q->y, z = q->z, w = q->w;
  float xx = muls(x, x), yy = muls(y, y), zz = muls(z, z);
  float zzxx = madds(z, z, xx), wwyy = madds(w, w, yy);
  float norm = adds(zzxx, wwyy);
  float s = gekko_fres(norm);
  s = muls(muls(s, nmsubs(norm, s, 2.0f)), 2.0f); /* 2 / |q|^2 */
  float zw = muls(z, w), yw = muls(y, w), xw = muls(x, w);
  float xzyw = madds(x, z, yw), yzxw = madds(y, z, xw);
  m[0][0] = nmsubs(adds(zz, yy), s, 1.0f);
  m[0][1] = muls(msubs(x, y, zw), s);
  m[0][2] = muls(xzyw, s);
  m[1][0] = muls(madds(x, y, zw), s);
  m[1][1] = nmsubs(zzxx, s, 1.0f);
  m[1][2] = muls(nmsubs(xw, 2.0f, yzxw), s);
  m[2][0] = muls(nmsubs(yw, 2.0f, xzyw), s);
  m[2][1] = muls(yzxw, s);
  m[2][2] = nmsubs(adds(xx, yy), s, 1.0f);
  m[0][3] = m[1][3] = m[2][3] = 0.0f;
}

void PSMTXMultVec(const Row* m, const V3* src, V3* dst) {
  V3 v = *src;
  float out[3];
  for (int i = 0; i < 3; i++)
    out[i] = adds(madds(m[i][2], v.z, muls(m[i][0], v.x)), madds(m[i][3], 1.0f, muls(m[i][1], v.y)));
  memcpy(dst, out, sizeof out);
}

void PSMTXMultVecSR(const Row* m, const V3* src, V3* dst) {
  V3 v = *src;
  float out[3];
  for (int i = 0; i < 3; i++) out[i] = madds(m[i][2], v.z, adds(muls(m[i][0], v.x), muls(m[i][1], v.y)));
  memcpy(dst, out, sizeof out);
}

void PSMTX44Identity(Row* m) {
  memset(m, 0, 4 * sizeof(Row));
  m[0][0] = m[1][1] = m[2][2] = m[3][3] = 1.0f;
}

void PSMTX44Copy(const Row* src, Row* dst) { memmove(dst, src, 4 * sizeof(Row)); }

/* ---- vectors ---- */

void PSVECAdd(const V3* a, const V3* b, V3* ab) {
  V3 v = {adds(a->x, b->x), adds(a->y, b->y), adds(a->z, b->z)};
  *ab = v;
}

void PSVECSubtract(const V3* a, const V3* b, V3* a_b) {
  V3 v = {subs(a->x, b->x), subs(a->y, b->y), subs(a->z, b->z)};
  *a_b = v;
}

void PSVECScale(const V3* src, V3* dst, float scale) {
  V3 v = {muls(src->x, scale), muls(src->y, scale), muls(src->z, scale)};
  *dst = v;
}

float PSVECSquareMag(const V3* v) { return adds(madds(v->z, v->z, muls(v->x, v->x)), muls(v->y, v->y)); }

/* (a zero vector becomes NaN, as on the console) */
void PSVECNormalize(const V3* src, V3* unit) { PSVECScale(src, unit, rsqrt_step(PSVECSquareMag(src))); }

float PSVECMag(const V3* v) {
  float sq = PSVECSquareMag(v);
  return sq == 0.0f ? sq : muls(sq, rsqrt_step(sq));
}

float PSVECDotProduct(const V3* a, const V3* b) {
  return adds(madds(a->x, b->x, muls(a->y, b->y)), muls(a->z, b->z));
}

void PSVECCrossProduct(const V3* a, const V3* b, V3* axb) {
  V3 v = {msubs(a->y, b->z, muls(b->y, a->z)), -msubs(a->x, b->z, muls(b->x, a->z)),
          -msubs(a->y, b->x, muls(b->y, a->x))};
  *axb = v;
}

float PSVECSquareDistance(const V3* a, const V3* b) {
  float x = subs(a->x, b->x), y = subs(a->y, b->y), z = subs(a->z, b->z);
  return adds(madds(x, x, muls(y, y)), muls(z, z));
}

float PSVECDistance(const V3* a, const V3* b) {
  float sq = PSVECSquareDistance(a, b);
  return sq == 0.0f ? sq : muls(sq, rsqrt_step(sq));
}

/* ---- quaternions ---- */

void PSQUATAdd(const Q4* p, const Q4* q, Q4* r) {
  Q4 v = {adds(p->x, q->x), adds(p->y, q->y), adds(p->z, q->z), adds(p->w, q->w)};
  *r = v;
}

void PSQUATSubtract(const Q4* p, const Q4* q, Q4* r) {
  Q4 v = {subs(p->x, q->x), subs(p->y, q->y), subs(p->z, q->z), subs(p->w, q->w)};
  *r = v;
}

float PSQUATDotProduct(const Q4* p, const Q4* q) {
  return adds(madds(p->z, q->z, muls(p->x, q->x)), madds(p->w, q->w, muls(p->y, q->y)));
}

static float lerp(float a, float b, float t) { return adds(a, muls(t, subs(b, a))); }
void C_QUATLerp(const Q4* p, const Q4* q, Q4* r, float t) {
  Q4 v = {lerp(p->x, q->x, t), lerp(p->y, q->y, t), lerp(p->z, q->z, t), lerp(p->w, q->w, t)};
  *r = v;
}

/* ---- the SDK's C functions: every operation rounds to single ---- */

void C_MTXTrans(Row* m, float x, float y, float z) { PSMTXTrans(m, x, y, z); }

void C_MTXConcat(const Row* a, const Row* b, Row* ab) {
  Row out[3];
  for (int i = 0; i < 3; i++) {
    for (int j = 0; j < 4; j++) {
      float v = adds(muls(a[i][2], b[2][j]), adds(muls(a[i][0], b[0][j]), muls(a[i][1], b[1][j])));
      out[i][j] = j == 3 ? adds(a[i][3], v) : v;
    }
  }
  memcpy(ab, out, sizeof out);
}

static float dot(const V3* a, const V3* b) {
  return adds(muls(a->z, b->z), adds(muls(a->x, b->x), muls(a->y, b->y)));
}

void C_MTXMultVec(const Row* m, const V3* src, V3* dst) {
  V3 v = *src;
  float out[3];
  for (int i = 0; i < 3; i++) out[i] = adds(m[i][3], dot((const V3*)m[i], &v));
  memcpy(dst, out, sizeof out);
}

void C_MTXLookAt(Row* m, const V3* eye, const V3* up, const V3* target) {
  V3 axis[3]; /* right, up, look */
  PSVECSubtract(eye, target, &axis[2]);
  PSVECNormalize(&axis[2], &axis[2]);
  PSVECCrossProduct(up, &axis[2], &axis[0]);
  PSVECNormalize(&axis[0], &axis[0]);
  PSVECCrossProduct(&axis[2], &axis[0], &axis[1]);
  V3 at = *eye;
  for (int i = 0; i < 3; i++) {
    memcpy(m[i], &axis[i], sizeof axis[i]);
    m[i][3] = -dot(&at, &axis[i]);
  }
}

void C_MTXFrustum(Row* m, float t, float b, float l, float r, float n, float f) {
  float w = divs(1.0f, subs(r, l)), h = divs(1.0f, subs(t, b)), d = divs(1.0f, subs(f, n)), n2 = muls(2.0f, n);
  memset(m, 0, 4 * sizeof(Row));
  m[0][0] = muls(n2, w);
  m[0][2] = muls(w, adds(r, l));
  m[1][1] = muls(n2, h);
  m[1][2] = muls(h, adds(t, b));
  m[2][2] = muls(-n, d);
  m[2][3] = muls(d, -muls(f, n));
  m[3][2] = -1.0f;
}

/* 1 / tan of half the angle, given in degrees */
static float cot_half(float fovY) { return divs(1.0f, mkgp2pc_tanf(muls(3.14159265358979323846f / 180.0f, muls(0.5f, fovY)))); }

void C_MTXPerspective(Row* m, float fovY, float aspect, float n, float f) {
  float cot = cot_half(fovY), d = divs(1.0f, subs(f, n));
  memset(m, 0, 4 * sizeof(Row));
  m[0][0] = divs(cot, aspect);
  m[1][1] = cot;
  m[2][2] = muls(-n, d);
  m[2][3] = muls(d, -muls(f, n));
  m[3][2] = -1.0f;
}

void C_MTXOrtho(Row* m, float t, float b, float l, float r, float n, float f) {
  float w = divs(1.0f, subs(r, l)), h = divs(1.0f, subs(t, b)), d = divs(1.0f, subs(f, n));
  memset(m, 0, 4 * sizeof(Row));
  m[0][0] = muls(2.0f, w);
  m[0][3] = muls(w, -adds(r, l));
  m[1][1] = muls(2.0f, h);
  m[1][3] = muls(h, -adds(t, b));
  m[2][2] = muls(-1.0f, d);
  m[2][3] = muls(-f, d);
  m[3][3] = 1.0f;
}

void C_MTXLightFrustum(Row* m, float t, float b, float l, float r, float n, float scaleS, float scaleT, float transS, float transT) {
  float w = divs(1.0f, subs(r, l)), h = divs(1.0f, subs(t, b)), n2 = muls(2.0f, n);
  memset(m, 0, 3 * sizeof(Row));
  m[0][0] = muls(scaleS, muls(n2, w));
  m[0][2] = subs(muls(scaleS, muls(w, adds(r, l))), transS);
  m[1][1] = muls(scaleT, muls(n2, h));
  m[1][2] = subs(muls(scaleT, muls(h, adds(t, b))), transT);
  m[2][2] = -1.0f;
}

void C_MTXLightPerspective(Row* m, float fovY, float aspect, float scaleS, float scaleT, float transS, float transT) {
  float cot = cot_half(fovY);
  memset(m, 0, 3 * sizeof(Row));
  m[0][0] = muls(scaleS, divs(cot, aspect));
  m[0][2] = -transS;
  m[1][1] = muls(cot, scaleT);
  m[1][2] = -transT;
  m[2][2] = -1.0f;
}

void C_MTXLightOrtho(Row* m, float t, float b, float l, float r, float scaleS, float scaleT, float transS, float transT) {
  float w = divs(1.0f, subs(r, l)), h = divs(1.0f, subs(t, b));
  memset(m, 0, 3 * sizeof(Row));
  m[0][0] = muls(muls(2.0f, w), scaleS);
  m[0][3] = adds(transS, muls(scaleS, muls(w, -adds(r, l))));
  m[1][1] = muls(muls(2.0f, h), scaleT);
  m[1][3] = adds(transT, muls(scaleT, muls(h, -adds(t, b))));
  m[2][3] = 1.0f;
}

/* ---- for the C library's maths (src/MSL_C/math) ---- */

/* a * c + b in double, rounded once (fmadd). The product as an exact sum of
 * two doubles (Dekker), then the three terms added with the small parts
 * rounded to odd, which leaves the last rounding right (Boldo, Melquiond:
 * "Emulation of FMA and correctly rounded sums", 2008). The host's own fma
 * is not used: Windows' and older Linux ones round twice. */
double mkgp2pc_fmadd(double a, double c, double b) {
  double p = a * c;
  if (!__builtin_isfinite(p + b) || p == 0.0 || __builtin_fabs(p) < 1e-270) return p + b;
  if (s_hwFma) return hw_fmadd(a, c, b);
  double t = 134217729.0 * a, ah = t - (t - a), al = a - ah;
  t = 134217729.0 * c;
  double ch = t - (t - c), cl = c - ch;
  double pl = ((ah * ch - p) + ah * cl + al * ch) + al * cl;
  double u = b + pl, v = u - b, ul = (b - (u - v)) + (pl - v);  /* b + pl */
  double s = p + u, w = s - p, sl = (p - (s - w)) + (u - w);    /* p + u */
  double low = sl + ul, x = low - sl, err = (sl - (low - x)) + (ul - x);
  if (err != 0.0) {
    uint64_t bits;
    memcpy(&bits, &low, 8);
    if (!(bits & 1)) {
      bits += (err > 0.0) == (low > 0.0) ? 1 : -1;
      memcpy(&low, &bits, 8);
    }
  }
  return s + low;
}

double mkgp2pc_sin(double), mkgp2pc_cos(double), mkgp2pc_tan(double), mkgp2pc_acos(double);
float mkgp2pc_sinf(float x) { return flush((float)mkgp2pc_sin(x)); }
float mkgp2pc_cosf(float x) { return flush((float)mkgp2pc_cos(x)); }
float mkgp2pc_tanf(float x) { return flush((float)mkgp2pc_tan(x)); }
float mkgp2pc_acosf(float x) { return flush((float)mkgp2pc_acos(x)); }

/* MSL's inlined sqrtf: the estimate and three Newton steps */
float mkgp2pc_sqrtf(float x) {
  if (!(x > 0.0f)) return x;
  double g = mkgp2pc_frsqrte(x);
  for (int i = 0; i < 3; i++) g = 0.5 * g * -mkgp2pc_fmadd(x, g * g, -3.0);
  return flush((float)(x * g));
}

int mkgp2pc_msl_errno; /* set by src/MSL_C/math, read by nobody */

float mkgp2pc_fmaddf(float a, float c, float b) { return s_hwFma ? hw_madds(a, c, b) : madds(a, c, b); }

/* The CPU's non-IEEE mode, which OSInit sets on the console: results too
 * small for a normal number are zero. Operands are not touched (Dolphin's
 * interpreter and its x64 mode change
 * results only), so not "denormals are zero", MXCSR's 0x40, which stood here
 * until 2026-12-31: memory nobody had written gave 0 * infinity, a NaN,
 * where the console has an infinity. Per thread: before
 * main for the first, and os_thread.c calls it in those it starts (a new
 * thread has its creator's mode on Linux, the processor's default on
 * Windows). */
__attribute__((constructor)) void mkgp2pc_ni_mode(void) { _mm_setcsr((_mm_getcsr() & ~0x40u) | 0x8000); }

/* Once a frame, on the game's thread: the same mode still, whatever the
 * graphics driver and other libraries did in between? Says so in the log
 * after 600 frames, and at the first frame that finds another one. */
void mkgp2pc_ni_mode_frame(void) {
  static unsigned frames, changed;
  const unsigned want = 0x9F80, now = _mm_getcsr() & 0xFFC0; /* all but the sticky flags */
  frames++;
  if (now != want) {
    if (changed++ == 0) fprintf(stderr, "float mode: %04x instead of %04x at frame %u, set back\n", now, want, frames);
    _mm_setcsr(want);
  }
  if (frames == 600) fprintf(stderr, "float mode: %04x, changed by others in %u of 600 frames\n", want, changed);
}
