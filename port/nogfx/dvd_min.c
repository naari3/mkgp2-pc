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
#include "../launcher/disc_check.h"

/*
 * Telling the player. The build with a window sets this (port/gfx/
 * video_aurora.c, only when the settings program started the game): it
 * shows `text` in a window and, with canRetry, asks whether to try again:
 * 1 try again, 0 stop. It returns -1 when it showed nothing: then, as
 * without it, the text is only in the log, and a failed read is tried again
 * every second for a minute.
 */
int (*mkgp2pc_disc_box_hook)(const char* text, int canRetry);
/* how the build with a window ends (video_aurora.c: without the library's
 * shutdown, which does not survive exit() on Windows) */
void (*mkgp2pc_disc_quit_hook)(int code);
static void disc_end(int code) {
  fflush(NULL);
  if (mkgp2pc_disc_quit_hook != NULL) {
    mkgp2pc_disc_quit_hook(code);
  }
  exit(code);
}
/* for the window the supervisor shows when the game dies (reset.c) */
void mkgp2pc_reset_disc_note(const char* text);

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
/* The files in the order they lie in the image, for the check of their
 * contents while the image is read ahead. */
typedef struct WarmFile {
  uint32_t at, length, index;
} WarmFile;
static int warm_by_place(const void* a, const void* b) {
  const WarmFile* x = (const WarmFile*)a;
  const WarmFile* y = (const WarmFile*)b;
  return x->at < y->at ? -1 : x->at > y->at;
}

/* Whether the files' contents are those of the right image: 1 yes, 0 no,
 * -1 not known (yet, or the image was not read to its end). */
int mkgp2pc_disc_content_ok = -1;

static void* warm_main(void* arg) {
  char* path = (char*)arg;
  enum { CHUNK = 1 << 20 };
  struct timespec t0, t1;
  char* buf = (char*)malloc(CHUNK);
  int fd = open(path, ISO_OPEN_FLAGS);
  long long total = 0;
  /* The same pass checks every file's contents (disc_check.h,
   * disc_content_add): the bytes are in hand anyway. */
  uint32_t nfiles = 0, cur = 0, hash = DISC_FNV32_START;
  uint64_t sum = 0;
  int complete = 0;
  WarmFile* files = (WarmFile*)malloc(sizeof(WarmFile) * (s_entries + 1));
  if (files != NULL) {
    for (uint32_t i = 1; i < s_entries; i++) {
      if (!is_dir(i)) {
        files[nfiles].at = be32(entry(i) + 4);
        files[nfiles].length = be32(entry(i) + 8);
        files[nfiles].index = i;
        nfiles++;
      }
    }
    qsort(files, nfiles, sizeof(WarmFile), warm_by_place);
  }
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
      if (n < 0) {
        break;
      }
      if (n == 0) {
        complete = 1;
        break;
      }
      /* the part of each file that lies in [total, total + n) */
      long long from = total, to = total + n;
      while (files != NULL && cur < nfiles) {
        long long fa = files[cur].at, fe = fa + files[cur].length;
        if (fa >= to) {
          break;
        }
        long long a = fa > from ? fa : from, e = fe < to ? fe : to;
        if (e > a) {
          hash = disc_fnv32(hash, (const unsigned char*)buf + (a - from), (size_t)(e - a));
        }
        if (fe > to) {
          break;
        }
        sum = disc_content_add(sum, files[cur].index, hash);
        hash = DISC_FNV32_START;
        cur++;
      }
      total += n;
    }
    close(fd);
  }
  clock_gettime(CLOCK_MONOTONIC, &t1);
  fprintf(stderr, "disc: image read ahead, %lld MB in %.1f s\n", total >> 20,
          (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) / 1e9);
  if (complete && files != NULL && cur == nfiles) {
    mkgp2pc_disc_content_ok = sum == DISC_EXPECT_CONTENT;
    if (mkgp2pc_disc_content_ok) {
      fprintf(stderr, "disc: the files are those of the original image\n");
    } else {
      fprintf(stderr, "disc: the files differ from those of the original image (0x%016llx): part of it may be "
              "broken\n", (unsigned long long)sum);
      mkgp2pc_reset_disc_note("ディスクイメージの中身に、元のものと違う所がありました。"
                              "一部が壊れているかもしれません。元のディスクからもう一度作り直すと直ることがあります。");
    }
  }
  fflush(stderr);
  free(files);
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

static char* s_path;     /* the image, to open again after a read failed */
static uint32_t s_fstSize;

/* the text for a refused image: what is wrong, then the file */
static void disc_text(char* out, size_t n, const char* path, int code, const uint8_t* head) {
  if (code < 0) {
    snprintf(out, n, "ディスクイメージを開けません。\n%s\n\nファイルがあるか、読めるところにあるか確かめてください。", path);
    return;
  }
  if (code == DISC_OTHER_GAME) {
    char id[7], name[64];
    disc_game_id(head, id);
    disc_game_name(head, name, sizeof(name));
    snprintf(out, n, "%s（%s「%s」）\n%s", disc_problem(code), id, name, path);
    return;
  }
  if (code == DISC_COMPRESSED) {
    snprintf(out, n, "%s（%s）\n%s", disc_problem(code), disc_format(head, 8), path);
    return;
  }
  snprintf(out, n, "%s\n%s", disc_problem(code), path);
}

/* Not the image this build can play: says why and ends. */
static void disc_refuse(const char* path, int code, const uint8_t* head) {
  char text[1024];
  disc_text(text, sizeof(text), path, code, head);
  fprintf(stderr, "disc: refused (%d): %s\n", code, text);
  fflush(stderr);
  if (mkgp2pc_disc_box_hook != NULL) {
    mkgp2pc_disc_box_hook(text, 0);
  }
  disc_end(2);
}

/*
 * A read of the image failed while the game runs (a drive taken away, a
 * network folder gone): the game waits here, on the thread that read, and
 * says so; each try opens the file again. Only one thread asks at a time;
 * the others wait and then try themselves. MKGP2PC_DISC_FAULT=FILE makes
 * every read fail while FILE exists (port/tools/disc_check.py);
 * MKGP2PC_DISC_SLOW=MS makes each take so much longer (sound_delay.py).
 */
static pthread_mutex_t s_troubleLock = PTHREAD_MUTEX_INITIALIZER;
static const char* s_fault;
static int s_slow;
static int disc_faulty(void) {
  return s_fault != NULL && access(s_fault, F_OK) == 0;
}
static ssize_t disc_pread(void* addr, size_t n, long long off) {
  if (s_fault != NULL && disc_faulty()) {
    return -1;
  }
  if (s_slow > 0) {
    usleep((unsigned)s_slow * 1000u);
  }
  return pread(s_fd, addr, n, off);
}
static ssize_t disc_trouble(void* addr, size_t n, long long off, const char* name) {
  ssize_t got = -1;
  pthread_mutex_lock(&s_troubleLock);
  char text[1024];
  snprintf(text, sizeof(text),
           /* the file inside the image is only in the log: a long name is not
              wrapped in the window and cuts the line off (seen under Wine) */
           "ディスクイメージが読めなくなりました。\n%s\n\n"
           "外付けのドライブやネットワークのフォルダにあるときは、つながっているか確かめてください。"
           "読めるようになったら「もう一度読む」で続けられます。",
           s_path != NULL ? s_path : "");
  for (int tries = 0;; tries++) {
    got = disc_pread(addr, n, off); /* another thread may have got it back */
    if (got >= 0) {
      break;
    }
    int fd = s_path != NULL ? open(s_path, ISO_OPEN_FLAGS) : -1;
    if (fd >= 0) {
      /* The file opened anew takes the place of the old one under the same
       * number (dup2): another thread may be reading through s_fd at this
       * moment. Closing the old number left that thread with a number that
       * the next open() could hand to another file, whose bytes it would
       * then have taken for the disc's. */
      dup2(fd, s_fd);
      close(fd);
      got = disc_pread(addr, n, off);
      if (got >= 0) {
        break;
      }
    }
    if (tries == 0) {
      fprintf(stderr, "disc: a read failed (%s at 0x%llx): the game waits until the image can be read again\n", name,
              off);
      fflush(stderr);
    }
    int answer = mkgp2pc_disc_box_hook != NULL ? mkgp2pc_disc_box_hook(text, 1) : -1;
    if (answer == 0) {
      fprintf(stderr, "disc: the player stopped the game\n");
      disc_end(3);
    }
    if (answer < 0) {
      if (tries >= 60) {
        fprintf(stderr, "disc: the image could not be read for a minute; the game ends\n");
        fflush(stderr);
        disc_end(3);
      }
      sleep(1);
    }
  }
  fprintf(stderr, "disc: the image can be read again\n");
  pthread_mutex_unlock(&s_troubleLock);
  return got;
}

static int disc(void) {
  static int tried;
  uint8_t head[0x440];
  if (tried) {
    return s_fd >= 0;
  }
  tried = 1;
  s_fault = getenv("MKGP2PC_DISC_FAULT");
  s_slow = getenv("MKGP2PC_DISC_SLOW") != NULL ? atoi(getenv("MKGP2PC_DISC_SLOW")) : 0;
  const char* path = getenv("MKGP2_ISO");
  if (!path || !*path) {
    fprintf(stderr, "nogfx: MKGP2_ISO is not set; there is no disc\n");
    if (mkgp2pc_disc_box_hook != NULL) {
      mkgp2pc_disc_box_hook("ディスクイメージが選ばれていません。ランチャー（mkgp2-launcher.exe）の「基本」のページの「ISO を選ぶ」で選んでください。", 0);
    }
    disc_end(2);
  }
  s_path = strdup(path);
  s_fd = open(path, ISO_OPEN_FLAGS);
  if (s_fd < 0) {
    disc_refuse(path, -1, head);
  }
  /* What the file is, before anything of it is used: the header, the file
   * table and the head of main.dol (port/launcher/disc_check.h). */
  long long fileSize = (long long)lseek(s_fd, 0, SEEK_END);
  memset(head, 0, sizeof(head));
  ssize_t got = pread(s_fd, head, sizeof(head), 0);
  uint32_t off = 0, size = 0;
  uint8_t dol[DISC_DOL_HEAD];
  int dolRead = 0;
  if (got < 0 || fileSize < 0) {
    disc_refuse(path, -1, head);
  }
  if (got == (ssize_t)sizeof(head) && disc_fst_place(head, fileSize, &off, &size)) {
    s_fst = (uint8_t*)malloc(size);
    if (s_fst != NULL && pread(s_fd, s_fst, size, off) != (ssize_t)size) {
      free(s_fst);
      s_fst = NULL;
    }
    dolRead = pread(s_fd, dol, sizeof(dol), be32(head + 0x420)) == (ssize_t)sizeof(dol);
  }
  int code = disc_check(head, got < (ssize_t)sizeof(head) ? got : fileSize, s_fst, size, dolRead ? dol : NULL);
  const char* any = getenv("MKGP2PC_DISC_ANY");
  const char* check = getenv("MKGP2PC_DISC_CHECK"); /* 0: the self-test's made-up image */
  if (check != NULL && strcmp(check, "0") == 0 && s_fst != NULL) {
    code = DISC_OK;
  }
  if (code == DISC_OTHER_VERSION && any != NULL && strcmp(any, "1") == 0) {
    fprintf(stderr, "disc: %s is another version of the game; going on (MKGP2PC_DISC_ANY=1)\n", path);
  } else if (code != DISC_OK) {
    disc_refuse(path, code, head);
  }
  s_entries = be32(s_fst + 8);
  s_fstSize = size;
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

/* For the graphics layer (port/gfx/gx_shim.cpp, "Files the race opens
 * late"): the disc's files one by one (name, size; 0 at the end), and a
 * whole file read without counting as the game's open. */
int mkgp2pc_dvd_file(uint32_t i, const char** name, uint32_t* size) {
  if (!disc()) {
    return 0;
  }
  for (; i < s_entries; i++) {
    if (!is_dir(i)) {
      *name = name_of(i);
      *size = be32(entry(i) + 8);
      return (int)i;
    }
  }
  return 0;
}
static int32_t read_at(void* addr, int32_t length, uint32_t offset);
extern uint64_t mkgp2pc_perf_dvd_ns, mkgp2pc_perf_dvd_bytes;
int32_t mkgp2pc_dvd_read_file(uint32_t i, void* buf, uint32_t size) {
  if (!disc() || i == 0 || i >= s_entries || is_dir(i) || size > be32(entry(i) + 8)) {
    return -1;
  }
  /* not the game's reads: left out of the frame-time log's counts */
  const uint64_t ns = mkgp2pc_perf_dvd_ns, bytes = mkgp2pc_perf_dvd_bytes, reads = mkgp2pc_perf_dvd_reads;
  const int32_t n = read_at(buf, (int32_t)size, be32(entry(i) + 4));
  mkgp2pc_perf_dvd_ns = ns, mkgp2pc_perf_dvd_bytes = bytes, mkgp2pc_perf_dvd_reads = reads;
  return n;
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
  ssize_t n = disc() ? disc_pread(addr, (size_t)length, (long long)offset) : -1;
  if (n < 0 && s_fd >= 0) {
    n = disc_trouble(addr, (size_t)length, (long long)offset, mkgp2pc_perf_dvd_last);
  }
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

int mkgp2pc_interrupts_open(void); /* os_thread.c */
void mkgp2pc_interrupts_close(int depth);
int32_t DVDReadPrio(DVDFileInfo* fi, void* addr, int32_t length, int32_t offset, int32_t prio) {
  (void)prio;
  /* clStream::updateAll reads the music with the interrupts off */
  const int depth = mkgp2pc_interrupts_open();
  const int32_t n = read_at(addr, length, fi->startAddr + (uint32_t)offset);
  mkgp2pc_interrupts_close(depth);
  return n;
}

int DVDReadAsyncPrio(DVDFileInfo* fi, void* addr, int32_t length, int32_t offset,
                     void (*callback)(int32_t, DVDFileInfo*), int32_t prio) {
  (void)prio;
  int32_t n = read_at(addr, length, fi->startAddr + (uint32_t)offset);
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
