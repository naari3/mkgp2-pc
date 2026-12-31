/*
 * DVD for the bring-up executable: files come straight out of a GameCube
 * disc image (environment variable MKGP2_ISO), media board addresses go to
 * the board emulation. Every call completes before it returns. The shipped
 * build uses Aurora's DVD instead; this exists so that the bring-up needs
 * nothing but libc.
 */
#define _FILE_OFFSET_BITS 64
#include <ctype.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>

#ifdef _WIN32
#include <windows.h>
/* No pread in the Windows C library. ReadFile takes the place to read from
 * in the same call: a seek and a read are two, and a second reader in between
 * would leave the first with the wrong piece of the disc. */
#include <io.h>
static ssize_t pread(int fd, void* buf, size_t n, long long off) {
  OVERLAPPED at;
  DWORD got = 0;
  memset(&at, 0, sizeof(at));
  at.Offset = (DWORD)off;
  at.OffsetHigh = (DWORD)(off >> 32);
  if (!ReadFile((HANDLE)_get_osfhandle(fd), buf, (DWORD)n, &got, &at)) {
    return GetLastError() == ERROR_HANDLE_EOF ? 0 : -1;
  }
  return (ssize_t)got;
}
#define ISO_OPEN_FLAGS (O_RDONLY | O_BINARY)
#else
#define ISO_OPEN_FLAGS O_RDONLY
#endif

#include "mkgp2pc/triforce.h"

typedef struct DVDCommandBlock {
  struct DVDCommandBlock* next;
  struct DVDCommandBlock* prev;
  uint32_t command;
  int32_t state;
  uint32_t offset, length;
  void* addr;
  uint32_t currTransferSize, transferredSize;
  void* id;
  void (*callback)(int32_t, struct DVDCommandBlock*);
  void* userData;
} DVDCommandBlock;
typedef void (*DVDCBCallback)(int32_t result, DVDCommandBlock* block);

typedef struct DVDFileInfo {
  DVDCommandBlock cb;
  uint32_t startAddr, length;
  void (*callback)(int32_t, struct DVDFileInfo*);
} DVDFileInfo;
typedef struct {
  uint32_t entryNum, location, next;
} DVDDir;
typedef struct {
  uint32_t entryNum;
  int isDir;
  char* name;
} DVDDirEntry;

static int s_fd = -1;
static uint8_t* s_fst;
static uint32_t s_entries;

static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static const uint8_t* entry(uint32_t i) { return s_fst + i * 12; }
static int is_dir(uint32_t i) { return entry(i)[0] != 0; }
static const char* name_of(uint32_t i) { return (const char*)s_fst + s_entries * 12 + (be32(entry(i)) & 0xFFFFFF); }

/*
 * Reading ahead. The game reads its music and the commentator's voice from
 * the disc while it races, 13 KB at a time a few times a second
 * (clStream::updateAll, src/game/clstream/ClStream.cpp), on its own thread,
 * and it waits for each read. From the system's file cache that takes
 * microseconds; from the drive, each one can cost a frame or more (Windows,
 * 2026-11-12: about 40 ms). So a thread of its own reads the whole image
 * once at start-up, in the background and with the lowest priority, and
 * throws the data away: what matters is that the system keeps it in its
 * cache, outside the game's memory. MKGP2PC_DISC_WARM=0 leaves it out.
 */
static void* warm_main(void* arg) {
  char* path = (char*)arg;
  enum { CHUNK = 1 << 20 };
  struct timespec t0, t1;
  char* buf = (char*)malloc(CHUNK);
  int fd = open(path, ISO_OPEN_FLAGS);
  long long total = 0;
#ifdef _WIN32
  SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
#endif
  clock_gettime(CLOCK_MONOTONIC, &t0);
  if (fd >= 0 && buf != NULL) {
    for (;;) {
#ifdef _WIN32
      int n = _read(fd, buf, CHUNK);
#else
      ssize_t n = read(fd, buf, CHUNK);
#endif
      if (n <= 0) {
        break;
      }
      total += n;
    }
    close(fd);
  }
  clock_gettime(CLOCK_MONOTONIC, &t1);
  fprintf(stderr, "disc: image read ahead, %lld MB in %.1f s\n", total >> 20,
          (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) / 1e9);
  free(buf);
  free(path);
  return NULL;
}
static void warm_start(const char* path) {
  const char* e = getenv("MKGP2PC_DISC_WARM");
  pthread_t t;
  char* copy = strdup(path);
  if ((e != NULL && strcmp(e, "0") == 0) || copy == NULL) {
    free(copy);
    return;
  }
  if (pthread_create(&t, NULL, warm_main, copy) == 0) {
    pthread_detach(t);
  } else {
    free(copy);
  }
}

static int disc(void) {
  static int tried;
  uint8_t head[0x440];
  if (tried) {
    return s_fd >= 0;
  }
  tried = 1;
  const char* path = getenv("MKGP2_ISO");
  if (!path) {
    fprintf(stderr, "nogfx: MKGP2_ISO is not set; there is no disc\n");
    return 0;
  }
  s_fd = open(path, ISO_OPEN_FLAGS);
  if (s_fd < 0 || pread(s_fd, head, sizeof(head), 0) != (ssize_t)sizeof(head)) {
    fprintf(stderr, "nogfx: cannot read %s\n", path);
    s_fd = -1;
    return 0;
  }
  uint32_t off = be32(head + 0x424), size = be32(head + 0x428);
  s_fst = (uint8_t*)malloc(size);
  if (pread(s_fd, s_fst, size, off) != (ssize_t)size) {
    s_fd = -1;
    return 0;
  }
  s_entries = be32(s_fst + 8);
  memcpy((void*)0x80000000u, head, 0x20); /* disk id, where the game expects it */
  warm_start(path);
  return 1;
}

void DVDInit(void) { disc(); }
void* DVDGetFSTLocation(void) { return disc() ? s_fst : NULL; }

int32_t DVDConvertPathToEntrynum(const char* path) {
  uint32_t dir = 0;
  if (!disc()) {
    return -1;
  }
  while (*path == '/') {
    path++;
  }
  while (*path) {
    size_t n = strcspn(path, "/");
    uint32_t end = be32(entry(dir) + 8), i = dir + 1, found = 0;
    while (i < end) {
      const char* name = name_of(i);
      if (strlen(name) == n && strncasecmp(name, path, n) == 0) {
        found = i;
        break;
      }
      i = is_dir(i) ? be32(entry(i) + 8) : i + 1;
    }
    if (!found) {
      return -1;
    }
    dir = found;
    path += n;
    while (*path == '/') {
      path++;
    }
    if (*path && !is_dir(dir)) {
      return -1;
    }
  }
  return (int32_t)dir;
}

/* Told the name of every file the game opens (set by port/gfx/gx_shim.cpp:
 * the high-resolution textures of the file are loaded from then on). */
void (*mkgp2pc_dvd_open_hook)(const char* name);

int DVDFastOpen(int32_t entrynum, DVDFileInfo* fi) {
  if (!disc() || entrynum < 0 || (uint32_t)entrynum >= s_entries || is_dir((uint32_t)entrynum)) {
    return 0;
  }
  if (mkgp2pc_dvd_open_hook != NULL) {
    mkgp2pc_dvd_open_hook(name_of((uint32_t)entrynum));
  }
  memset(fi, 0, sizeof(*fi));
  fi->startAddr = be32(entry((uint32_t)entrynum) + 4);
  fi->length = be32(entry((uint32_t)entrynum) + 8);
  return 1;
}

/* the file opened last and how many reads there were, for the race event
 * count (port/gfx/video_aurora.c, hitch_log) */
char mkgp2pc_perf_dvd_last[64];
uint64_t mkgp2pc_perf_dvd_reads;
int DVDOpen(const char* name, DVDFileInfo* fi) {
  int32_t e = DVDConvertPathToEntrynum(name);
  snprintf(mkgp2pc_perf_dvd_last, sizeof(mkgp2pc_perf_dvd_last), "%s", name);
  if (e < 0) {
    fprintf(stderr, "nogfx: DVDOpen(%s): not found\n", name);
    return 0;
  }
  {
    /* MKGP2PC_TRACE_DVD=1: print every file the game opens */
    static int trace = -1;
    if (trace < 0) {
      trace = getenv("MKGP2PC_TRACE_DVD") != NULL;
    }
    if (trace) {
      fprintf(stderr, "dvd: open %s\n", name);
    }
  }
  return DVDFastOpen(e, fi);
}

int DVDClose(DVDFileInfo* fi) {
  (void)fi;
  return 1;
}

/* Reads complete inside the call, on the thread that asked: time and bytes
 * are counted for the frame-time log (port/gfx/video_aurora.c). Counted on
 * every thread; a loader thread's reads show up too. */
uint64_t mkgp2pc_perf_dvd_ns, mkgp2pc_perf_dvd_bytes;
static int32_t read_at(void* addr, int32_t length, uint32_t offset) {
  struct timespec t0, t1;
  clock_gettime(CLOCK_MONOTONIC, &t0);
  ssize_t n = disc() ? pread(s_fd, addr, (size_t)length, (off_t)offset) : -1;
  clock_gettime(CLOCK_MONOTONIC, &t1);
  mkgp2pc_perf_dvd_ns += (uint64_t)((int64_t)(t1.tv_sec - t0.tv_sec) * 1000000000ll + (t1.tv_nsec - t0.tv_nsec));
  mkgp2pc_perf_dvd_bytes += (uint64_t)(length > 0 ? length : 0);
  mkgp2pc_perf_dvd_reads++;
  if (n < 0) {
    memset(addr, 0, (size_t)length);
    return -1;
  }
  if (n < length) {
    memset((char*)addr + n, 0, (size_t)(length - n));
  }
  return length;
}

int32_t DVDReadPrio(DVDFileInfo* fi, void* addr, int32_t length, int32_t offset, int32_t prio) {
  (void)prio;
  return read_at(addr, length, fi->startAddr + (uint32_t)offset);
}

int DVDReadAsyncPrio(DVDFileInfo* fi, void* addr, int32_t length, int32_t offset,
                     void (*callback)(int32_t, DVDFileInfo*), int32_t prio) {
  int32_t n = DVDReadPrio(fi, addr, length, offset, prio);
  fi->cb.transferredSize = (uint32_t)(n < 0 ? 0 : n);
  if (callback) {
    callback(n, fi);
  }
  return 1;
}

int DVDReadAbsAsyncPrio(DVDCommandBlock* block, void* addr, int32_t length, int32_t offset,
                        DVDCBCallback callback, int32_t prio) {
  (void)prio;
  if (mkgp2pc_mediaboard_owns((uint32_t)offset)) {
    mkgp2pc_mediaboard_read((uint32_t)offset, addr, (uint32_t)length);
  } else {
    read_at(addr, length, (uint32_t)offset);
  }
  if (callback) {
    callback(length, block);
  }
  return 1;
}

int32_t DVDGetCommandBlockStatus(const DVDCommandBlock* block) {
  (void)block;
  return 0; /* everything completes inside the call */
}

int DVDOpenDir(const char* name, DVDDir* dir) {
  int32_t e = DVDConvertPathToEntrynum(name);
  if (e < 0 || !is_dir((uint32_t)e)) {
    return 0;
  }
  dir->entryNum = (uint32_t)e;
  dir->location = (uint32_t)e + 1;
  dir->next = be32(entry((uint32_t)e) + 8);
  return 1;
}

int DVDReadDir(DVDDir* dir, DVDDirEntry* out) {
  uint32_t i = dir->location;
  if (i <= dir->entryNum || i >= dir->next) {
    return 0;
  }
  out->entryNum = i;
  out->isDir = is_dir(i);
  out->name = (char*)name_of(i);
  dir->location = is_dir(i) ? be32(entry(i) + 8) : i + 1;
  return 1;
}

int DVDCloseDir(DVDDir* dir) {
  (void)dir;
  return 1;
}
