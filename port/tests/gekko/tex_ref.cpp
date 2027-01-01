// Aurora's texture decoding beside one written from the formats' documented
// layout (docs/port/texture_check.md). Built and run by
// port/tools/texture_check.py with Aurora's own texture_convert.cpp.o.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

#include "gfx/texture_convert.hpp"

namespace aurora {
void log_internal(AuroraLogLevel, char const* m, char const* s, unsigned l) noexcept { fprintf(stderr, "%s %.*s\n", m, (int)l, s); }
} // namespace aurora

typedef uint8_t u8_;
struct Px { int r, g, b, a; };
struct Format { int id; const char* name; int bw, bh, bytes; };
static const Format kFormats[] = {
    {0, "I4", 8, 8, 32},      {1, "I8", 8, 4, 32},     {2, "IA4", 8, 4, 32},   {3, "IA8", 4, 4, 32},
    {4, "RGB565", 4, 4, 32},  {5, "RGB5A3", 4, 4, 32}, {6, "RGBA8", 4, 4, 64}, {14, "CMPR", 8, 8, 32},
    {8, "C4", 8, 8, 32},      {9, "C8", 8, 4, 32},
};

// n bits to 8 by repeating the top bits
static int wide(int v, int n) {
  int r = v << (8 - n);
  for (int have = n; have < 8; have += n) r |= have * 2 <= 8 ? v << (8 - have - n) : v >> (have + n - 8);
  return r;
}
static Px rgb565(int v) { return {wide(v >> 11, 5), wide(v >> 5 & 63, 6), wide(v & 31, 5), 255}; }
static Px rgb5a3(int v) {
  if (v & 0x8000) return {wide(v >> 10 & 31, 5), wide(v >> 5 & 31, 5), wide(v & 31, 5), 255};
  return {(v >> 8 & 15) * 17, (v >> 4 & 15) * 17, (v & 15) * 17, wide(v >> 12 & 7, 3)};
}
static Px ia8(int v) { return {v & 255, v & 255, v & 255, v >> 8}; }

static Px texel(const Format& f, const u8_* level, int w, int x, int y, const u8_* pal, int palFormat) {
  const int across = (w + f.bw - 1) / f.bw;
  const u8_* t = level + (y / f.bh * across + x / f.bw) * f.bytes;
  const int bx = x % f.bw, by = y % f.bh, n = by * f.bw + bx;
  const auto word = [](const u8_* p) { return p[0] << 8 | p[1]; };
  switch (f.id) {
  case 0:
  case 8: {
    const int v = t[n / 2] >> (n & 1 ? 0 : 4) & 15;
    if (f.id == 0) return {v * 17, v * 17, v * 17, v * 17};
    const int c = word(pal + v * 2);
    return palFormat == 0 ? ia8(c) : palFormat == 1 ? rgb565(c) : rgb5a3(c);
  }
  case 1: return {t[n], t[n], t[n], t[n]};
  case 9: {
    const int c = word(pal + t[n] * 2);
    return palFormat == 0 ? ia8(c) : palFormat == 1 ? rgb565(c) : rgb5a3(c);
  }
  case 2: { const int i = (t[n] & 15) * 17; return {i, i, i, (t[n] >> 4) * 17}; }
  case 3: return ia8(word(t + n * 2));
  case 4: return rgb565(word(t + n * 2));
  case 5: return rgb5a3(word(t + n * 2));
  case 6: return {t[n * 2 + 1], t[32 + n * 2], t[33 + n * 2], t[n * 2]};
  default: { // four 4x4 blocks of two colours and 2-bit choices
    t += (by / 4 * 2 + bx / 4) * 8;
    const int c0 = word(t), c1 = word(t + 2), pick = t[4 + by % 4] >> (6 - 2 * (bx % 4)) & 3;
    const Px a = rgb565(c0), b = rgb565(c1);
    if (pick < 2) return pick ? b : a;
    const auto mix = [](Px p, Px q, int m, int n, int s, int al) {
      return Px{(p.r * m + q.r * n) >> s, (p.g * m + q.g * n) >> s, (p.b * m + q.b * n) >> s, al};
    };
    if (c0 > c1) return pick == 2 ? mix(a, b, 5, 3, 3, 255) : mix(a, b, 3, 5, 3, 255);
    return mix(a, b, 1, 1, 1, pick == 2 ? 255 : 0);
  }
  }
}

int main() {
  std::mt19937 rng(1);
  long bad = 0;
  for (const Format& f : kFormats) {
    for (int palFormat = 0; palFormat < (f.id == 8 || f.id == 9 ? 3 : 1); palFormat++) {
      long count = 0, wrong = 0;
      int most = 0;
      for (const auto& s : {std::pair{4, 4}, {8, 8}, {32, 32}, {64, 16}, {16, 128}, {256, 64}, {640, 480}, {100, 36}, {30, 50}, {1, 1}}) {
        const auto [w, h] = s;
        const bool powers = !(w & (w - 1)) && !(h & (h - 1));
        int levels = powers ? 32 - __builtin_clz(w > h ? w : h) : 1;
        if (f.id == 8 || f.id == 9) levels = 1;
        std::vector<size_t> at{0};
        for (int l = 0; l < levels; l++) {
          const int lw = w >> l ? w >> l : 1, lh = h >> l ? h >> l : 1;
          at.push_back(at.back() + (size_t)((lw + f.bw - 1) / f.bw) * ((lh + f.bh - 1) / f.bh) * f.bytes);
        }
        std::vector<u8_> data(at.back()), pal(512);
        for (auto& b : data) b = rng();
        for (auto& b : pal) b = rng();
        if (f.id == 14) { // also equal and nearly equal colours
          for (size_t i = 0; i + 8 <= data.size(); i += 24) memcpy(&data[i + 2], &data[i], 2), data[i + 3] ^= rng() & 1;
        }
        const aurora::ArrayRef<uint8_t> in{data.data(), data.size()};
        const auto got = f.id == 8 || f.id == 9
                             ? aurora::gfx::convert_texture_palette(f.id, w, h, levels, in, (GXTlutFmt)palFormat, f.id == 8 ? 16 : 256,
                                                                    {pal.data(), pal.size()})
                             : aurora::gfx::convert_texture(f.id, w, h, levels, in);
        const u8_* g = got.data.data();
        for (int l = 0; l < levels; l++) {
          const int lw = w >> l ? w >> l : 1, lh = h >> l ? h >> l : 1;
          for (int y = 0; y < lh; y++) {
            for (int x = 0; x < lw; x++, g += 4) {
              const Px p = texel(f, &data[at[l]], lw, x, y, pal.data(), palFormat);
              const int d[4] = {abs(p.r - g[0]), abs(p.g - g[1]), abs(p.b - g[2]), abs(p.a - g[3])};
              int m = 0;
              for (int v : d) m = v > m ? v : m;
              count++;
              wrong += m != 0;
              most = m > most ? m : most;
            }
          }
        }
      }
      static const char* const pals[] = {" IA8", " RGB565", " RGB5A3"};
      printf("%s%s: %ld texels, %ld differ (at most by %d)\n", f.name, f.id == 8 || f.id == 9 ? pals[palFormat] : "", count, wrong, most);
      bad += wrong;
    }
  }
  return bad != 0;
}
