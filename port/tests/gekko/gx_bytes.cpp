/*
 * The command stream of the graphics library for the same calls, twice
 * (port/tools/gx_check.py): once from main.dol's own GX, run by the
 * interpreter beside this file, and once from the port's, port/gfx/gx_shim.cpp
 * and Aurora's lib/dolphin/gx, which write the console's register format too.
 *
 *     gx_bytes main.dol addresses recorded out [part parts]
 *
 * addresses: "NAME hex" lines of the GX functions in main.dol. recorded: what
 * the lockstep build wrote with MKGP2PC_GX_RECORD (gx_log.c). out: for every
 * frame 'GXBY', its number, the counts, then a mark for every entry (its
 * number in GX_CALLS, the ends of both streams after it) and both streams.
 */
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

extern "C" {
#include "gekko.h"
}
#include "../../lockstep/gx_calls.h"

/* Aurora's lib/gx/fifo.hpp without the renderer behind it */
namespace aurora::gx::fifo {
using DrawDoneCallback = void (*)();
namespace detail {
uint8_t* sBufferData;
uint32_t sBufferSize, sBufferCapacity;
bool sInDisplayList;
uint8_t* sDlBuffer;
uint32_t sDlSize, sDlWritePos;
} // namespace detail
void write_data_grow(const void* data, uint32_t length) {
  detail::sBufferCapacity = 2 * detail::sBufferCapacity + length + 65536;
  detail::sBufferData = static_cast<uint8_t*>(std::realloc(detail::sBufferData, detail::sBufferCapacity));
  std::memcpy(detail::sBufferData + detail::sBufferSize, data, length);
  detail::sBufferSize += length;
}
void publish() noexcept {}
void drain() {}
void finish_draw() noexcept {}
bool in_display_list() { return false; }
void patch_u32(uint32_t, uint32_t) { std::abort(); /* only GX_AUTO */ }
const uint8_t* get_buffer_data() { return detail::sBufferData; }
uint32_t get_buffer_size() { return detail::sBufferSize; }
DrawDoneCallback set_draw_done_callback(DrawDoneCallback) noexcept { return nullptr; }
} // namespace aurora::gx::fifo
namespace fifo = aurora::gx::fifo;

/* what gx_check.py puts in place of the rest of the port */
extern "C" {
char gx_zero[1 << 20];
int gx_nothing(void) { return 0; }
uint32_t mkgp2pc_array_extent(const void*) { return 0x1000; } /* (no memory of the game here to look at) */
}

extern "C" {
#define X(name, args) void name(void);
GX_CALLS(X, X)
#undef X
void* GXInit(void* base, uint32_t size);
void GXEnd(void);
}
/* the port's functions; all cdecl, so words in the order of the arguments do */
typedef void (*Fn)(...);
struct Call {
  const char *name, *args;
  Fn port;
  uint32_t console;
};
static Call sCalls[] = {
#define X(name, args) {#name, args, reinterpret_cast<Fn>(name), 0},
    GX_CALLS(X, X)
#undef X
};
constexpr int kCalls = sizeof sCalls / sizeof *sCalls;
static std::map<std::string, uint32_t> sAddress;
static std::map<std::string, int> sNumber;
static uint32_t sLow = ~0u, sHigh;

static std::vector<uint8_t> sPipe;
static uint64_t rd(uint32_t a, int n) {
  if (a >= 0xC0000000u) return 0; /* hardware registers */
  uint8_t* p = gekko_mem(a | 0x80000000u);
  uint64_t v = 0;
  for (int i = 0; i < n; i++) v = v << 8 | p[i];
  return v;
}
static void wr(uint32_t a, int n, uint64_t v) {
  if (a >= 0xCC008000u && a < 0xCC008008u) { /* (psq_st stores two words) */
    for (int i = n; i-- > 0;) sPipe.push_back(v >> (8 * i));
  } else if (a < 0xC0000000u) {
    uint8_t* p = gekko_mem(a | 0x80000000u);
    for (int i = n; i-- > 0; v >>= 8) p[i] = v;
  }
}
/* everything that is not GX (interrupts, caches, video) does nothing */
static uint32_t sConvert;
static int on_call(uint32_t* fn) {
  if ((*fn >= sLow && *fn <= sHigh) || *fn == sConvert) return 0;
  gk_r[3] = 0;
  return 1;
}
static const char* sNow = "GXInit";
static void on_stop(const char* why, uint32_t pc, uint32_t what) {
  std::fprintf(stderr, "gx_bytes: %s: %s at %08x (%08x)\n", sNow, why, pc, what);
  std::exit(1);
}
static const GekkoEnv sEnv{rd, wr, on_call, on_stop, 1000000};

constexpr uint32_t kScratch = 0x81700000u, kObject = 0x81701000u;
static uint32_t sScratch;
static uint32_t put(const uint32_t* w, int n, int size) {
  uint32_t at = sScratch;
  for (int i = 0; i < n; i++) wr(at + i * size, size, w[i]);
  sScratch += (n * size + 31) & ~31;
  return at;
}
static uint8_t sPortScratch[4096] __attribute__((aligned(32)));
alignas(32) static uint8_t sPortObject[512];
static uint8_t* sPortAt;
static void* port_put(const uint32_t* w, int n, int size) {
  uint8_t* at = sPortAt;
  for (int i = 0; i < n; i++) std::memcpy(at + i * size, &w[i], size);
  sPortAt += (n * size + 31) & ~31;
  return at;
}
static float as_float(uint32_t v) {
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}

/* one entry's words to both libraries; o: "o" in args is the object being filled */
static void run(const Call& c, const char* args, const uint32_t* w, int n) {
  uint32_t a[24] = {}, *port = a;
  int gpr = 3, fpr = 1;
  sScratch = kScratch, sPortAt = sPortScratch;
  std::memset(sPortScratch, 0, 1024);
  sNow = c.name;
  const auto both = [&](uint32_t console, const void* p) { gk_r[gpr++] = console, *port++ = (uint32_t)(uintptr_t)p; };
  const uint32_t* end = w + n;
  for (const char* s = args; *s;) {
    char type = *s++;
    int count = std::strtol(s, const_cast<char**>(&s), 10);
    switch (type) {
    case 'o': both(kObject, sPortObject); break;
    case 'f': gk_f[fpr][0] = gk_f[fpr][1] = as_float(*w), fpr++, *port++ = *w++; break;
    case 'm': both(put(w, count, 4), port_put(w, count, 4)), w += count; break;
    case 'M': count = end - w - 2; both(put(w, count, 4), port_put(w, count, 4)), w += count; break;
    case 'N': {
      uint32_t v[12] = {};
      for (int i = 0; i < 9; i++) v[i / 3 * 4 + i % 3] = w[i];
      both(put(v, 12, 4), port_put(v, 12, 4)), w += 9;
      break;
    }
    case 'k': both(put(w, count, 2), port_put(w, count, 2)), w += count; break;
    case 'B': both(put(w, count, 1), port_put(w, count, 1)), w += count; break;
    case 'C': gk_r[gpr++] = put(w, 4, 1), std::memcpy(port++, port_put(w, 4, 1), 4), w += 4; break;
    case 'S': gk_r[gpr++] = put(w, 4, 2), std::memcpy(port, port_put(w, 4, 2), 8), port += 2, w += 4; break;
    case 'V': case 'W': {
      std::vector<uint32_t> v, p(w, end);
      p.push_back(0xFF);
      for (int i = 1; i < 4; i++) p.push_back(0);
      if (type == 'V') {
        both(put(p.data(), p.size(), 4), port_put(p.data(), p.size(), 4));
      } else { /* {attr, cnt, type, u8 frac} */
        for (size_t i = 0; i < p.size(); i++) v.push_back(i % 4 == 3 ? p[i] << 24 : p[i]);
        both(put(v.data(), v.size(), 4), port_put(p.data(), p.size(), 4));
      }
      w = end;
      break;
    }
    default: gk_r[gpr++] = *port++ = *w++;
    }
  }
  if (c.console) {
    gk_r[1] = 0x817F0000u;
    if (gpr > 11) wr(gk_r[1] + 8, 4, gk_r[11]); /* the ninth argument is on the stack */
    gekko_call(c.console);
  } else { /* the pipe itself */
    wr(0xCC008000u, args[0] == 'b' ? 1 : args[0] == 'h' ? 2 : 4, a[0]);
  }
  c.port(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11]);
}
static void run(const char* name, const char* args, std::vector<uint32_t> w) {
  Call c = sCalls[sNumber.at(name)];
  run(c, args, w.data(), w.size());
}

/* Aurora copies a list into its stream, the console's processor is sent its
 * address: here the "list" is that command */
alignas(32) static uint8_t sList[1 << 20];

static void play(int k, const uint32_t* w, int n) {
  const Call& c = sCalls[k];
  const std::string name = c.name;
  if (name.compare(0, 6, "GXInit") == 0 || name == "GXAbortFrame" || name == "GXDrawDone" || name == "GXWaitDrawDone") {
    return; /* objects come with the call that loads them; waiting is not drawing */
  }
  if (name == "GXLoadTexObj") {
    const uint32_t size = w[1], wrap = w[3], lod = w[4];
    std::vector<uint32_t> a{w[0], size & 0xFFFF, size >> 16, w[2], wrap & 0xFF, wrap >> 8 & 0xFF, wrap >> 16 & 1};
    if (w[2] >= 8 && w[2] <= 10) {
      a.push_back(wrap >> 24);
      run("GXInitTexObjCI", "oihhiiibi", a);
    } else {
      run("GXInitTexObj", "oihhiiib", a);
    }
    if (lod | w[5] | w[6] | w[7]) {
      run("GXInitTexObjLOD", "oiifffbbi", {lod & 15, lod >> 4 & 15, w[5], w[6], w[7], lod >> 8 & 1, lod >> 9 & 1, lod >> 12});
    }
    run(c, "oi", w + 8, 1);
  } else if (name == "GXLoadTlut") {
    run("GXInitTlutObj", "oiih", {w[0], w[1], w[2]});
    run(c, "oi", w + 3, 1);
  } else if (name == "GXLoadLightObjImm") {
    const uint32_t* v = w; /* attn 6, pos 3, dir 3, colour (gx_log.c) */
    std::memset(sPortObject, 0, sizeof sPortObject);
    for (int i = 0; i < 64; i++) wr(kObject + 4 * i, 4, 0);
    if (v[2] == ~0u) run("GXInitLightSpot", "ofi", {v[0], v[1]});
    if (v[5] < 16 && v[5] > 0) run("GXInitLightDistAttn", "offi", {v[3], v[4], v[5]});
    if (v[2] != ~0u && !(v[5] < 16 && v[5] > 0)) run("GXInitLightAttn", "offffff", {v[0], v[1], v[2], v[3], v[4], v[5]});
    run("GXInitLightPos", "offf", {v[6], v[7], v[8]});
    run("GXInitLightDir", "offf", {v[9], v[10], v[11]});
    run("GXInitLightColor", "oC", {v[12] & 0xFF, v[12] >> 8 & 0xFF, v[12] >> 16 & 0xFF, v[12] >> 24});
    run(c, "oi", w + 16, 1);
  } else if (name == "GXCallDisplayList") {
    const uint32_t physical = w[0] & 0x3FFFFFFF;
    std::memset(sList, 0, w[1]);
    sList[0] = 0x40;
    for (int i = 0; i < 4; i++) sList[1 + i] = physical >> (24 - 8 * i), sList[5 + i] = w[1] >> (24 - 8 * i);
    gk_r[3] = w[0], gk_r[4] = w[1], gk_r[1] = 0x817F0000u, sNow = c.name;
    gekko_call(c.console);
    c.port(sList, w[1]);
  } else {
    run(c, c.args, w, n);
  }
}

int main(int argc, char** argv) {
  if (argc < 5 || gekko_load(argv[1]) != 0) return 2;
  char name[128];
  uint32_t at;
  FILE* f = std::fopen(argv[2], "r");
  while (f && std::fscanf(f, "%127s %x", name, &at) == 2) {
    if (std::strcmp(name, "__cvt_fp2unsigned") == 0) { /* fog and depth use it */
      sConvert = at;
      continue;
    }
    sAddress[name] = at;
    if (at < sLow) sLow = at;
    if (at > sHigh) sHigh = at;
  }
  for (int i = 0; i < kCalls; i++) {
    sNumber[sCalls[i].name] = i;
    sCalls[i].console = sAddress[sCalls[i].name];
    if (!sCalls[i].console && std::strncmp(sCalls[i].name, "GXParam", 7) != 0) std::fprintf(stderr, "gx_bytes: no %s\n", sCalls[i].name);
  }
  gk_env = &sEnv;
  static uint8_t base[0x10000];
  GXInit(base, sizeof base);
  gk_r[1] = 0x817F0000u, gk_r[3] = 0x81600000u, gk_r[4] = 0x10000;
  gekko_call(sAddress["GXInit"]);

  FILE *in = std::fopen(argv[3], "rb"), *out = std::fopen(argv[4], "wb");
  uint32_t head[3];
  const int part = argc > 6 ? std::atoi(argv[5]) : 0, parts = argc > 6 ? std::atoi(argv[6]) : 1;
  int index = 0;
  while (in && std::fread(head, 4, 3, in) == 3 && head[0] == 0x47584652) {
    if (index++ % parts != part) { /* (every frame begins with all it needs) */
      std::fseek(in, 4 * (long)head[2], SEEK_CUR);
      continue;
    }
    std::vector<uint32_t> w(head[2]), marks;
    if (std::fread(w.data(), 4, w.size(), in) != w.size()) break;
    bool open = false;
    for (size_t i = 0; i < w.size(); i += 1 + (w[i] & 0xFFFF)) {
      const uint32_t k = w[i] >> 16;
      if (k < (uint32_t)kCalls) {
        const bool data = std::strncmp(sCalls[k].name, "GXParam", 7) == 0;
        if (open && !data) GXEnd(), open = false;
        play(k, &w[i + 1], w[i] & 0xFFFF);
        if (std::strcmp(sCalls[k].name, "GXBegin") == 0) open = true;
      }
      marks.insert(marks.end(), {k, (uint32_t)i, (uint32_t)sPipe.size(), fifo::detail::sBufferSize});
    }
    const uint32_t info[5] = {0x47584259, head[1], (uint32_t)marks.size(), (uint32_t)sPipe.size(), fifo::detail::sBufferSize};
    std::fwrite(info, 4, 5, out), std::fwrite(marks.data(), 4, marks.size(), out);
    std::fwrite(sPipe.data(), 1, sPipe.size(), out), std::fwrite(fifo::detail::sBufferData, 1, fifo::detail::sBufferSize, out);
    sPipe.clear(), fifo::detail::sBufferSize = 0;
  }
  std::fclose(out);
  return 0;
}
