/* The console's vertex lighting in whole numbers, beside the lines Aurora
 * writes into its vertex shader (port/tools/light_check.py,
 * docs/port/tev_check.md "Lighting").
 *
 * Written from the chip's documented behaviour: the ambient colour and every
 * light's share are added as whole numbers of 8 bits, the sum is cut to
 * 0..255 and grows by its highest bit so that 255 means all of the material. */
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
typedef float vec3f __attribute__((ext_vector_type(3)));
typedef float vec4f __attribute__((ext_vector_type(4)));
typedef uint32_t u32;
static float dot(vec3f a, vec3f b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static float max(float a, float b) { return a > b ? a : b; }
static vec3f mk3(float x, float y, float z) {
  vec3f r;
  r.x = x, r.y = y, r.z = z;
  return r;
}
static vec3f normalize(vec3f a) { return a / sqrtf(dot(a, a)); }
template <class T> static T select(T no, T yes, bool c) { return c ? yes : no; }
static vec4f clamp(vec4f v, vec4f l, vec4f h) {
  for (int i = 0; i < 4; i++)
    v[i] = v[i] < l[i] ? l[i] : v[i] > h[i] ? h[i] : v[i];
  return v;
}
struct Light {
  vec3f pos, dir;
  vec4f color;
  vec3f cos_att, dist_att;
};
struct Ubuf {
  Light lights[8];
  u32 lightState0, lightState1;
  vec4f cc0_amb, cc0_mat, cc1_amb, cc1_mat;
};
struct Out {
  vec4f cc0, cc1;
};
#include "lighting.inc"

/* the chip: kind 0 = angle and distance (diffuse, clamped), 1 = highlight (no diffuse) */
static void chip(const double l[][16], int n, int spec, const double p[3], const double v[3], const int amb[4], const int mat[4], int out[4]) {
  int sum[4] = {amb[0], amb[1], amb[2], amb[3]};
  for (int i = 0; i < n; i++) {
    const double *pos = l[i], *dir = l[i] + 3, *ca = l[i] + 6, *da = l[i] + 9, *col = l[i] + 12;
    double d[3] = {pos[0] - p[0], pos[1] - p[1], pos[2] - p[2]};
    double d2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2], len = sqrt(d2);
    for (double& x : d)
      x /= len;
    double facing = d[0] * v[0] + d[1] * v[1] + d[2] * v[2], share;
    if (spec) {
      double a = facing >= 0 ? std::max(0., v[0] * dir[0] + v[1] * dir[1] + v[2] * dir[2]) : 0;
      share = std::max(0., ca[0] + ca[1] * a + ca[2] * a * a) / (da[0] + da[1] * a + da[2] * a * a);
    } else {
      double a = std::max(0., d[0] * dir[0] + d[1] * dir[1] + d[2] * dir[2]);
      share = std::max(0., ca[0] + ca[1] * a + ca[2] * a * a) / (da[0] + da[1] * len + da[2] * d2) * std::max(0., facing);
    }
    for (int c = 0; c < 4; c++)
      sum[c] += (int)nearbyint(share * col[c]);
  }
  for (int c = 0; c < 4; c++) {
    int s = std::clamp(sum[c], 0, 255);
    out[c] = mat[c] * (s + (s >> 7)) >> 8;
  }
}

static double rnd(double a, double b) { return a + (b - a) * (rand() / (double)RAND_MAX); }

/* a line: formula, channel, spec, number of lights, amb[4], mat[4] (0..255), place[3], then 16 numbers for each light */
int main(int argc, char** argv) {
  FILE* f = fopen(argv[1], "r");
  int samples = atoi(argv[2]), fn, chan, spec, n, line = 0;
  while (fscanf(f, "%d %d %d %d", &fn, &chan, &spec, &n) == 4) {
    int amb[4], mat[4], worst = 0;
    double at[3], l[8][16];
    for (int& x : amb)
      if (fscanf(f, "%d", &x) != 1) return 1;
    for (int& x : mat)
      if (fscanf(f, "%d", &x) != 1) return 1;
    for (double& x : at)
      if (fscanf(f, "%lf", &x) != 1) return 1;
    Ubuf u{};
    (chan ? u.lightState1 : u.lightState0) = (1u << n) - 1;
    for (int i = 0; i < n; i++) {
      for (double& x : l[i])
        if (fscanf(f, "%lf", &x) != 1) return 1;
      Light& o = u.lights[i];
      for (int k = 0; k < 3; k++)
        o.pos[k] = l[i][k], o.dir[k] = l[i][3 + k], o.cos_att[k] = l[i][6 + k], o.dist_att[k] = l[i][9 + k];
      for (int k = 0; k < 4; k++)
        o.color[k] = l[i][12 + k] / 255.f;
    }
    for (int k = 0; k < 4; k++) {
      (chan ? u.cc1_amb : u.cc0_amb)[k] = amb[k] / 255.f;
      (chan ? u.cc1_mat : u.cc0_mat)[k] = mat[k] / 255.f;
    }
    long hist[6] = {}, odd = 0;
    for (int s = 0; s < samples; s++) {
      double v[3], len;
      do {
        for (double& x : v)
          x = rnd(-1, 1);
        len = sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
      } while (len > 1 || len < .01);
      double size = pow(10, rnd(-1, 3)), p[3];
      vec3f fp, fv;
      for (int k = 0; k < 3; k++) {
        v[k] /= len;
        fv[k] = v[k];
        p[k] = at[k] + rnd(-size, size);
        fp[k] = p[k];
      }
      vec4f in_clr0;
      for (int k = 0; k < 4; k++)
        in_clr0[k] = mat[k] / 255.f;
      Out o{};
      g_fn[fn](u, fp, normalize(fv), in_clr0, o);
      int want[4];
      chip(l, n, spec, p, v, amb, mat, want);
      vec4f got = chan ? o.cc1 : o.cc0;
      int d = 0;
      for (int k = 0; k < 3; k++) { /* the alpha comes from its own channel in every state */
        if (got[k] != got[k]) { odd++; d = 255; break; }
        d = std::max(d, std::abs((int)nearbyintf(got[k] * 255.f) - want[k]));
      }
      hist[std::min(d, 5)]++;
      worst = std::max(worst, d);
    }
    printf("%d %ld %ld %ld %ld %ld %ld %ld %d\n", line++, hist[0], hist[1], hist[2], hist[3], hist[4], hist[5], odd, worst);
  }
}
