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
} Live;
static Live s_live[LIVE_SLOTS];

typedef struct {
  uintptr_t lo, hi;
} Range;
static Range s_heaps[MAX_HEAPS];

typedef struct {
  uintptr_t ptr;
  uint32_t size;
  int32_t heap;
} Held;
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

static void release_oldest(void) {
  Held* h = &s_held[s_heldHead];
  s_heldHead = (s_heldHead + 1) % HELD_SLOTS;
  s_heldCount--;
  s_heldBytes -= h->size;
  if (h->ptr != 0) {
    __real_OSFreeToHeap(h->heap, (void*)h->ptr);
  }
}

/* every held block of one heap (or of all, heap -1) goes back now */
static void release_heap(int heap, int dropOnly) {
  for (uint32_t k = 0; k < s_heldCount; k++) {
    Held* h = &s_held[(s_heldHead + k) % HELD_SLOTS];
    if (h->ptr != 0 && (heap < 0 || h->heap == heap)) {
      if (!dropOnly) {
        __real_OSFreeToHeap(h->heap, (void*)h->ptr);
      }
      h->ptr = 0;
    }
  }
}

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

/* Game_Shutdown calls AcLib_Shutdown just before it restarts the game: it
 * then writes the 256-byte save block at the end of the arena and
 * AmBoot_Reboot copies it to 0x81200000 - 256, both into free space of a
 * heap that still exists (as on the console, where nothing else runs any
 * more). Heap checking ends here. */
void __real_AcLib_Shutdown(void);
void __wrap_AcLib_Shutdown(void) {
  pthread_mutex_lock(&s_lock);
  forget_heap(-1);
  s_heldHead = s_heldCount = s_heldBytes = 0;
  pthread_mutex_unlock(&s_lock);
  __real_AcLib_Shutdown();
}
