/*
 * AddressSanitizer for the game's own heaps (sanitizer build only:
 * port/tools/link_census.py --sanitize, docs/port/sanitize.md).
 *
 * The game allocates from Dolphin OS heaps inside main memory
 * (OSAllocFromHeap, src/game/OSAlloc_Game.cpp), which AddressSanitizer
 * knows nothing about: to it the whole of main memory is one mapping that
 * may be read and written anywhere. This file sits between the game and
 * that allocator (the link wraps OSAllocFromHeap, OSFreeToHeap,
 * OSCreateHeap, OSDestroyHeap and OSInitAlloc) and tells AddressSanitizer
 * which bytes are a live block:
 *
 * - a heap is poisoned from end to end when it is created; the allocator's
 *   unit is compiled without instrumentation, so its own headers and free
 *   lists stay usable;
 * - each block is asked for with RIGHT_RZ more bytes, and only the bytes the
 *   game asked for are unpoisoned (the allocator's 32-byte header in front
 *   of the block stays poisoned: the left red zone);
 * - a freed block is poisoned again and held back (QUARANTINE bytes in all)
 *   before it really goes back to the heap, so a use after the free finds
 *   poisoned memory instead of a new block;
 * - a free of something that is not a live block is reported with the
 *   caller's stack and not passed on.
 *
 * OSDestroyHeap ends every block of the heap at once (HSD does that between
 * scenes): the heap is poisoned again and the blocks held back are dropped.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <sanitizer/asan_interface.h>
#include <sanitizer/common_interface_defs.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RIGHT_RZ 32u
#define QUARANTINE (4u << 20)
#define MAX_HEAPS 8
#define LIVE_SLOTS (1u << 18) /* open addressing; more than the game ever has */

void* __real_OSAllocFromHeap(int heap, unsigned long size);
void __real_OSFreeToHeap(int heap, void* ptr);
int __real_OSCreateHeap(void* start, void* end);
void __real_OSDestroyHeap(int heap);
void* __real_OSInitAlloc(void* start, void* end, int maxHeaps);

/* the sound and loader threads allocate too */
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;

typedef struct {
  uintptr_t ptr; /* 0: empty (linear probing, deletion by shifting back) */
  uint32_t size;
  int32_t heap;
  uintptr_t by[6]; /* (CALLERS) who allocated it, for the reports (describe) */
} Live;
static Live s_live[LIVE_SLOTS];

typedef struct {
  uintptr_t lo, hi;
} Range;
static Range s_heaps[MAX_HEAPS];

#define CALLERS 6
typedef struct {
  uintptr_t ptr;
  uint32_t size;
  int32_t heap;
  uintptr_t freer[CALLERS]; /* who freed it, for the reports (describe) */
} Held;

/* the last heaps OSDestroyHeap ended, for the reports */
typedef struct {
  uintptr_t lo, hi;
  int32_t heap;
  uintptr_t by[CALLERS];
} Ended;
#define ENDED_SLOTS 16u
static Ended s_ended[ENDED_SLOTS];
static uint32_t s_endedNext;

/* The return addresses of the caller's callers, by the frame pointers
 * (the game's units are compiled without optimisation). Code without
 * frame pointers (MusyX, the host's libraries) leaves anything in the slot,
 * so the walk stays inside the thread's own stack. */
static __thread uintptr_t s_stackLo, s_stackHi;
__attribute__((no_sanitize("address"), noinline)) static void callers(uintptr_t* out) {
  memset(out, 0, CALLERS * sizeof(*out));
  if (s_stackHi == 0) {
    pthread_attr_t attr;
    void* base;
    size_t size;
    if (pthread_getattr_np(pthread_self(), &attr) != 0) {
      return;
    }
    if (pthread_attr_getstack(&attr, &base, &size) == 0) {
      s_stackLo = (uintptr_t)base, s_stackHi = (uintptr_t)base + size;
    }
    pthread_attr_destroy(&attr);
    if (s_stackHi == 0) {
      return;
    }
  }
  uintptr_t* fp = (uintptr_t*)__builtin_frame_address(0);
  for (int i = 0; i < CALLERS + 1; i++) {
    if ((uintptr_t)fp < s_stackLo || (uintptr_t)fp > s_stackHi - 2 * sizeof(uintptr_t) || ((uintptr_t)fp & 3u) != 0) {
      break;
    }
    uintptr_t* next = (uintptr_t*)fp[0];
    if (i > 0) {
      out[i - 1] = fp[1];
    }
    if (next <= fp) {
      break;
    }
    fp = next;
  }
}
#define HELD_SLOTS 65536u
static Held s_held[HELD_SLOTS];
static uint32_t s_heldHead, s_heldCount, s_heldBytes;

static uint32_t slot_of(uintptr_t p) { return (uint32_t)((p >> 5) * 2654435761u) & (LIVE_SLOTS - 1); }

static Live* live_find(uintptr_t p) {
  for (uint32_t i = slot_of(p), n = 0; n < LIVE_SLOTS; i = (i + 1) & (LIVE_SLOTS - 1), n++) {
    if (s_live[i].ptr == p) {
      return &s_live[i];
    }
    if (s_live[i].ptr == 0) {
      return NULL;
    }
  }
  return NULL;
}

static void live_add(uintptr_t p, uint32_t size, int heap) {
  for (uint32_t i = slot_of(p);; i = (i + 1) & (LIVE_SLOTS - 1)) {
    if (s_live[i].ptr == 0) {
      s_live[i].ptr = p, s_live[i].size = size, s_live[i].heap = heap;
      callers(s_live[i].by);
      return;
    }
  }
}

static void live_del(Live* l) {
  uint32_t i = (uint32_t)(l - s_live), j = i;
  for (;;) {
    j = (j + 1) & (LIVE_SLOTS - 1);
    if (s_live[j].ptr == 0) {
      break;
    }
    uint32_t k = slot_of(s_live[j].ptr);
    /* the entry at j may move to i when its home k is not in (i, j] */
    if ((i <= j) ? (k <= i || k > j) : (k <= i && k > j)) {
      s_live[i] = s_live[j];
      i = j;
    }
  }
  s_live[i].ptr = 0;
}

static void report(const char* what, int heap, const void* p) {
  fprintf(stderr, "==heap_redzones== %s: heap %d, pointer %p\n", what, heap, p);
  __sanitizer_print_stack_trace();
}

/* blocks that went back to their heap after being held, for the reports */
#define GONE_SLOTS 16384u
static Held s_gone[GONE_SLOTS];
static uint32_t s_goneNext;
static void gone(const Held* h) { s_gone[s_goneNext++ % GONE_SLOTS] = *h; }

static void release_oldest(void) {
  Held* h = &s_held[s_heldHead];
  s_heldHead = (s_heldHead + 1) % HELD_SLOTS;
  s_heldCount--;
  s_heldBytes -= h->size;
  if (h->ptr != 0) {
    gone(h);
    __real_OSFreeToHeap(h->heap, (void*)h->ptr);
  }
}

/* every held block of one heap (or of all, heap -1) goes back now */
static void release_heap(int heap, int dropOnly) {
  for (uint32_t k = 0; k < s_heldCount; k++) {
    Held* h = &s_held[(s_heldHead + k) % HELD_SLOTS];
    if (h->ptr != 0 && (heap < 0 || h->heap == heap)) {
      if (!dropOnly) {
        gone(h);
        __real_OSFreeToHeap(h->heap, (void*)h->ptr);
      }
      h->ptr = 0;
    }
  }
}

/* With rendering the link wraps OSAllocFromHeap for port/gfx/gx_shim.cpp,
 * whose wrapper hands the call on to this one. */
#ifdef MKGP2PC_GFX
#define __wrap_OSAllocFromHeap mkgp2pc_san_OSAllocFromHeap
#endif
void* __wrap_OSAllocFromHeap(int heap, unsigned long size) {
  unsigned long ask = ((size + 7u) & ~7ul) + RIGHT_RZ;
  pthread_mutex_lock(&s_lock);
  void* p = __real_OSAllocFromHeap(heap, ask);
  if (p == NULL && s_heldCount != 0) {
    release_heap(heap, 0);
    p = __real_OSAllocFromHeap(heap, ask);
  }
  if (p != NULL) {
    ASAN_UNPOISON_MEMORY_REGION(p, size);
    /* MKGP2PC_HEAP_FILL=<byte>: what a new block holds. Without it that is
     * whatever was there before, mostly zeros here, while on the console and
     * on another system it may be anything. */
    static int fill = -2;
    if (fill == -2) {
      const char* e = getenv("MKGP2PC_HEAP_FILL");
      fill = e != NULL ? (int)(strtoul(e, NULL, 0) & 255u) : -1;
    }
    if (fill >= 0) {
      memset(p, fill, size);
    }
    live_add((uintptr_t)p, (uint32_t)size, heap);
  }
  pthread_mutex_unlock(&s_lock);
  return p;
}

void __wrap_OSFreeToHeap(int heap, void* ptr) {
  pthread_mutex_lock(&s_lock);
  Live* l = live_find((uintptr_t)ptr);
  if (l == NULL) {
    pthread_mutex_unlock(&s_lock);
    report("free of a pointer that is not a live block (double free, or not from this heap's allocator)", heap, ptr);
    return;
  }
  if (l->heap != heap) {
    report("block freed to another heap than the one it came from", heap, ptr);
    heap = l->heap;
  }
  uint32_t size = l->size;
  live_del(l);
  ASAN_POISON_MEMORY_REGION(ptr, size);
  while (s_heldCount == HELD_SLOTS || (s_heldCount != 0 && s_heldBytes + size > QUARANTINE)) {
    release_oldest();
  }
  Held* h = &s_held[(s_heldHead + s_heldCount) % HELD_SLOTS];
  h->ptr = (uintptr_t)ptr, h->size = size, h->heap = heap;
  callers(h->freer);
  s_heldCount++;
  s_heldBytes += size;
  pthread_mutex_unlock(&s_lock);
}

int __wrap_OSCreateHeap(void* start, void* end) {
  pthread_mutex_lock(&s_lock);
  int heap = __real_OSCreateHeap(start, end);
  if (heap >= 0 && heap < MAX_HEAPS) {
    s_heaps[heap].lo = ((uintptr_t)start + 31u) & ~(uintptr_t)31u;
    s_heaps[heap].hi = (uintptr_t)end & ~(uintptr_t)31u;
    ASAN_POISON_MEMORY_REGION((void*)s_heaps[heap].lo, s_heaps[heap].hi - s_heaps[heap].lo);
  }
  pthread_mutex_unlock(&s_lock);
  return heap;
}

static void forget_heap(int heap) {
  release_heap(heap, 1);
  if (heap < 0) {
    memset(s_live, 0, sizeof s_live);
  } else {
    for (uint32_t i = 0; i < LIVE_SLOTS;) {
      if (s_live[i].ptr != 0 && s_live[i].heap == heap) {
        live_del(&s_live[i]); /* (an entry may have moved into i) */
      } else {
        i++;
      }
    }
  }
  for (int k = 0; k < MAX_HEAPS; k++) {
    if ((heap < 0 || k == heap) && s_heaps[k].hi != 0) {
      ASAN_POISON_MEMORY_REGION((void*)s_heaps[k].lo, s_heaps[k].hi - s_heaps[k].lo);
      if (heap < 0) {
        /* OSInitAlloc: the memory goes back to the arena */
        ASAN_UNPOISON_MEMORY_REGION((void*)s_heaps[k].lo, s_heaps[k].hi - s_heaps[k].lo);
        s_heaps[k].lo = s_heaps[k].hi = 0;
      }
    }
  }
}

void __wrap_OSDestroyHeap(int heap) {
  pthread_mutex_lock(&s_lock);
  if (heap >= 0 && heap < MAX_HEAPS && s_heaps[heap].hi != 0) {
    Ended* e = &s_ended[s_endedNext++ % ENDED_SLOTS];
    e->lo = s_heaps[heap].lo, e->hi = s_heaps[heap].hi, e->heap = heap;
    callers(e->by);
  }
  forget_heap(heap);
  __real_OSDestroyHeap(heap);
  pthread_mutex_unlock(&s_lock);
}

void* __wrap_OSInitAlloc(void* start, void* end, int maxHeaps) {
  pthread_mutex_lock(&s_lock);
  forget_heap(-1);
  s_heldHead = s_heldCount = s_heldBytes = 0;
  void* r = __real_OSInitAlloc(start, end, maxHeaps);
  pthread_mutex_unlock(&s_lock);
  return r;
}

/* Game_Shutdown__Fv calls AcLib_Shutdown__Fv just before it restarts the game: it
 * then writes the 256-byte save block at the end of the arena and
 * AmBoot_Reboot copies it to 0x81200000 - 256, both into free space of a
 * heap that still exists (as on the console, where nothing else runs any
 * more). Heap checking ends here. */
void __real_AcLib_Shutdown__Fv(void);
void __wrap_AcLib_Shutdown__Fv(void) {
  pthread_mutex_lock(&s_lock);
  forget_heap(-1);
  s_heldHead = s_heldCount = s_heldBytes = 0;
  pthread_mutex_unlock(&s_lock);
  __real_AcLib_Shutdown__Fv();
}

/* For port/gfx/gx_shim.cpp: the size the game asked for, of the live block
 * that starts at ptr (0: none starts there). */
uint32_t mkgp2pc_san_block_size(const void* ptr) {
  pthread_mutex_lock(&s_lock);
  const Live* l = live_find((uintptr_t)ptr);
  uint32_t size = l != NULL ? l->size : 0;
  pthread_mutex_unlock(&s_lock);
  return size;
}

void mkgp2pc_san_describe(uintptr_t a);
/* ---- what an AddressSanitizer report's address was, in the game's heaps -- */
static void print_callers(const uintptr_t* pcs) {
  for (int i = 0; i < CALLERS && pcs[i] != 0; i++) {
    char text[256];
    __sanitizer_symbolize_pc((void*)(pcs[i] - 1), "%F %L", text, sizeof(text));
    fprintf(stderr, "    #%d %p %s\n", i, (void*)pcs[i], text);
  }
}

/* Called by AddressSanitizer with the text of each report: an address in a
 * game heap gets a line on what is there (the report itself only knows
 * the memory is poisoned). No lock: the report may come from inside the
 * wrappers, and the tables are only read. */
static void describe(const char* text) {
  const char* at = strstr(text, " on address 0x");
  if (at == NULL) {
    at = strstr(text, " address 0x");
  }
  if (at == NULL) {
    return;
  }
  mkgp2pc_san_describe((uintptr_t)strtoul(strstr(at, "0x"), NULL, 16));
}

static void describe_live(uintptr_t a, const Live* l) {
  long off = (long)(a - l->ptr);
  fprintf(stderr, "==heap_redzones== %p is %ld bytes %s a live block of %u bytes of heap %d (%p), allocated by:\n", (void*)a,
          off < 0 ? -off : off >= (long)l->size ? off - (long)l->size : off,
          off < 0 ? "before" : off >= (long)l->size ? "past the end of" : "into", (unsigned)l->size, (int)l->heap, (void*)l->ptr);
  print_callers(l->by);
}

/* What is at a game heap address: a live block (with who allocated it), a
 * block freed (held back, or given back since) with who freed it, a heap
 * that was ended, a red zone next to a live block, or free space. Prints
 * nothing outside the heaps. */
void mkgp2pc_san_describe(uintptr_t a) {
  int heap = -1;
  for (int k = 0; k < MAX_HEAPS; k++) {
    if (s_heaps[k].hi != 0 && a >= s_heaps[k].lo && a < s_heaps[k].hi) {
      heap = k;
    }
  }
  const Live* near = NULL; /* the live block a is in or next to */
  if (heap >= 0) {
    for (uint32_t k = 0; k < LIVE_SLOTS; k++) {
      const Live* l = &s_live[k];
      if (l->ptr != 0 && l->ptr <= a + 64 && a < l->ptr + l->size + RIGHT_RZ && (near == NULL || l->ptr > near->ptr)) {
        near = l;
      }
    }
    if (near != NULL && a >= near->ptr && a < near->ptr + near->size) {
      describe_live(a, near);
      return;
    }
  }
  for (uint32_t k = 0; k < s_heldCount; k++) {
    const Held* h = &s_held[(s_heldHead + k) % HELD_SLOTS];
    if (h->ptr != 0 && a >= h->ptr && a < h->ptr + h->size + RIGHT_RZ) {
      fprintf(stderr, "==heap_redzones== %p is %u bytes into a block of %u bytes of heap %d, freed (held back) by:\n", (void*)a,
              (unsigned)(a - h->ptr), (unsigned)h->size, (int)h->heap);
      print_callers(h->freer);
      return;
    }
  }
  for (uint32_t k = 1; k <= GONE_SLOTS && k <= s_goneNext; k++) {
    const Held* h = &s_gone[(s_goneNext - k) % GONE_SLOTS];
    if (h->ptr != 0 && a >= h->ptr && a < h->ptr + h->size + RIGHT_RZ) {
      fprintf(stderr, "==heap_redzones== %p is %u bytes into a block of %u bytes of heap %d, freed and given back (%u frees ago) by:\n",
              (void*)a, (unsigned)(a - h->ptr), (unsigned)h->size, (int)h->heap, (unsigned)k);
      print_callers(h->freer);
      return;
    }
  }
  for (uint32_t k = 0; k < ENDED_SLOTS; k++) {
    const Ended* e = &s_ended[(s_endedNext - 1 - k) % ENDED_SLOTS];
    if (e->hi != 0 && a >= e->lo && a < e->hi) {
      fprintf(stderr, "==heap_redzones== %p is in heap %d (%p..%p), ended by OSDestroyHeap%s from:\n", (void*)a, (int)e->heap,
              (void*)e->lo, (void*)e->hi, heap == e->heap ? " (made again since)" : "");
      print_callers(e->by);
      return;
    }
  }
  if (near != NULL) {
    describe_live(a, near);
    return;
  }
  if (heap >= 0) {
    fprintf(stderr, "==heap_redzones== %p is in heap %d but not in a live block (an allocator header, a red zone, free space, or a block given back)\n",
            (void*)a, heap);
  }
}

__attribute__((constructor)) static void describe_install(void) { __asan_set_error_report_callback(describe); }
