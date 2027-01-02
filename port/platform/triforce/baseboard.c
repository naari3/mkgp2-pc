/*
 * Triforce AM baseboard, PC side.
 *
 * Replaces src/triforce/amexi.c function for function. The original talks to
 * the baseboard over EXI (channel 0, device 2): an addressed byte store that
 * the am* libraries use as backup RAM, plus a few 16-bit registers used by
 * the media board network code. Here the store is a plain array and the
 * registers read as zero, so ambackup / amcoin / amsys above run unchanged.
 *
 * The protocol facts come from the decompiled amexi.c itself (command bytes
 * 01 set address, 02 write byte, 03 read, 05 block write, 82/83/86/87/FF
 * registers).
 *
 * The store is kept in a file (docs/port/backup_memory.md), by default
 * backup_ram.bin in the current directory, MKGP2PC_BACKUP_FILE names another
 * and MKGP2PC_BACKUP=0 gives an empty store that is never saved, as before.
 *   - Layout: 16 bytes (magic "MKGP2BKP", version, CRC-32 of the image),
 *     then the 0x10000 bytes of the store.
 *   - Read once, before the game's first access. A file that fails the check
 *     is set aside as <name>.broken (.broken2 ...) and <name>.bak (the file as it was at the
 *     last good start) is used instead.
 *   - Written by a thread of its own shortly after the game changed the
 *     store, so that the game never waits for the disk: a new file
 *     <name>.new is written, flushed to the disk and renamed over the old
 *     one. The process may be ended at any point of that (it is ended with
 *     TerminateProcess on Windows); the file under the real name is always a
 *     whole one. The ways out that the port controls (window closed, reset)
 *     call mkgp2pc_baseboard_flush first.
 *   - One game per file: the file is guarded by <name>.lock, and a second
 *     copy of the game running from the same folder (two cabinets on one PC)
 *     uses <name>.2, then .3 and .4, so each cabinet keeps records of its own.
 *
 * Symbol names are the address-based ones upstream uses today; when upstream
 * names them, rename here too (link_census.py reports them as missing).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
typedef CRITICAL_SECTION Lock;
#define lock_init(l) InitializeCriticalSection(l)
#define lock(l) EnterCriticalSection(l)
#define unlock(l) LeaveCriticalSection(l)
#else
#include <pthread.h>
#include <time.h>
#include <unistd.h>
typedef pthread_mutex_t Lock;
#define lock_init(l) pthread_mutex_init(l, NULL)
#define lock(l) pthread_mutex_lock(l)
#define unlock(l) pthread_mutex_unlock(l)
#endif

#include "mkgp2pc/save_file.h"
#include "mkgp2pc/triforce.h"


#define STORE_SIZE 0x10000u /* the address field of the protocol is 16 bits */
#define HEADER_SIZE 16u
#define FILE_SIZE (HEADER_SIZE + STORE_SIZE)
#define FILE_VERSION 1u
#define SETTLE_MS 60u /* a record written byte by byte is saved whole */
#define POLL_MS 30u
#define RETRY_MS 5000u /* after a write that failed (disk full, file read-only) */

static uint8_t s_store[STORE_SIZE];
static void (*s_exiCallback[3])(int32_t chan, void* context);

/* ---- the file ------------------------------------------------------------------- */

static Lock s_storeLock;         /* s_store, s_changed, s_changedAt */
static Lock s_fileLock;          /* one writer at a time (thread, flush) */
static int s_state;              /* 0 not set up yet, 1 kept in a file, 2 memory only */
static char s_path[1024];        /* the file of this copy of the game */
static uint32_t s_changed;       /* counts the game's writes */
static uint32_t s_written;       /* value of s_changed the file holds (s_fileLock) */
static uint64_t s_changedAt;     /* time of the last write, ms */
static uint8_t s_out[FILE_SIZE]; /* the file being written (s_fileLock) */
static uint8_t s_start[STORE_SIZE]; /* the store as this run found it */
static int s_writeFailed;
static uint64_t s_retryAt; /* not before this, after a failed write (s_fileLock) */
static SaveLock s_lock;

static uint64_t now_ms(void) {
#ifdef _WIN32
  return GetTickCount64();
#else
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (uint64_t)t.tv_sec * 1000u + (uint64_t)(t.tv_nsec / 1000000);
#endif
}

static uint32_t crc32_of(const uint8_t* p, uint32_t n) {
  uint32_t c = 0xFFFFFFFFu;
  while (n-- != 0) {
    c ^= *p++;
    for (int k = 0; k < 8; k++) {
      c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
  }
  return ~c;
}

static void put32(uint8_t* p, uint32_t v) {
  p[0] = (uint8_t)(v >> 24), p[1] = (uint8_t)(v >> 16), p[2] = (uint8_t)(v >> 8), p[3] = (uint8_t)v;
}
static uint32_t get32(const uint8_t* p) {
  return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* 1: `image` holds the store saved in `path`. 0: no such file. -1: a file
 * that is not a whole save. -2: a file that cannot be read. */
static int file_read(const char* path, uint8_t* image) {
  static uint8_t data[FILE_SIZE + 1];
  int n = mkgp2pc_save_read(path, data, sizeof(data));
  if (n < 0) {
    return n == SAVE_MISSING ? 0 : -2;
  }
  if (n != (int)FILE_SIZE || memcmp(data, "MKGP2BKP", 8) != 0 || get32(data + 8) != FILE_VERSION ||
      get32(data + 12) != crc32_of(data + HEADER_SIZE, STORE_SIZE)) {
    return -1;
  }
  memcpy(image, data + HEADER_SIZE, STORE_SIZE);
  return 1;
}

static int file_write(const char* path, const uint8_t* image) {
  memcpy(s_out, "MKGP2BKP", 8);
  put32(s_out + 8, FILE_VERSION);
  memcpy(s_out + HEADER_SIZE, image, STORE_SIZE);
  put32(s_out + 12, crc32_of(s_out + HEADER_SIZE, STORE_SIZE));
  return mkgp2pc_save_write(path, s_out, FILE_SIZE, NULL);
}

/* Writes the file when the game changed the store since the last write.
 * `settled`: only when the last change is SETTLE_MS old. */
static void save_if_changed(int settled) {
  static uint8_t image[STORE_SIZE];
  if (s_state != 1) {
    return;
  }
  lock(&s_fileLock);
  lock(&s_storeLock);
  uint32_t changed = s_changed;
  int due = changed != s_written && (!settled || (now_ms() - s_changedAt >= SETTLE_MS && now_ms() >= s_retryAt));
  if (due) {
    memcpy(image, s_store, STORE_SIZE);
  }
  unlock(&s_storeLock);
  if (due) {
    if (file_write(s_path, image)) {
      if (s_writeFailed) {
        fprintf(stderr, "backup: %s is written again\n", s_path);
      }
      s_writeFailed = 0;
      s_written = changed;
      mkgp2pc_save_set_problem(SAVE_BACKUP, 0);
    } else {
      if (!s_writeFailed) { /* said once */
        fprintf(stderr, "backup: cannot write %s (%s; tried again every %u s); it is as it was\n", s_path,
                mkgp2pc_save_reason(s_path), RETRY_MS / 1000u);
      }
      s_writeFailed = 1;
      s_retryAt = now_ms() + RETRY_MS;
      mkgp2pc_save_set_problem(SAVE_BACKUP, 1);
    }
  }
  unlock(&s_fileLock);
}

#ifdef _WIN32
static DWORD WINAPI save_thread(LPVOID unused) {
  (void)unused;
  for (;;) {
    Sleep(POLL_MS);
    save_if_changed(1);
  }
  return 0;
}
#else
static void* save_thread(void* unused) {
  (void)unused;
  for (;;) {
    usleep(POLL_MS * 1000u);
    save_if_changed(1);
  }
  return NULL;
}
#endif

/* Before the first access: finds the file of this copy of the game and
 * reads it. The game starts on one thread, so does this. */
static void store_setup(void) {
  const char* e = getenv("MKGP2PC_BACKUP");
  const char* base = getenv("MKGP2PC_BACKUP_FILE");
  lock_init(&s_storeLock);
  lock_init(&s_fileLock);
  s_state = 2;
  if (e != NULL && strcmp(e, "0") == 0) {
    fprintf(stderr, "backup: MKGP2PC_BACKUP=0, the backup memory starts empty and is not saved\n");
    return;
  }
  if (base == NULL || *base == 0) {
    base = "backup_ram.bin";
  }
  int copy, taken = SAVE_LOCK_IN_USE;
  for (copy = 1; copy <= 4; copy++) {
    if (copy == 1) {
      snprintf(s_path, sizeof(s_path), "%s", base);
    } else {
      snprintf(s_path, sizeof(s_path), "%s.%d", base, copy);
    }
    taken = mkgp2pc_save_lock(s_path, &s_lock);
    if (taken != SAVE_LOCK_IN_USE) {
      break;
    }
  }
  if (copy > 4) {
    fprintf(stderr, "backup: %s and its copies .2 to .4 are in use; the backup memory of this run is not saved\n", base);
    mkgp2pc_save_set_problem(SAVE_BACKUP, 1);
    return;
  }
  /* Without the lock (a folder nothing can be written to) the file is read
   * and nothing is saved. */
  int keep = taken == SAVE_LOCK_TAKEN;
  char other[1100];
  int r = file_read(s_path, s_store);
  if (r > 0) {
    /* a good file: keep it as the one to fall back on */
    snprintf(other, sizeof(other), "%s.bak", s_path);
    if (keep) {
      file_write(other, s_store);
    }
    fprintf(stderr, "backup: backup memory read from %s\n", s_path);
  } else {
    if (r == -1 && keep) {
      /* set aside under a name that is free: an older one may be the one
       * somebody wants to repair */
      int moved = 0;
      for (int i = 1; i < 100 && !moved; i++) {
        uint8_t byte;
        snprintf(other, sizeof(other), i == 1 ? "%s.broken" : "%s.broken%d", s_path, i);
        if (mkgp2pc_save_read(other, &byte, 1) == SAVE_MISSING) {
          moved = rename(s_path, other) == 0;
          if (!moved) {
            break;
          }
        }
      }
      if (moved) {
        fprintf(stderr, "backup: %s is damaged and was set aside as %s\n", s_path, other);
      } else {
        fprintf(stderr, "backup: %s is damaged and cannot be set aside; it is left as it is\n", s_path);
        keep = 0;
      }
    } else if (r == -1) {
      fprintf(stderr, "backup: %s is damaged\n", s_path);
    } else if (r == -2) {
      fprintf(stderr, "backup: %s cannot be read; it is left as it is\n", s_path);
      keep = 0;
    }
    snprintf(other, sizeof(other), "%s.bak", s_path);
    int b = file_read(other, s_store);
    if (b <= 0) {
      memset(s_store, 0, STORE_SIZE);
    }
    if (b > 0) {
      fprintf(stderr, "backup: %s is %s; its copy of the last good start (.bak) is used\n", s_path,
              r == 0 ? "missing" : "not usable");
    } else {
      fprintf(stderr, "backup: no %s yet, the backup memory starts empty (the game sets it up)\n", s_path);
    }
    s_changed = b > 0; /* the real name gets a file again */
  }
  if (!keep) {
    fprintf(stderr, "backup: nothing can be written to %s; the records and settings of this run are not saved\n", s_path);
    mkgp2pc_save_set_problem(SAVE_BACKUP, 1);
    memcpy(s_start, s_store, STORE_SIZE);
    return;
  }
  memcpy(s_start, s_store, STORE_SIZE);
  s_state = 1;
  atexit(mkgp2pc_baseboard_flush);
#ifdef _WIN32
  CloseHandle(CreateThread(NULL, 0, save_thread, NULL, 0, NULL));
#else
  pthread_t t;
  if (pthread_create(&t, NULL, save_thread, NULL) == 0) {
    pthread_detach(t);
  }
#endif
}

static void store_begin(void) {
  if (s_state == 0) {
    store_setup();
  }
  lock(&s_storeLock);
}
static void store_end(int wrote) {
  if (wrote) {
    s_changed++;
    s_changedAt = now_ms();
  }
  unlock(&s_storeLock);
}

void mkgp2pc_baseboard_flush(void) {
  /* Every way out (a reset's execv or TerminateProcess, quit_now) comes
   * through here, past atexit: the card's write left to its thread ends
   * first (card_reader.c, census.md 129). */
  mkgp2pc_save_wait();
  if (s_state == 1) {
    save_if_changed(0);
  }
}

int mkgp2pc_baseboard_save_start(const char* path) {
  if (s_state == 0) {
    store_setup();
  }
  lock(&s_fileLock);
  int ok = file_write(path, s_start);
  unlock(&s_fileLock);
  return ok;
}

const char* mkgp2pc_baseboard_file(void) { return s_state == 1 ? s_path : ""; }

/* ---- amexi.c -------------------------------------------------------------------- */

/* exi_disconnect */
int exi_disconnect(int32_t chan) {
  (void)chan;
  return 1;
}

/* exi_connect2: the original checks EXI ID 0x06041000 ("GC-AM BASE PCB"). */
int exi_connect2(int32_t chan, uint32_t dev) {
  (void)chan, (void)dev;
  return 1;
}

/* write one byte at addr */
int AmExi_WriteReg(int32_t chan, uint32_t dev, uint16_t addr, uint8_t data) {
  (void)chan, (void)dev;
  store_begin();
  if (s_store[addr] != data) {
    s_store[addr] = data;
    store_end(1);
  } else {
    store_end(0);
  }
  return 1;
}

/* read one byte at addr */
int AmExi_ReadReg(int32_t chan, uint32_t dev, uint16_t addr, uint8_t* data) {
  (void)chan, (void)dev;
  store_begin();
  *data = s_store[addr];
  store_end(0);
  return 1;
}

static uint32_t clamp_len(uint16_t addr, uint32_t len) {
  return addr + len > STORE_SIZE ? STORE_SIZE - addr : len;
}

/* block write (EXI DMA in the original); `sync` 0 would complete from an
 * interrupt there, here it is always complete on return */
int AmExi_WriteBlock(int32_t chan, uint32_t dev, uint16_t addr, void* buf, uint32_t len, int sync) {
  (void)chan, (void)dev, (void)sync;
  len = clamp_len(addr, len);
  store_begin();
  if (memcmp(&s_store[addr], buf, len) != 0) {
    memcpy(&s_store[addr], buf, len);
    store_end(1);
  } else {
    store_end(0);
  }
  return 1;
}

/* block read */
int AmExi_ReadBlock(int32_t chan, uint32_t dev, uint16_t addr, void* buf, uint32_t len, int sync) {
  (void)chan, (void)dev, (void)sync;
  memset(buf, 0, len);
  store_begin();
  memcpy(buf, &s_store[addr], clamp_len(addr, len));
  store_end(0);
  return 1;
}

/* wait until the channel is idle */
void AmExi_WaitIdle(int32_t chan) { (void)chan; }

/* 16-bit registers (commands 82 / 86 read, 83 / 87 / FF write): media board
 * and interrupt control. No media board here: reads give 0, writes are
 * dropped. */
int AmExi_ReadIrqStatus(int32_t chan, uint32_t dev, uint16_t* data) {
  /* interrupt status: which media board has an answer (src/triforce/amnet.c) */
  *data = (chan == 0 && dev == 2) ? (uint16_t)mkgp2pc_mediaboard_irq() : 0;
  return 1;
}
int AmExi_AckIrq(int32_t chan, uint32_t dev, uint16_t data) {
  (void)chan, (void)dev, (void)data;
  return 1;
}
int AmExi_WriteIrqMask(int32_t chan, uint32_t dev, uint16_t data) {
  (void)chan, (void)dev, (void)data;
  return 1;
}
int AmExi_ReadIrqMask(int32_t chan, uint32_t dev, uint16_t* data) {
  (void)chan, (void)dev;
  *data = 0;
  return 1;
}
int AmExi_WriteControl(int32_t chan, uint32_t dev, uint16_t data) {
  (void)chan, (void)dev, (void)data;
  return 1;
}

void mkgp2pc_baseboard_raise_exi(int channel) {
  if (channel >= 0 && channel < 3 && s_exiCallback[channel]) {
    s_exiCallback[channel](channel, 0);
  }
}

/* EXISetExiCallback */
void AmExi_SetExiCallback(int32_t chan, void (*callback)(int32_t, void*)) {
  if (chan >= 0 && chan < 3) {
    s_exiCallback[chan] = callback;
  }
}
