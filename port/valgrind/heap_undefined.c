/*
 * Memcheck and the game's own heaps (port/tools/link_census.py --valgrind,
 * docs/port/sanitize.md "Uninitialised reads").
 *
 * The game allocates from Dolphin OS heaps inside main memory, one mapping
 * that Memcheck takes for initialised (zero) memory. The link wraps
 * OSAllocFromHeap so that every new block counts as undefined, as on the
 * console, where it holds what was there before. The bytes keep their old
 * values; only a value that decides something is reported.
 */
#include <stddef.h>
#include <valgrind/memcheck.h>

void* __real_OSAllocFromHeap(int heap, unsigned long size);

void* __wrap_OSAllocFromHeap(int heap, unsigned long size) {
  void* p = __real_OSAllocFromHeap(heap, size);
  if (p != NULL) {
    VALGRIND_MAKE_MEM_UNDEFINED(p, size);
  }
  return p;
}
