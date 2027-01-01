/*
 * The game's functions next to the console's, call by call, in the running
 * port (link_census.py --lockstep, port/tools/lockstep_check.py;
 * docs/port/float_math.md).
 *
 * Every game function starts with five nops in this build. A call of the
 * hook goes there. On the way in, the interpreter of port/tests/gekko runs
 * main.dol's code for the function on the port's own memory: the 32-bit
 * structures have the console's layout, only the bytes of a word are the
 * other way round. What it writes goes to a list, not to memory. Then the
 * port's function runs, and on its return the list is compared with what is
 * in memory, and the result with the interpreter's.
 *
 * MKGP2PC_LOCKSTEP: the table lockstep_check.py writes. A function whose
 * calls reach something the interpreter has no part in (OS, sound, disc)
 * is given up for that call and counted.
 */
#define _GNU_SOURCE
#include <math.h>
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "../tests/gekko/gekko.h"
#include "gx_calls.h"

int OSDisableInterrupts(void);
int OSRestoreInterrupts(int level);
extern char __executable_start[]; /* (the linker: where the program begins) */

typedef struct {
  uint32_t host, ppc;
  char* name;
  char* sig;       /* result, ':' and the arguments (lockstep_check.py) */
  int check;       /* hook it */
  int trace;       /* print its calls when it differs */
  int wide;        /* bit k: a method of the class s_wide[k] */
  int left;        /* outermost checks still to do */
  unsigned calls, checked, differ, own, stopped, notes;
  char why[96];
  double seconds; /* spent on the console's side */
  int endless;    /* given up for its length so often */
} Fn;
typedef struct { uint32_t ppc, size, host; char* name; int vt; /* a virtual table */ int slots; } Obj;

static Fn* s_fn;
static int s_nfn;
static Obj* s_obj;
static int s_nobj;
static int* s_byHost;  /* (indices of s_fn by host address) */
static struct Alias { uint32_t host, ppc; } * s_alias; /* other host entries of a function (sorted by host) */
static int s_nalias;
static struct { uint32_t host, size; } * s_vt; /* the port's virtual tables (sorted) */
static int s_nvt;
static int* s_objByHost; /* (of the s_obj that have one, by it) */
static int s_nobjByHost;
/* 64-bit integers in objects of the game: the console has the high word
 * first, the port the low one. Known by the class whose methods run on them. */
typedef struct { char* class; uint32_t off; } Wide;
static Wide s_wide[16];
static int s_nwide;
static uint32_t s_freeToHeap = ~0u; /* OSFreeToHeap, in s_fn: hooked, not compared */
/* Addresses of such integers, a hash table. seen: ~0u a variable that is
 * always there, 1 an object's (from the first call of a method on it), 0 gone
 * (its block freed or its stack frame left). An object stays known for as long
 * as it lives: functions of other classes read its integers too, long after
 * the last call of a method (KartDriver::GetItemCollision the item flags of
 * ItemEffectBus), and until 2027-01-01 a count of 30,000 calls without one
 * made the checker read both words the wrong way round then (reach_check.md). */
static struct { uint32_t at, seen; } s_cell[4096];
static uint32_t* s_foreign;
static char** s_foreignName;
static int s_nforeign;
static FILE* s_out;
static int s_on, s_notes = 6, s_total;
static int s_depth; /* calls being compared, one inside the other */
static int s_comparing; /* those of them whose console's side came to its end */
static __thread int s_mine;
static uint32_t s_end;
static unsigned s_inner = 3000; /* checks of a function called from another checked one */

/* ---- the interpreter's memory ---- */
#define PSTACK 0x00200000u
static uint8_t* s_stack; /* its stack: words like the port's, doubles with the high word first */
typedef struct { uint32_t at; uint8_t mask, b[4]; } Word;
#define NWORD (1u << 17)
typedef struct { Word* w; int n; } Writes;
static Word s_word[NWORD];
static uint32_t s_used[NWORD / 2];
static int s_nused;
static sigjmp_buf s_stop;
static volatile int s_inside;
static char s_why[96];

static void stop(const char* why, uint32_t pc, uint32_t what);

static Word* word(uint32_t at, int make) {
  uint32_t h = (at >> 2) * 2654435761u >> 15;
  for (;; h = (h + 1) & (NWORD - 1)) {
    Word* w = &s_word[h];
    if (w->mask && w->at == at) return w;
    if (!w->mask) {
      if (!make) return NULL;
      if (s_nused >= (int)(NWORD / 2)) stop("writes", 0, 0);
      s_used[s_nused++] = h;
      w->at = at;
      return w;
    }
  }
}
static void forget(void) {
  while (s_nused) s_word[s_used[--s_nused]].mask = 0;
}

static Obj* object(uint32_t a) {
  int lo = 0, hi = s_nobj;
  while (lo < hi) {
    int m = (lo + hi) / 2;
    if (s_obj[m].ppc <= a) lo = m + 1; else hi = m;
  }
  Obj* o = lo ? &s_obj[lo - 1] : NULL;
  return o && a - o->ppc < o->size ? o : NULL;
}
#define STATIC(a) ((a) - 0x80003100u < 0x006DD000u - 0x3100u)

#define ONLY_THERE 0x40000000u
/* the host address of a, or 0: read main.dol's bytes */
static uint32_t place(uint32_t a, int write) {
  if (!STATIC(a)) return a;
  Obj* o = object(a);
  if (o && o->host == 1) {
    snprintf(s_why, sizeof s_why, "uses %s", o->name);
    siglongjmp(s_stop, 1);
  }
  if (o && o->host == 2) { /* a static's guard (lockstep_check.py): set */
    static uint32_t one[2] = {0x01010101u, 0x01010101u};
    static uint32_t scratch[2];
    if (write) return (uint32_t)(uintptr_t)scratch + (a - o->ppc) % 8;
    return (uint32_t)(uintptr_t)one + (a - o->ppc) % 8;
  }
  if (o && o->vt && a - o->ppc < 8 && !write) return 0; /* the type information in front: MWCC's, for its __dynamic_cast */
  if (o && o->host) return a - o->ppc + o->host;
  /* An object only main.dol has (a table under another name, a static the
   * port's compiler took apart): what is written stays with this call. */
  if (write) return a + ONLY_THERE;
  return 0;
}

static Fn* by_ppc(uint32_t a) {
  int lo = 0, hi = s_nfn;
  while (lo < hi) {
    int m = (lo + hi) / 2;
    if (s_fn[m].ppc < a) lo = m + 1; else hi = m;
  }
  return lo < s_nfn && s_fn[lo].ppc == a ? &s_fn[lo] : NULL;
}
static Fn* by_host(uint32_t a) {
  int lo = 0, hi = s_nfn;
  while (lo < hi) {
    int m = (lo + hi) / 2;
    if (s_fn[s_byHost[m]].host < a) lo = m + 1; else hi = m;
  }
  return lo < s_nfn && s_fn[s_byHost[lo]].host == a ? &s_fn[s_byHost[lo]] : NULL;
}

/* those on the port's stack: gone with the frame they stand in */
static uint32_t s_onStack[64];
static int s_nonStack;
static void frames_left(uint32_t sp) {
  int n = 0;
  for (int i = 0; i < s_nonStack; i++) {
    uint32_t a = s_onStack[i], h = (a >> 3) * 2654435761u >> 20;
    if (a >= sp) { s_onStack[n++] = a; continue; }
    while (s_cell[h].at && s_cell[h].at != a) h = (h + 1) & 4095;
    if (s_cell[h].at) s_cell[h].seen = 0;
  }
  s_nonStack = n;
}
/* those in a block the game frees: what comes to lie there next is no 64-bit
 * integer (the size stands in the heap's header, src/game/OSAlloc_Game.cpp) */
static void block_freed(uint32_t block) {
  uint32_t size = block ? *(uint32_t*)(uintptr_t)(block - 0x20 + 8) : 0;
  for (int h = 0; h < 4096; h++)
    if (s_cell[h].at && s_cell[h].seen != ~0u && s_cell[h].at - block < size) s_cell[h].seen = 0;
}
static void enter_cell(uint32_t a, uint32_t sp) {
  if (a - sp < 0x800000u) {
    int k = 0;
    while (k < s_nonStack && s_onStack[k] != a) k++;
    if (k == 64) return;
    if (k == s_nonStack) s_onStack[s_nonStack++] = a;
  }
  uint32_t h = (a >> 3) * 2654435761u >> 20;
  int gone = -1; /* the first place of one that is gone, taken when a is new */
  for (int k = 0; k < 4096; k++, h = (h + 1) & 4095) {
    if (s_cell[h].at == a) {
      if (s_cell[h].seen != ~0u) s_cell[h].seen = 1;
      return;
    }
    if (!s_cell[h].at) break;
    if (gone < 0 && s_cell[h].seen == 0) gone = (int)h;
  }
  if (gone >= 0) h = (uint32_t)gone;
  if (!s_cell[h].at || gone >= 0) s_cell[h].at = a, s_cell[h].seen = 1;
}
static void enter_variable(uint32_t a) { /* one that is always there */
  uint32_t h = (a >> 3) * 2654435761u >> 20;
  while (s_cell[h].at) h = (h + 1) & 4095;
  s_cell[h].at = a, s_cell[h].seen = ~0u;
}
static uint32_t halves(uint32_t a, int n) {
  if (n > 4) return a;
  uint32_t c = a & ~7u, h = (c >> 3) * 2654435761u >> 20;
  for (int k = 0; k < 4096 && s_cell[h].at; k++, h = (h + 1) & 4095)
    if (s_cell[h].at == c) return s_cell[h].seen ? a ^ 4 : a;
  return a;
}

/* Classes with members in front of their first virtual function: MWCC puts
 * the virtual table's address behind those members, the port's compiler puts
 * it first and them behind it. An object is known by its table. */
static struct { uint32_t at, size, members; } s_behind[128];
static int s_nbehind;
static uint32_t s_behindLo = ~0u, s_behindHi, s_behindMost;
static int vtable(uint32_t v);
static uint32_t members(uint32_t a, int n) {
  if (n > 4 || a - 0x80800000u >= 0x3800000u) return a; /* only the heap */
  for (uint32_t w = a & ~3u, off = 0; off <= s_behindMost; off += 4) {
    /* (a block of the heap starts at 32 bytes; elsewhere it is what a freed
     * object left in front of the heap's own words or of another object) */
    if (w - off & 31) continue;
    uint32_t v = *(volatile uint32_t*)(uintptr_t)(w - off);
    if (v - s_behindLo >= s_behindHi - s_behindLo) continue;
    /* a table a freed object left, which this call has written over since */
    Word* o = s_nused ? word(w - off, 0) : NULL;
    if (o && o->mask == 15) {
      memcpy(&v, o->b, 4);
      if (!STATIC(v) || !vtable(v)) continue;
      v = *(volatile uint32_t*)(uintptr_t)(w - off);
    }
    for (int i = 0; i < s_nbehind; i++)
      if (v - s_behind[i].at < s_behind[i].size) return off < s_behind[i].members ? a + 4 : off == s_behind[i].members ? a - off : a;
  }
  return a;
}

static int is_behind(uint32_t v) {
  if (v - s_behindLo < s_behindHi - s_behindLo)
    for (int i = 0; i < s_nbehind; i++) if (v - s_behind[i].at < s_behind[i].size) return 1;
  return 0;
}

/* A freed block keeps what the object there left, also its table, and what
 * comes next in that place was taken for that object, and read or written
 * four bytes further on: an array of bytes read before it was written
 * (ResourceSlot::tlutNames), the heap's own words where OSAllocFromHeap cuts
 * a block in two (under HSD_MtxAlloc). So the tables go with the object;
 * objects and the heap's words start at 32 bytes. The call that freed it is
 * compared without those dead objects (s_dead, until the place is used
 * again). */
static uint32_t s_dead[256];
static unsigned s_ndead;
static int dead(uint32_t a) {
  for (int i = 0; i < 256; i++) if (s_dead[i] && a - s_dead[i] < s_behindMost + 4) return 1;
  return 0;
}
void __real_OSFreeToHeap(int heap, void* ptr);
void __wrap_OSFreeToHeap(int heap, void* ptr) {
  uint32_t size = ptr ? ((uint32_t*)ptr)[-6] : 0; /* of the block with its 32 bytes in front */
  for (uint32_t* p = ptr; size > 32; size -= 32, p += 8) {
    if (is_behind(*p)) *p = 0, s_dead[s_ndead++ & 255] = (uint32_t)(uintptr_t)p;
  }
  __real_OSFreeToHeap(heap, ptr);
}
void* __real_OSAllocFromHeap(int heap, unsigned long size);
void* __wrap_OSAllocFromHeap(int heap, unsigned long size) {
  void* p = __real_OSAllocFromHeap(heap, size);
  for (int i = 0; p && i < 256; i++) if (s_dead[i] - (uint32_t)(uintptr_t)p < size) s_dead[i] = 0;
  return p;
}

/* a pointer in the port's memory to a function or object main.dol has too:
 * the console's address of it, since the code compares it with that */
/* (Inside an object: only for an argument, and for the item slots, which
 * point to each other. A word in memory is more often a number.) */
static uint32_t to_console(uint32_t v, int argument) {
  if (v - (uint32_t)(uintptr_t)__executable_start >= s_end - (uint32_t)(uintptr_t)__executable_start) return v;
  int lo = 0, hi = s_nobjByHost;
  while (lo < hi) {
    int m = (lo + hi) / 2;
    if (s_obj[s_objByHost[m]].host <= v) lo = m + 1; else hi = m;
  }
  if (lo) {
    Obj* o = &s_obj[s_objByHost[lo - 1]];
    if (v == o->host || !(v & 3) && v - o->host < o->size && (argument || o->slots)) return v - o->host + o->ppc;
  }
  Fn* f = by_host(v);
  return f ? f->ppc : v;
}

/* start values only main.dol has as data: arrays of bytes (1) or of 16-bit
 * numbers (2), which MWCC copies to the stack by words */
static struct { uint32_t at, size, kind; } s_small[256];
static int s_nsmall;
static int small_array(uint32_t a) {
  for (int i = 0; i < s_nsmall; i++) if (a - s_small[i].at < s_small[i].size) return s_small[i].kind;
  return 0;
}

/* states of random number generators: any number, also one that looks like
 * an address of the port */
static uint32_t s_random[8];
static int s_nrandom;

/* The bytes of the interpreter's stack last written one at a time (text
 * that sprintf put in a buffer there): read as a halfword they are in the
 * console's order, as the console's code reads them
 * (TextManager::DecodeText tests `*(unsigned short *)cursor`). Not words:
 * a colour built a byte at a time and copied by lwz/stw must keep the
 * port's order. */
static uint8_t s_stackBytes[PSTACK / 8];
/* The same for halfwords: a string of 16-bit characters copied there is
 * read a byte at a time by sprintf (console_text, TextManager::SetTextW). */
static uint8_t s_stackHalves[PSTACK / 8];
#define STACK_HALF(a) (s_stackHalves[((a) - (uint32_t)(uintptr_t)s_stack) >> 3] >> (((a) - (uint32_t)(uintptr_t)s_stack) & 7) & 1)
#define STACK_BYTE(a) (s_stackBytes[((a) - (uint32_t)(uintptr_t)s_stack) >> 3] >> (((a) - (uint32_t)(uintptr_t)s_stack) & 7) & 1)
static uint64_t env_read(uint32_t a, int n) {
  uint64_t v = 0;
  if (a - (uint32_t)(uintptr_t)s_stack < PSTACK) {
    if (n == 8) return env_read(a, 4) << 32 | env_read(a + 4, 4);
    if (n == 2 && STACK_BYTE(a) && STACK_BYTE(a + 1)) {
      for (int i = 0; i < n; i++) v = v << 8 | *(uint8_t*)(uintptr_t)(a + i);
      return v;
    }
    for (int i = n; i-- > 0;) v = v << 8 | *(uint8_t*)(uintptr_t)(a + i);
    /* a float copied to the stack as a word, taken for a pointer on the way */
    if (gk_float_load && STATIC(v)) { Obj* o = object(v); if (o && o->host > 2) v = v - o->ppc + o->host; }
    return v;
  }
  Obj* o = STATIC(a) ? object(a) : NULL;
  int part = o && !o->host && (n == 2 || n == 4) ? small_array(a) : 0;
  if (part == 2 && n == 4) { /* a copy of two of them, on its way to the stack */
    uint8_t* p = gekko_mem(a);
    return (uint32_t)p[2] << 24 | p[3] << 16 | p[0] << 8 | p[1];
  }
  if (part == 1 || !part && o && !o->host && o->size <= 8 && (n == 2 || n == 4 && o->size % 4)) {
    /* the start values of a small array of bytes, on their way to the stack: a copy */
    uint8_t* p = gekko_mem(a);
    for (int i = n; i-- > 0;) v = v << 8 | p[i];
    return v;
  }
  uint32_t h = place(a, 0);
  if (h < 0x10000u && !STATIC(a)) stop("read of", 0, a);
  if (!h) {
    uint8_t* p = gekko_mem(a);
    for (int i = 0; i < n; i++) {
      uint32_t b = a + ONLY_THERE + i;
      Word* w = s_nused ? word(b & ~3u, 0) : NULL;
      /* (written a byte at a time: an array of bytes, not a number) */
      v |= (uint64_t)(w && w->mask >> (b & 3) & 1 ? w->b[b & 3] : p[w && w->mask != 15 ? i : n - 1 - i]) << (8 * i);
    }
    return v;
  }
  h = members(halves(h, n), n);
  for (int i = 0; i < n; i++) {
    uint32_t b = h + i;
    Word* w = s_nused ? word(b & ~3u, 0) : NULL;
    uint8_t c = w && w->mask >> (b & 3) & 1 ? w->b[b & 3] : *(volatile uint8_t*)(uintptr_t)b;
    v |= (uint64_t)c << (8 * i);
  }
  for (int k = 0; k < s_nrandom; k++) if (h == s_random[k]) return v;
  return n == 4 && !gk_float_load ? to_console(v, 0) : v;
}
static void gx_pipe(int n, uint64_t v);
#define UNSET 0xA5 /* what the console's stack holds before a call */
static uint32_t s_partColors[2]; /* HSD_TExpSetReg, GXChannel_PushChannelColors */
static uint32_t s_low; /* the lowest place written on it */
#define GX_PIPE(a) ((a) - 0xCC008000u < 0x20u) /* the write-gather pipe: vertex data of an inline GXPosition*() */
static void env_write(uint32_t a, int n, uint64_t v) {
  if (GX_PIPE(a)) { gx_pipe(n, v); return; } /* what goes to the graphics processor */
  if (a - (uint32_t)(uintptr_t)s_stack < PSTACK) {
    if (a < s_low) s_low = a;
    if (n == 8) { env_write(a, 4, v >> 32); env_write(a + 4, 4, (uint32_t)v); return; }
    for (int i = 0; i < n; i++, v >>= 8) {
      uint32_t k = a + i - (uint32_t)(uintptr_t)s_stack;
      *(uint8_t*)(uintptr_t)(a + i) = v;
      if (n == 1) s_stackBytes[k >> 3] |= 1 << (k & 7);
      else s_stackBytes[k >> 3] &= ~(1 << (k & 7));
      if (n == 2) s_stackHalves[k >> 3] |= 1 << (k & 7);
      else s_stackHalves[k >> 3] &= ~(1 << (k & 7));
    }
    return;
  }
  uint32_t h = place(a, 1);
  if (h < 0x10000u) stop("write to", 0, h);
  h = members(halves(h, n), n);
  for (int i = 0; i < n; i++, v >>= 8) {
    Word* w = word((h + i) & ~3u, 1);
    w->mask |= 1 << ((h + i) & 3);
    w->b[(h + i) & 3] = v;
  }
}

/* What the console's side sends to GX (gx_calls.h); the port's side is in
 * mkgp2pc_gx_port (gx_log.c). */
extern GxLog mkgp2pc_gx_port;
static GxLog s_gx;
static const struct { const char *name, *args; } kGx[] = {
#define X(name, args) {#name, args},
    GX_CALLS(X, X)
#undef X
};
enum { GX_KINDS = sizeof kGx / sizeof *kGx };
static int gx_kind(const char* name) {
  for (int k = 0; k < GX_KINDS; k++) if (strcmp(kGx[k].name, name) == 0) return k;
  return -1;
}
static uint32_t gx_word(uint32_t at, int size) { /* as it stands in the port's memory */
  gk_float_load = 1;
  uint32_t v = (uint32_t)env_read(at, size);
  gk_float_load = 0;
  return v;
}
static void gx_words(uint32_t at, int size, int count) {
  for (int i = 0; i < count; i++) gx_put(&s_gx, at ? gx_word(at + i * size, size) : 0);
}
void sound_console_begin(void); /* sound.c */
int sound_console(const char* name, uint32_t* r3);
static void gx_console(const char* name) {
  int k = gx_kind(name), head = s_gx.n, g = 3, f = 1;
  if (k < 0) return;
  gx_put(&s_gx, 0);
  for (const char* s = kGx[k].args; *s;) {
    char type = *s++;
    if (type == 'f') {
      float x = (float)gk_f[f++][0];
      uint32_t v;
      memcpy(&v, &x, 4);
      gx_put(&s_gx, v);
      continue;
    }
    uint32_t v = g <= 10 ? gk_r[g] : gx_word(gk_r[1] + 8 + 4 * (g - 11), 4); /* (the ninth is on the stack) */
    g++;
    int n = strtol(s, (char**)&s, 10);
    switch (type) {
    case 'h': gx_put(&s_gx, (uint16_t)v); break;
    case 'b': gx_put(&s_gx, (uint8_t)v); break;
    case 'm': case 't': gx_words(v, 4, n); break;
    case 'k': gx_words(v, 2, n); break;
    case 'B': gx_words(v, 1, n); break;
    case 'N': for (int i = 0; i < 3; i++) gx_words(v + 16 * i, 4, 3); break;
    case 'M': gx_words(v, 4, gk_r[5] == 1 ? 8 : 12); break;
    case 'C': /* (HSD_TExpSetReg sends registers of which it set one member) */
      for (int i = 0; i < 4; i++) {
        uint32_t c = (uint32_t)env_read(v + i, 1);
        gx_put(&s_gx, c == UNSET && v - (uint32_t)(uintptr_t)s_stack < PSTACK ? GX_UNSET : c);
      }
      break;
    case 'S': for (int i = 0; i < 4; i++) gx_put(&s_gx, (uint16_t)env_read(v + 2 * i, 2)); break;
    case 'V': case 'W':
      for (; gx_word(v, 4) != 0xFF && s_gx.n < head + 200; v += type == 'V' ? 8 : 16) {
        gx_words(v, 4, type == 'V' ? 2 : 3);
        if (type == 'W') gx_words(v + 12, 1, 1);
      }
      break;
    default: gx_put(&s_gx, v);
    }
  }
  s_gx.w[head] = (uint32_t)k << 16 | (s_gx.n - head - 1);
}
static void gx_pipe(int n, uint64_t v) {
  static int kind[5] = {-1, -1, -1, -1, -1};
  if (n > 4) { gx_pipe(4, v >> 32); gx_pipe(4, (uint32_t)v); return; }
  if (kind[n] < 0) kind[n] = gx_kind(n == 1 ? "GXParam1u8" : n == 2 ? "GXParam1u16" : "GXParam1u32");
  gx_put(&s_gx, (uint32_t)kind[n] << 16 | 1);
  gx_put(&s_gx, (uint32_t)v & (n == 4 ? ~0u : (1u << (8 * n)) - 1));
}

/* A GX call that only sends commands to the graphics processor and gives
 * nothing back: the console's side goes on without it, the port's sends its
 * own to the port's renderer. Both sides' calls are compared at the end of
 * the function (gx_compare). (GXInit* fill objects of the game, GXGet* answer:
 * those still stop the comparison.) */
static int gx_command(const char* name) {
  static const char* const prefix[] = {"GXSet", "GXLoad", "GXInvalidate", "GXClear", "GXBegin", "GXCallDisplayList",
                                       "GXDrawDone", "GXWaitDrawDone", "GXPixModeSync", "GXTexModeSync",
                                       "GXCopyDisp", "GXCopyTex", "GXAbortFrame", "GXFlush"};
  if (strncmp(name, "GX", 2) != 0 || strstr(name, "Callback") || strstr(name, "Fifo")) return 0;
  for (size_t i = 0; i < sizeof prefix / sizeof *prefix; i++)
    if (strncmp(name, prefix[i], strlen(prefix[i])) == 0) return 1;
  return 0;
}

/* Functions of the port's own library that fill an object of the game, or
 * only answer: the console's side calls the port's function too, on a copy
 * of the object. Arguments: oN a copy of N bytes, given back; cN the same,
 * only read; s text, of which two bytes are read and the place behind them is
 * the result (it may have been written by the console's side in this call); C a GXColor; i a word, h b (halves, bytes), l (two words), f. */
typedef struct { const char* name; void* fn; const char* args; } Library;
#define LIB(n, a) {#n, (void*)n, a}
#define WEAK(n) extern void n(void) __attribute__((weak));
WEAK(GXGetCullMode) WEAK(GXGetProjectionv) WEAK(GXGetViewportv) WEAK(GXGetScissor) WEAK(GXGetTexBufferSize)
WEAK(GXInitTexObj) WEAK(GXInitTexObjCI) WEAK(GXInitTexObjLOD) WEAK(GXInitTlutObj) WEAK(GXInitTexObjTlut)
WEAK(GXInitLightPos) WEAK(GXInitLightDir) WEAK(GXInitLightAttn) WEAK(GXInitLightAttnA) WEAK(GXInitLightAttnK)
WEAK(GXInitLightColor) WEAK(GXInitLightSpot) WEAK(GXInitLightDistAttn) WEAK(GXInitSpecularDir) WEAK(GXInitSpecularDirHA)
WEAK(OSGetFontEncode) WEAK(OSGetFontTexture) WEAK(OSGetFontWidth) WEAK(OSTicksToCalendarTime)
WEAK(GXGetTexObjWidth) WEAK(GXGetTexObjHeight) WEAK(GXGetTexObjFmt) WEAK(GXGetTexObjData)
static const Library kLibrary[] = {
    LIB(GXGetCullMode, "o4"), LIB(GXGetProjectionv, "o28"), LIB(GXGetViewportv, "o24"), LIB(GXGetScissor, "o4o4o4o4"),
    LIB(GXGetTexBufferSize, "hhibb"),
    LIB(GXInitTexObj, "o32ihhiiib"), LIB(GXInitTexObjCI, "o32ihhiiibi"), LIB(GXInitTexObjLOD, "o32iifffbbi"),
    LIB(GXInitTexObjTlut, "o32i"), LIB(GXInitTlutObj, "o12iih"),
    LIB(GXInitLightPos, "o64fff"), LIB(GXInitLightDir, "o64fff"), LIB(GXInitLightAttn, "o64ffffff"),
    LIB(GXInitLightAttnA, "o64fff"), LIB(GXInitLightAttnK, "o64fff"), LIB(GXInitLightSpot, "o64fi"),
    LIB(GXInitLightDistAttn, "o64ffi"), LIB(GXInitLightColor, "o64C"), LIB(GXInitSpecularDir, "o64fff"), LIB(GXInitSpecularDirHA, "o64ffffff"),
    LIB(OSGetFontEncode, ""), LIB(OSGetFontTexture, "so4o4o4o4"), LIB(OSGetFontWidth, "so4"),
    LIB(OSTicksToCalendarTime, "lo40"),
    LIB(GXGetTexObjWidth, "c32"), LIB(GXGetTexObjHeight, "c32"), LIB(GXGetTexObjFmt, "c32"), LIB(GXGetTexObjData, "c32"),
};
static uint32_t to_port(uint32_t v) { /* an argument that may point to an object of main.dol */
  Obj* o = STATIC(v) ? object(v) : NULL;
  return o && o->host > 2 ? v - o->ppc + o->host : v;
}
static int library(const char* name) {
  const Library* l = NULL;
  for (size_t i = 0; i < sizeof kLibrary / sizeof *kLibrary; i++) if (strcmp(kLibrary[i].name, name) == 0) l = &kLibrary[i];
  if (!l || !l->fn) return 0;
  static uint8_t copy[8][64] __attribute__((aligned(32)));
  struct { uint32_t at; int size, back; uint8_t* p; } obj[8];
  uint32_t a[16] = {0}, stack = gk_r[1] + 8;
  int n = 0, objs = 0, g = 3, f = 1;
  uint8_t text[4] = {0};
  uint32_t textAt = 0;
  for (const char* s = l->args; *s;) {
    char type = *s++;
    if (type == 'f') { float x = (float)gk_f[f++][0]; memcpy(&a[n++], &x, 4); continue; }
    uint32_t v;
    if (type == 'l') { g += !(g & 1); a[n++] = gk_r[g + 1]; a[n++] = gk_r[g]; g += 2; continue; }
    if (g <= 10) v = gk_r[g++]; else v = env_read(stack, 4), stack += 4;
    if (type == 'C') { /* a colour: its address there, its four bytes here */
      uint8_t c[4];
      for (int i = 0; i < 4; i++) c[i] = (uint8_t)env_read(v + i, 1);
      memcpy(&v, c, 4);
    } else if (type == 'o' || type == 'c') {
      int size = (int)strtol(s, (char**)&s, 10);
      uint8_t* p = copy[objs];
      for (int i = 0; i < size; i += 4) { gk_float_load = 1; uint32_t w = env_read(v + i, 4); gk_float_load = 0; memcpy(p + i, &w, 4); }
      obj[objs].at = v, obj[objs].size = size, obj[objs].back = type == 'o', obj[objs++].p = p;
      v = (uint32_t)(uintptr_t)p;
    } else if (type == 's') {
      text[0] = (uint8_t)env_read(v, 1), text[1] = text[0] ? (uint8_t)env_read(v + 1, 1) : 0;
      textAt = v, v = (uint32_t)(uintptr_t)text;
    } else if (type == 'h') v = (uint16_t)v;
    else if (type == 'b') v = (uint8_t)v;
    else v = to_port(v);
    a[n++] = v;
  }
  gk_r[3] = ((uint32_t(*)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t))l->fn)(
      a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9]);
  if (textAt) gk_r[3] += textAt - (uint32_t)(uintptr_t)text;
  for (int k = 0; k < objs; k++)
    for (int i = 0; obj[k].back && i < obj[k].size; i += 4) { uint32_t w; memcpy(&w, obj[k].p + i, 4); env_write(obj[k].at + i, 4, w); }
  return 1;
}

/* sprintf and its relatives for the console's side: MSL's formatter does not
 * come through the interpreter whole, so the C library formats, one
 * conversion at a time, with the arguments where the console's code left
 * them (registers and stack, or the va_list a caller filled). */
typedef struct { int g, f; uint32_t list, over; } Args;
static uint32_t next_word(Args* a) {
  uint32_t v;
  if (a->list) {
    /* the two counts: va_start writes them as one word */
    uint32_t w = env_read(a->list, 4), n = w >> 24;
    if (n < 8) { v = env_read(env_read(a->list + 8, 4) + 4 * n, 4); env_write(a->list, 4, w + 0x01000000u); return v; }
    v = env_read(a->list + 4, 4);
    env_write(a->list + 4, 4, v + 4);
    return env_read(v, 4);
  }
  if (a->g <= 10) return gk_r[a->g++];
  v = env_read(a->over, 4);
  a->over += 4;
  return v;
}
static double next_double(Args* a) {
  uint64_t bits;
  double d;
  uint32_t v;
  if (!a->list && a->f <= 8) return gk_f[a->f++][0];
  if (a->list) {
    uint32_t w = env_read(a->list, 4), n = w >> 16 & 255;
    if (n < 8) { bits = env_read(env_read(a->list + 8, 4) + 32 + 8 * n, 8); env_write(a->list, 4, w + 0x00010000u); goto have; }
    v = (env_read(a->list + 4, 4) + 7) & ~7u;
    env_write(a->list + 4, 4, v + 8);
  } else {
    v = (a->over + 7) & ~7u;
    a->over = v + 8;
  }
  bits = env_read(v, 8);
have:
  memcpy(&d, &bits, 8);
  return d;
}
static void console_text(uint32_t at, char* out, size_t n) {
  size_t i = 0;
  for (; i + 1 < n; i++) {
    uint32_t a = at + i;
    if (a - (uint32_t)(uintptr_t)s_stack < PSTACK && STACK_HALF(a)) a ^= 1;
    if (!(out[i] = env_read(a, 1))) break;
  }
  out[i] = 0;
}
static int console_printf(const char* name) {
  static char fmt[2048], out[8192], text[4096];
  int v = name[0] == 'v', n = strstr(name, "snprintf") != NULL;
  size_t len = 0, room = n ? gk_r[4] : sizeof out;
  Args a = {5 + n, 1, 0, gk_r[1] + 8};
  if (strcmp(name + v, "sprintf") != 0 && !n) return 0;
  if (v) a.list = gk_r[5 + n];
  console_text(gk_r[4 + n], fmt, sizeof fmt);
  for (const char* p = fmt; *p && len < sizeof out - 1;) {
    char one[64], type;
    size_t k = 0;
    int stars = 0, star[2] = {0, 0}, wide = 0, put;
    if (*p != '%') { out[len++] = *p++; continue; }
    while (*p && k < sizeof one - 4 && (k == 0 || !strchr("%diouxXcsfFeEgGpn", *p))) {
      if (*p == '*' && stars < 2) star[stars++] = (int)next_word(&a);
      if (*p == 'l') wide++;
      one[k++] = *p++;
    }
    type = one[k++] = *p ? *p++ : '%';
    one[k] = 0;
    char* to = out + len;
    size_t left = sizeof out - len;
#define PUT(x) (stars == 2 ? snprintf(to, left, one, star[0], star[1], x) : stars ? snprintf(to, left, one, star[0], x) : snprintf(to, left, one, x))
    if (type == '%') put = snprintf(to, left, "%%");
    else if (type == 'n' || wide > 1) { stop("printf format", 0, 0); return 0; }
    else if (type == 's') { uint32_t from = next_word(&a); console_text(from, text, sizeof text); put = PUT(text); }
    else if (strchr("fFeEgG", type)) { double d = next_double(&a); put = PUT(d); }
    else { uint32_t w = next_word(&a); put = PUT(w); }
    if (put > 0) len += (size_t)put < left ? (size_t)put : left - 1;
  }
  uint32_t dst = gk_r[3];
  if (room) {
    size_t m = len < room ? len : room - 1;
    for (size_t i = 0; i < m; i++) env_write(dst + i, 1, (uint8_t)out[i]);
    env_write(dst + m, 1, 0);
  }
  gk_r[3] = len;
  return 1;
}

/* The clock stands still from the first look the console's side takes at it
 * to the end of that comparison, so that both sides see the same time. */
static int64_t s_clockBase, s_frozen;
static int s_froze; /* the depth of the call it stands still for, + 1 */
static unsigned s_looks; /* the port's at it meanwhile */
static int64_t clock_now(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 40500000ll + (int64_t)ts.tv_nsec * 40500000ll / 1000000000ll;
}
int64_t OSGetTime(void);
uint32_t OSGetTick(void);
static int64_t lockstep_time(void) {
  if (!s_froze || !s_mine) return s_clockBase + clock_now();
  if (++s_looks > 1000) s_frozen += 405; /* it waits for time to pass (DVDLoad_ReadFileTimed): 10 us a look */
  return s_frozen;
}
static uint32_t lockstep_tick(void) { return (uint32_t)lockstep_time(); }
static int64_t console_time(void) {
  if (!s_froze) s_frozen = s_clockBase + clock_now(), s_froze = s_depth + 1, s_looks = 0;
  return s_frozen;
}

static void console_step(uint32_t ppc);
static int s_tracing;
static uint32_t s_strcmp, s_strcpy, s_record;
/* The console's projection and viewport, once its side has set them in this
 * comparison (the port's own state must not see that): what is drawn does
 * not matter, but some functions read them back. */
static float s_proj[7], s_view[6];
static int s_projSet, s_viewSet;
static float real(uint32_t a) {
  gk_float_load = 1;
  uint32_t w = (uint32_t)env_read(a, 4);
  gk_float_load = 0;
  float f;
  memcpy(&f, &w, 4);
  return f;
}
static int transform(const char* name) {
  uint32_t a = gk_r[3];
  if (strcmp(name, "GXSetProjection") == 0) {
    int side = gk_r[4] ? 12 : 8;
    float p[7] = {gk_r[4] ? 1.0f : 0.0f, real(a), real(a + side), real(a + 20), real(a + 16 + side), real(a + 40), real(a + 44)};
    memcpy(s_proj, p, sizeof p);
    return s_projSet = 1;
  }
  if (strcmp(name, "GXSetProjectionv") == 0) {
    for (int i = 0; i < 7; i++) s_proj[i] = real(a + 4 * i);
    return s_projSet = 1;
  }
  if (strncmp(name, "GXSetViewport", 13) == 0) {
    for (int i = 0; i < 6; i++) s_view[i] = (float)gk_f[1 + i][0];
    if (name[13] && gk_r[3] == 0) s_view[1] -= 0.5f; /* GXSetViewportJitter */
    return s_viewSet = 1;
  }
  int projection = s_projSet && strcmp(name, "GXGetProjectionv") == 0;
  if (!projection && !(s_viewSet && strcmp(name, "GXGetViewportv") == 0)) return 0;
  for (int i = 0; i < (projection ? 7 : 6); i++) {
    uint32_t w;
    memcpy(&w, projection ? &s_proj[i] : &s_view[i], 4);
    env_write(a + 4 * i, 4, w);
  }
  return 1;
}

/* A narrow argument past r10, passed by one of the console's functions to
 * another: the caller stores the word, the callee reads its last byte or
 * halfword, which in this memory (whole words in the port's order) is the
 * other end. run_console does the same for the arguments of the call it
 * starts with. */
static void narrow_stack(const Fn* f) {
  int gi = 3, fi = 1;
  uint32_t at = gk_r[1] + 8;
  for (const char* s = strchr(f->sig, ':') + 1; *s; s++) {
    switch (*s) {
    case 'f': if (fi++ > 8) at += 4; continue;
    case 'd': if (fi++ > 8) return; continue;
    case 'l': gi += 2 + !(gi & 1); if (gi > 11) return; continue;
    case 'K': case 'V': strtol(s + 1, (char**)&s, 10); s--; break;
    }
    if (gi++ <= 10) continue;
    if (*s == 'b' || *s == 'B' || *s == 'h' || *s == 'H') {
      uint32_t v = (uint32_t)env_read(at, 4);
      env_write(at, 4, *s == 'b' || *s == 'B' ? (v & 0xFFFFFF) | v << 24 : (v & 0xFFFF) | v << 16);
    }
    at += 4;
  }
}

static int env_call(uint32_t* fn) {
  if (!STATIC(*fn)) { /* a pointer out of the port's memory */
    Fn* f = by_host(*fn);
    if (f) *fn = f->ppc;
    else {
      int lo = 0, hi = s_nalias;
      while (lo < hi) {
        int m = (lo + hi) / 2;
        if (s_alias[m].host < *fn) lo = m + 1; else hi = m;
      }
      if (lo == s_nalias || s_alias[lo].host != *fn) stop("call through a pointer to", 0, *fn);
      *fn = s_alias[lo].ppc;
    }
  }
  int lo = 0, hi = s_nforeign;
  while (lo < hi) {
    int m = (lo + hi) / 2;
    if (s_foreign[m] < *fn) lo = m + 1; else hi = m;
  }
  if (*fn == s_record) return 1; /* the profiler's sums of measured times */
  if (lo < s_nforeign && s_foreign[lo] == *fn) {
    /* what every `new` and `delete` calls: they time themselves */
    const char* os = s_foreignName[lo];
    if (strcmp(os, "OSRestoreInterrupts") == 0 || strcmp(os, "__dt__11ScopedTimerFv") == 0) return 1;
    if (strcmp(os, "OSDisableInterrupts") == 0) {
      /* games keep the answer (g_ClStream_SavedInterruptLevel) */
      int was = OSDisableInterrupts();
      OSRestoreInterrupts(was);
      gk_r[3] = (uint32_t)was;
      return 1;
    }
    if (strcmp(os, "OSGetTick") == 0) { gk_r[3] = (uint32_t)console_time(); return 1; }
    if (strcmp(os, "OSGetTime") == 0) { int64_t t = console_time(); gk_r[3] = t >> 32, gk_r[4] = (uint32_t)t; return 1; }
    if (strcmp(os, "DebugPrintf") == 0) return 1; /* a line on the console's debug output, nothing in memory */
    gx_console(os);
    if (transform(os) || gx_command(os) || sound_console(os, &gk_r[3])) return 1;
    /* taken and given back within one function; the port's threads never
     * switch in the middle of the console's side */
    if (strcmp(os, "OSWaitSemaphore") == 0 || strcmp(os, "OSTryWaitSemaphore") == 0 || strcmp(os, "OSSignalSemaphore") == 0 ||
        strncmp(os, "DCFlush", 7) == 0 || strncmp(os, "DCInvalidate", 12) == 0 || strncmp(os, "DCStore", 7) == 0) { gk_r[3] = 1; return 1; }
    if (strcmp(os, "OSInitSemaphore") == 0) { env_write(gk_r[3], 4, gk_r[4]); return 1; } /* (os_thread.c's) */
    /* hardware waits the port answers at once (jvs_si.c, baseboard.c):
     * the console's side does the same, nothing of the game's changes.
     * (Not VIWaitForRetrace: the port's runs the retrace callbacks, which
     * change HSD_VIData; Frame_PostDrawOverlay then differed every frame.) */
    if (strcmp(os, "SIIsChanBusy") == 0) { gk_r[3] = 0; return 1; }
    if (strcmp(os, "AmExi_WaitIdle") == 0) return 1;
    if (strcmp(os, "DVDClose") == 0) { gk_r[3] = 1; return 1; } /* (dvd_min.c's: nothing to give back) */
    if (library(os)) return 1;
    if (strstr(os, "printf") && console_printf(os)) return 1;
    snprintf(s_why, sizeof s_why, "calls %s", s_foreignName[lo]);
    siglongjmp(s_stop, 1);
  }
  if (s_tracing < 0) console_step(*fn);
  /* these two read whole words: other bytes than the port's */
  if (*fn == s_strcmp || *fn == s_strcpy) {
    uint32_t p = gk_r[3], q = gk_r[4], c, d;
    do {
      d = env_read(q++, 1);
      if (*fn == s_strcpy) env_write(p++, 1, c = d); else c = env_read(p++, 1);
    } while (c && c == d);
    if (*fn == s_strcmp) gk_r[3] = c - d;
    return 1;
  }
  const Fn* f = by_ppc(*fn);
  if (f) narrow_stack(f);
  /* these two send colours of which they set one member: the rest of their
   * frame is to look unset, not like what an earlier function left there */
  if (*fn == s_partColors[0] || *fn == s_partColors[1])
    memset((void*)(uintptr_t)(gk_r[1] - 0x200), UNSET, 0x200), s_low = s_low < gk_r[1] - 0x200 ? s_low : gk_r[1] - 0x200;
  return 0;
}
static void stop(const char* why, uint32_t pc, uint32_t what) {
  snprintf(s_why, sizeof s_why, "%s %08x at %08x", why, what, pc);
  siglongjmp(s_stop, 1);
}
static struct sigaction s_oldSegv;
static int s_child; /* a copy made for one call, see lockstep_child() */
static void report(void);
static void on_segv(int sig, siginfo_t* si, void* ctx) {
  if (s_inside && s_mine) {
    snprintf(s_why, sizeof s_why, "reads %p", si->si_addr);
    siglongjmp(s_stop, 1);
  }
  if (s_child) report(); /* (the port's side crashed: what was compared until then) */
  sigaction(SIGSEGV, &s_oldSegv, NULL);
  (void)sig, (void)ctx;
}
static GekkoEnv kEnv = {env_read, env_write, env_call, stop, 0};

/* ---- the calls a function makes, for lockstep_check.py table --trace ---- */
typedef struct { Fn* fn; uint32_t r[3]; float f[3]; } Step;
#define NSTEP 4000
static Step s_con[NSTEP], s_port[NSTEP];
static int s_ncon, s_nport, s_tracing; /* s_tracing: the depth of the traced call, or 0 */

static void console_step(uint32_t ppc) {
  Fn* f = by_ppc(ppc);
  if (!f || s_ncon >= NSTEP) return;
  Step* t = &s_con[s_ncon++];
  t->fn = f;
  for (int i = 0; i < 3; i++) t->r[i] = gk_r[3 + i], t->f[i] = gk_f[1 + i][0];
}
static void port_step(Fn* f, const uint32_t* arg) {
  if (s_nport >= NSTEP) return;
  Step* t = &s_port[s_nport++];
  int g = 0, n = 0;
  memset(t, 0, sizeof *t);
  t->fn = f;
  for (const char* s = strchr(f->sig, ':') + 1; *s; s++) {
    if (*s == 'f') { if (n < 3) memcpy(&t->f[n++], arg, 4); arg++; }
    else if (*s == 'd') { double d; memcpy(&d, arg, 8); if (n < 3) t->f[n++] = d; arg += 2; }
    else if (*s == 'l') arg += 2;
    else if (*s == 'K') { strtol(s + 1, (char**)&s, 10); s--; }
    else if (*s == 'V') { int size = strtol(s + 1, (char**)&s, 10); s--; if (g < 3) t->r[g++] = 0; arg += (size + 3) / 4; }
    else { if (g < 3) t->r[g++] = *arg; arg++; }
  }
}
static void print_steps(const char* who, const Step* t, int n) {
  for (int i = 0; i < n && i < 60; i++)
    fprintf(s_out, "      %s %s(%x %x %x | %.9g %.9g %.9g)\n", who, t[i].fn->name, t[i].r[0], t[i].r[1], t[i].r[2], t[i].f[0], t[i].f[1], t[i].f[2]);
}

static void print_words(uint32_t at) { /* what the first argument points to, after the call */
  if (at < 0x80000000u || at >= 0x82000000u) return;
  fprintf(s_out, "      memory");
  for (int i = 0; i < 16; i++) fprintf(s_out, " %08x", ((uint32_t*)(uintptr_t)at)[i]);
  fputc('\n', s_out);
}

/* ---- the calls ---- */
typedef struct {
  Fn* fn;
  uint32_t ret, args, argsEnd;
  int compare;      /* the interpreter came through */
  int childDiffers;
  uint32_t r3, r4;
  double f1;
  Writes w;
  GxLog gx;         /* what the console's side sent to GX */
  int gxFrom;       /* where the port's own begins in mkgp2pc_gx_port */
} Call;
static Call s_call[512];

void lockstep_hook(void);
void lockstep_exit(void);

static void run_console(Call* c, uint32_t* sp) {
  Fn* f = c->fn;
  int gi = 3, fi = 1;
  uint32_t* arg = sp + 2;
  uint32_t top = (uint32_t)(uintptr_t)s_stack + PSTACK - 0x1000;
  uint32_t out = top + 8;
  if (s_low) memset((void*)(uintptr_t)s_low, UNSET, (uint32_t)(uintptr_t)s_stack + PSTACK - s_low);
  else memset(s_stack, UNSET, PSTACK);
  s_low = (uint32_t)(uintptr_t)s_stack + PSTACK;
  memset(&gk_r[3], 0, 29 * 4);
  gk_r[0] = 0;
  memset(gk_f, 0, sizeof gk_f);
  s_projSet = s_viewSet = 0;
  gk_r[1] = top;
  gk_r[2] = 0x806DA260;
  gk_r[13] = 0x806D6D20;
  for (const char* s = strchr(f->sig, ':') + 1; *s; s++) {
    uint32_t v = *arg;
    float fl;
    double db;
    switch (*s) {
    /* past f8 a float goes to the stack as a single (MWCC; SprScene::Draw
     * takes nine floats); a double there is given up, no function has one */
    case 'f':
      memcpy(&fl, arg++, 4);
      if (fi > 8) { uint32_t w; memcpy(&w, &fl, 4); env_write(out, 4, w); out += 4; continue; }
      gk_f[fi][0] = gk_f[fi][1] = fl;
      fi++;
      continue;
    case 'd': memcpy(&db, arg, 8); arg += 2; if (fi > 8) goto many; gk_f[fi++][0] = db; continue;
    case 'b': v = (uint8_t)v; arg++; break;
    case 'B': v = (int8_t)v; arg++; break;
    case 'h': v = (uint16_t)v; arg++; break;
    case 'H': v = (int16_t)v; arg++; break;
    case 'i': arg++; break;
    case 'l':
      gi += !(gi & 1);
      if (gi > 9) goto many;
      gk_r[gi++] = arg[1];
      gk_r[gi++] = arg[0];
      arg += 2;
      continue;
    case 'K': /* no argument on the port's side: a constant for the console (a destructor's flag) */
      v = (uint32_t)strtol(s + 1, (char**)&s, 10);
      s--;
      if (gi <= 10) gk_r[gi++] = v;
      continue;
    case 'V': { /* a struct by value: the console gets its address */
      int size = strtol(s + 1, (char**)&s, 10);
      s--;
      v = (uint32_t)(uintptr_t)arg;
      arg += (size + 3) / 4;
      break;
    }
    }
    v = to_console(v, 1);
    if (gi <= 10) gk_r[gi++] = v;
    else {
      /* a narrow argument on the stack: the console's code reads the last
       * byte or halfword of its word, which is the first in the port's order */
      if (*s == 'b' || *s == 'B') v = (v & 0xFFFFFF) | v << 24;
      else if (*s == 'h' || *s == 'H') v = (v & 0xFFFF) | v << 16;
      env_write(out, 4, v);
      out += 4;
    }
  }
  c->args = (uint32_t)(uintptr_t)sp;
  c->argsEnd = (uint32_t)(uintptr_t)arg;
  gk_float_load = 0; /* (a call given up in the middle) */
  gk_env = &kEnv;
  gekko_call(f->ppc);
  c->r3 = gk_r[3];
  c->r4 = gk_r[4];
  c->f1 = gk_f[1][0];
  return;
many:
  stop("more arguments than the registers hold", 0, 0);
}

int lockstep_enter(uint32_t* sp) {
  if (!s_on || s_inside) return 0;
  Fn* f = by_host(sp[0] - 5);
  if (!f) return 0;
  if ((uint32_t)(f - s_fn) == s_freeToHeap) { block_freed(sp[3]); return 0; } /* (heap, block) */
  if (!s_mine) {
    /* the thread main runs in; main itself never returns */
    if (strcmp(f->name, "main") != 0) return 0;
    s_mine = 1;
    return 0;
  }
  f->calls++;
  if (s_nonStack) frames_left((uint32_t)(uintptr_t)sp);
  if (f->wide && sp[2])
    for (int k = 0; k < s_nwide; k++) if (f->wide >> k & 1) enter_cell(sp[2] + s_wide[k].off, (uint32_t)(uintptr_t)sp);
  int inner = s_depth > 0;
  /* Not compared this time: (1) a display list, 3,000,000 steps each time;
   * (2) after a while a slow one (a whole scene's update or drawing) only now
   * and then; (3) called often enough. One that has differed before may do so
   * now: what its caller then shows is not the caller's own. */
  int endless = f->endless >= 3 && !f->checked;
  if (endless || (f->seconds > 1 && f->left < 1000000 && f->checked >= 100 && f->calls % 16) || s_depth >= 500 || (!inner && f->left <= 0) ||
      (inner && f->checked + f->stopped > s_inner)) {
    if (endless) f->stopped++;
    if (inner && f->differ) s_call[s_depth - 1].childDiffers = 1;
    return 0;
  }
  if (!inner) f->left--;
  Call* c = &s_call[s_depth];
  memset(c, 0, sizeof *c);
  c->fn = f;
  c->ret = sp[1];
  s_inside = 1;
  if (!s_comparing) mkgp2pc_gx_port.n = 0;
  c->gxFrom = mkgp2pc_gx_port.n;
  s_gx.n = 0;
  sound_console_begin();
  if (s_tracing > 0) port_step(f, sp + 2);
  if (f->trace && !s_tracing) s_tracing = -1, s_ncon = s_nport = 0;
  struct timespec from, to;
  clock_gettime(CLOCK_MONOTONIC, &from);
  /* (given up for its length: the next time with more, so that a long loader or
   * a search through a table is compared at all) */
  kEnv.max_steps = f->endless == 1 && !f->checked ? 60000000 : 3000000;
  if (sigsetjmp(s_stop, 1) == 0) {
    run_console(c, sp);
    c->compare = 1;
    c->w.n = s_nused;
    c->w.w = malloc(s_nused * sizeof(Word) + 1);
    for (int i = 0; i < s_nused; i++) c->w.w[i] = s_word[s_used[i]];
    if (s_gx.n) for (int i = 0; i < s_gx.n; i++) gx_put(&c->gx, s_gx.w[i]);
  } else {
    f->stopped++;
    if (!f->why[0]) strcpy(f->why, s_why);
    if (strncmp(s_why, "steps", 5) == 0) f->endless++;
    if (s_froze == s_depth + 1) s_froze = 0;
  }
  clock_gettime(CLOCK_MONOTONIC, &to);
  f->seconds += (to.tv_sec - from.tv_sec) + (to.tv_nsec - from.tv_nsec) / 1e9;
  forget();
  s_inside = 0;
  s_depth++;
  s_comparing += c->compare;
  if (s_tracing < 0) s_tracing = s_depth;
  sp[1] = (uint32_t)(uintptr_t)lockstep_exit;
  return 1;
}

/* the console's value v against the port's h: the same thing? */
static int same(uint32_t v, uint32_t h) {
  if (v == h) return 1;
  if ((v & 0x7FFFFFFF) == 0 && (h & 0x7FFFFFFF) == 0) return 1; /* 0 and -0 */
  if ((v & 0x7FFFFFFF) > 0x7F800000 && (h & 0x7FFFFFFF) > 0x7F800000) return 1; /* NaN */
  if (v - (uint32_t)(uintptr_t)s_stack < PSTACK) return 1;
  Fn* f = by_ppc(v);
  if (f && f->host == h) return 1; /* (also a number that looks like a function of the port: flags 0x08002A00) */
  if (STATIC(v)) {
    Obj* o = object(v);
    if (o && o->host > 2 && v - o->ppc + o->host == h) return 1;
    Obj* next = object(v + 0x40); /* (row -1 of an array) */
    if (next && next->host > 2 && v - next->ppc + next->host == h) return 1;
    return !(o && o->host > 2) && h >= (uint32_t)(uintptr_t)__executable_start && h < s_end; /* code, a string */
  }
  return 0;
}

static void report(void);
static unsigned long long s_gxCalls; /* entries of gx_calls.h that were compared */
static int s_next;
static int vtable(uint32_t v) {
  Obj* o = object(v);
  return o && o->ppc == v && o->vt;
}
static int vtable_host(uint32_t h) { /* inside one of the port's virtual tables */
  int lo = 0, hi = s_nvt;
  while (lo < hi) {
    int m = (lo + hi) / 2;
    if (s_vt[m].host <= h) lo = m + 1; else hi = m;
  }
  return lo && h - s_vt[lo - 1].host < s_vt[lo - 1].size;
}
static uint32_t s_page = 1; /* a page found mapped during this comparison */
static int mapped(uint32_t a) {
  unsigned char in;
  if ((a & ~4095u) == s_page) return 1;
  if (mincore((void*)(uintptr_t)(a & ~4095u), 4096, &in) != 0) return 0;
  s_page = a & ~4095u;
  return 1;
}

static void note(Call* c, const char* where, uint32_t v, uint32_t h) {
  float a, b;
  memcpy(&a, &v, 4);
  memcpy(&b, &h, 4);
  if (c->fn->notes++ < (unsigned)s_notes)
    fprintf(s_out, "  %s: %s console %08x (%.9g) port %08x (%.9g)\n", c->fn->name, where, v, a, h, b);
}

int lockstep_logging(void) { return s_mine && s_comparing && !s_inside; }

/* The two lists of a call side by side: the first difference is noted. */
/* MKGP2PC_LOCKSTEP_GX=N: with a difference, both lists from 8 calls before it to N calls after it */
static void gx_print(const char* side, const GxLog* l, int from, int k) {
  static int count = -1;
  if (count < 0) count = getenv("MKGP2PC_LOCKSTEP_GX") ? atoi(getenv("MKGP2PC_LOCKSTEP_GX")) : 0;
  if (!count) return;
  fprintf(s_out, "    %s:", side);
  for (int i = from, at = 0; i < l->n && at < k + count; i += 1 + (l->w[i] & 0xFFFF), at++) {
    if (at < k - 8) continue;
    const char* name = kGx[l->w[i] >> 16].name;
    fprintf(s_out, " %s", strncmp(name, "GXParam", 7) == 0 ? "" : name + 2);
    for (int q = 1; q <= (int)(l->w[i] & 0xFFFF); q++) fprintf(s_out, "%s%x", q > 1 ? "," : "", l->w[i + q]);
  }
  fprintf(s_out, "\n");
}
static int gx_compare(Call* c) {
  const GxLog *a = &c->gx, *b = &mkgp2pc_gx_port;
  int i = 0, j = c->gxFrom, k = 0;
  static int f32 = -1, u32;
  if (f32 < 0) f32 = gx_kind("GXParam1f32"), u32 = gx_kind("GXParam1u32");
  char buf[160];
  for (; i < a->n && j < b->n; k++) {
    int x = a->w[i] >> 16, y = b->w[j] >> 16, n = a->w[i] & 0xFFFF, m = b->w[j] & 0xFFFF;
    if (y == f32) y = u32; /* (a stfs or a stw to the pipe) */
    if (x != y || n != m) {
      if (c->fn->notes++ < (unsigned)s_notes)
        fprintf(s_out, "  %s: GX call %d console %s (%d words) port %s (%d words)\n", c->fn->name, k, kGx[x].name, n, kGx[y].name, m);
      return 1;
    }
    for (int q = 1; q <= n; q++)
      if (!same(a->w[i + q], b->w[j + q]) && a->w[i + q] != GX_UNSET) {
        snprintf(buf, sizeof buf, "GX call %d %s word %d", k, kGx[x].name, q - 1);
        note(c, buf, a->w[i + q], b->w[j + q]);
        if (c->fn->notes <= (unsigned)s_notes) gx_print("console", a, 0, k), gx_print("port", b, c->gxFrom, k);
        return 1;
      }
    i += n + 1, j += m + 1;
  }
  s_gxCalls += k;
  if (i >= a->n && j >= b->n) return 0;
  if (c->fn->notes++ < (unsigned)s_notes)
    fprintf(s_out, "  %s: GX call %d only on the %s: %s\n", c->fn->name, k, i < a->n ? "console" : "port",
            kGx[(i < a->n ? a->w[i] : b->w[j]) >> 16].name);
  return 1;
}

uint32_t lockstep_leave(uint32_t eax, uint32_t edx, uint8_t* fpu, uint32_t esp) {
  Call* c = &s_call[--s_depth];
  s_comparing -= c->compare;
  Fn* f = c->fn;
  int n = 0;
  s_inside = 1;
  if (c->compare) {
    char buf[160];
    f->checked++;
    s_total++;
    switch (f->sig[0]) {
    case 'f': case 'd': {
      long double st;
      memcpy(&st, fpu + 28, 10);
      double p = st, q = c->f1;
      if (p != q && !(isnan(p) && isnan(q))) {
        n++;
        if (f->notes++ < (unsigned)s_notes) fprintf(s_out, "  %s: result console %.17g port %.17g\n", f->name, q, p);
      }
      break;
    }
    case 'b': case 'B': if ((uint8_t)eax != (uint8_t)c->r3) { n++; note(c, "result", (uint8_t)c->r3, (uint8_t)eax); } break;
    case 'h': case 'H': if ((uint16_t)eax != (uint16_t)c->r3) { n++; note(c, "result", (uint16_t)c->r3, (uint16_t)eax); } break;
    case 'i': if (!same(c->r3, eax)) { n++; note(c, "result", c->r3, eax); } break;
    case 'l': if (c->r4 != eax || c->r3 != edx) { n++; note(c, "result", c->r4, eax); } break;
    }
    s_page = 1;
    for (int i = 0; i < c->w.n; i++) {
      Word* w = &c->w.w[i];
      if (STATIC(w->at - ONLY_THERE)) continue;
      if (w->at >= c->args - 0x10000 && w->at < c->argsEnd) continue;
      uint32_t v = 0, h = 0, m = 0;
      memcpy(&v, w->b, 4);
      if (!mapped(w->at)) { /* the port has given the memory back meanwhile (a destructor's delete) */
        if (f->notes++ < (unsigned)s_notes) fprintf(s_out, "  %s: wrote %08x, no longer the port's\n", f->name, w->at);
        continue;
      }
      memcpy(&h, (void*)(uintptr_t)w->at, 4);
      if (w->mask == 15 && STATIC(v) && vtable(v) && vtable_host(h)) {
        /* a destructor (this one or one it reached) sets each base's table
         * pointer on the way down; the object is dead after it, and clang
         * leaves out those stores. (A constructor's table pointer is the
         * same one on both sides and passes above.) */
        continue;
      }
      for (int k = 0; k < 4; k++) if (w->mask >> k & 1) m |= 0xFFu << (8 * k);
      if (w->mask == 15 ? same(v, h) : ((v ^ h) & m) == 0) continue;
      if (dead(w->at)) continue;
      /* an object this call made: its table was not there yet when the console's
       * side wrote its members */
      uint32_t there = members(w->at, 4);
      if (there != w->at) {
        uint32_t o;
        memcpy(&o, (void*)(uintptr_t)there, 4);
        if (w->mask == 15 ? same(v, o) : ((v ^ o) & m) == 0) continue;
      }
      uint32_t* arg = (uint32_t*)(uintptr_t)c->args + 2;
      const char* name = NULL;
      uint32_t off = 0;
      for (int k = 0; k < s_nobj; k++)
        if (s_obj[k].host > 2 && w->at - s_obj[k].host < s_obj[k].size) { name = s_obj[k].name; off = w->at - s_obj[k].host; break; }
      if (name && (strcmp(name, "g_spriteProfileTimes") == 0 || strstr(name, "Tick"))) continue; /* measured times */
      n++;
      if (name) snprintf(buf, sizeof buf, "%.100s+%x", name, off);
      else {
        int best = -1;
        for (int k = 0; arg + k < (uint32_t*)(uintptr_t)c->argsEnd; k++)
          if (w->at - arg[k] < 0x4000 && (best < 0 || arg[k] > arg[best])) best = k;
        if (best >= 0) snprintf(buf, sizeof buf, "arg%d+%x", best, w->at - arg[best]);
        else snprintf(buf, sizeof buf, "%08x", w->at);
      }
      note(c, buf, v & m, h & m);
    }
    free(c->w.w);
    n += gx_compare(c);
  }
  free(c->gx.w);
  if (n && f->notes <= (unsigned)s_notes) { /* the call's arguments */
    uint32_t* arg = (uint32_t*)(uintptr_t)c->args + 2;
    fprintf(s_out, "    call %u, arguments", f->calls);
    for (int k = 0; k < 10 && arg + k < (uint32_t*)(uintptr_t)c->argsEnd; k++) {
      float x;
      memcpy(&x, arg + k, 4);
      fprintf(s_out, " %08x(%.9g)", arg[k], x);
    }
    fputc('\n', s_out);
  }
  if (s_tracing == s_depth + 1) {
    if (n && f->differ < 3) print_words(((uint32_t*)(uintptr_t)c->args)[2]), print_steps("console", s_con, s_ncon), print_steps("port   ", s_port, s_nport);
    s_tracing = 0;
  }
  if (n) f->differ++;
  if (n && !c->childDiffers) f->own++;
  if ((n || c->childDiffers) && s_depth) s_call[s_depth - 1].childDiffers = 1;
  if (s_froze > s_depth) s_froze = 0;
  s_inside = 0;
  if (s_total >= s_next) s_next = s_total + 3000, report();
  (void)esp;
  return c->ret;
}

__asm__(
    ".text\n.globl lockstep_hook\nlockstep_hook:\n"
    "  pushf\n  pusha\n  lea 36(%esp), %eax\n  mov %esp, %ebx\n  sub $528, %esp\n  and $-16, %esp\n  fxsave (%esp)\n"
    "  sub $12, %esp\n  push %eax\n  cld\n  call lockstep_enter\n  add $16, %esp\n  fxrstor (%esp)\n  mov %ebx, %esp\n  popa\n  popf\n  ret\n"
    ".globl lockstep_exit\nlockstep_exit:\n"
    "  sub $4, %esp\n  pushf\n  pusha\n  mov %esp, %ebx\n  sub $624, %esp\n  and $-16, %esp\n"
    "  fxsave 112(%esp)\n  fnsave (%esp)\n  mov %esp, %ecx\n"
    "  sub $16, %esp\n  mov %ebx, 12(%esp)\n  mov %ecx, 8(%esp)\n  mov 20(%ebx), %edx\n  mov %edx, 4(%esp)\n  mov 28(%ebx), %eax\n  mov %eax, (%esp)\n  cld\n"
    "  call lockstep_leave\n  add $16, %esp\n  fxrstor 112(%esp)\n  mov %eax, 36(%ebx)\n  mov %ebx, %esp\n  popa\n  popf\n  ret\n");

/* The list of functions so far, beside the notes: OUT.<pid>.sum. A game under test is
 * usually killed, so it is written now and then. */
static char s_sum[2100];
static void report(void) {
  FILE* o = s_sum[0] ? fopen(s_sum, "w") : NULL;
  if (!o) return;
  for (int i = 0; i < s_nfn; i++) {
    Fn* f = &s_fn[i];
    if (f->calls) fprintf(o, "F %s calls %u checked %u differ %u own %u stopped %u %s\n", f->name, f->calls, f->checked, f->differ, f->own, f->stopped, f->why[0] ? f->why : "-");
    if (f->seconds >= 0.1) fprintf(o, "T %s %.1f\n", f->name, f->seconds);
  }
  fprintf(o, "GX %llu\n", s_gxCalls);
  fclose(o);
  fflush(s_out);
}

/* A copy made by fork() for one call (control.c's `call fork`): its own
 * notes and list, counted from nothing, so that they hold that call only. */
static char s_base[2048];
void lockstep_child(void (*crash)(int, siginfo_t*, void*)) {
  char name[2100];
  if (!s_on || !s_base[0]) return;
  s_child = 1;
  memset(&s_oldSegv, 0, sizeof s_oldSegv); /* what on_segv hands the port's own faults to */
  s_oldSegv.sa_sigaction = crash;
  s_oldSegv.sa_flags = SA_SIGINFO;
  snprintf(name, sizeof name, "%s.%d", s_base, (int)getpid());
  s_out = fopen(name, "w");
  if (!s_out) s_out = stderr;
  snprintf(s_sum, sizeof s_sum, "%s.sum", name);
  for (int i = 0; i < s_nfn; i++) {
    Fn* f = &s_fn[i];
    f->left = 1000; /* (a scene is short and mostly new code) */
    f->calls = f->checked = f->differ = f->own = f->stopped = f->notes = 0;
    f->why[0] = 0;
    f->seconds = 0;
  }
}
/* the watched function an address of the port is in, or the next one below it */
const char* lockstep_where(uint32_t host, uint32_t* off) {
  int lo = 0, hi = s_nfn;
  while (lo < hi) {
    int m = (lo + hi) / 2;
    if (s_fn[s_byHost[m]].host <= host) lo = m + 1; else hi = m;
  }
  if (!s_on || !lo) return NULL;
  *off = host - s_fn[s_byHost[lo - 1]].host;
  return s_fn[s_byHost[lo - 1]].name;
}
void lockstep_child_done(void) { report(); fflush(s_out); }

static int cmp_host(const void* a, const void* b) {
  uint32_t x = s_fn[*(const int*)a].host, y = s_fn[*(const int*)b].host;
  return x < y ? -1 : x > y;
}

static int cmp_objHost(const void* a, const void* b) {
  uint32_t x = s_obj[*(const int*)a].host, y = s_obj[*(const int*)b].host;
  return x < y ? -1 : x > y;
}

__attribute__((constructor)) static void start(void) {
  const char* path = getenv("MKGP2PC_LOCKSTEP");
  FILE* t = path ? fopen(path, "r") : NULL;
  if (!t) return;
  static char line[4096], a[2048], b[2048];
  int each = 20, n;
  uint32_t x, y, z;
  s_out = stderr;
  while (fgets(line, sizeof line, t)) {
    if (sscanf(line, "DOL %2000[^\n]", a) == 1) { if (gekko_load(a)) { fprintf(stderr, "lockstep: %s\n", a); exit(1); } }
    else if (sscanf(line, "OUT %2000[^\n]", a) == 1) {
      /* one pair of files for each copy that plays */
      char name[2100];
      snprintf(s_base, sizeof s_base, "%s", a);
      snprintf(name, sizeof name, "%s.%d", a, (int)getpid());
      s_out = fopen(name, "w");
      snprintf(s_sum, sizeof s_sum, "%s.sum", name);
    }
    else if (sscanf(line, "EACH %d", &each) == 1) ;
    else if (sscanf(line, "END %x", &s_end) == 1) ;
    else if (s_nwide < 16 && sscanf(line, "W %s %x", a, &x) == 2) s_wide[s_nwide++] = (Wide){strdup(a), x};
    else if (sscanf(line, "L %x", &x) == 1) enter_variable(x);
    else if (s_nsmall < 256 && sscanf(line, "S %x %x %x", &s_small[s_nsmall].at, &s_small[s_nsmall].size, &s_small[s_nsmall].kind) == 3) s_nsmall++;
    else if (s_nbehind < 128 && sscanf(line, "B %x %x %x", &s_behind[s_nbehind].at, &s_behind[s_nbehind].size, &s_behind[s_nbehind].members) == 3) {
      uint32_t at = s_behind[s_nbehind].at, end = at + s_behind[s_nbehind].size, m = s_behind[s_nbehind++].members;
      if (at < s_behindLo) s_behindLo = at;
      if (end > s_behindHi) s_behindHi = end;
      if (m > s_behindMost) s_behindMost = m;
    }
    else if (sscanf(line, "TRACE %s", a) == 1) {
      for (int k = 0; k < s_nfn; k++) if (strcmp(s_fn[k].name, a) == 0) s_fn[k].trace = 1;
    }
    else if (sscanf(line, "STRCMP %x", &s_strcmp) == 1 || sscanf(line, "STRCPY %x", &s_strcpy) == 1) ;
    else if (sscanf(line, "INNER %u", &s_inner) == 1) ;
    else if (sscanf(line, "NOTES %d", &s_notes) == 1) ;
    else if (sscanf(line, "F %x %x %d %s %s", &x, &y, &n, a, b) == 5) {
      if (s_nfn % 4096 == 0) s_fn = realloc(s_fn, (s_nfn + 4096) * sizeof *s_fn);
      memset(&s_fn[s_nfn], 0, sizeof *s_fn);
      s_fn[s_nfn].ppc = x, s_fn[s_nfn].host = y, s_fn[s_nfn].check = n, s_fn[s_nfn].left = each;
      s_fn[s_nfn].sig = strdup(a), s_fn[s_nfn].name = strdup(b);
      if (strncmp(b, "Profiler_RecordFrame", 20) == 0) s_record = x;
      if (strcmp(b, "HSD_TExpSetReg") == 0) s_partColors[0] = x;
      if (strncmp(b, "GXChannel_PushChannelColors", 27) == 0) s_partColors[1] = x;
      if (strcmp(b, "OSFreeToHeap") == 0) s_freeToHeap = s_nfn;
      for (int k = 0; k < s_nwide; k++) if (strstr(b, s_wide[k].class)) s_fn[s_nfn].wide |= 1 << k;
      s_nfn++;
    } else if (sscanf(line, "D %x %x %x %s", &x, &y, &z, a) == 4) {
      if (s_nrandom < 8 && (y == 4 && (strcmp(a, "seed") == 0 || strstr(a, "RandSeed") && a[0] == 'g' || strcmp(a, "g_vsSharedSeed") == 0) ||
                            strcmp(a, "g_lcgState") == 0)) /* rand()'s state (8 bytes in symbols.txt, the word at +0) */
        s_random[s_nrandom++] = z;
      if (s_nobj % 4096 == 0) s_obj = realloc(s_obj, (s_nobj + 4096) * sizeof *s_obj);
      s_obj[s_nobj++] = (Obj){x, y, z, strdup(a), strncmp(a, "__vt__", 6) == 0, strcmp(a, "g_itemObjectManager") == 0};
    } else if (sscanf(line, "V %x %x", &x, &y) == 2) {
      if (s_nvt % 1024 == 0) s_vt = realloc(s_vt, (s_nvt + 1024) * sizeof *s_vt);
      s_vt[s_nvt].host = x, s_vt[s_nvt++].size = y;
    } else if (sscanf(line, "H %x %x", &x, &y) == 2) {
      if (s_nalias % 1024 == 0) s_alias = realloc(s_alias, (s_nalias + 1024) * sizeof *s_alias);
      s_alias[s_nalias].host = x, s_alias[s_nalias++].ppc = y;
    } else if (sscanf(line, "X %x %s", &x, a) == 2) {
      if (s_nforeign % 1024 == 0) {
        s_foreign = realloc(s_foreign, (s_nforeign + 1024) * 4);
        s_foreignName = realloc(s_foreignName, (s_nforeign + 1024) * sizeof(char*));
      }
      s_foreign[s_nforeign] = x, s_foreignName[s_nforeign++] = strdup(a);
    }
  }
  /* only the copies compare (port/tools/direct_scene.py): the way there is short */
  if (getenv("MKGP2PC_LOCKSTEP_COPIES")) for (int i = 0; i < s_nfn; i++) s_fn[i].left = 0;
  fclose(t);
  s_byHost = malloc(s_nfn * sizeof(int));
  for (int i = 0; i < s_nfn; i++) s_byHost[i] = i;
  qsort(s_byHost, s_nfn, sizeof(int), cmp_host);
  s_objByHost = malloc(s_nobj * sizeof(int));
  for (int i = 0; i < s_nobj; i++) if (s_obj[i].host > 2) s_objByHost[s_nobjByHost++] = i;
  qsort(s_objByHost, s_nobjByHost, sizeof(int), cmp_objHost);
  s_stack = mmap(NULL, PSTACK, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  struct sigaction sa;
  memset(&sa, 0, sizeof sa);
  sa.sa_sigaction = on_segv;
  sa.sa_flags = SA_SIGINFO | SA_NODEFER;
  sigaction(SIGSEGV, &sa, &s_oldSegv);
  int hooked = 0, bad = 0;
  { /* the port's clock through lockstep_time() */
    uint8_t* from[2] = {(uint8_t*)(uintptr_t)OSGetTime, (uint8_t*)(uintptr_t)OSGetTick};
    s_clockBase = OSGetTime() - clock_now();
    for (int k = 0; k < 2; k++) {
      uint8_t* p = from[k];
      mprotect((void*)((uintptr_t)p & ~4095u), 8192, PROT_READ | PROT_WRITE | PROT_EXEC);
      int32_t rel = (int32_t)((k ? (uint8_t*)lockstep_tick : (uint8_t*)lockstep_time) - (p + 5));
      p[0] = 0xE9;
      memcpy(p + 1, &rel, 4);
    }
  }
  for (int i = 0; i < s_nfn; i++) {
    uint8_t* p = (uint8_t*)(uintptr_t)s_fn[i].host;
    if (!s_fn[i].check && (uint32_t)i != s_freeToHeap) continue;
    if (memcmp(p, "\x90\x90\x90\x90\x90", 5) && memcmp(p, "\x66\x90\x66\x90\x90", 5)) { bad++; continue; }
    void* page = (void*)((uintptr_t)p & ~4095u);
    mprotect(page, 8192, PROT_READ | PROT_WRITE | PROT_EXEC);
    int32_t rel = (int32_t)((uint8_t*)lockstep_hook - (p + 5));
    p[0] = 0xE8;
    memcpy(p + 1, &rel, 4);
    hooked++;
  }
  fprintf(stderr, "lockstep: %d functions, %d without the room for a hook\n", hooked, bad);
  atexit(report);
  s_on = 1;
}
