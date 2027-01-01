/* The console's way from textures, vertex colours and constants to a pixel, in
 * whole numbers, beside the shader Aurora makes for the same state
 * (port/tools/tev_check.py, docs/port/tev_check.md).
 *
 * Written from the chip's documented behaviour: a, b, c are 8 bits, d has 11
 * with its sign, c grows by its highest bit so that 255 means all of b, the
 * sum is rounded once for each stage, then cut to 0..255 or -1024..1023; the
 * last colour and alpha are their low 8 bits; the alpha test comes before the
 * fog, the blending after it. */
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <vector>
typedef float vec2f __attribute__((ext_vector_type(2)));
typedef float vec3f __attribute__((ext_vector_type(3)));
typedef float vec4f __attribute__((ext_vector_type(4)));
typedef uint32_t u32;
static int g_lerp;
static float g_bdiv = 8388638.0f;
static inline float mix(float a, float b, float c) { return g_lerp ? a + (b - a) * c : a * (1.f - c) + b * c; }
static inline vec3f mix(vec3f a, vec3f b, vec3f c) { return g_lerp ? a + (b - a) * c : a * (vec3f(1.f) - c) + b * c; }
static inline vec3f mix(vec3f a, vec3f b, float c) { return mix(a, b, vec3f(c)); }
static inline float clamp(float v, float l, float h) { return v < l ? l : v > h ? h : v; }
static inline vec3f clamp(vec3f v, vec3f l, vec3f h) {
  vec3f r;
  for (int i = 0; i < 3; i++)
    r[i] = clamp(v[i], l[i], h[i]);
  return r;
}
static inline float round_(float v) { return nearbyintf(v); }
static inline vec4f mk4(vec3f a, float b) {
  vec4f r;
  r.rgb = a;
  r.a = b;
  return r;
}
static inline float tev_overflow_f32(float v) {
  float b = v * 255.f;
  return (b - floorf(b / 256.f) * 256.f) / 255.f;
}
static inline vec3f tev_overflow_vec3f(vec3f v) {
  vec3f r;
  for (int i = 0; i < 3; i++)
    r[i] = tev_overflow_f32(v[i]);
  return r;
}
struct Fog {
  vec4f color;
  float a, b, c;
};
struct Ubuf {
  vec4f kcolor0, kcolor1, kcolor2, kcolor3, tevprev, tevreg0, tevreg1, tevreg2;
  Fog fog;
};
struct In {
  vec4f cc0, cc1;
  vec4f pos;
  vec4f tex[8];
};
#include "shaders.inc" // made by tev_check.py: typedef vec4f (*Fn)(const Ubuf&, const In&, bool&); Fn g_fn[]

// ---- the state, as in Aurora's ShaderConfig (words)
struct Stage {
  u32 cc[4], ca[4];
  u32 op[2], bias[2], scale[2], out[2];
  bool cl[2];
  u32 ks, ka, coord, map, chan, sras, stex;
};
struct State {
  int fn;
  u32 fog;
  u32 swap[4][4];
  int n;
  Stage s[16];
  u32 c0, r0, aop, c1, r1, zf, blend, bs, bd;
  bool zc, zu, cu;
};

// what the chip gets: whole numbers
struct Chip {
  int k[4][4], reg[4][4], ras[2][4], tex[8][4];
  u32 z;
  u32 fogA, fogB, fogBs, fogC;
  int fogCol[3];
};

static int konst(const Chip &c, u32 sel, int ch) { // sel: GXTevKColorSel / GXTevKAlphaSel
  static const int step[8] = {255, 223, 191, 159, 128, 96, 64, 32};
  if (sel < 8) return step[sel];
  if (sel < 16) return c.k[sel - 12][ch];
  return c.k[(sel - 16) & 3][(sel - 16) >> 2];
}
// one channel of one stage. a, b, c are 8 bits, d has 11 with its sign
static int combine(int a, int b, int c, int d, int op, int bias, int scale, bool cl) {
  a &= 255;
  b &= 255;
  c &= 255;
  c += c >> 7;
  int up = scale == 1 ? 1 : scale == 2 ? 2 : 0, mixed = a * (256 - c) + b * c;
  mixed <<= up;
  int base = (d + (bias == 1 ? 128 : bias == 2 ? -128 : 0)) * (1 << up);
  int r = op == 0 ? base + ((mixed + 128) >> 8) : base - ((mixed + 127) >> 8);
  if (scale == 3) r >>= 1;
  return cl ? std::clamp(r, 0, 255) : std::clamp(r, -1024, 1023);
}
static double unfloat(u32 v) {
  u32 w = ((v >> 19) & 1) << 31 | ((v >> 11) & 255) << 23 | (v & 0x7FF) << 12;
  float f;
  memcpy(&f, &w, 4);
  return f;
}

static int fog_amount(const State &st, const Chip &c) { // 0..256
  double a = unfloat(c.fogA), cc = unfloat(c.fogC), ze;
  if (st.fog & 8)
    ze = a * c.z / 16777216.0;
  else {
    int64_t den = (int64_t)c.fogB - (c.z >> c.fogBs);
    if (den <= 0) return a > 0 ? 256 : 0;
    ze = a * 16777216.0 / den;
  }
  double f = std::clamp(ze - cc, 0.0, 1.0);
  return (int)lrint(f * 256);
}
static bool cmp(u32 f, int a, int r) {
  bool t[8] = {false, a<r, a == r, a <= r, a> r, a != r, a >= r, true};
  return t[f];
}

static bool chip(const State &st, const Chip &c, int out[4]) {
  int reg[4][4];
  memcpy(reg, c.reg, sizeof reg);
  u32 lastc = 0, lasta = 0;
  for (int i = 0; i < st.n; i++) {
    const Stage &s = st.s[i];
    int tex[4], ras[4];
    for (int k = 0; k < 4; k++) {
      tex[k] = s.map < 8 ? c.tex[s.map][st.swap[s.stex][k]] : 255;
      int ch = s.chan == 0 || s.chan == 2 || s.chan == 4 ? 0 : s.chan == 1 || s.chan == 3 || s.chan == 5 ? 1 : -1;
      ras[k] = ch < 0 ? 0 : c.ras[ch][st.swap[s.sras][k]];
    }
    int nc[3], na;
    for (int k = 0; k < 3; k++) {
      int v[4];
      for (int j = 0; j < 4; j++) {
        u32 x = s.cc[j];
        v[j] = x < 8     ? (x & 1 ? reg[x >> 1][3] : reg[x >> 1][k])
               : x == 8  ? tex[k]
               : x == 9  ? tex[3]
               : x == 10 ? ras[k]
               : x == 11 ? ras[3]
               : x == 12 ? 255
               : x == 13 ? 128
               : x == 14 ? konst(c, s.ks, k)
                         : 0;
      }
      nc[k] = combine(v[0], v[1], v[2], v[3], s.op[0], s.bias[0], s.scale[0], s.cl[0]);
    }
    int v[4];
    for (int j = 0; j < 4; j++) {
      u32 x = s.ca[j];
      v[j] = x < 4 ? reg[x][3] : x == 4 ? tex[3] : x == 5 ? ras[3] : x == 6 ? konst(c, s.ka, 3) : 0;
    }
    na = combine(v[0], v[1], v[2], v[3], s.op[1], s.bias[1], s.scale[1], s.cl[1]);
    for (int k = 0; k < 3; k++)
      reg[s.out[0]][k] = nc[k];
    reg[s.out[1]][3] = na;
    lastc = s.out[0];
    lasta = s.out[1];
  }
  for (int k = 0; k < 3; k++)
    out[k] = reg[lastc][k] & 255;
  out[3] = reg[lasta][3] & 255;
  bool a = cmp(st.c0, out[3], st.r0), b = cmp(st.c1, out[3], st.r1);
  bool pass = st.aop == 0 ? a && b : st.aop == 1 ? a || b : st.aop == 2 ? a != b : a == b;
  if (st.fog) {
    int f = fog_amount(st, c);
    for (int k = 0; k < 3; k++)
      out[k] = (out[k] * (256 - f) + c.fogCol[k] * f) >> 8;
  }
  return pass;
}

static int factor(u32 f, bool src, int s, int d, int sa) {
  switch (f) {
  case 0: return 0;
  case 1: return 255;
  case 2: return src ? d : s;
  case 3: return 255 - (src ? d : s);
  case 4: return sa;
  case 5: return 255 - sa;
  case 6: return 255;
  default: return 0;
  }
}
static int chip_blend(const State &st, int s, int sa, int d) {
  if (!st.blend) return s;
  if (st.blend == 3) return std::max(0, d - s);
  int fs = factor(st.bs, true, s, d, sa), fd = factor(st.bd, false, s, d, sa);
  return std::min(255, (s * (fs + (fs >> 7)) + d * (fd + (fd >> 7))) >> 8);
}
static int pc_blend(const State &st, float s, float sa, int di) {
  float d = di / 255.f;
  s = clamp(s, 0, 1);
  sa = clamp(sa, 0, 1); // the target holds 0..1, so the blend unit clamps first
  auto f = [&](u32 k, bool src) {
    switch (k) {
    case 0: return 0.f;
    case 1: return 1.f;
    case 2: return src ? d : s;
    case 3: return 1 - (src ? d : s);
    case 4: return sa;
    case 5: return 1 - sa;
    case 6: return 1.f;
    default: return 0.f;
    }
  };
  float r = !st.blend ? s : st.blend == 3 ? d - s : s * f(st.bs, true) + d * f(st.bd, false);
  return (int)lrintf(clamp(r, 0, 1) * 255);
}

static uint64_t g_rng = 88172645463325252ull;
static u32 rnd() {
  g_rng ^= g_rng << 13;
  g_rng ^= g_rng >> 7;
  g_rng ^= g_rng << 17;
  return g_rng >> 11;
}
static float val(bool smooth) { // a byte; the ends and their neighbours often
  static const int ends[] = {0, 0, 0, 1, 2, 127, 128, 129, 253, 254, 255, 255, 255};
  u32 r = rnd() & 3;
  float v = r == 0 ? ends[rnd() % 13] : rnd() & 255;
  if (smooth && v > 0 && v < 255 && (rnd() & 1)) v += ((rnd() & 1023) / 1024.f - .5f) * .98f;
  return v;
}

int main(int argc, char **argv) {
  int n = atoi(argv[2]);
  bool smooth = atoi(argv[3]);
  g_lerp = atoi(argv[4]);
  if (argc > 5) g_bdiv = atof(argv[5]);
  FILE *f = fopen(argv[1], "r");
  int count;
  if (fscanf(f, "%d", &count) != 1) return 1;
  for (int i = 0; i < count; i++) {
    State st;
    memset(&st, 0, sizeof st);
    auto u = [&] {
      long v;
      if (fscanf(f, "%ld", &v) != 1) exit(2);
      return (u32)v;
    };
    st.fn = u();
    st.fog = u();
    for (auto &a : st.swap)
      for (auto &b : a)
        b = u();
    st.n = u();
    for (int k = 0; k < st.n; k++) {
      Stage &s = st.s[k];
      for (auto &x : s.cc)
        x = u();
      for (auto &x : s.ca)
        x = u();
      for (int j = 0; j < 2; j++) {
        s.op[j] = u();
        s.bias[j] = u();
        s.scale[j] = u();
        s.out[j] = u();
        s.cl[j] = u();
      }
      s.ks = u();
      s.ka = u();
      s.coord = u();
      s.map = u();
      s.chan = u();
      s.sras = u();
      s.stex = u();
    }
    st.c0 = u();
    st.r0 = u();
    st.aop = u();
    st.c1 = u();
    st.r1 = u();
    st.zf = u();
    st.blend = u();
    st.bs = u();
    st.bd = u();
    st.zc = u();
    st.zu = u();
    st.cu = u();
    // constants this state was seen with: K0..3, prev, reg0..2 (rgba each), fog A B shift C colour; -9999 = any
    int seen = u();
    std::vector<std::vector<int>> cs(seen);
    for (auto &v : cs) {
      v.resize(39);
      for (auto &x : v)
        x = (int)u();
    }
    long hist[6] = {}, cut = 0;
    int worst = 0;
    char what[400] = "";
    g_rng = 88172645463325252ull + i;
    for (int q = 0; q < n; q++) {
      Chip c;
      Ubuf ub;
      In in;
      memset(&c, 0, sizeof c);
      memset(&ub, 0, sizeof ub);
      memset(&in, 0, sizeof in);
      const std::vector<int> *s = seen ? &cs[rnd() % seen] : nullptr;
      vec4f *uk = &ub.kcolor0;
      for (int a = 0; a < 8; a++)
        for (int k = 0; k < 4; k++) {
          int v = s ? (*s)[a * 4 + k] : -9999;
          if (v == -9999) v = (int)val(false);
          (a < 4 ? c.k[a] : c.reg[a - 4])[k] = v;
          uk[a][k] = v / 255.f;
        }
      for (int a = 0; a < 10; a++)
        for (int k = 0; k < 4; k++) {
          float v = val(smooth);
          int w = (int)nearbyintf(v);
          if (a < 2) {
            c.ras[a][k] = w;
            (a ? in.cc1 : in.cc0)[k] = v / 255.f;
          } else {
            c.tex[a - 2][k] = w;
            in.tex[a - 2][k] = v / 255.f;
          }
        }
      c.z = rnd() & 0xFFFFFF;
      if (st.fog) {
        if (s && (*s)[32] != -9999) {
          c.fogA = (*s)[32];
          c.fogB = (*s)[33];
          c.fogBs = (*s)[34];
          c.fogC = (*s)[35];
          for (int k = 0; k < 3; k++)
            c.fogCol[k] = (*s)[36 + k];
        } else { /* GXSetFog(linear, 0, 3000, 0.1, 32000, ...) */
          c.fogA = 0x370BC;
          c.fogB = 0x40001C;
          c.fogBs = 2;
          c.fogC = 0x400000;
          for (int k = 0; k < 3; k++)
            c.fogCol[k] = rnd() & 255;
        }
        // depths spread over the distances between fog start and end, in 1/w
        double A = ldexp(unfloat(c.fogA), c.fogBs), B = c.fogB / 8388638.0 * ldexp(1.0, (int)c.fogBs - 1), C = unfloat(c.fogC);
        if (A != 0) {
          double ze = C + (rnd() % 1100) / 1000.0 - .05;
          double z = B - A / ze;
          c.z = (u32)std::clamp(z * 16777215.0, 0.0, 16777215.0);
        }
        ub.fog.a = (float)ldexp(unfloat(c.fogA), c.fogBs);
        ub.fog.b = (float)ldexp((float)c.fogB / g_bdiv, (int)c.fogBs - 1);
        ub.fog.c = (float)C;
        if (st.fog & 8) ub.fog.a = (float)unfloat(c.fogA);
        for (int k = 0; k < 3; k++)
          ub.fog.color[k] = c.fogCol[k] / 255.f;
      }
      in.pos.z = 1.f - (float)(c.z / 16777215.0);
      int out[4];
      bool gone = false;
      bool pass = chip(st, c, out);
      vec4f pc = g_fn[st.fn](ub, in, gone);
      int dst[3], m = 0, A[3], P[3];
      for (int k = 0; k < 3; k++) {
        dst[k] = rnd() & 255;
        A[k] = pass ? chip_blend(st, out[k], out[3], dst[k]) : dst[k];
        P[k] = gone ? dst[k] : pc_blend(st, pc[k], pc.a, dst[k]);
        m = std::max(m, abs(A[k] - P[k]));
      }
      if (pass == gone && fabsf(pc.a * 255 - out[3]) < 1.5f) {
        cut++;
        continue;
      } // the same alpha but for its rounding
      hist[m < 3 ? m : m < 5 ? 3 : m < 9 ? 4 : 5]++;
      if (m > worst) {
        worst = m;
        snprintf(what, sizeof what,
                 "chip %d %d %d a%d%s screen %d %d %d | pc %.2f %.2f %.2f a%.2f%s screen %d %d %d | dst %d %d %d ras0 %d %d %d "
                 "%d tex0 %d %d %d %d tex1 %d %d %d %d z %06x",
                 out[0], out[1], out[2], out[3], pass ? "" : " cut", A[0], A[1], A[2], pc.r * 255, pc.g * 255, pc.b * 255,
                 pc.a * 255, gone ? " cut" : "", P[0], P[1], P[2], dst[0], dst[1], dst[2], c.ras[0][0], c.ras[0][1], c.ras[0][2],
                 c.ras[0][3], c.tex[0][0], c.tex[0][1], c.tex[0][2], c.tex[0][3], c.tex[1][0], c.tex[1][1], c.tex[1][2],
                 c.tex[1][3], c.z);
      }
    }
    printf("%d %d %ld %ld %ld %ld %ld %ld %ld %s\n", i, worst, hist[0], hist[1], hist[2], hist[3], hist[4], hist[5], cut, what);
  }
}
