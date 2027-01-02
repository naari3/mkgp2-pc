// mkgp2-hires: makes the high-resolution 2D texture folder of the PC port
// from the player's own disc image (docs/port/hires_textures.md). The same
// work as make_hires.py, as one program without Python, so that it can be
// handed out next to the game and started from the settings program.
//
//   mkgp2-hires --iso <disc image> --out <folder> [--scale 2|4] [--models] [--jobs N]
//   mkgp2-hires --iso ... --out ... [--ai <model>] [--ai-models <model>] --work <folder> [--tool <folder>]
//               [--download] [--tile N]      (--ai: the sprites, --ai-models: the 3D models' textures)
//   --scale-courses 4    the textures of the courses' own archives at four times (others stay at --scale);
//                        nothing wider than 2048 texels is made
//   mkgp2-hires --iso ... --export-sprites <folder>
//   mkgp2-hires --iso ... --out ... --import-sprites <folder>
//   mkgp2-hires --iso ... --out <folder> --index-only
//                        brings a folder made by an older mkgp2-hires up to date without making its
//                        pictures again: <folder>/sources.txt (which disc file holds which texture;
//                        every run writes it), the characters of the text fonts, and what was wrong
//                        in some pictures of the models. What it replaces stays in
//                        <folder>.before-repair; pictures somebody drew are not touched. The game runs
//                        this by itself, with --follow: it then stops while a race runs and ends with
//                        the game, and goes on at its next start.
//   mkgp2-hires --restore <folder>
//                        puts the replaced pictures back
//   mkgp2-hires --iso ... --check <folder> [--pictures <folder>] [--models]
//                        reduces every picture of the folder to the size of the game's own texture
//                        and lists those that differ most (check.txt); --pictures: original and
//                        enlarged side by side for the first 60
//
// Every texture palette file (*.tpl) on the disc is decoded and written back
// enlarged as PNG, named the way Dolphin names custom textures, which is what
// the rendering library looks for (port/gfx/gx_shim.cpp, MKGP2PC_HIRES=1).
//
// Standard output carries lines for the settings program:
//   stage <name>      what is being done (read, fonts, sprites, models, export, download, enlarge-rgb,
//                     enlarge-alpha, enlarge-models-rgb, enlarge-models-alpha, import, import-models)
//   progress <0-100>  how far the stage is
//   error <text>      why it stopped (exit code 1)
//   done <folder>
//
// The output is derived from the game's data: it stays on the player's
// machine. Nothing of it belongs in the repository.
//
// stb_image.h and stb_image_write.h (public domain, Sean Barrett) read and
// write the PNG files and unpack zlib streams.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STB_IMAGE_STATIC
#include "stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#include "stb_image_write.h"

#ifdef _WIN32
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <urlmon.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;
typedef std::vector<uint8_t> Bytes;

static std::mutex gPrint;

static void say(const char* fmt, ...) {
  std::lock_guard<std::mutex> lock(gPrint);
  va_list ap;
  va_start(ap, fmt);
  vprintf(fmt, ap);
  va_end(ap);
  putchar('\n');
  fflush(stdout);
}

[[noreturn]] static void fail(const char* fmt, ...) {
  char text[1024];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(text, sizeof text, fmt, ap);
  va_end(ap);
  say("error %s", text);
  exit(1);
}

// Started by the game (--follow): it writes "pause" on this program's standard
// input while a race runs or loads and "go" when it is over, and the input
// ends with the game. Then this program ends too, after the file in work; the
// game's next start goes on from there.
static std::mutex gGate;
static std::condition_variable gGateOpen;
static bool gPaused = false, gQuit = false;

// before each piece of work; false: no more of it
static bool gate() {
  std::unique_lock<std::mutex> lock(gGate);
  gGateOpen.wait(lock, [] { return !gPaused || gQuit; });
  return !gQuit;
}

static void follow_input() {
#ifdef _WIN32
  SetPriorityClass(GetCurrentProcess(), IDLE_PRIORITY_CLASS);
#else
  if (nice(19) == -1) {}
#endif
  std::thread([] {
    std::string line;
    char c;
    // (read, not fgets: a thread waiting in the C library's stream would hold up exit)
    while (read(0, &c, 1) == 1) {
      if (c != '\n') {
        if (c != '\r') line += c;
        continue;
      }
      {
        std::lock_guard<std::mutex> lock(gGate);
        if (line == "pause") gPaused = true;
        if (line == "go") gPaused = false;
      }
      line.clear();
      gGateOpen.notify_all();
    }
    std::lock_guard<std::mutex> lock(gGate);
    gQuit = true;
    gGateOpen.notify_all();
  }).detach();
}

// Paths come in as UTF-8 (the settings program passes them so; a Windows
// console start converts in wmain below).
static fs::path upath(const std::string& s) { return fs::u8path(s); }

static FILE* open_file(const fs::path& p, const char* mode) {
#ifdef _WIN32
  wchar_t wmode[8];
  for (int i = 0; i < 8; i++) {
    wmode[i] = (wchar_t)mode[i];
    if (!mode[i]) break;
  }
  return _wfopen(p.c_str(), wmode);
#else
  return fopen(p.c_str(), mode);
#endif
}

// ------------------------------------------------------------------ hashing

static inline uint64_t rotl64(uint64_t x, int r) { return (x << r) | (x >> (64 - r)); }
static inline uint64_t le64(const uint8_t* p) {
  uint64_t v = 0;
  for (int i = 7; i >= 0; i--) v = (v << 8) | p[i];
  return v;
}

// XXH64 with seed 0 (the hash of Dolphin's custom texture names).
static uint64_t xxh64(const uint8_t* p, size_t n) {
  const uint64_t P1 = 0x9E3779B185EBCA87ull, P2 = 0xC2B2AE3D27D4EB4Full, P3 = 0x165667B19E3779F9ull,
                 P4 = 0x85EBCA77C2B2AE63ull, P5 = 0x27D4EB2F165667C5ull;
  auto round = [&](uint64_t acc, uint64_t lane) { return rotl64(acc + lane * P2, 31) * P1; };
  const uint8_t* end = p + n;
  uint64_t h;
  if (n >= 32) {
    uint64_t v[4] = {P1 + P2, P2, 0, 0 - P1};
    for (; p + 32 <= end; p += 32)
      for (int i = 0; i < 4; i++) v[i] = round(v[i], le64(p + 8 * i));
    h = rotl64(v[0], 1) + rotl64(v[1], 7) + rotl64(v[2], 12) + rotl64(v[3], 18);
    for (int i = 0; i < 4; i++) h = (h ^ round(0, v[i])) * P1 + P4;
  } else {
    h = P5;
  }
  h += n;
  for (; p + 8 <= end; p += 8) h = rotl64(h ^ round(0, le64(p)), 27) * P1 + P4;
  if (p + 4 <= end) {
    uint64_t v = (uint64_t)p[0] | ((uint64_t)p[1] << 8) | ((uint64_t)p[2] << 16) | ((uint64_t)p[3] << 24);
    h = rotl64(h ^ (v * P1), 23) * P2 + P3;
    p += 4;
  }
  for (; p < end; p++) h = rotl64(h ^ (*p * P5), 11) * P1;
  h ^= h >> 33;
  h *= P2;
  h ^= h >> 29;
  h *= P3;
  return h ^ (h >> 32);
}

// --------------------------------------------------------------- disc image

static inline uint32_t be32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }
static inline uint16_t be16(const uint8_t* p) { return (uint16_t)((p[0] << 8) | p[1]); }

// The disc header of Mario Kart Arcade GP 2 (Japan); its main.dol is GNLJ82.
static const char GAME_ID[] = "GGPJ02";
// main.dol of GNLJ82 (config/GNLJ82/symbols.txt)
static const uint32_t ADDR_PATHS = 0x80350508, N_PATHS = 4804;          // kResourcePathTable
static const uint32_t ADDR_RESOURCES = 0x80422208, N_RESOURCES = 11008;  // kResourceTableMain, 0x28 bytes each
static const uint32_t ADDR_GLYPHS = 0x804E5590, N_GLYPHS = 739;          // sGlyphTable, 16 bytes each

struct Disc {
  FILE* f = nullptr;
  std::mutex lock;
  std::map<std::string, std::pair<uint32_t, uint32_t>> files;  // path -> offset, size (sorted)
  std::vector<std::pair<uint32_t, Bytes>> sections;

  Bytes at(uint32_t off, uint32_t size) {
    std::lock_guard<std::mutex> g(lock);
    Bytes b(size);
    if (fseek(f, (long)off, SEEK_SET) != 0 || fread(b.data(), 1, size, f) != size) fail("the disc image is cut short");
    return b;
  }

  void open(const std::string& path) {
    f = open_file(upath(path), "rb");
    if (!f) fail("cannot open the disc image: %s", path.c_str());
    uint8_t head[0x440];
    if (fread(head, 1, sizeof head, f) != sizeof head || memcmp(head, GAME_ID, 6) != 0)
      fail("not a disc image of Mario Kart Arcade GP 2 (Japan): %s", path.c_str());
    uint32_t dol = be32(head + 0x420), fst = be32(head + 0x424), fstSize = be32(head + 0x428);
    Bytes t = at(fst, fstSize);
    uint32_t n = be32(&t[8]);
    const char* names = (const char*)&t[n * 12];
    std::vector<std::pair<uint32_t, std::string>> dirs;
    for (uint32_t i = 1; i < n; i++) {
      while (!dirs.empty() && i >= dirs.back().first) dirs.pop_back();
      uint32_t word = be32(&t[i * 12]), off = be32(&t[i * 12 + 4]), size = be32(&t[i * 12 + 8]);
      std::string name = names + (word & 0xFFFFFF);
      if (word >> 24) {
        dirs.push_back({size, name});
      } else {
        std::string full;
        for (auto& d : dirs) full += d.second + "/";
        files[full + name] = {off, size};
      }
    }
    Bytes h = at(dol, 0x100);
    for (int i = 0; i < 18; i++) {
      uint32_t o = be32(&h[i * 4]), a = be32(&h[0x48 + i * 4]), s = be32(&h[0x90 + i * 4]);
      if (s) sections.push_back({a, at(dol + o, s)});
    }
  }

  const uint8_t* mem(uint32_t addr, uint32_t size) const {
    for (auto& s : sections)
      if (s.first <= addr && addr + size <= s.first + s.second.size()) return &s.second[addr - s.first];
    fail("address %08x is not in main.dol", addr);
  }
};

static std::string lower(std::string s) {
  for (auto& c : s)
    if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
  return s;
}

struct Glyph {
  int ch = 0;  // the character's code in the game's table
  int cw = 0, chh = 0, cls = 0;
  bool outline = false;
};

// {file name (lower case): character, cell size, size class} for the main
// texture and the outline texture ('_a') of every character of the 16 and
// 24 pixel fonts.
static std::map<std::string, Glyph> glyph_table(const Disc& disc) {
  const uint8_t* paths = disc.mem(ADDR_PATHS, N_PATHS * 4);
  const uint8_t* res = disc.mem(ADDR_RESOURCES, N_RESOURCES * 0x28);
  const uint8_t* raw = disc.mem(ADDR_GLYPHS, N_GLYPHS * 16);
  std::map<std::string, Glyph> out;
  for (uint32_t i = 0; i < N_GLYPHS; i++) {
    int code = be16(raw + i * 16 + 2);
    uint32_t r[2] = {be32(raw + i * 16 + 4), be32(raw + i * 16 + 8)};
    for (int k = 0; k < 2; k++) {
      int cls = k ? 24 : 16;
      if (r[k] >= N_RESOURCES) continue;
      const uint8_t* e = res + r[k] * 0x28;
      uint32_t bx = be32(e + 0x0C), by = be32(e + 0x10);
      float sx, sy;
      memcpy(&sx, &bx, 4);
      memcpy(&sy, &by, 4);
      int pi = (int16_t)be16(e + 0x16);
      if (pi < 0 || (uint32_t)pi >= N_PATHS) continue;
      uint32_t addr = be32(paths + pi * 4);
      std::string name = lower((const char*)disc.mem(addr, 1));
      char tag[32];
      snprintf(tag, sizeof tag, "sysfont_%d_", cls);
      if (name.find(tag) == std::string::npos || name.size() < 5) continue;
      // the half-width entries of the table name the same textures
      Glyph g{code, (int)sx, (int)sy, cls, false};
      out.insert({name, g});
      g.outline = true;
      out.insert({name.substr(0, name.size() - 4) + "_a.tpl", g});
    }
  }
  return out;
}

// ---------------------------------------------------------- texture palettes

struct Entry {
  int w = 0, h = 0, fmt = 0;
  uint32_t off = 0;
  bool hasPal = false;
  int palN = 0, palFmt = 0;
  uint32_t palOff = 0;
};

// A *.tpl of this game is either plain or 8 bytes followed by a zlib stream.
static bool tpl_bytes(Bytes& d) {
  static const uint8_t magic[4] = {0x00, 0x20, 0xAF, 0x30};
  if (d.size() >= 4 && memcmp(d.data(), magic, 4) == 0) return true;
  if (d.size() < 16) return false;
  int len = 0;
  char* p = stbi_zlib_decode_malloc_guesssize((const char*)d.data() + 8, (int)d.size() - 8, (int)d.size() * 4, &len);
  if (!p) return false;
  d.assign((uint8_t*)p, (uint8_t*)p + len);
  free(p);
  return d.size() >= 4 && memcmp(d.data(), magic, 4) == 0;
}

static std::vector<Entry> tpl_entries(const Bytes& d) {
  std::vector<Entry> out;
  if (d.size() < 12) return out;
  uint32_t count = be32(&d[4]), table = be32(&d[8]);
  for (uint32_t i = 0; i < count; i++) {
    if ((uint64_t)table + i * 8 + 8 > d.size()) break;
    uint32_t image = be32(&d[table + i * 8]), clut = be32(&d[table + i * 8 + 4]);
    if (image == 0 || (uint64_t)image + 12 > d.size()) continue;
    Entry e;
    e.h = be16(&d[image]);
    e.w = be16(&d[image + 2]);
    e.fmt = (int)be32(&d[image + 4]);
    e.off = be32(&d[image + 8]);
    if (clut && (uint64_t)clut + 12 <= d.size()) {
      e.hasPal = true;
      e.palN = be16(&d[clut]);
      e.palFmt = (int)be32(&d[clut + 4]);
      e.palOff = be32(&d[clut + 8]);
    }
    out.push_back(e);
  }
  return out;
}

struct Block {
  int bw, bh, bpp;
};
static bool block_of(int fmt, Block& b) {
  switch (fmt) {
    case 0: case 8: case 14: b = {8, 8, 4}; return true;
    case 1: case 2: case 9: b = {8, 4, 8}; return true;
    case 3: case 4: case 5: case 10: b = {4, 4, 16}; return true;
    case 6: b = {4, 4, 32}; return true;
  }
  return false;
}

static size_t tex_size(int w, int h, int fmt) {
  Block b;
  block_of(fmt, b);
  return (size_t)((w + b.bw - 1) / b.bw) * ((h + b.bh - 1) / b.bh) * b.bw * b.bh * b.bpp / 8;
}

static inline void rgb5a3(uint32_t v, uint8_t* o) {
  if (v & 0x8000) {
    o[0] = (uint8_t)(((v >> 10) & 31) * 255 / 31);
    o[1] = (uint8_t)(((v >> 5) & 31) * 255 / 31);
    o[2] = (uint8_t)((v & 31) * 255 / 31);
    o[3] = 255;
  } else {
    o[0] = (uint8_t)(((v >> 8) & 15) * 17);
    o[1] = (uint8_t)(((v >> 4) & 15) * 17);
    o[2] = (uint8_t)((v & 15) * 17);
    o[3] = (uint8_t)(((v >> 12) & 7) * 255 / 7);
  }
}

static inline void rgb565(uint32_t v, uint8_t* o) {
  o[0] = (uint8_t)(((v >> 11) & 31) * 255 / 31);
  o[1] = (uint8_t)(((v >> 5) & 63) * 255 / 63);
  o[2] = (uint8_t)((v & 31) * 255 / 31);
  o[3] = 255;
}

// RGBA8 picture as the console shows the texture.
static std::vector<uint8_t> tex_decode(const Bytes& d, const Entry& e) {
  int w = e.w, h = e.h;
  Block b;
  block_of(e.fmt, b);
  const uint8_t* raw = &d[e.off];
  std::vector<uint8_t> px((size_t)w * h * 4);
  std::vector<uint8_t> pal;
  int palN = 0;
  if (e.fmt == 8 || e.fmt == 9 || e.fmt == 10) {
    palN = e.palN;
    pal.resize((size_t)std::max(palN, 1) * 4);
    for (int i = 0; i < palN; i++) {
      uint32_t v = be16(&d[e.palOff + i * 2]);
      uint8_t* o = &pal[i * 4];
      if (e.palFmt == 0) {
        o[0] = o[1] = o[2] = (uint8_t)(v & 255);
        o[3] = (uint8_t)(v >> 8);
      } else if (e.palFmt == 1) {
        rgb565(v, o);
      } else {
        rgb5a3(v, o);
      }
    }
  }
  auto put = [&](int x, int y, const uint8_t* c) {
    if (x < w && y < h) memcpy(&px[((size_t)y * w + x) * 4], c, 4);
  };
  auto index = [&](int x, int y, int i) {
    if (palN <= 0) return;
    put(x, y, &pal[(size_t)std::min(i, palN - 1) * 4]);
  };
  int cols = (w + b.bw - 1) / b.bw, rows = (h + b.bh - 1) / b.bh;
  const uint8_t* p = raw;
  for (int by = 0; by < rows; by++)
    for (int bx = 0; bx < cols; bx++) {
      int x0 = bx * b.bw, y0 = by * b.bh;
      switch (e.fmt) {
        case 0: case 8:
          for (int y = 0; y < 8; y++)
            for (int x = 0; x < 8; x += 2) {
              uint8_t v = *p++;
              int n[2] = {v >> 4, v & 15};
              for (int k = 0; k < 2; k++) {
                if (e.fmt == 8) {
                  index(x0 + x + k, y0 + y, n[k]);
                } else {
                  uint8_t c = (uint8_t)(n[k] * 17);
                  uint8_t o[4] = {c, c, c, c};
                  put(x0 + x + k, y0 + y, o);
                }
              }
            }
          break;
        case 1: case 2: case 9:
          for (int y = 0; y < 4; y++)
            for (int x = 0; x < 8; x++) {
              uint8_t v = *p++;
              if (e.fmt == 9) {
                index(x0 + x, y0 + y, v);
              } else if (e.fmt == 1) {
                uint8_t o[4] = {v, v, v, v};
                put(x0 + x, y0 + y, o);
              } else {
                uint8_t i = (uint8_t)((v & 15) * 17), a = (uint8_t)((v >> 4) * 17);
                uint8_t o[4] = {i, i, i, a};
                put(x0 + x, y0 + y, o);
              }
            }
          break;
        case 3: case 4: case 5: case 10:
          for (int y = 0; y < 4; y++)
            for (int x = 0; x < 4; x++) {
              uint32_t v = be16(p);
              p += 2;
              uint8_t o[4];
              if (e.fmt == 3) {
                o[0] = o[1] = o[2] = (uint8_t)(v & 255);
                o[3] = (uint8_t)(v >> 8);
                put(x0 + x, y0 + y, o);
              } else if (e.fmt == 4) {
                rgb565(v, o);
                put(x0 + x, y0 + y, o);
              } else if (e.fmt == 5) {
                rgb5a3(v, o);
                put(x0 + x, y0 + y, o);
              } else {
                index(x0 + x, y0 + y, (int)(v & 0x3FFF));
              }
            }
          break;
        case 6:
          for (int y = 0; y < 4; y++)
            for (int x = 0; x < 4; x++) {
              const uint8_t* ar = p + (y * 4 + x) * 2;
              const uint8_t* gb = p + 32 + (y * 4 + x) * 2;
              uint8_t o[4] = {ar[1], gb[0], gb[1], ar[0]};
              put(x0 + x, y0 + y, o);
            }
          p += 64;
          break;
        case 14:
          for (int sub = 0; sub < 4; sub++) {
            uint32_t c0 = be16(p), c1 = be16(p + 2);
            int col[4][4];
            uint8_t t[4];
            rgb565(c0, t);
            for (int k = 0; k < 4; k++) col[0][k] = t[k];
            rgb565(c1, t);
            for (int k = 0; k < 4; k++) col[1][k] = t[k];
            for (int k = 0; k < 4; k++) {
              if (c0 > c1) {
                col[2][k] = (5 * col[0][k] + 3 * col[1][k]) >> 3;
                col[3][k] = (5 * col[1][k] + 3 * col[0][k]) >> 3;
              } else {
                col[2][k] = (col[0][k] + col[1][k]) / 2;
                // not black as in a PC's DXT1: the console keeps the colour
                // half way, and light that is added shows it
                col[3][k] = col[2][k];
              }
            }
            col[3][3] = c0 > c1 ? 255 : 0;
            int sx = x0 + (sub & 1) * 4, sy = y0 + (sub >> 1) * 4;
            for (int y = 0; y < 4; y++) {
              uint8_t bits = p[4 + y];
              for (int x = 0; x < 4; x++) {
                int i = (bits >> (6 - 2 * x)) & 3;
                uint8_t o[4] = {(uint8_t)col[i][0], (uint8_t)col[i][1], (uint8_t)col[i][2], (uint8_t)col[i][3]};
                put(sx + x, sy + y, o);
              }
            }
            p += 8;
          }
          break;
      }
    }
  return px;
}

// File name stem of the replacement: Dolphin's convention, as the rendering
// library reads it (aurora lib/gfx/texture_replacement.cpp). Empty when the
// texture cannot be named.
static std::string tex_key(const Bytes& d, const Entry& e) {
  size_t size = tex_size(e.w, e.h, e.fmt);
  if ((uint64_t)e.off + size > d.size()) return "";
  const uint8_t* t = &d[e.off];
  char name[128];
  int n = snprintf(name, sizeof name, "tex1_%dx%d_%016llx", e.w, e.h, (unsigned long long)xxh64(t, size));
  if (e.fmt == 8 || e.fmt == 9 || e.fmt == 10) {
    if (!e.hasPal) return "";
    int lo = 0x7FFFFFFF, hi = -1;
    if (e.fmt == 8) {
      for (size_t i = 0; i < size; i++) {
        int a = t[i] >> 4, b = t[i] & 15;
        lo = std::min(lo, std::min(a, b));
        hi = std::max(hi, std::max(a, b));
      }
    } else if (e.fmt == 9) {
      for (size_t i = 0; i < size; i++) {
        lo = std::min(lo, (int)t[i]);
        hi = std::max(hi, (int)t[i]);
      }
    } else {
      for (size_t i = 0; i + 1 < size; i += 2) {
        int a = be16(t + i) & 0x3FFF;
        lo = std::min(lo, a);
        hi = std::max(hi, a);
      }
    }
    if (hi >= e.palN || hi < 0) return "";
    if ((uint64_t)e.palOff + 2 * (hi + 1) > d.size()) return "";
    n += snprintf(name + n, sizeof name - n, "_%016llx",
                  (unsigned long long)xxh64(&d[e.palOff + 2 * lo], (size_t)2 * (hi + 1 - lo)));
  }
  snprintf(name + n, sizeof name - n, "_%d", e.fmt);
  return name;
}

// ------------------------------------------------------------------ filters

struct Plane {
  int w = 0, h = 0;
  std::vector<float> v;
  Plane() {}
  Plane(int w_, int h_, float fill = 0) : w(w_), h(h_), v((size_t)w_ * h_, fill) {}
  float& at(int x, int y) { return v[(size_t)y * w + x]; }
  float at(int x, int y) const { return v[(size_t)y * w + x]; }
};

// Gaussian blur, edges repeated.
static void blur(Plane& a, float radius) {
  int n = std::max(1, (int)std::ceil(radius * 3));
  std::vector<float> k(2 * n + 1);
  float sum = 0;
  for (int i = -n; i <= n; i++) sum += k[i + n] = std::exp(-0.5f * (i / radius) * (i / radius));
  for (auto& x : k) x /= sum;
  Plane t(a.w, a.h);
  for (int y = 0; y < a.h; y++) {  // along y, a row at a time
    float* dst = &t.v[(size_t)y * a.w];
    for (int i = -n; i <= n; i++) {
      const float* src = &a.v[(size_t)std::min(std::max(y + i, 0), a.h - 1) * a.w];
      float w = k[i + n];
      for (int x = 0; x < a.w; x++) dst[x] += w * src[x];
    }
  }
  std::vector<float> row((size_t)a.w + 2 * n);
  for (int y = 0; y < a.h; y++) {  // along x
    for (int x = -n; x < a.w + n; x++) row[x + n] = t.at(std::min(std::max(x, 0), a.w - 1), y);
    for (int x = 0; x < a.w; x++) {
      float acc = 0;
      for (int i = 0; i <= 2 * n; i++) acc += k[i] * row[x + i];
      a.at(x, y) = acc;
    }
  }
}

enum { BOX, BILINEAR, BICUBIC, LANCZOS };

static double filter_at(int kind, double x) {
  x = std::fabs(x);
  switch (kind) {
    case BOX: return x <= 0.5 ? 1.0 : 0.0;  // (-0.5, 0.5]
    case BILINEAR: return x < 1 ? 1 - x : 0;
    case BICUBIC: {
      const double a = -0.5;
      if (x < 1) return ((a + 2) * x - (a + 3)) * x * x + 1;
      if (x < 2) return (((x - 5) * x + 8) * x - 4) * a;
      return 0;
    }
    default: {
      if (x >= 3) return 0;
      if (x == 0) return 1;
      const double pi = 3.14159265358979323846;
      double px = x * pi;
      return std::sin(px) / px * std::sin(px / 3) / (px / 3);
    }
  }
}

// Resampling as the Pillow library does it: one pass per axis, the filter
// widened when reducing, weights normalised, edges cut off.
static void resample_axis(const std::vector<float>& in, int inN, int stride, int lines, int lineStride,
                          std::vector<float>& out, int outN, int kind) {
  static const double support0[] = {0.5, 1.0, 2.0, 3.0};
  double scale = (double)inN / outN, fscale = std::max(scale, 1.0), support = support0[kind] * fscale;
  std::vector<int> first(outN), count(outN);
  int kmax = (int)std::ceil(support) * 2 + 1;
  std::vector<float> weights((size_t)outN * kmax);
  for (int x = 0; x < outN; x++) {
    double center = (x + 0.5) * scale;
    int lo = std::max(0, (int)(center - support + 0.5)), hi = std::min(inN, (int)(center + support + 0.5));
    double sum = 0;
    for (int i = lo; i < hi; i++) sum += filter_at(kind, (i - center + 0.5) / fscale);
    for (int i = lo; i < hi; i++)
      weights[(size_t)x * kmax + (i - lo)] = (float)(filter_at(kind, (i - center + 0.5) / fscale) / (sum != 0 ? sum : 1));
    first[x] = lo;
    count[x] = hi - lo;
  }
  for (int l = 0; l < lines; l++) {
    const float* src = &in[(size_t)l * lineStride];
    float* dst = &out[(size_t)l * (stride == 1 ? outN : lineStride)];
    for (int x = 0; x < outN; x++) {
      const float* wt = &weights[(size_t)x * kmax];
      float acc = 0;
      for (int i = 0; i < count[x]; i++) acc += wt[i] * src[(size_t)(first[x] + i) * stride];
      dst[(size_t)x * stride] = acc;
    }
  }
}

static Plane resize(const Plane& a, int ow, int oh, int kind) {
  Plane t(ow, a.h);
  resample_axis(a.v, a.w, 1, a.h, a.w, t.v, ow, kind);
  Plane o(ow, oh);
  // columns: treat each column as a line with stride ow
  static const double support0[] = {0.5, 1.0, 2.0, 3.0};
  double scale = (double)a.h / oh, fscale = std::max(scale, 1.0), support = support0[kind] * fscale;
  std::vector<float> wt;
  for (int y = 0; y < oh; y++) {
    double center = (y + 0.5) * scale;
    int lo = std::max(0, (int)(center - support + 0.5)), hi = std::min(a.h, (int)(center + support + 0.5));
    wt.assign(hi - lo, 0);
    double sum = 0;
    for (int i = lo; i < hi; i++) sum += filter_at(kind, (i - center + 0.5) / fscale);
    for (int i = lo; i < hi; i++) wt[i - lo] = (float)(filter_at(kind, (i - center + 0.5) / fscale) / (sum != 0 ? sum : 1));
    float* dst = &o.v[(size_t)y * ow];
    for (int x = 0; x < ow; x++) dst[x] = 0;
    for (int i = lo; i < hi; i++) {
      const float* src = &t.v[(size_t)i * ow];
      float k = wt[i - lo];
      for (int x = 0; x < ow; x++) dst[x] += k * src[x];
    }
  }
  return o;
}

// Minimum and maximum over each texel's 3x3 neighbourhood.
static void local_range(const Plane& a, Plane& lo, Plane& hi) {
  lo = Plane(a.w, a.h);
  hi = Plane(a.w, a.h);
  for (int y = 0; y < a.h; y++)
    for (int x = 0; x < a.w; x++) {
      float mn = 1e30f, mx = -1e30f;
      for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++) {
          float v = a.at(std::min(std::max(x + dx, 0), a.w - 1), std::min(std::max(y + dy, 0), a.h - 1));
          mn = std::min(mn, v);
          mx = std::max(mx, v);
        }
      lo.at(x, y) = mn;
      hi.at(x, y) = mx;
    }
}

static Plane halve(const Plane& a) {
  Plane o(a.w / 2, a.h / 2);
  for (int y = 0; y < o.h; y++)
    for (int x = 0; x < o.w; x++)
      o.at(x, y) = (a.at(2 * x, 2 * y) + a.at(2 * x + 1, 2 * y) + a.at(2 * x, 2 * y + 1) + a.at(2 * x + 1, 2 * y + 1)) * 0.25f;
  return o;
}

struct Picture {  // four planes, 0..255
  Plane c[4];
  int w() const { return c[0].w; }
  int h() const { return c[0].h; }
};

static Picture to_picture(const std::vector<uint8_t>& px, int w, int h) {
  Picture p;
  for (int k = 0; k < 4; k++) {
    p.c[k] = Plane(w, h);
    for (size_t i = 0; i < (size_t)w * h; i++) p.c[k].v[i] = px[i * 4 + k];
  }
  return p;
}

// Texels that are fully transparent and black carry no colour. Give them the
// colour of what is near, so that enlarging does not draw a dark rim into
// the edge of every shape.
static void fill_unknown(Picture& p) {
  size_t n = p.c[0].v.size();
  std::vector<uint8_t> todo(n);
  size_t count = 0;
  for (size_t i = 0; i < n; i++) {
    todo[i] = p.c[3].v[i] == 0 && p.c[0].v[i] == 0 && p.c[1].v[i] == 0 && p.c[2].v[i] == 0;
    count += todo[i];
  }
  if (count == 0 || count == n) return;
  Plane known(p.w(), p.h());
  for (size_t i = 0; i < n; i++) known.v[i] = todo[i] ? 0.f : 1.f;
  Plane src[3] = {p.c[0], p.c[1], p.c[2]};
  for (int k = 0; k < 3; k++)
    for (size_t i = 0; i < n; i++) src[k].v[i] *= known.v[i];
  static const float radii[] = {1, 2, 4, 8, 16};
  for (float radius : radii) {
    Plane den = known;
    blur(den, radius);
    bool any = false;
    for (size_t i = 0; i < n && !any; i++) any = todo[i] && den.v[i] > 0.02f;
    if (any) {
      for (int k = 0; k < 3; k++) {
        Plane num = src[k];
        blur(num, radius);
        for (size_t i = 0; i < n; i++)
          if (todo[i] && den.v[i] > 0.02f) p.c[k].v[i] = num.v[i] / std::max(den.v[i], 1e-6f);
      }
      count = 0;
      for (size_t i = 0; i < n; i++) {
        if (todo[i] && den.v[i] > 0.02f) todo[i] = 0;
        count += todo[i];
      }
    }
    if (count == 0) break;
  }
}

static const int WORK_SCALE = 4;  // edges are found at four times, whatever size is written

// Enlargement of one plane that keeps the picture's own shapes and makes its
// edges crisp. Bicubic interpolation at four times, kept between the
// smallest and largest value of the source's 3x3 neighbourhood (no ringing,
// no new colours); then, where that neighbourhood spans an edge (more than
// `low` levels, fully from `high`), the value is pushed toward the nearer
// side, `rounds` times. A gradient stays a gradient. For twice the size the
// result is averaged down, which keeps the edges where they were found.
static Plane enlarge_plane(const Plane& a, int scale, int rounds, float low, float high) {
  float mn = a.v[0], mx = a.v[0];
  for (float v : a.v) {
    mn = std::min(mn, v);
    mx = std::max(mx, v);
  }
  if (mn == mx) return Plane(a.w * scale, a.h * scale, mn);
  int f = WORK_SCALE, W = a.w * f, H = a.h * f;
  Plane up = resize(a, W, H, BICUBIC);
  blur(up, f * 0.2f);
  Plane lo, hi;
  {
    Plane l0, h0;
    local_range(a, l0, h0);
    lo = resize(l0, W, H, BILINEAR);
    hi = resize(h0, W, H, BILINEAR);
  }
  blur(lo, f * 0.5f);
  blur(hi, f * 0.5f);
  for (size_t i = 0; i < up.v.size(); i++) {
    float l = lo.v[i], h = hi.v[i], u = std::min(std::max(up.v[i], l), h);
    if (rounds > 0) {
      float span = h - l, t = (u - l) / std::max(span, 1e-3f), s = t;
      for (int r = 0; r < rounds; r++) s = s * s * (3 - 2 * s);
      float k = std::min(std::max((span - low) / (high - low), 0.f), 1.f);
      u = l + span * (t + (s - t) * k);
    }
    up.v[i] = u;
  }
  lo = Plane();
  hi = Plane();
  while (f > scale) {
    up = halve(up);
    f /= 2;
  }
  return up;
}

static Picture enlarge_sprite(const std::vector<uint8_t>& px, int w, int h, int scale, int fmt, bool fill = true) {
  // Block-compressed and 16-bit colour textures are mostly rendered
  // pictures: tightening edges hard there brings the compression blocks out.
  int rounds = 2;
  float low = 12, high = 40;
  if (fmt == 14) rounds = 1, low = 32, high = 96;
  if (fmt == 4) rounds = 1, low = 24, high = 64;
  Picture src = to_picture(px, w, h);
  if (fill) fill_unknown(src);
  bool grey = src.c[0].v == src.c[1].v && src.c[0].v == src.c[2].v;
  Picture out;
  for (int k = 0; k < 4; k++) {
    if (grey && (k == 1 || k == 2)) {
      out.c[k] = out.c[0];
    } else {
      out.c[k] = enlarge_plane(src.c[k], scale, rounds, low, high);
    }
    src.c[k] = Plane();
  }
  return out;
}

// -------------------------------------------------------------------- fonts

static const int FONT_SCALE = 4;  // the characters are small: always four times, with mip levels
static const float MAIN_GAIN = 3.0f;     // the character itself: a crisp edge
static const float OUTLINE_GAIN = 1.6f;  // the outline texture keeps most of its soft fall-off
static const float LIKENESS = 0.80f;

struct Box {
  bool ok = false;
  float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};

// Ink box of a coverage picture (0..1) with sub-texel edges, of the cell
// (cw x ch) at the picture's top left.
static Box ink_box(const Plane& cov, int cw, int ch) {
  cw = std::min(cw, cov.w);
  ch = std::min(ch, cov.h);
  std::vector<float> cols(cw, 0), rows(ch, 0);
  for (int y = 0; y < ch; y++)
    for (int x = 0; x < cw; x++) {
      cols[x] = std::max(cols[x], cov.at(x, y));
      rows[y] = std::max(rows[y], cov.at(x, y));
    }
  const float level = 0.5f;
  auto edges = [&](const std::vector<float>& v, float& lo, float& hi) {
    int a = -1, b = -1, n = (int)v.size();
    for (int i = 0; i < n; i++)
      if (v[i] >= level) {
        if (a < 0) a = i;
        b = i;
      }
    if (a < 0) return false;
    // where the profile crosses the level, between texel centres
    lo = a + 0.5f - ((a > 0 && v[a - 1] < level) ? (v[a] - level) / std::max(v[a] - v[a - 1], 1e-3f) : 0.5f);
    hi = b + 0.5f + ((b + 1 < n && v[b + 1] < level) ? (v[b] - level) / std::max(v[b] - v[b + 1], 1e-3f) : 0.5f);
    return true;
  };
  Box box;
  box.ok = edges(cols, box.x0, box.x1) && edges(rows, box.y0, box.y1);
  return box;
}

// A character's shape (coverage 0..1) enlarged: smooth interpolation, then
// the soft edge narrowed around the line half way between the darkest and the
// brightest texel of the neighbourhood, which is where the eye puts the
// outline of the original bitmap. At the outside of a stroke that is half
// coverage; between two strokes of a dense character, where the original has
// 0.6 or 0.8 and never nothing, it lies higher, and the gap stays open (a
// fixed half filled it in). The shape stays the game's own; gain 1 would be
// plain interpolation. The fonts' empty texels hold one level of 15: taken as
// nothing.
static Plane enlarge_coverage(const Plane& cov0, int scale, float gain) {
  Plane cov = cov0;
  for (auto& v : cov.v) v = std::max((v - 1 / 15.f) / (14 / 15.f), 0.f);
  int W = cov.w * scale, H = cov.h * scale;
  Plane up = resize(cov, W, H, BICUBIC), lo, hi;
  blur(up, scale * 0.25f);
  {
    Plane l0, h0;
    local_range(cov, l0, h0);
    lo = resize(l0, W, H, BILINEAR);
    hi = resize(h0, W, H, BILINEAR);
  }
  blur(lo, scale * 0.5f);
  blur(hi, scale * 0.5f);
  for (size_t i = 0; i < up.v.size(); i++) {
    float l = lo.v[i], h = hi.v[i], span = h - l, t = (std::min(std::max(up.v[i], l), h) - l) / std::max(span, 1e-3f);
    float s = std::min(std::max((t - 0.5f) * gain + 0.5f, 0.f), 1.f);
    float k = std::min(std::max((span - 0.05f) / 0.1f, 0.f), 1.f);
    up.v[i] = std::min(std::max(l + span * (t + (s - t) * k), 0.f), 1.f);
  }
  return up;
}

// the same until 2027-01-02: the edge at half coverage everywhere
static Plane enlarge_coverage_before(const Plane& cov, int scale, float gain) {
  Plane up = resize(cov, cov.w * scale, cov.h * scale, BICUBIC);
  blur(up, scale * 0.25f);
  for (auto& v : up.v) v = std::min(std::max((v - 0.5f) * gain + 0.5f, 0.f), 1.f);
  return up;
}

// The same character from the larger font, already enlarged FONT_SCALE times
// (src), brought to where and how large the small font's character is: ink
// box onto ink box, one scale for both directions. Bicubic, nothing outside.
static Plane from_larger(const Plane& src, const Box& sb, const Box& db, int dw, int dh) {
  float k = ((db.x1 - db.x0) / (sb.x1 - sb.x0) + (db.y1 - db.y0) / (sb.y1 - sb.y0)) / 2;
  float scx = (sb.x0 + sb.x1) / 2, scy = (sb.y0 + sb.y1) / 2, dcx = (db.x0 + db.x1) / 2, dcy = (db.y0 + db.y1) / 2;
  int f = FONT_SCALE;
  double ax = 1 / k, cx = (scx - dcx / k) * f, cy = (scy - dcy / k) * f;
  Plane out(dw * f, dh * f);
  auto cubic = [](double d, double* w) {
    const double a = -0.5;
    for (int i = 0; i < 4; i++) {
      double x = std::fabs(d - (i - 1));
      w[i] = x < 1 ? ((a + 2) * x - (a + 3)) * x * x + 1 : x < 2 ? (((x - 5) * x + 8) * x - 4) * a : 0;
    }
  };
  for (int y = 0; y < out.h; y++)
    for (int x = 0; x < out.w; x++) {
      double xin = ax * (x + 0.5) + cx - 0.5, yin = ax * (y + 0.5) + cy - 0.5;
      if (xin < 0 || yin < 0 || xin >= src.w || yin >= src.h) continue;
      int x0 = (int)std::floor(xin), y0 = (int)std::floor(yin);
      double wx[4], wy[4];
      cubic(xin - x0, wx);
      cubic(yin - y0, wy);
      double acc = 0;
      for (int j = 0; j < 4; j++) {
        int yy = std::min(std::max(y0 - 1 + j, 0), src.h - 1);
        double row = 0;
        for (int i = 0; i < 4; i++) row += wx[i] * src.at(std::min(std::max(x0 - 1 + i, 0), src.w - 1), yy);
        acc += wy[j] * row;
      }
      out.at(x, y) = (float)std::min(std::max(acc, 0.0), 1.0);
    }
  return out;
}

// Overlap of the candidate (reduced FONT_SCALE times) with the original
// bitmap, 1 = the same shape.
static float likeness(const Plane& cand, const Plane& cov) {
  int f = FONT_SCALE;
  double mins = 0, sa = 0, sb = 0;
  for (int y = 0; y < cov.h; y++)
    for (int x = 0; x < cov.w; x++) {
      float a = 0;
      for (int j = 0; j < f; j++)
        for (int i = 0; i < f; i++) a += cand.at(x * f + i, y * f + j);
      a /= f * f;
      float b = std::min(std::max((cov.at(x, y) - 0.5f) * MAIN_GAIN + 0.5f, 0.f), 1.f);
      mins += std::min(a, b);
      sa += a;
      sb += b;
    }
  return (float)(2 * mins / std::max(sa + sb, 1e-6));
}

// --------------------------------------------------------------------- work

// With beside, the file is written under another name and renamed, for a folder
// the game may be reading; a file that is in use stays as it is.
static Bytes encode_png(const Picture& p, int channels = 4) {
  int w = p.w(), h = p.h();
  std::vector<uint8_t> px((size_t)w * h * channels);
  for (int k = 0; k < channels; k++)
    for (size_t i = 0; i < (size_t)w * h; i++)
      px[i * channels + k] = (uint8_t)std::min(std::max(std::nearbyint(p.c[k].v[i]), 0.f), 255.f);
  int len = 0;
  unsigned char* png = stbi_write_png_to_mem(px.data(), w * channels, w, h, channels, &len);
  if (!png) fail("cannot encode a picture of %dx%d", w, h);
  Bytes out(png, png + len);
  STBIW_FREE(png);
  return out;
}

static void write_png(const fs::path& path, const Picture& p, int channels = 4) {
  Bytes png = encode_png(p, channels);
  FILE* f = open_file(path, "wb");
  if (!f || fwrite(png.data(), 1, png.size(), f) != png.size()) fail("cannot write %s (disk full?)", path.u8string().c_str());
  if (fclose(f) != 0) fail("cannot write %s (disk full?)", path.u8string().c_str());
}

// Alpha of a texture that is cut out (every texel either 0 or 255, drawn with
// an alpha test). The game's edge runs from one texel's centre to the next.
// Enlarged, its faint outer end reached a quarter of a texel further out, and
// what passes the test there is nearly clear but still covers what is drawn
// behind it later: a rim of the background round every hole. A steeper edge
// with the same middle ends inside the game's.
static const float CUT_GAIN = 1.6f;

static bool is_cutout(const std::vector<uint8_t>& px) {
  bool clear = false, full = false;
  for (size_t i = 3; i < px.size(); i += 4) {
    clear |= px[i] == 0;
    full |= px[i] == 255;
    if (px[i] != 0 && px[i] != 255) return false;
  }
  return clear && full;
}

// The same for the level that has the texture's own size: its alpha is the
// texture's (reduced from the larger one, a faint texel stood round every hole).
static void cut_edge(Plane& alpha, const std::vector<uint8_t>& px) {
  if (alpha.v.size() * 4 == px.size()) {
    for (size_t i = 0; i < alpha.v.size(); i++) alpha.v[i] = px[i * 4 + 3];
    return;
  }
  for (auto& v : alpha.v) v = std::min(std::max((v - 127.5f) * CUT_GAIN + 127.5f, 0.f), 255.f);
}

// cutout: the texels of a texture that is cut out
static void write_with_mips(const fs::path& dir, const std::string& stem, Picture& p, int levels,
                            const std::vector<uint8_t>* cutout = nullptr) {
  if (cutout) cut_edge(p.c[3], *cutout);
  write_png(dir / (stem + ".png"), p);
  for (int level = 1; level <= levels; level++) {
    for (int k = 0; k < 4; k++) p.c[k] = halve(p.c[k]);
    if (cutout && p.c[3].v.size() * 4 >= cutout->size()) cut_edge(p.c[3], *cutout);
    write_png(dir / (stem + "_mip" + std::to_string(level) + ".png"), p);
  }
}

struct Tex {
  std::shared_ptr<Bytes> data;
  Entry e;
  std::string stem;
  // textures of 3D models (from the *.dat files): how they repeat along each
  // axis (GX: 0 clamp, 1 repeat, 2 mirror) and whether they carry mip levels
  bool model = false, mipped = false;
  int wrapS = 0, wrapT = 0;
  bool course = false;  // used by a course's own archive
  // some material shows its colour whatever the alpha says (light that is added
  // to the picture), or it has no alpha of its own: its empty texels stay black
  bool colourAlone = false;
};

struct Options {
  std::string iso, out, exportDir, importDir, only, ai, aiModels, work, tool, checkDir, picturesDir;
  std::string restoreDir;
  int scale = 2, scaleCourses = 0, jobs = 0, tile = 0;
  bool download = false, models = false, indexOnly = false, follow = false;
};

static const int MODEL_PAD = 4;     // texels of surrounding added to a model texture before enlarging
static const int MODEL_PAD_AI = 8;  // the same for an outside enlarger, which looks further

static bool read_png_plane(const fs::path& path, int w, int h, int scale, Plane out[3], int channels) {
  FILE* f = open_file(path, "rb");
  if (!f) return false;
  int iw = 0, ih = 0, n = 0;
  unsigned char* px = stbi_load_from_file(f, &iw, &ih, &n, 3);
  fclose(f);
  if (!px) return false;
  bool ok = iw >= w && (int64_t)iw * h == (int64_t)ih * w;
  if (!ok) say("note %s: %dx%d does not fit a %dx%d texture, ignored", path.u8string().c_str(), iw, ih, w, h);
  if (ok) {
    for (int k = 0; k < channels; k++) {
      Plane p(iw, ih);
      for (size_t i = 0; i < (size_t)iw * ih; i++) p.v[i] = px[i * 3 + k];
      int ow = w * scale, oh = h * scale;
      out[k] = (iw == ow) ? p : resize(p, ow, oh, (iw % ow == 0) ? BOX : LANCZOS);
    }
  }
  stbi_image_free(px);
  return ok;
}

// The picture an outside enlarger made of an exported texture, brought to
// scale times the texture's size; false when there is none (the built-in
// filter is used then).
static bool import_sprite(const fs::path& dir, const Tex& t, const std::vector<uint8_t>& px, int scale, Picture& out) {
  int w = t.e.w, h = t.e.h;
  // a model texture was exported with its surroundings (see enlarge_model)
  int P = t.model ? MODEL_PAD_AI : 0, W = w + 2 * P, H = h + 2 * P;
  const char* rgbDir = t.model ? "models-rgb" : "rgb";
  const char* alphaDir = t.model ? "models-alpha" : "alpha";
  Plane rgb[3];
  if (!read_png_plane(dir / rgbDir / (t.stem + ".png"), W, H, scale, rgb, 3)) return false;
  auto cut = [&](const Plane& a) {
    if (P == 0) return a;
    Plane c(w * scale, h * scale);
    for (int y = 0; y < c.h; y++)
      memcpy(&c.v[(size_t)y * c.w], &a.v[(size_t)(y + P * scale) * a.w + P * scale], sizeof(float) * c.w);
    return c;
  };
  uint8_t a0 = px[3];
  bool flat = true;
  for (size_t i = 0; i < (size_t)w * h && flat; i++) flat = px[i * 4 + 3] == a0;
  if (flat) {
    out.c[3] = Plane(w * scale, h * scale, a0);
  } else {
    Plane a[3];
    if (!read_png_plane(dir / alphaDir / (t.stem + ".png"), W, H, scale, a, 1)) return false;
    out.c[3] = cut(a[0]);
  }
  for (int k = 0; k < 3; k++) out.c[k] = cut(rgb[k]);
  return true;
}

static inline int wrap_index(int i, int n, int mode) {
  if (mode == 1) return ((i % n) + n) % n;
  if (mode == 2) {
    int m = ((i % (2 * n)) + 2 * n) % (2 * n);
    return m < n ? m : 2 * n - 1 - m;
  }
  return std::min(std::max(i, 0), n - 1);
}

// A model texture is drawn repeating or mirrored, and the game filters
// across its edge into the other side. The enlargement has to see the same
// neighbours or a seam shows where two copies meet: the picture is extended
// by what the wrap mode puts there, enlarged, and cut back.
static std::vector<uint8_t> with_surroundings(const Tex& t, const std::vector<uint8_t>& px, int P) {
  int w = t.e.w, h = t.e.h, W = w + 2 * P, H = h + 2 * P;
  std::vector<uint8_t> padded((size_t)W * H * 4);
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++)
      memcpy(&padded[((size_t)y * W + x) * 4],
             &px[((size_t)wrap_index(y - P, h, t.wrapT) * w + wrap_index(x - P, w, t.wrapS)) * 4], 4);
  return padded;
}

static Picture enlarge_model(const Tex& t, const std::vector<uint8_t>& px, int scale) {
  int w = t.e.w, h = t.e.h, P = MODEL_PAD, W = w + 2 * P, H = h + 2 * P;
  std::vector<uint8_t> padded = with_surroundings(t, px, P);
  Picture big = enlarge_sprite(padded, W, H, scale, t.e.fmt, !t.colourAlone);
  Picture out;
  for (int k = 0; k < 4; k++) {
    out.c[k] = Plane(w * scale, h * scale);
    for (int y = 0; y < h * scale; y++)
      memcpy(&out.c[k].v[(size_t)y * w * scale], &big.c[k].v[(size_t)(y + P * scale) * W * scale + P * scale],
             sizeof(float) * w * scale);
  }
  return out;
}

// Smaller levels of a model texture whose original has them: all the way down.
static int mip_levels(const Tex& t, int scale) {
  int levels = 0;
  for (int m = std::min(t.e.w, t.e.h) * scale; m > 4; m /= 2) levels++;
  return levels;
}

static void do_sprite(const Tex& t, const Options& o, const fs::path& outDir, int scale, bool allowImport) {
  std::vector<uint8_t> px = tex_decode(*t.data, t.e);
  int w = t.e.w, h = t.e.h;
  if (!o.exportDir.empty() && allowImport) {
    // for an outside enlarger: the colour as an opaque picture, and the
    // alpha (when it is not the same everywhere) as a grey one
    int P = t.model ? MODEL_PAD_AI : 0;
    Picture p = P ? to_picture(with_surroundings(t, px, P), w + 2 * P, h + 2 * P) : to_picture(px, w, h);
    if (!t.colourAlone) fill_unknown(p);
    write_png(upath(o.exportDir) / (t.model ? "models-rgb" : "rgb") / (t.stem + ".png"), p, 3);
    bool flat = true;
    for (size_t i = 0; i < (size_t)w * h && flat; i++) flat = px[i * 4 + 3] == px[3];
    if (!flat) {
      Picture a;
      a.c[0] = a.c[1] = a.c[2] = p.c[3];
      write_png(upath(o.exportDir) / (t.model ? "models-alpha" : "alpha") / (t.stem + ".png"), a, 3);
    }
    return;
  }
  Picture big;
  if (!(allowImport && !o.importDir.empty() && import_sprite(upath(o.importDir), t, px, scale, big)))
    big = t.model ? enlarge_model(t, px, scale) : enlarge_sprite(px, w, h, scale, t.e.fmt, !t.colourAlone);
  int levels = scale >= 4 ? 1 : 0;
  if (t.model) {
    // A model texture gets mip levels only where the original has them
    // (then all the way down). Given levels where the original has none,
    // the game drew it from a smaller level and it came out softer than the
    // original (seen on the start banner of Yoshi Park, Linux, 2026-11-12).
    // At four times one level is given all the same: it is the picture at
    // twice the size, never softer than that, and without it the far parts
    // of a course shimmer.
    levels = scale >= 4 ? 1 : 0;
    if (t.mipped) {
      levels = mip_levels(t, scale);
    }
  }
  write_with_mips(t.model ? outDir / "models" : outDir, t.stem, big, levels,
                  t.model && is_cutout(px) ? &px : nullptr);
}

struct GlyphJob {
  Glyph g;
  Tex main;
  bool hasOutline = false;
  Tex outline;
  bool hasBig = false, bigHasOutline = false;
  Tex bigOutline;  // only for how the characters were made before
  int bcw = 0, bch = 0;
  Tex bigMain;
};

static void planes_of(const Tex& t, Plane& intensity, Plane& alpha) {
  std::vector<uint8_t> px = tex_decode(*t.data, t.e);
  intensity = Plane(t.e.w, t.e.h);
  alpha = Plane(t.e.w, t.e.h);
  for (size_t i = 0; i < intensity.v.size(); i++) {
    intensity.v[i] = px[i * 4] / 255.f;
    alpha.v[i] = px[i * 4 + 3] / 255.f;
  }
}

// One character of a text font: its main texture (intensity = the shape,
// alpha opaque) and its outline texture (the grown shape, in intensity and
// alpha). Returns whether it came from the larger font.
//
// A character of the 16 pixel font is taken from the 24 pixel font's bitmap
// of the same character when that, reduced to 16, is the same drawing (kana
// and kanji are; the Latin letters and digits of the two fonts are different
// designs). Otherwise its own bitmap is enlarged.
// before: as this program made them until 2027-01-02, to know a folder's own
// characters from somebody else's
static bool glyph_pictures(const GlyphJob& j, bool before, Picture& p, Picture& q) {
  auto enlarge = before ? enlarge_coverage_before : enlarge_coverage;
  Plane cov, unused;
  planes_of(j.main, cov, unused);
  int w = cov.w, h = cov.h;
  Plane drawn, oi, oa;
  bool larger = false;
  if (j.hasBig) {
    Plane bcov;
    planes_of(j.bigMain, bcov, unused);
    Box db = ink_box(cov, j.g.cw, j.g.chh), sb = ink_box(bcov, j.bcw, j.bch);
    bool same = false;
    if (db.ok && sb.ok) {
      // the two fonts' Latin letters and digits are different designs: the
      // 16 pixel ones are narrower (ink box 0.66 to 0.79 of the 24 pixel
      // one's proportions), kana and kanji 0.94 to 1.06
      float shape = ((db.x1 - db.x0) * (sb.y1 - sb.y0)) / ((db.y1 - db.y0) * (sb.x1 - sb.x0));
      same = shape >= 0.88f && shape <= 1.14f;
    }
    if (same) {
      Plane cand = from_larger(enlarge(bcov, FONT_SCALE, MAIN_GAIN), sb, db, w, h);
      if (likeness(cand, cov) >= LIKENESS) {
        drawn = cand;
        larger = true;
        if (before && j.hasOutline && j.bigHasOutline) {
          Plane bi, ba;
          planes_of(j.bigOutline, bi, ba);
          oi = from_larger(enlarge(bi, FONT_SCALE, OUTLINE_GAIN), sb, db, w, h);
          oa = from_larger(enlarge(ba, FONT_SCALE, OUTLINE_GAIN), sb, db, w, h);
        }
      }
    }
  }
  if (drawn.v.empty()) drawn = enlarge(cov, FONT_SCALE, MAIN_GAIN);
  for (auto& v : drawn.v) v *= 255;
  p.c[0] = p.c[1] = p.c[2] = drawn;
  p.c[3] = Plane(drawn.w, drawn.h, 255);
  if (j.hasOutline) {
    // always the character's own: both fonts' outlines are as many texels wide,
    // so the larger font's, brought to this size, was a third too thin
    if (oi.v.empty()) {
      Plane i0, a0;
      planes_of(j.outline, i0, a0);
      oi = enlarge(i0, FONT_SCALE, OUTLINE_GAIN);
      oa = enlarge(a0, FONT_SCALE, OUTLINE_GAIN);
    }
    for (auto& v : oi.v) v *= 255;
    for (auto& v : oa.v) v *= 255;
    q.c[0] = q.c[1] = q.c[2] = oi;
    q.c[3] = oa;
  }
  return larger;
}

static bool do_glyph(const GlyphJob& j, const fs::path& outDir) {
  Picture p, q;
  bool larger = glyph_pictures(j, false, p, q);
  write_with_mips(outDir, j.main.stem, p, 2);
  if (j.hasOutline) write_with_mips(outDir, j.outline.stem, q, 2);
  return larger;
}

// Runs fn(i) for i in [0, n) on several threads. `weight` is the job's size
// in texels; no more than `budget` texels are in work at a time (one job
// always may run), which bounds the memory of a 32-bit process.
template <typename F, typename W>
static void run_jobs(size_t n, int threads, uint64_t budget, W weight, F fn, const char* stage) {
  say("stage %s", stage);
  uint64_t total = 0;
  for (size_t i = 0; i < n; i++) total += weight(i);
  std::mutex m;
  std::condition_variable cv;
  size_t next = 0;
  uint64_t inWork = 0, done = 0;
  int lastPercent = -1;
  auto worker = [&]() {
    for (;;) {
      size_t i;
      uint64_t wgt;
      {
        std::unique_lock<std::mutex> lock(m);
        cv.wait(lock, [&] { return next >= n || inWork == 0 || inWork + weight(next) <= budget; });
        if (next >= n) return;
        i = next++;
        wgt = weight(i);
        inWork += wgt;
      }
      fn(i);
      {
        std::lock_guard<std::mutex> lock(m);
        inWork -= wgt;
        done += wgt;
        int percent = (int)(100 * done / std::max<uint64_t>(total, 1));
        if (percent != lastPercent) {
          lastPercent = percent;
          say("progress %d", percent);
        }
      }
      cv.notify_all();
    }
  };
  std::vector<std::thread> pool;
  for (int t = 0; t < threads; t++) pool.emplace_back(worker);
  for (auto& t : pool) t.join();
}

static bool dat_bytes(Bytes& d);
static void dat_textures(const Bytes& d, std::vector<Tex>& out, std::set<std::string>& seen, int& skipped, bool course,
                         std::set<std::pair<std::string, std::string>>& sources, const std::string& base);
static bool course_archive(const std::string& name);
static void dol_textures(const Disc& disc, std::vector<Tex>& out, std::set<std::string>& seen);

struct Work {
  std::vector<Tex> sprites;
  std::vector<Tex> models;         // textures of the 3D models, written to <out>/models
  std::vector<Tex> strayOutlines;  // enlarged like sprites, at the font scale
  std::vector<GlyphJob> glyphs;
  int skipped = 0;
  // {disc file name (lower case), texture name} of every texture found, a
  // texture in several files once for each: sources.txt, which the game
  // reads to load a file's textures when the file is opened
  std::set<std::pair<std::string, std::string>> sources;
};

static Work collect(Disc& disc, const Options& o) {
  say("stage read");
  std::map<std::string, Glyph> glyphOf = glyph_table(disc);
  Work wk;
  std::set<std::string> seen;
  struct Found {
    Glyph g;
    Tex t;
  };
  std::map<std::string, Found> glyphMain, glyphOutline;
  std::vector<std::string> only;  // the parts of --only, between commas
  for (size_t at = 0; at < o.only.size();) {
    size_t end = std::min(o.only.find(',', at), o.only.size());
    if (end > at) only.push_back(lower(o.only.substr(at, end - at)));
    at = end + 1;
  }
  size_t count = 0, total = disc.files.size();
  int lastPercent = -1;
  for (auto& f : disc.files) {
    if (!gate()) {
      say("note stopped");
      exit(0);
    }
    int percent = (int)(100 * ++count / total);
    if (percent != lastPercent) say("progress %d", lastPercent = percent);
    std::string base = lower(f.first.substr(f.first.rfind('/') + 1));
    if (!only.empty() && std::none_of(only.begin(), only.end(), [&](const std::string& part) {
          return base.find(part) != std::string::npos;
        })) continue;
    if (o.models && base.size() >= 4 && base.compare(base.size() - 4, 4, ".dat") == 0) {
      Bytes d = disc.at(f.second.first, f.second.second);
      if (dat_bytes(d)) {
        dat_textures(d, wk.models, seen, wk.skipped, course_archive(f.first.substr(f.first.rfind('/') + 1)), wk.sources,
                     base);
      } else {
        wk.skipped++;
      }
      continue;
    }
    if (base.size() < 4 || base.compare(base.size() - 4, 4, ".tpl") != 0) continue;
    auto data = std::make_shared<Bytes>(disc.at(f.second.first, f.second.second));
    if (!tpl_bytes(*data)) {
      wk.skipped++;
      continue;
    }
    for (const Entry& e : tpl_entries(*data)) {
      Block b;
      if (!block_of(e.fmt, b) || e.w == 0 || e.h == 0) {
        wk.skipped++;
        continue;
      }
      std::string stem = tex_key(*data, e);
      if (stem.empty()) {
        wk.skipped++;
        continue;
      }
      if (e.hasPal && (uint64_t)e.palOff + 2 * (uint64_t)e.palN > data->size()) {
        wk.skipped++;
        continue;
      }
      wk.sources.insert({base, stem});
      if (!seen.insert(stem).second) continue;
      Tex t{data, e, stem};
      t.colourAlone = e.fmt == 0 || e.fmt == 1;  // I4, I8: the alpha is the colour
      auto g = glyphOf.find(base);
      if (g != glyphOf.end()) {
        std::string key = g->second.outline ? base.substr(0, base.size() - 6) + ".tpl" : base;
        (g->second.outline ? glyphOutline : glyphMain)[key] = Found{g->second, t};
      } else {
        wk.sprites.push_back(t);
      }
    }
  }
  // the 24 pixel font's texture of each character, for the 16 pixel font
  std::map<int, const Found*> bigMain;
  for (auto& m : glyphMain)
    if (m.second.g.cls == 24) bigMain[m.second.g.ch] = &m.second;
  std::map<int, const Found*> bigOutline;
  for (auto& m : glyphMain)
    if (m.second.g.cls == 24) {
      auto o2 = glyphOutline.find(m.first);
      bigOutline[m.second.g.ch] = o2 != glyphOutline.end() ? &o2->second : nullptr;
    }
  std::set<std::string> usedOutlines;
  for (auto& m : glyphMain) {
    GlyphJob j;
    j.g = m.second.g;
    j.main = m.second.t;
    auto o2 = glyphOutline.find(m.first);
    if (o2 != glyphOutline.end()) {
      j.hasOutline = true;
      j.outline = o2->second.t;
      usedOutlines.insert(m.first);
    }
    if (j.g.cls == 16) {
      auto b = bigMain.find(j.g.ch);
      if (b != bigMain.end()) {
        j.hasBig = true;
        j.bcw = b->second->g.cw;
        j.bch = b->second->g.chh;
        j.bigMain = b->second->t;
        if (const Found* o3 = bigOutline[j.g.ch]) {
          j.bigHasOutline = true;
          j.bigOutline = o3->t;
        }
      }
    }
    wk.glyphs.push_back(j);
  }
  if (o.models && (only.empty() || std::any_of(only.begin(), only.end(), [](const std::string& part) {
                    return std::string("main.dol").find(part) != std::string::npos;
                  })))
    dol_textures(disc, wk.models, seen);
  // an outline texture whose main texture is the same picture as another
  // character's (dropped above as a duplicate) is enlarged like a sprite
  for (auto& m : glyphOutline)
    if (!usedOutlines.count(m.first)) wk.strayOutlines.push_back(m.second.t);
  // A picture that is both in a sprite file and in a model is made once, as
  // whichever was read first; the folder it lands in does not matter to the game.
  std::stable_sort(wk.sprites.begin(), wk.sprites.end(),
                   [](const Tex& a, const Tex& b) { return a.e.w * a.e.h > b.e.w * b.e.h; });
  std::stable_sort(wk.models.begin(), wk.models.end(),
                   [](const Tex& a, const Tex& b) { return a.e.w * a.e.h > b.e.w * b.e.h; });
  return wk;
}

// ------------------------------------------------------------ model files
//
// The textures of the 3D models are inside the model archives (*.dat, the
// HSD library's format: a 0x20 byte header, the data, then a table of the
// offsets in the data that hold pointers). A texture is an image record
// {pointer to the texels, u16 width, u16 height, u32 format, u32 mip flag,
// ...} that a texture object points at from its offset 0x4C; the texture
// object has its wrap modes at 0x34 and 0x38. They are found by looking at
// every pointer in the table, without walking the model tree.

static bool dat_bytes(Bytes& d) {
  if (d.size() >= 0x20 && be32(&d[0]) == d.size()) return true;
  if (d.size() < 16) return false;
  int len = 0;
  char* p = stbi_zlib_decode_malloc_guesssize((const char*)d.data() + 8, (int)d.size() - 8, (int)d.size() * 4, &len);
  if (!p) return false;
  d.assign((uint8_t*)p, (uint8_t*)p + len);
  free(p);
  return d.size() >= 0x20 && be32(&d[0]) == d.size();
}

// Image records in main.dol's own data: the same record as in the model
// files, with an absolute address. One on this disc, the environment picture
// of the kart's item flash (g_kartItemFlashImageDesc, 128x128 CMPR). Its
// texture object (the word at +0x4C pointing at the record) gives the wrap.
// main.dol is not opened through the disc's file table, so it has no line in
// sources.txt: the picture is loaded when first drawn.
static void dol_textures(const Disc& disc, std::vector<Tex>& out, std::set<std::string>& seen) {
  static const int formats[] = {0, 1, 2, 3, 4, 5, 6, 14};
  uint32_t lo = UINT32_MAX, hi = 0;
  for (auto& sec : disc.sections) {
    lo = std::min(lo, sec.first);
    hi = std::max(hi, sec.first + (uint32_t)sec.second.size());
  }
  for (auto& sec : disc.sections) {
    const Bytes& b = sec.second;
    for (size_t i = 0; i + 0x18 <= b.size(); i += 4) {
      uint32_t texels = be32(&b[i]), mip = be32(&b[i + 12]);
      Entry e;
      e.w = be16(&b[i + 4]);
      e.h = be16(&b[i + 6]);
      e.fmt = (int)be32(&b[i + 8]);
      if (texels < lo || texels >= hi || texels % 32 || e.w < 4 || e.h < 4 || e.w > 1024 || e.h > 1024 || mip > 1 ||
          std::find(std::begin(formats), std::end(formats), e.fmt) == std::end(formats))
        continue;
      uint32_t size = (uint32_t)tex_size(e.w, e.h, e.fmt);
      const uint8_t* t = nullptr;
      for (auto& s2 : disc.sections)
        if (s2.first <= texels && (uint64_t)texels + size <= s2.first + s2.second.size()) t = &s2.second[texels - s2.first];
      if (!t) continue;
      auto data = std::make_shared<Bytes>(t, t + size);
      e.off = 0;
      Tex tex;
      tex.data = data;
      tex.e = e;
      tex.model = true;
      tex.mipped = mip != 0;
      tex.stem = tex_key(*data, e);
      if (tex.stem.empty() || !seen.insert(tex.stem).second) continue;
      const uint32_t record = sec.first + (uint32_t)i;
      for (auto& sec2 : disc.sections) {  // the texture object pointing here
        const Bytes& c = sec2.second;
        for (size_t j = 0x4C; j + 4 <= c.size(); j += 4) {
          if (be32(&c[j]) != record) continue;
          uint32_t ws = be32(&c[j - 0x4C + 0x34]), wt = be32(&c[j - 0x4C + 0x38]);
          if (ws <= 2) tex.wrapS = (int)ws;
          if (wt <= 2) tex.wrapT = (int)wt;
        }
      }
      out.push_back(tex);
    }
  }
}

// The archives of the courses themselves: two or three capitals and an
// underscore (YIA_cake.dat, MR_highway_long_A.dat, ...); AT_ is the attract
// film.
static bool course_archive(const std::string& name) {
  size_t n = 0;
  while (n < name.size() && name[n] >= 'A' && name[n] <= 'Z') n++;
  return (n == 2 || n == 3) && n < name.size() && name[n] == '_' && name.compare(0, 3, "AT_") != 0;
}

// The size a model texture is made at: --scale-courses for the courses'
// own, as long as no side passes 2048 texels.
static int model_scale(const Tex& t, const Options& o) {
  int s = t.course && o.scaleCourses ? o.scaleCourses : o.scale;
  while (s > 2 && std::max(t.e.w, t.e.h) * s > 2048) s /= 2;
  return s;
}

static void dat_textures(const Bytes& d, std::vector<Tex>& out, std::set<std::string>& seen, int& skipped, bool course,
                         std::set<std::pair<std::string, std::string>>& sources, const std::string& base) {
  static std::map<std::string, size_t> place;  // of a model texture in out
  uint32_t ds = be32(&d[4]), nrel = be32(&d[8]);
  if ((uint64_t)0x20 + ds + (uint64_t)nrel * 4 > d.size()) return;
  auto data = std::make_shared<Bytes>(d.begin() + 0x20, d.begin() + 0x20 + ds);
  const Bytes& b = *data;
  std::map<uint32_t, uint32_t> target;  // where a pointer is -> where it points
  for (uint32_t i = 0; i < nrel; i++) {
    uint32_t at = be32(&d[0x20 + ds + i * 4]);
    if ((uint64_t)at + 4 <= ds) target[at] = be32(&b[at]);
  }
  std::map<uint32_t, Tex> found;  // by the image record's offset
  for (auto& t : target) {
    uint32_t at = t.first, texels = t.second;
    if ((uint64_t)at + 0x18 > ds || target.count(at + 4) || target.count(at + 8)) continue;
    Entry e;
    e.w = be16(&b[at + 4]);
    e.h = be16(&b[at + 6]);
    e.fmt = (int)be32(&b[at + 8]);
    e.off = texels;
    uint32_t mip = be32(&b[at + 12]);
    Block blk;
    if (e.w < 1 || e.h < 1 || e.w > 1024 || e.h > 1024 || mip > 1 || !block_of(e.fmt, blk)) continue;
    if (e.fmt == 8 || e.fmt == 9 || e.fmt == 10) continue;  // none on this disc; they would need the palette record
    if ((uint64_t)texels + tex_size(e.w, e.h, e.fmt) > ds) continue;
    Tex tex;
    tex.data = data;
    tex.e = e;
    tex.model = true;
    tex.mipped = mip != 0;
    found[at] = tex;
  }
  std::set<uint32_t> used;
  // drawn both ways somewhere: repeating wins, a clamped use shows less of the edge
  auto merge = [](int have, uint32_t now) { return now == 1 || have == 1 ? 1 : now == 2 || have == 2 ? 2 : 0; };
  for (auto& t : target) {
    auto f = found.find(t.second);
    if (f == found.end()) continue;
    used.insert(t.second);
    if (t.first >= 0x4C) {  // the texture object that points here
      uint32_t ws = be32(&b[t.first - 0x4C + 0x34]), wt = be32(&b[t.first - 0x4C + 0x38]);
      if (ws <= 2) f->second.wrapS = merge(f->second.wrapS, ws);
      if (wt <= 2) f->second.wrapT = merge(f->second.wrapT, wt);
      // its flags: bits 20 to 23 say what its alpha does, 0 nothing
      if (ws <= 2 && wt <= 2 && (be32(&b[t.first - 0x4C + 0x40]) >> 20 & 15) == 0) f->second.colourAlone = true;
    }
  }
  for (uint32_t at : used) {
    Tex& tex = found[at];
    tex.stem = tex_key(*data, tex.e);
    if (tex.stem.empty()) {
      skipped++;
      continue;
    }
    tex.course = course;
    sources.insert({base, tex.stem});
    if (seen.insert(tex.stem).second) {
      place[tex.stem] = out.size();
      out.push_back(tex);
    } else if (auto at = place.find(tex.stem); at != place.end()) {
      // in another file too: what any of them needs (21 textures have smaller
      // levels in one file and none in the file read first)
      Tex& have = out[at->second];
      have.course |= course;
      have.mipped |= tex.mipped;
      have.colourAlone |= tex.colourAlone;
      have.wrapS = merge(have.wrapS, tex.wrapS);
      have.wrapT = merge(have.wrapT, tex.wrapT);
    }
  }
}

static uint64_t texels(const Tex& t) { return (uint64_t)t.e.w * t.e.h; }

static const char* const EXPORT_KINDS[] = {"rgb", "alpha", "models-rgb", "models-alpha"};

static void export_sprites(const Work& wk, const Options& o, int threads, uint64_t budget, bool sprites, bool models) {
  for (const char* kind : EXPORT_KINDS) fs::create_directories(upath(o.exportDir) / kind);
  std::vector<const Tex*> all;
  if (sprites)
    for (auto& t : wk.sprites) all.push_back(&t);
  if (models)
    for (auto& t : wk.models) all.push_back(&t);
  run_jobs(all.size(), threads, budget, [&](size_t i) { return texels(*all[i]); },
           [&](size_t i) { do_sprite(*all[i], o, fs::path(), o.scale, true); }, "export");
  say("note %d sprite textures exported", (int)all.size());
}

// sources.txt: which disc file each texture comes from. The game reads it
// (port/gfx/gx_shim.cpp) and, when the game opens one of these files, loads
// the file's enlarged textures at once, during the loading screen, instead of
// the first time each is drawn in the race.
// version 1 is the same list beside pictures that have not been brought up to
// date yet: the game uses it and starts --index-only
//
// Version 2 also leaves REPAIRED in the folder: a build from before it does
// not know version 2 and has version 1 written over it, and the pictures
// must not be repaired a second time when a newer build comes back.
static const char REPAIRED[] = "repaired.txt";
static void mark_repaired(const fs::path& dir) {
  FILE* f = open_file(dir / REPAIRED, "wb");
  const bool ok = f && fputs("2: mkgp2-hires is through with this folder and does not repair it again\n", f) >= 0;
  if (!f || fclose(f) != 0 || !ok) fail("cannot write %s", (dir / REPAIRED).u8string().c_str());
}
static void write_sources(const Work& wk, const fs::path& dir, int version = 2) {
  if (version >= 2) mark_repaired(dir);
  // first line: the format, which the game checks (gx_shim.cpp, SOURCES_HEADER)
  // written beside it and renamed, so that the game never reads half a file
  fs::path tmp = dir / ("sources.txt." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  FILE* f = open_file(tmp, "wb");
  if (!f) fail("cannot write %s", tmp.u8string().c_str());
  fprintf(f, "# mkgp2-hires sources %d: disc file, texture it holds (the game loads a file's textures when it opens it)\n",
          version);
  for (auto& s : wk.sources) fprintf(f, "%s %s\n", s.first.c_str(), s.second.c_str());
  std::error_code ec;
  const bool bad = ferror(f) != 0;
  if (fclose(f) != 0 || bad) {
    fs::remove(tmp, ec);
    fail("cannot write %s (disk full?)", tmp.u8string().c_str());
  }
  fs::rename(tmp, dir / "sources.txt", ec);
  if (ec) {
    fs::remove(tmp, ec);
    fail("cannot write %s", (dir / "sources.txt").u8string().c_str());
  }
}

// Has transparent texels an older program showed in another colour, beside
// others: the black ones were filled, and CMPR's were read as black.
static bool has_empty(const Tex& t) {
  std::vector<uint8_t> px = tex_decode(*t.data, t.e);
  size_t n = 0;
  for (size_t i = 0; i < px.size(); i += 4) n += !px[i + 3] && (t.e.fmt == 14 || (!px[i] && !px[i + 1] && !px[i + 2]));
  return n != 0 && n * 4 != px.size();
}

// ------------------------------------------- bringing an older folder up to date

// Somebody's folder may have taken an outside enlarger an hour, so no picture
// of it is lost: what is replaced stays, under its old name, in a folder
// beside (<folder>.before-repair, where the game does not look), and is only
// replaced once it is there. --restore puts it back.
//
// The run may end at any time. Each file is either the old or the new one (the
// new one is written beside it and renamed), and the kept one says which:
// where the two differ the file is done. So the next run goes on, and always
// starts from the kept picture, never from one it made.
class Repair {
public:
  explicit Repair(const fs::path& folder) {
    std::error_code ec;
    dir = fs::absolute(folder, ec).lexically_normal();
    if (!dir.has_filename()) dir = dir.parent_path();
  }
  ~Repair() {
    if (added) fclose(added);
#ifdef _WIN32
    if (lock != INVALID_HANDLE_VALUE) CloseHandle(lock);
#else
    if (lock >= 0) {
      if (held) unlink((dir / LOCK).c_str());
      close(lock);
    }
#endif
  }

  // false: another program is at this folder (error stays empty), or it
  // cannot be written in
  bool take() {
    const fs::path at = dir / LOCK;
#ifdef _WIN32
    lock = CreateFileW(at.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (lock == INVALID_HANDLE_VALUE) {
      if (GetLastError() != ERROR_SHARING_VIOLATION) stop("nothing can be written in %s", dir);
      return false;
    }
#else
    lock = open(at.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0644);
    if (lock < 0) {
      stop("nothing can be written in %s", dir);
      return false;
    }
    if (flock(lock, LOCK_EX | LOCK_NB) != 0) return false;
    held = true;
#endif
    return true;
  }

  // takes the folder and makes the one beside it
  bool begin() {
    std::error_code ec;
    if (!take()) return false;
    for (int n = 1;; n++) {
      kept = kept_folder(dir, n);
      if (!fs::exists(kept, ec) || fs::exists(kept / UNFINISHED, ec)) break;
    }
    fs::create_directories(kept, ec);
    if (!write_text(kept / UNFINISHED, "mkgp2-hires is not through yet, or was ended; the game's next start goes on.\n") ||
        !write_text(kept / "README.txt",
                    "The pictures of the folder beside this one that mkgp2-hires replaced, as they were before.\n"
                    "To put them back:   mkgp2-hires --restore <that folder>\n"
                    "When the new ones are right this folder can be deleted.\n\n"
                    u8"隣の hires フォルダーで、mkgp2-hires が差し替えた絵の、差し替える前のものです。\n"
                    u8"元に戻すには:   mkgp2-hires --restore <hires フォルダー>\n"
                    u8"新しい絵に問題がなければ、このフォルダーは消してかまいません。\n")) {
      stop("the old pictures cannot be kept in %s (folder not writable, or disk full); nothing was changed", kept);
      return false;
    }
    return true;
  }

  // all through: the kept ones stay, without the mark
  void finish() {
    std::error_code ec;
    if (added) fclose(added);
    added = nullptr;
    fs::remove(kept / UNFINISHED, ec);
    if (kept_any) return;
    bool any = false;
    for (auto it = fs::recursive_directory_iterator(kept, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
      any |= it->path().filename() != "README.txt" && !it->is_directory(ec);
    if (!any) fs::remove_all(kept, ec);
  }

  bool ok() const { return !stopped; }
  std::string why() {
    std::lock_guard<std::mutex> g(m);
    return error;
  }
  fs::path kept_in() const { return kept; }

  // the picture as it was before the repair
  fs::path before(const fs::path& name) const {
    std::error_code ec;
    return fs::exists(kept / name, ec) ? kept / name : dir / name;
  }

  // a run before this one got through with it (or somebody put another there since)
  bool done(const fs::path& name) const {
    std::error_code ec;
    if (!fs::exists(kept / name, ec) || !fs::exists(dir / name, ec)) return false;
    if (fs::equivalent(kept / name, dir / name, ec)) return false;
    return !same_bytes(kept / name, dir / name);
  }

  // false: not replaced, and nothing more will be
  bool put(const fs::path& name, const Picture& p) {
    if (stopped || !gate()) return false;
    if (done(name)) return true;
    const Bytes png = encode_png(p);
    std::error_code ec;
    const fs::path to = dir / name, keep = kept / name;
    if (fs::exists(to, ec)) {
      if (!fs::exists(keep, ec) && !keep_file(to, keep))
        return stop("the old picture cannot be kept in %s (folder not writable, or disk full); it was not changed", keep);
      kept_any = true;
    } else if (!fs::exists(keep, ec)) {
      std::lock_guard<std::mutex> g(m);
      if (!added) added = open_file(kept / "added.txt", "ab");
      if (!added || fprintf(added, "%s\n", name.generic_u8string().c_str()) < 0 || fflush(added) != 0)
        return stop_locked("the list of new pictures cannot be written in %s", kept);
      kept_any = true;
    }
    fs::path fresh = to;
    fresh += ".new";
    if (!room(to, png.size()) || !write_bytes(fresh, png)) {
      fs::remove(fresh, ec);
      return stop("%s cannot be written (disk full?); the old one stays", to);
    }
    fs::rename(fresh, to, ec);
    for (int i = 0; ec && i < 40; i++) {  // the game may be reading it
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      fs::rename(fresh, to, ec);
    }
    if (ec) {
      fs::remove(fresh, ec);
      return stop("%s cannot be replaced (read-only, or open in another program); the old one stays", to);
    }
    return true;
  }

  static fs::path kept_folder(const fs::path& dir, int n) {
    fs::path k = dir;
    k += n == 1 ? ".before-repair" : ".before-repair-" + std::to_string(n);
    return k;
  }

  static constexpr const char* UNFINISHED = "unfinished.txt";
  static constexpr const char* LOCK = "repair.lock";

private:
  static constexpr uint64_t SPARE = 200ull << 20;  // room left alone on the disk

  static bool room(const fs::path& at, uint64_t bytes) {
    std::error_code ec;
    const auto s = fs::space(at.parent_path(), ec);
    return ec || s.available >= bytes + SPARE;
  }

  // through to the disk, so that a power cut leaves no empty picture either
  static bool write_bytes(const fs::path& to, const Bytes& b) {
    FILE* f = open_file(to, "wb");
    if (!f) return false;
    bool ok = fwrite(b.data(), 1, b.size(), f) == b.size() && fflush(f) == 0;
    if (ok && b.size() > 64 * 1024) {  // (the characters, small and quickly made again, are left to the system)
#ifdef _WIN32
      ok = _commit(_fileno(f)) == 0;
#else
      ok = fsync(fileno(f)) == 0;
#endif
    }
    return fclose(f) == 0 && ok;
  }

  static bool write_text(const fs::path& to, const char* text) {
    return write_bytes(to, Bytes((const uint8_t*)text, (const uint8_t*)text + strlen(text)));
  }
#if defined(__cpp_char8_t)
  static bool write_text(const fs::path& to, const char8_t* text) { return write_text(to, (const char*)text); }
#endif

  static bool read_bytes(const fs::path& from, Bytes& b) {
    FILE* f = open_file(from, "rb");
    if (!f) return false;
    uint8_t part[65536];
    for (size_t n; (n = fread(part, 1, sizeof part, f)) != 0;) b.insert(b.end(), part, part + n);
    bool ok = !ferror(f);
    fclose(f);
    return ok;
  }
  static bool same_bytes(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    if (fs::file_size(a, ec) != fs::file_size(b, ec)) return false;
    Bytes x, y;
    return read_bytes(a, x) && read_bytes(b, y) && x == y;
  }

  // A second name for the same file where the disk can (NTFS): it takes no
  // room and the old bytes are not touched. A copy elsewhere (exFAT).
  static bool keep_file(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    fs::create_directories(to.parent_path(), ec);
    fs::create_hard_link(from, to, ec);
    if (!ec) return true;
    Bytes b;
    fs::path part = to;
    part += ".new";
    if (read_bytes(from, b) && room(to, b.size()) && write_bytes(part, b) && same_bytes(from, part)) {
      fs::rename(part, to, ec);
      if (!ec) return true;
    }
    fs::remove(part, ec);
    return false;
  }

  bool stop(const char* fmt, const fs::path& what) {
    std::lock_guard<std::mutex> g(m);
    return stop_locked(fmt, what);
  }
  bool stop_locked(const char* fmt, const fs::path& what) {
    if (!stopped) {
      char text[1200];
      snprintf(text, sizeof text, fmt, what.u8string().c_str());
      error = text;
      stopped = true;
    }
    return false;
  }

  fs::path dir, kept;
  std::mutex m;
  std::string error;
  std::atomic<bool> stopped{false}, kept_any{false};
  FILE* added = nullptr;
#ifdef _WIN32
  HANDLE lock = INVALID_HANDLE_VALUE;
#else
  int lock = -1;
  bool held = false;
#endif
};

// Puts the pictures the last repair replaced back and takes the ones it added
// away. sources.txt stays (its first line says version 2), so the game does
// not start the repair again.
static void restore_folder(const fs::path& folder) {
  std::error_code ec;
  fs::path dir = fs::absolute(folder, ec).lexically_normal();
  if (!dir.has_filename()) dir = dir.parent_path();
  int n = 0;
  while (fs::exists(Repair::kept_folder(dir, n + 1), ec)) n++;
  if (n == 0) fail("there is no %s: nothing was replaced, or it was deleted", Repair::kept_folder(dir, 1).u8string().c_str());
  const fs::path kept = Repair::kept_folder(dir, n);
  Repair here(dir);
  if (!here.take()) fail("%s", here.ok() ? "another mkgp2-hires is at this folder (end the game first)" : here.why().c_str());
  mark_repaired(dir);
  // the list first: a run that was cut off left version 1, which the game would repair again
  Bytes list;
  if (FILE* f = open_file(dir / "sources.txt", "rb")) {
    uint8_t part[65536];
    for (size_t k; (k = fread(part, 1, sizeof part, f)) != 0;) list.insert(list.end(), part, part + k);
    fclose(f);
  }
  static const char one[] = "# mkgp2-hires sources 1:";
  if (list.size() > sizeof one && memcmp(list.data(), one, sizeof one - 1) == 0) {
    list[sizeof one - 3] = '2';
    FILE* f = open_file(dir / "sources.txt.new", "wb");
    bool ok = f && fwrite(list.data(), 1, list.size(), f) == list.size();
    if (f) ok = fclose(f) == 0 && ok;
    if (ok) fs::rename(dir / "sources.txt.new", dir / "sources.txt", ec);
    if (!ok || ec) fail("cannot write %s", (dir / "sources.txt").u8string().c_str());
  }
  int back = 0, gone = 0;
  std::vector<fs::path> files;
  for (auto it = fs::recursive_directory_iterator(kept, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
    if (it->path().extension() == ".png") files.push_back(it->path());
  for (auto& from : files) {
    const fs::path to = dir / from.lexically_relative(kept);
    fs::rename(from, to, ec);
    if (ec) fail("%s cannot be put back (is the game running?); start this again", to.u8string().c_str());
    back++;
  }
  if (FILE* f = open_file(kept / "added.txt", "rb")) {
    char line[512];
    while (fgets(line, sizeof line, f)) {
      line[strcspn(line, "\r\n")] = 0;
      if (*line && !strstr(line, "..")) gone += fs::remove(dir / upath(line), ec);
    }
    fclose(f);
  }
  fs::remove_all(kept, ec);
  say("note %d pictures put back, %d taken away", back, gone);
}

static bool load_picture(const fs::path& path, Picture& p) {
  FILE* f = open_file(path, "rb");
  if (!f) return false;
  int w = 0, h = 0, n = 0;
  unsigned char* px = stbi_load_from_file(f, &w, &h, &n, 4);
  fclose(f);
  if (!px) return false;
  p = to_picture(std::vector<uint8_t>(px, px + (size_t)w * h * 4), w, h);
  stbi_image_free(px);
  return true;
}

// Mean difference of two pictures of one size, all channels.
static float mean_difference(const Picture& a, const Picture& b) {
  if (a.w() != b.w() || a.h() != b.h()) return 255;
  double sum = 0;
  for (int c = 0; c < 4; c++)
    for (size_t i = 0; i < a.c[c].v.size(); i++) sum += std::fabs(a.c[c].v[i] - b.c[c].v[i]);
  return (float)(sum / (4.0 * a.c[0].v.size()));
}

// Mean over 5x5 texels (fewer at the edge of the picture).
static Plane around(const Plane& a) {
  const int w = a.w, h = a.h;
  Plane row(w, h), r(w, h);
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++)
      for (int i = std::max(x - 2, 0); i <= std::min(x + 2, w - 1); i++) row.at(x, y) += a.at(i, y);
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {
      const int up = std::max(y - 2, 0), down = std::min(y + 2, h - 1);
      for (int j = up; j <= down; j++) r.at(x, y) += row.at(x, j);
      r.at(x, y) /= (float)((down - up + 1) * (std::min(x + 2, w - 1) - std::max(x - 2, 0) + 1));
    }
  return r;
}

// What a picture is beside the texture it stands for, both at the texture's size.
// Colour and shape are means over some texels around: a neural enlarger takes
// dots and grain away, moves thin lines and sharpens, all of which is gone in
// the mean, while another drawing stays another one.
struct Against {
  float colour = 0;  // mean difference of the colour where the texture is opaque
  float empty = 0;   // and where it is transparent (texel by texel)
  float shape = 0;   // share of the texels where the alpha is another one
};
static Against against(const Picture& p, const std::vector<uint8_t>& own, int w, int h) {
  const int s = p.w() / w;
  Against r;
  Plane off[4], full(w, h);  // the differences, colour only where the texture is opaque
  for (auto& o : off) o = Plane(w, h);
  double empty = 0;
  size_t opaque = 0, clear = 0;
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {
      float d[4] = {};
      const uint8_t* o = &own[((size_t)y * w + x) * 4];
      for (int c = 0; c < 4; c++) {
        for (int j = 0; j < s; j++)
          for (int i = 0; i < s; i++) d[c] += p.c[c].at(x * s + i, y * s + j);
        d[c] = d[c] / (float)(s * s) - o[c];
      }
      if (o[3] >= 128) {
        for (int c = 0; c < 3; c++) off[c].at(x, y) = d[c];
        full.at(x, y) = 1;
        opaque++;
      }
      if (o[3] == 0) empty += (std::fabs(d[0]) + std::fabs(d[1]) + std::fabs(d[2])) / 3, clear++;
      off[3].at(x, y) = d[3];
    }
  for (auto& o : off) o = around(o);
  const Plane share = around(full);
  double colour = 0;
  size_t other = 0;
  for (size_t i = 0; i < full.v.size(); i++) {
    if (full.v[i] > 0) colour += (std::fabs(off[0].v[i]) + std::fabs(off[1].v[i]) + std::fabs(off[2].v[i])) / (3 * share.v[i]);
    other += std::fabs(off[3].v[i]) > 64;
  }
  r.colour = opaque ? (float)(colour / opaque) : 0;
  r.empty = clear ? (float)(empty / clear) : 0;
  r.shape = (float)other / (float)(w * h);
  return r;
}
// How far from grey a picture is, on average.
static float tint(const Picture& p) {
  double sum = 0;
  for (size_t i = 0; i < p.c[0].v.size(); i++) {
    const float r = p.c[0].v[i], g = p.c[1].v[i], b = p.c[2].v[i];
    sum += std::max(r, std::max(g, b)) - std::min(r, std::min(g, b));
  }
  return (float)(sum / p.c[0].v.size());
}
// More than any enlarger changes: somebody drew another picture.
static bool drawn_anew(const Against& a) { return a.colour > 16 || a.shape > 0.03f; }

static fs::path level_name(const Tex& t, int level) {
  std::string n = t.stem + (level ? "_mip" + std::to_string(level) : "") + ".png";
  return t.model ? fs::path("models") / n : fs::path(n);
}

struct RepairCounts {
  std::atomic<int> characters{0}, light{0}, edges{0}, levels{0}, others{0};
};

// The characters of a folder made before. Only those that are this program's
// (four times, two smaller levels, and the picture it made then).
static void repair_glyph(const GlyphJob& j, Repair& r, RepairCounts& n) {
  Picture main, outline, had;
  auto there = [&](const Tex& t) {
    std::error_code ec;
    return load_picture(r.before(level_name(t, 0)), had) && had.w() == t.e.w * FONT_SCALE && had.h() == t.e.h * FONT_SCALE &&
           fs::exists(r.before(level_name(t, 2)), ec);
  };
  if (!there(j.main)) return;
  Picture hadMain = had;
  if (j.hasOutline && !there(j.outline)) return;
  glyph_pictures(j, true, main, outline);
  const bool ours = mean_difference(hadMain, main) <= 4 && (!j.hasOutline || mean_difference(had, outline) <= 4);
  glyph_pictures(j, false, main, outline);
  if (!ours) {
    // (made by the present program already, or somebody's own)
    n.others += mean_difference(hadMain, main) > 1 || (j.hasOutline && mean_difference(had, outline) > 1);
    return;
  }
  auto put = [&](const Tex& t, Picture& p) {
    for (int level = 0; level <= 2; level++) {
      if (level)
        for (auto& c : p.c) c = halve(c);
      if (!r.put(level_name(t, level), p)) return false;
    }
    return true;
  };
  if (put(j.main, main) && (!j.hasOutline || put(j.outline, outline))) n.characters++;
}

// A model's texture (or a sprite without an alpha of its own), whoever
// enlarged it: what is right about it stays.
static void repair_texture(const Tex& t, Repair& r, RepairCounts& n) {
  const std::vector<uint8_t> own = tex_decode(*t.data, t.e);
  const bool light = t.colourAlone && has_empty(t), cut = !t.colourAlone && t.model && is_cutout(own);
  if (!light && !cut && !t.mipped) return;
  std::error_code ec;
  Picture p;
  if (!load_picture(r.before(level_name(t, 0)), p)) return;
  const int s = p.w() / t.e.w;
  if (s < 2 || p.w() != t.e.w * s || p.h() != t.e.h * s) return;
  int have = 0;  // smaller levels in the folder
  while (fs::exists(r.before(level_name(t, have + 1)), ec)) have++;
  const int want = t.mipped ? std::max(have, mip_levels(t, s)) : have;
  bool again = false, edge = false;
  const Against a = against(p, own, t.e.w, t.e.h);
  if (light && a.empty > 8) {
    // The empty texels had been filled with what is beside them, and they
    // are seen. The rest of the picture stays.
    // In I4 and I8 the colour is the alpha: an old picture's, filled in the
    // empty part, is far off at every thin line, so the shape alone decides,
    // unless somebody coloured it.
    const bool intensity = t.e.fmt == 0 || t.e.fmt == 1;
    Against shape = a;
    if (intensity) shape.colour = 0;
    if (drawn_anew(shape) || (intensity && tint(p) > 12)) {
      n.others++;
      return;
    }
    if (intensity) {
      for (int c = 0; c < 3; c++) p.c[c] = p.c[3];  // the alpha is the colour
    } else {
      const Picture q = t.model ? enlarge_model(t, own, s) : enlarge_sprite(own, t.e.w, t.e.h, s, t.e.fmt, false);
      for (int c = 0; c < 3; c++)
        for (size_t i = 0; i < p.c[c].v.size(); i++) {
          const float k = p.c[3].v[i] / 255;
          p.c[c].v[i] = q.c[c].v[i] + (p.c[c].v[i] - q.c[c].v[i]) * k;
        }
    }
    again = true;
  }
  auto faint = [&](const Picture& q) {  // an edge that is steep already has none (or hardly any) of these
    for (float v : q.c[3].v)
      if (v > 0 && v < 48) return true;
    return false;
  };
  if (cut) {
    edge = faint(p);
    for (int level = 1; level <= have && !edge; level++) {
      Picture q;
      if (!load_picture(r.before(level_name(t, level)), q) || q.w() < t.e.w) break;
      edge = faint(q);
    }
  }
  if (!again && !edge && have >= want) return;
  if (!again && drawn_anew(a)) {
    n.others++;
    return;
  }
  bool changed = false, added = false;
  for (int level = 0; level <= want; level++) {
    if (level)
      for (auto& c : p.c) c = halve(c);
    const bool larger = p.w() >= t.e.w;
    if (edge && larger) {
      // its own smaller picture stays, with another edge
      Picture q;
      if (level && level <= have && load_picture(r.before(level_name(t, level)), q) && q.w() == p.w() && q.h() == p.h()) {
        for (int c = 0; c < 3; c++) p.c[c] = q.c[c];
        p.c[3] = q.c[3];
      }
      cut_edge(p.c[3], own);
    }
    const bool isNew = level > have;
    if (!again && !isNew && !(edge && larger)) continue;
    if (!r.put(level_name(t, level), p)) return;
    (isNew ? added : changed) = true;
  }
  if (again) n.light++;
  if (edge && changed) n.edges++;
  if (added) n.levels++;
}

// false: not through (said why)
static bool update_folder(const Work& wk, const fs::path& dir, int threads, uint64_t budget) {
  Repair r(dir);
  if (!r.begin()) {
    if (r.ok()) say("note another mkgp2-hires is at this folder");
    else say("error %s", r.why().c_str());
    return false;
  }
  RepairCounts n;
  auto go = [&] { return r.ok() && gate(); };
  run_jobs(wk.glyphs.size(), threads, budget, [&](size_t) { return (uint64_t)1; },
           [&](size_t i) {
             if (go()) repair_glyph(wk.glyphs[i], r, n);
           },
           "fonts");
  std::vector<const Tex*> all;
  for (auto& t : wk.models) all.push_back(&t);
  for (auto& t : wk.sprites)
    if (t.colourAlone) all.push_back(&t);
  run_jobs(all.size(), threads, budget, [&](size_t i) { return texels(*all[i]) * 4; },
           [&](size_t i) {
             if (go()) repair_texture(*all[i], r, n);
           },
           "textures");
  say("note repaired: %d characters, %d textures of light, %d cut out textures; %d textures given their smaller levels",
      n.characters.load(), n.light.load(), n.edges.load(), n.levels.load());
  if (n.others) say("note %d pictures are somebody's own and stay as they are", n.others.load());
  if (!r.ok()) {
    say("error %s", r.why().c_str());
    return false;
  }
  if (!gate()) return false;
  const std::string kept = r.kept_in().u8string();
  write_sources(wk, dir);
  r.finish();
  std::error_code ec;
  if (fs::exists(upath(kept), ec)) say("note the pictures as they were are kept in %s", kept.c_str());
  return true;
}

static void make_pack(const Work& wk, const Options& o, const fs::path& outDir, int threads, uint64_t budget) {
  fs::create_directories(outDir);
  write_sources(wk, outDir);
  if (!wk.models.empty()) fs::create_directories(outDir / "models");
  say("note %d sprite textures (x%d), %d characters (x%d), %d model textures, %d files skipped",
      (int)(wk.sprites.size() + wk.strayOutlines.size()), o.scale, (int)wk.glyphs.size(), FONT_SCALE, (int)wk.models.size(),
      wk.skipped);
  std::atomic<int> larger{0};
  run_jobs(wk.glyphs.size(), threads, budget, [&](size_t) { return (uint64_t)1; },
           [&](size_t i) { larger += do_glyph(wk.glyphs[i], outDir) ? 1 : 0; }, "fonts");
  Options plain = o;
  plain.exportDir.clear();
  run_jobs(wk.strayOutlines.size(), threads, budget, [&](size_t i) { return texels(wk.strayOutlines[i]); },
           [&](size_t i) { do_sprite(wk.strayOutlines[i], plain, outDir, FONT_SCALE, false); }, "fonts");
  run_jobs(wk.sprites.size(), threads, budget, [&](size_t i) { return texels(wk.sprites[i]); },
           [&](size_t i) { do_sprite(wk.sprites[i], plain, outDir, o.scale, true); },
           o.importDir.empty() ? "sprites" : "import");
  if (o.scaleCourses) {
    uint64_t n = 0, before = 0, after = 0;
    for (auto& t : wk.models) {
      if (!t.course) continue;
      int sc = model_scale(t, o);
      n++;
      before += texels(t) * o.scale * o.scale;
      after += texels(t) * sc * sc;
    }
    say("note course textures: %d, %d MB of texels at x%d, %d MB as asked", (int)n, (int)(before * 4 >> 20), o.scale,
        (int)(after * 4 >> 20));
  }
  run_jobs(wk.models.size(), threads, budget,
           [&](size_t i) {
             int sc = model_scale(wk.models[i], o);
             return texels(wk.models[i]) * (sc * sc / 4);
           },
           [&](size_t i) { do_sprite(wk.models[i], plain, outDir, model_scale(wk.models[i], o), true); },
           o.importDir.empty() ? "models" : "import-models");
  say("note characters: %d enlarged from their own bitmap, %d of the 16 pixel font from the 24 pixel bitmap",
      (int)wk.glyphs.size() - larger.load(), larger.load());
}

// --------------------------------------------------------------- the check

// How far an enlarged picture, reduced to the texture's own size, is from the
// texture: the largest difference (0..255) of a 3x3 texel average, of the
// colour as it is seen (times alpha) and of the alpha. An enlargement that
// only sharpens stays near 0; a lost dot pattern, a thinner outline, a shifted
// or a wrong picture does not.
struct Deviation {
  float seen = 0, alpha = 0;
  int x = 0, y = 0;  // where the larger of the two is
  double area = 0;  // share of the texels where either is over 24
};

static bool load_reduced(const fs::path& path, int w, int h, Picture& out, int& scale) {
  FILE* f = open_file(path, "rb");
  if (!f) return false;
  int iw = 0, ih = 0, n = 0;
  unsigned char* px = stbi_load_from_file(f, &iw, &ih, &n, 4);
  fclose(f);
  if (!px) return false;
  scale = iw / w;
  bool ok = scale >= 1 && iw == w * scale && ih == h * scale;
  if (ok) {
    for (auto& c : out.c) c = Plane(w, h);
    float k = 1.f / (scale * scale);
    for (int y = 0; y < ih; y++)
      for (int x = 0; x < iw; x++) {
        const unsigned char* p = px + ((size_t)y * iw + x) * 4;
        size_t at = (size_t)(y / scale) * w + x / scale;
        for (int c = 0; c < 3; c++) out.c[c].v[at] += p[c] * (p[3] / 255.f) * k;  // times alpha
        out.c[3].v[at] += p[3] * k;
      }
  }
  stbi_image_free(px);
  return ok;
}

static Deviation deviation(const std::vector<uint8_t>& px, int w, int h, const Picture& big) {
  Deviation d;
  std::vector<uint8_t> over((size_t)w * h);
  for (int c = 0; c < 4; c++) {
    Plane e(w, h);
    for (size_t i = 0; i < e.v.size(); i++)
      e.v[i] = big.c[c].v[i] - (c == 3 ? (float)px[i * 4 + 3] : px[i * 4 + c] * (px[i * 4 + 3] / 255.f));
    for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++) {
        float sum = 0;
        for (int j = -1; j <= 1; j++)
          for (int i = -1; i <= 1; i++) sum += e.at(std::min(std::max(x + i, 0), w - 1), std::min(std::max(y + j, 0), h - 1));
        sum = std::fabs(sum / 9);
        if (sum > std::max(d.seen, d.alpha)) d.x = x, d.y = y;
        float& worst = c == 3 ? d.alpha : d.seen;
        worst = std::max(worst, sum);
        if (sum > 24) over[(size_t)y * w + x] = 1;
      }
  }
  size_t n = 0;
  for (uint8_t v : over) n += v;
  d.area = (double)n / over.size();
  return d;
}

// The texture (each texel a square) and its picture beside it, over grey
// squares where they are transparent.
static void side_by_side(const fs::path& to, const fs::path& picture, const std::vector<uint8_t>& px, int w, int h) {
  FILE* f = open_file(picture, "rb");
  if (!f) return;
  int iw = 0, ih = 0, n = 0;
  unsigned char* big = stbi_load_from_file(f, &iw, &ih, &n, 4);
  fclose(f);
  if (!big) return;
  Picture out;
  for (auto& c : out.c) c = Plane(iw * 2 + 8, ih, 255);
  for (int y = 0; y < ih; y++)
    for (int x = 0; x < iw; x++) {
      float back = ((x / 16 + y / 16) & 1) ? 112.f : 144.f;
      const uint8_t* a = &px[((size_t)(y * (int64_t)h / ih) * w + (size_t)(x * (int64_t)w / iw)) * 4];
      const uint8_t* b = big + ((size_t)y * iw + x) * 4;
      for (int c = 0; c < 3; c++) {
        out.c[c].at(x, y) = back + (a[c] - back) * (a[3] / 255.f);
        out.c[c].at(x + iw + 8, y) = back + (b[c] - back) * (b[3] / 255.f);
      }
    }
  stbi_image_free(big);
  write_png(to, out, 3);
}

static void check_pack(const Work& wk, const Options& o, int threads, uint64_t budget) {
  struct Row {
    const Tex* t;
    const char* kind;
    bool there = false;
    int scale = 0;
    Deviation d;
  };
  std::vector<Row> rows;
  auto add = [&](const Tex& t, const char* kind) {
    Row r;
    r.t = &t;
    r.kind = kind;
    rows.push_back(r);
  };
  for (auto& t : wk.sprites) add(t, "sprite");
  for (auto& t : wk.strayOutlines) add(t, "font");
  for (auto& g : wk.glyphs) {
    add(g.main, "font");
    if (g.hasOutline) add(g.outline, "outline");
  }
  for (auto& t : wk.models) add(t, "model");
  fs::path dir = upath(o.checkDir);
  auto path_of = [&](const Tex& t) {
    fs::path p = dir / (t.stem + ".png");
    std::error_code ec;
    return t.model && !fs::exists(p, ec) ? dir / "models" / (t.stem + ".png") : p;
  };
  run_jobs(rows.size(), threads, budget, [&](size_t i) { return texels(*rows[i].t) * 4; },
           [&](size_t i) {
             Row& r = rows[i];
             Picture p;
             r.there = load_reduced(path_of(*r.t), r.t->e.w, r.t->e.h, p, r.scale);
             if (r.there) r.d = deviation(tex_decode(*r.t->data, r.t->e), r.t->e.w, r.t->e.h, p);
           },
           "check");
  std::map<std::string, std::string> from;  // one disc file of each texture
  for (auto& s : wk.sources) from.insert({s.second, s.first});
  auto key = [](const Row& r) { return r.there ? std::max(r.d.seen, r.d.alpha) : 1000.f; };
  std::stable_sort(rows.begin(), rows.end(), [&](const Row& a, const Row& b) { return key(a) > key(b); });
  fs::path list = dir / "check.txt";
  if (!o.picturesDir.empty()) {
    fs::create_directories(upath(o.picturesDir));
    list = upath(o.picturesDir) / "check.txt";
  }
  FILE* f = open_file(list, "wb");
  if (!f) fail("cannot write %s", list.u8string().c_str());
  fprintf(f, "# colour alpha area%% at kind size texture disc-file\n");
  int missing = 0, shown = 0, count[4] = {};
  for (auto& r : rows) {
    const char* file = from.count(r.t->stem) ? from[r.t->stem].c_str() : "-";
    if (!r.there) {
      missing++;
      fprintf(f, "missing %s %s %s\n", r.kind, r.t->stem.c_str(), file);
      continue;
    }
    float k = key(r);
    count[k > 48 ? 0 : k > 24 ? 1 : k > 12 ? 2 : 3]++;
    fprintf(f, "%5.1f %5.1f %5.1f %4d,%-4d %-7s x%d %s %s\n", r.d.seen, r.d.alpha, r.d.area * 100, r.d.x, r.d.y, r.kind, r.scale, r.t->stem.c_str(), file);
    if (!o.picturesDir.empty() && shown < 60) {
      char name[32];
      snprintf(name, sizeof name, "%02d_", ++shown);
      side_by_side(upath(o.picturesDir) / (name + r.t->stem + ".png"), path_of(*r.t), tex_decode(*r.t->data, r.t->e), r.t->e.w, r.t->e.h);
    }
  }
  fclose(f);
  say("note %d textures: %d without a picture; difference over 48: %d, over 24: %d, over 12: %d, less: %d", (int)rows.size(),
      missing, count[0], count[1], count[2], count[3]);
  say("note list in %s", list.u8string().c_str());
}

// ------------------------------------------------- the outside enlarger (AI)
//
// realesrgan-ncnn-vulkan (Real-ESRGAN, BSD 3-clause): a Vulkan program that
// enlarges a folder of pictures four times with a neural network. It is not
// part of the port; with --download it is fetched from the project's GitHub
// releases into the tool folder, on the player's say-so.

static const char TOOL_URL[] =
    "https://github.com/xinntao/Real-ESRGAN/releases/download/v0.2.5.0/realesrgan-ncnn-vulkan-20220424-windows.zip";
static const char TOOL_EXE[] = "realesrgan-ncnn-vulkan.exe";

static fs::path find_tool(const fs::path& dir) {
  std::error_code ec;
  if (!fs::is_directory(dir, ec)) return fs::path();
  for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
    if (it->path().filename() == TOOL_EXE) return it->path();
  return fs::path();
}

static bool read_file(const fs::path& p, Bytes& out) {
  FILE* f = open_file(p, "rb");
  if (!f) return false;
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  out.resize(n > 0 ? (size_t)n : 0);
  bool ok = n >= 0 && fread(out.data(), 1, out.size(), f) == out.size();
  fclose(f);
  return ok;
}

// Unpacks a zip archive (stored and deflated members) into a folder.
static bool unzip(const fs::path& zip, const fs::path& dest) {
  Bytes z;
  if (!read_file(zip, z) || z.size() < 22) return false;
  auto le16 = [&](size_t o) { return (uint32_t)z[o] | (z[o + 1] << 8); };
  auto le32 = [&](size_t o) { return (uint32_t)z[o] | (z[o + 1] << 8) | (z[o + 2] << 16) | ((uint32_t)z[o + 3] << 24); };
  size_t eocd = z.size() - 22;
  while (le32(eocd) != 0x06054b50) {
    if (eocd == 0 || z.size() - eocd > 66000) return false;
    eocd--;
  }
  uint32_t count = le16(eocd + 10);
  size_t p = le32(eocd + 16);
  for (uint32_t i = 0; i < count; i++) {
    if (p + 46 > z.size() || le32(p) != 0x02014b50) return false;
    uint32_t method = le16(p + 10), csize = le32(p + 20), usize = le32(p + 24);
    uint32_t nlen = le16(p + 28), xlen = le16(p + 30), clen = le16(p + 32), local = le32(p + 42);
    std::string name((const char*)&z[p + 46], nlen);
    p += 46 + nlen + xlen + clen;
    if (name.find("..") != std::string::npos || name.empty() || name[0] == '/' || name.find(':') != std::string::npos) return false;
    fs::path target = dest / upath(name);
    if (name.back() == '/') {
      fs::create_directories(target);
      continue;
    }
    if (local + 30 > z.size() || le32(local) != 0x04034b50) return false;
    size_t data = local + 30 + le16(local + 26) + le16(local + 28);
    if (data + csize > z.size()) return false;
    fs::create_directories(target.parent_path());
    FILE* f = open_file(target, "wb");
    if (!f) return false;
    bool ok = true;
    if (method == 0) {
      ok = fwrite(&z[data], 1, csize, f) == csize;
    } else if (method == 8) {
      int len = 0;
      char* u = stbi_zlib_decode_malloc_guesssize_headerflag((const char*)&z[data], (int)csize, (int)usize + 16, &len, 0);
      ok = u && (uint32_t)len == usize && fwrite(u, 1, len, f) == (size_t)len;
      free(u);
    } else {
      ok = false;
    }
    fclose(f);
    if (!ok) return false;
  }
  return true;
}

static size_t count_png(const fs::path& dir) {
  size_t n = 0;
  std::error_code ec;
  for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
    if (it->path().extension() == ".png") n++;
  return n;
}

#ifdef _WIN32
static std::wstring quote(const std::wstring& s) { return L"\"" + s + L"\""; }

// Runs the enlarger on one folder; progress from the number of pictures it
// has written. The child dies with this process (job object), so that a
// cancel from the settings program stops the GPU work too.
static bool run_tool(const fs::path& exe0, const fs::path& in0, const fs::path& out0, const std::string& model, int tile) {
  // it is started in its own folder, so no path may be relative to ours
  fs::path exe = fs::absolute(exe0), in = fs::absolute(in0), out = fs::absolute(out0);
  size_t total = std::max<size_t>(count_png(in), 1);
  std::wstring cmd = quote(exe.wstring()) + L" -i " + quote(in.wstring()) + L" -o " + quote(out.wstring()) + L" -n " +
                     std::wstring(model.begin(), model.end()) + L" -m " + quote((exe.parent_path() / "models").wstring()) +
                     L" -s 4 -f png -t " + std::to_wstring(tile);
  HANDLE job = CreateJobObjectW(nullptr, nullptr);
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION info = {};
  info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof info);
  STARTUPINFOW si = {};
  si.cb = sizeof si;
  si.dwFlags = STARTF_USESTDHANDLES;
  SECURITY_ATTRIBUTES sa = {sizeof sa, nullptr, TRUE};
  HANDLE nul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
  si.hStdOutput = si.hStdError = nul;  // it prints a line per tile
  PROCESS_INFORMATION pi = {};
  std::vector<wchar_t> buf(cmd.begin(), cmd.end());
  buf.push_back(0);
  if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr,
                      exe.parent_path().c_str(), &si, &pi)) {
    CloseHandle(nul);
    CloseHandle(job);
    return false;
  }
  AssignProcessToJobObject(job, pi.hProcess);
  ResumeThread(pi.hThread);
  int last = -1;
  while (WaitForSingleObject(pi.hProcess, 1000) == WAIT_TIMEOUT) {
    int percent = (int)(100 * std::min(count_png(out), total) / total);
    if (percent != last) say("progress %d", last = percent);
  }
  DWORD code = 1;
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  CloseHandle(nul);
  CloseHandle(job);
  // the program's exit code is not dependable; what counts is that every picture is there
  return count_png(out) >= count_png(in);
}

static bool download(const fs::path& dest) {
  std::wstring url(TOOL_URL, TOOL_URL + strlen(TOOL_URL));
  return URLDownloadToFileW(nullptr, url.c_str(), dest.c_str(), 0, nullptr) == S_OK;
}
#endif

static void ai_enlarge(const Options& o, const fs::path& work) {
#ifdef _WIN32
  fs::path toolDir = o.tool.empty() ? work / "tool" : upath(o.tool);
  fs::path exe = find_tool(toolDir);
  if (exe.empty()) {
    if (!o.download) fail("the enlarger is not in %s (start with --download to fetch it from %s)", toolDir.u8string().c_str(), TOOL_URL);
    say("stage download");
    fs::create_directories(toolDir);
    fs::path zip = work / "realesrgan.zip";
    if (!download(zip)) fail("the download failed: %s", TOOL_URL);
    if (!unzip(zip, toolDir)) fail("the downloaded archive could not be unpacked");
    std::error_code ec;
    fs::remove(zip, ec);
    exe = find_tool(toolDir);
    if (exe.empty()) fail("the downloaded archive holds no %s", TOOL_EXE);
  }
  for (const char* kind : EXPORT_KINDS) {
    const std::string& model = strncmp(kind, "models", 6) == 0 ? o.aiModels : o.ai;
    fs::path in = work / "src" / kind, out = work / "up" / kind;
    std::error_code ec;
    fs::remove_all(out, ec);
    fs::create_directories(out);
    say("stage enlarge-%s", kind);
    if (count_png(in) == 0 || model.empty()) continue;
    if (!run_tool(exe, in, out, model, o.tile))
      fail("the enlarger stopped before it was done (%s). It needs a graphics card with Vulkan.", kind);
    say("progress 100");
  }
#else
  (void)o;
  (void)work;
  fail("--ai is only built for Windows; use --export-sprites and --import-sprites");
#endif
}

// ---------------------------------------------------------------------- main

static int run(const std::vector<std::string>& args) {
  Options o;
  if (args.size() == 3 && args[0] == "--unzip") {  // testing aid: the archive reader alone
    bool ok = unzip(upath(args[1]), upath(args[2]));
    say(ok ? "done %s" : "error cannot unpack %s", args[1].c_str());
    return ok ? 0 : 1;
  }
  for (size_t i = 0; i < args.size(); i++) {
    const std::string& a = args[i];
    auto value = [&]() -> std::string {
      if (i + 1 >= args.size()) fail("%s needs a value", a.c_str());
      return args[++i];
    };
    if (a == "--iso") o.iso = value();
    else if (a == "--out") o.out = value();
    else if (a == "--scale") o.scale = atoi(value().c_str());
    else if (a == "--scale-courses") o.scaleCourses = atoi(value().c_str());
    else if (a == "--jobs") o.jobs = atoi(value().c_str());
    else if (a == "--only") o.only = value();
    else if (a == "--export-sprites") o.exportDir = value();
    else if (a == "--import-sprites") o.importDir = value();
    else if (a == "--ai") o.ai = value();
    else if (a == "--ai-models") o.aiModels = value();
    else if (a == "--work") o.work = value();
    else if (a == "--tool") o.tool = value();
    else if (a == "--tile") o.tile = atoi(value().c_str());
    else if (a == "--download") o.download = true;
    else if (a == "--models") o.models = true;
    else if (a == "--check") o.checkDir = value();
    else if (a == "--pictures") o.picturesDir = value();
    else if (a == "--index-only") o.indexOnly = o.models = true;
    else if (a == "--follow") o.follow = true;
    else if (a == "--restore") o.restoreDir = value();
    else fail("unknown argument %s", a.c_str());
  }
  if (!o.restoreDir.empty()) {
    restore_folder(upath(o.restoreDir));
    say("done %s", o.restoreDir.c_str());
    return 0;
  }
  if (o.iso.empty()) fail("--iso <disc image> is needed");
  if (o.scale != 2 && o.scale != 4) fail("--scale is 2 or 4");
  if (o.scaleCourses != 0 && o.scaleCourses != 2 && o.scaleCourses != 4) fail("--scale-courses is 2 or 4");
  if (o.scaleCourses) o.models = true;
  if (!o.checkDir.empty() && (!o.ai.empty() || !o.aiModels.empty() || o.indexOnly || !o.exportDir.empty()))
    fail("--check goes alone");
  if (o.exportDir.empty() && o.out.empty()) o.out = "hires";
  for (const std::string* m : {&o.ai, &o.aiModels})
    if (!m->empty() && *m != "realesrgan-x4plus-anime" && *m != "realesrgan-x4plus") fail("unknown model %s", m->c_str());
  if (!o.aiModels.empty()) o.models = true;
  bool ai = !o.ai.empty() || !o.aiModels.empty();
  if (o.follow) follow_input();
  int threads = o.follow ? 1 : o.jobs > 0 ? o.jobs : (int)std::max(1u, std::thread::hardware_concurrency());
  // About 100 bytes of working memory per source texel at the peak; a 32-bit
  // process has 2 to 4 GB of address space.
  uint64_t budget = sizeof(void*) == 4 ? 6u * 1024 * 1024 : 64u * 1024 * 1024;

  auto started = std::chrono::steady_clock::now();
  Disc disc;
  disc.open(o.iso);
  Work wk = collect(disc, o);

  if (o.indexOnly) {  // what an older folder lacks; the list's first line says when all is there
    const fs::path dir = upath(o.out);
    std::error_code ec;
    fs::create_directories(dir, ec);
    char line[64] = "";
    if (FILE* f = open_file(dir / "sources.txt", "rb")) {
      if (!fgets(line, sizeof line, f)) line[0] = 0;
      fclose(f);
    }
    if (strncmp(line, "# mkgp2-hires sources ", 22) != 0) {  // the game can use it meanwhile
      write_sources(wk, dir, 1);
      say("note %d sources", (int)wk.sources.size());
    }
    if (fs::exists(dir / REPAIRED, ec)) {
      write_sources(wk, dir);
      for (int n = 1; fs::exists(Repair::kept_folder(dir, n), ec); n++) fs::remove(Repair::kept_folder(dir, n) / Repair::UNFINISHED, ec);
    } else if (!update_folder(wk, dir, threads, budget)) {
      return 1;
    }
    say("note %d sources", (int)wk.sources.size());
    say("done %s", o.out.c_str());
    return 0;
  }

  if (!o.checkDir.empty()) {
    check_pack(wk, o, threads, budget);
    say("done %s", o.checkDir.c_str());
    return 0;
  }

  if (!o.exportDir.empty() && !ai) {
    export_sprites(wk, o, threads, budget, true, true);
    say("done %s", o.exportDir.c_str());
    return 0;
  }

  fs::path work;
  if (ai) {
    work = o.work.empty() ? upath(o.out).parent_path() / "hires-ai" : upath(o.work);
    std::error_code ec;
    fs::remove_all(work / "src", ec);
    fs::remove_all(work / "up", ec);
    fs::create_directories(work);
    o.exportDir = (work / "src").u8string();
    export_sprites(wk, o, threads, budget, !o.ai.empty(), !o.aiModels.empty());
    ai_enlarge(o, work);
    o.exportDir.clear();
    o.importDir = (work / "up").u8string();
  }

  // Made beside the destination and renamed at the end, so that a run that
  // is stopped half way leaves the old folder as it was.
  fs::path out = upath(o.out), tmp = out;
  tmp += ".making";
  std::error_code ec;
  fs::remove_all(tmp, ec);
  make_pack(wk, o, tmp, threads, budget);
  {
    Repair here(out);  // the game's repair of the old folder must not go on in the new one
    std::error_code gone;
    if (fs::exists(out, gone) && !here.take() && here.ok()) fail("the game is at this folder: %s", out.u8string().c_str());
  }
  fs::remove_all(out, ec);
  fs::rename(tmp, out, ec);
  if (ec) fail("cannot put the folder in place: %s", out.u8string().c_str());
  // What a repair kept of the folder that is gone: --restore must not put it
  // into this one.
  for (int n = 1; fs::exists(Repair::kept_folder(out, n), ec); n++) {
    fs::path aside = out;
    aside += ".earlier-folder";
    for (int k = 2; fs::exists(aside, ec); k++) {
      aside = out;
      aside += ".earlier-folder-" + std::to_string(k);
    }
    fs::rename(Repair::kept_folder(out, n), aside, ec);
  }
  if (ai) {
    fs::remove_all(work / "src", ec);
    fs::remove_all(work / "up", ec);
  }
  double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
  say("note done in %.0f s", seconds);
  say("done %s", o.out.c_str());
  return 0;
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
  std::vector<std::string> args;
  for (int i = 1; i < argc; i++) {
    int n = WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, s.data(), n, nullptr, nullptr);
    args.push_back(s);
  }
  return run(args);
}
#else
int main(int argc, char** argv) { return run(std::vector<std::string>(argv + 1, argv + argc)); }
#endif
