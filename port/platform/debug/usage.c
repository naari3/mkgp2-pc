/* What this process uses of what can run out: for `usage` on the control
 * port and port/tools/soak.py (docs/port/soak.md). A 32-bit process ends
 * when it finds no hole large enough in its address space, long before the
 * computer is out of memory, so the largest hole is counted too. */
#include <mkgp2pc/usage.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- the game's own heap (src/game/OSAlloc_Game.cpp) */
typedef struct Cell {
  struct Cell* prev;
  struct Cell* next;
  long size;
} Cell;
typedef struct {
  long size;
  Cell* free;
  Cell* allocated;
} HeapDesc;
extern HeapDesc* HeapArray;
extern volatile int __OSCurrHeap;

__attribute__((no_sanitize("address"))) /* the heads of the cells are poisoned there */
static void game_heap(Mkgp2pcUsage* u) {
  if (HeapArray == NULL || __OSCurrHeap < 0) {
    return;
  }
  const HeapDesc* h = &HeapArray[__OSCurrHeap];
  for (const Cell* c = h->free; c != NULL; c = c->next) {
    u->heapFree += (unsigned long long)c->size;
    u->heapHoles++;
    if ((unsigned long long)c->size > u->heapLargest) {
      u->heapLargest = (unsigned long long)c->size;
    }
  }
  for (const Cell* c = h->allocated; c != NULL; c = c->next) {
    u->heapUsed += (unsigned long long)c->size;
    u->heapBlocks++;
  }
}

/* written on the sound's thread; 64 bits are two halves here (32-bit) */
static _Atomic unsigned long long s_audioFrames;
void mkgp2pc_usage_audio(int frames) { s_audioFrames += (unsigned)frames; }

static void hole(Mkgp2pcUsage* u, unsigned long long size) {
  u->spaceFree += size;
  if (size > u->spaceLargest) {
    u->spaceLargest = size;
  }
}

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

static void holes(HANDLE of, Mkgp2pcUsage* u) {
  SYSTEM_INFO si;
  GetSystemInfo(&si);
  uintptr_t at = (uintptr_t)si.lpMinimumApplicationAddress;
  const uintptr_t end = (uintptr_t)si.lpMaximumApplicationAddress;
  MEMORY_BASIC_INFORMATION mi;
  while (at < end && VirtualQueryEx(of, (void*)at, &mi, sizeof(mi)) != 0) {
    const uintptr_t next = (uintptr_t)mi.BaseAddress + mi.RegionSize;
    if (mi.State == MEM_FREE) {
      /* a new block starts at a multiple of 64 KB */
      const uintptr_t lo = ((uintptr_t)mi.BaseAddress + 0xFFFF) & ~(uintptr_t)0xFFFF;
      if (next > lo) {
        hole(u, next - lo);
      }
    } else {
      u->spaceUsed += mi.RegionSize;
      u->regions++;
    }
    if (next <= at) {
      break;
    }
    at = next;
  }
}

/* Under Wine the Linux libraries (the graphics driver above all) take their
 * memory without the Windows side being told, from what Wine has not set
 * aside for itself. So there the Linux list of the process is read too, by
 * Linux system calls (never on Windows), and the smaller number counts. */
static int linux_call(int number, int a, const void* b, int c) {
  int r;
  __asm__ volatile("int $0x80" : "=a"(r) : "0"(number), "b"(a), "c"(b), "d"(c) : "memory", "cc");
  return r;
}
static void wine_holes(Mkgp2pcUsage* u) {
  static int s_wine = -1;
  if (s_wine < 0) {
    s_wine = GetProcAddress(GetModuleHandleA("ntdll.dll"), "wine_get_version") != NULL;
  }
  if (!s_wine) {
    return;
  }
  const int fd = linux_call(5, (int)"/proc/self/maps", (const void*)0, 0); /* open, read only */
  if (fd < 0) {
    return;
  }
  Mkgp2pcUsage real;
  memset(&real, 0, sizeof(real));
  /* lines "lo-hi rest": only the two numbers at the start are read */
  char part[4096];
  unsigned long long last = 0x10000, number = 0, lo = 0;
  int field = 0, n;
  while ((n = linux_call(3, fd, part, sizeof(part))) > 0) {
    for (int i = 0; i < n; i++) {
      const char c = part[i];
      if (c == '\n') {
        field = 0;
        number = 0;
      } else if (field > 1) {
        continue;
      } else if (c == '-' || c == ' ') {
        if (field++ == 0) {
          lo = number;
          if (lo > last && lo <= 0x100000000ull) {
            hole(&real, lo - last);
          }
        } else if (number <= 0x100000000ull && number > last) {
          last = number;
        }
        number = 0;
      } else {
        number = number * 16 + (unsigned)(c <= '9' ? c - '0' : c - 'a' + 10);
      }
    }
  }
  linux_call(6, fd, (const void*)0, 0); /* close */
  if (real.spaceFree != 0 && real.spaceFree < u->spaceFree) {
    u->spaceFree = real.spaceFree;
  }
  if (real.spaceLargest != 0 && real.spaceLargest < u->spaceLargest) {
    u->spaceLargest = real.spaceLargest;
  }
}

static void process(HANDLE of, Mkgp2pcUsage* u) {
  const DWORD id = GetProcessId(of);
  holes(of, u);
  if (id == GetCurrentProcessId()) {
    wine_holes(u);
  }
  PROCESS_MEMORY_COUNTERS_EX pm;
  memset(&pm, 0, sizeof(pm));
  if (K32GetProcessMemoryInfo(of, (PROCESS_MEMORY_COUNTERS*)&pm, sizeof(pm))) {
    u->privateBytes = pm.PrivateUsage != 0 ? pm.PrivateUsage : pm.PagefileUsage;
  }
  DWORD n = 0;
  if (GetProcessHandleCount(of, &n)) {
    u->handles = (int)n;
  }
  if (n == 0 && id == GetCurrentProcessId()) { /* Wine does not count them */
    DWORD flags;
    for (uintptr_t h = 4; h < 0x20000; h += 4) {
      u->handles += GetHandleInformation((HANDLE)h, &flags) != 0;
    }
  }
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (snap != INVALID_HANDLE_VALUE) {
    THREADENTRY32 te = {.dwSize = sizeof(te)};
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
      u->threads += te.th32OwnerProcessID == id;
    }
    CloseHandle(snap);
  }
}
/* another process: the first five counts and the last three */
void mkgp2pc_usage_of(void* of, Mkgp2pcUsage* u) {
  memset(u, 0, sizeof(*u));
  process(of, u);
}
#else
#include <dirent.h>
#include <sys/mman.h>

static int entries(const char* path) {
  int n = 0;
  DIR* d = opendir(path);
  if (d != NULL) {
    while (readdir(d) != NULL) {
      n++;
    }
    closedir(d);
  }
  return n > 2 ? n - 2 : 0;
}

static void holes(Mkgp2pcUsage* u) {
  char line[512];
  FILE* f = fopen("/proc/self/maps", "r");
  if (f != NULL) {
    unsigned long long last = 0x10000;
    while (fgets(line, sizeof(line), f) != NULL) {
      unsigned long long lo, hi;
      if (sscanf(line, "%llx-%llx", &lo, &hi) != 2 || hi > 0x100000000ull) {
        continue;
      }
      if (lo > last) {
        hole(u, lo - last);
      }
      last = hi;
      u->spaceUsed += hi - lo;
      u->regions++;
    }
    fclose(f);
    if (last < 0xFFFFE000ull) {
      hole(u, 0xFFFFE000ull - last);
    }
  }
}

static void process(Mkgp2pcUsage* u) {
  char line[512];
  holes(u);
  FILE* f = fopen("/proc/self/status", "r");
  if (f != NULL) {
    while (fgets(line, sizeof(line), f) != NULL) {
      unsigned long long kb;
      if (sscanf(line, "RssAnon: %llu", &kb) == 1 || sscanf(line, "VmSwap: %llu", &kb) == 1) {
        u->privateBytes += kb * 1024;
      }
    }
    fclose(f);
  }
  u->handles = entries("/proc/self/fd") - 1; /* the folder being read */
  u->threads = entries("/proc/self/task");
}
#endif

void mkgp2pc_usage(Mkgp2pcUsage* u) {
  memset(u, 0, sizeof(*u));
#ifdef _WIN32
  process(GetCurrentProcess(), u);
#else
  process(u);
#endif
  game_heap(u);
  u->audioFrames = s_audioFrames;
}

/* ---- the address space alone, and its lowest point */
static _Atomic unsigned long long s_leastFree = ~0ull, s_leastPiece = ~0ull;
static void lower(_Atomic unsigned long long* least, unsigned long long now) {
  unsigned long long was = *least;
  while (now < was && !__atomic_compare_exchange_n((unsigned long long*)least, &was, now, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
  }
}
void mkgp2pc_space(unsigned long long* left, unsigned long long* largest) {
  Mkgp2pcUsage u;
  memset(&u, 0, sizeof(u));
#ifdef _WIN32
  holes(GetCurrentProcess(), &u);
  wine_holes(&u);
#else
  holes(&u);
#endif
  lower(&s_leastFree, u.spaceFree);
  lower(&s_leastPiece, u.spaceLargest);
  *left = u.spaceFree;
  *largest = u.spaceLargest;
}
void mkgp2pc_space_lowest(unsigned long long* left, unsigned long long* largest) {
  *left = s_leastFree;
  *largest = s_leastPiece;
}

void mkgp2pc_space_take(void) {
  const char* v = getenv("MKGP2PC_SPACE_TAKEN");
  int pieces = v != NULL ? atoi(v) / 16 : 0, n = 0;
  while (n < pieces) {
#ifdef _WIN32
    if (VirtualAlloc(NULL, 16 << 20, MEM_RESERVE, PAGE_NOACCESS) == NULL) {
#else
    if (mmap(NULL, 16 << 20, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0) == MAP_FAILED) {
#endif
      break;
    }
    n++;
  }
  if (pieces > 0) {
    fprintf(stderr, "space: %d MB taken for a test (MKGP2PC_SPACE_TAKEN)\n", n * 16);
  }
}
