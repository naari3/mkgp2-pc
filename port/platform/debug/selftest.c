/* MKGP2PC_SELFTEST=1: instead of starting the game, the executable checks
 * the functions that are not the same code on Linux and on Windows, prints
 * one line for each that is wrong and ends with 0 or 1. Needs no disc image,
 * no window and no driver, so CI runs the Windows executable with it
 * (.github/workflows/port.yml, docs/port/build.md "The self-test").
 *
 * The part compiled like the game's own units is port/selftest/game_side.cpp.
 * This file has the rest: the console's OS functions and the port's files.
 *
 * It runs before the game's static objects are made (priority 200) and after
 * the console's memory is there (os_min.c, 101). */
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "mkgp2pc/save_file.h"

static int s_checked, s_wrong;

void mkgp2pc_selftest_text(const char* what, const char* got, const char* want) {
  s_checked++;
  if (got == NULL || strcmp(got, want) != 0) {
    s_wrong++;
    printf("WRONG %s: \"%s\", not \"%s\"\n", what, got != NULL ? got : "(null)", want);
  }
}
void mkgp2pc_selftest_number(const char* what, double got, double want) {
  s_checked++;
  if (!(got == want)) {
    s_wrong++;
    printf("WRONG %s: %.17g, not %.17g\n", what, got, want);
  }
}
#define NUMBER(want, x) mkgp2pc_selftest_number(#x, (double)(x), (double)(want))
#define BETWEEN(lo, x, hi)                                        \
  do {                                                            \
    double v = (double)(x);                                       \
    s_checked++;                                                  \
    if (!(v >= (lo) && v <= (hi))) {                              \
      s_wrong++;                                                  \
      printf("WRONG " #x ": %.17g, not from " #lo " to " #hi "\n", v); \
    }                                                             \
  } while (0)

/* called by game_side.cpp */
double mkgp2pc_selftest_mixed(int a, double b, unsigned char c, long long d, float e, const char* f, short g) {
  return a + b + c + (double)d + e + *f + g;
}
long long mkgp2pc_selftest_wide(long long a, int b) { return a * b; }
float mkgp2pc_selftest_float(float a) { return a + 1.0f; }
void mkgp2pc_selftest_game(void);

/* ---- the formats of the port's own files and logs ------------------------- */
static void formats(void) {
  char buf[128];
  snprintf(buf, sizeof(buf), "%llu %lld %016llx", 5000000000ull, -5000000000ll, 0xE09A17E809B9B3BBull);
  mkgp2pc_selftest_text("64-bit numbers", buf, "5000000000 -5000000000 e09a17e809b9b3bb");
  snprintf(buf, sizeof(buf), "%8llu|%.*s|%.2g|%08lx|%-4d|", 12ull, 3, "abcdef", 0.5, 0xBEEFul, 7);
  mkgp2pc_selftest_text("widths", buf, "      12|abc|0.5|0000beef|7   |");
  NUMBER(6, snprintf(buf, 4, "abcdef"));
  mkgp2pc_selftest_text("snprintf cut off", buf, "abc");
  unsigned long long wide = 0;
  unsigned a = 0;
  char word[8] = "";
  NUMBER(3, sscanf("e09a17e809b9b3bb 1F name", "%llx %x %7s", &wide, &a, word));
  NUMBER(1, wide == 0xE09A17E809B9B3BBull && a == 0x1F && strcmp(word, "name") == 0);
  struct tm tm = {.tm_year = 126, .tm_mon = 11, .tm_mday = 31, .tm_hour = 9, .tm_min = 5, .tm_sec = 7};
  strftime(buf, sizeof(buf), "%Y%m%d_%H%M%S", &tm);
  mkgp2pc_selftest_text("strftime", buf, "20261231_090507");
}

/* ---- wide characters are 16 bits wide in the game ------------------------- */
typedef uint16_t Wide;
int game_vswprintf(Wide* dst, size_t n, const Wide* fmt, va_list ap) __asm__("vswprintf"); /* port/compat/wchar16.c */
static int print_wide(Wide* dst, size_t n, const Wide* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  int r = game_vswprintf(dst, n, fmt, ap);
  va_end(ap);
  return r;
}
static void wide_text(void) {
  static const Wide fmt[] = {'%', '0', '5', '.', '1', 'f', ' ', '%', 's', ' ', '%', 'l', 's', ' ', '%', '2', 'd', 0};
  static const Wide name[] = {0x30AB, 0x30FC, 0x30C8, 0};
  static const Wide want[] = {'0', '0', '6', '.', '2', ' ', 'a', 'b', ' ', 0x30AB, 0x30FC, 0x30C8, ' ', ' ', '7', 0};
  Wide buf[64];
  memset(buf, 0xFF, sizeof(buf));
  NUMBER(15, print_wide(buf, 64, fmt, 6.25, "ab", name, 7));
  NUMBER(0, memcmp(buf, want, sizeof(want)));
}

/* ---- the clock ------------------------------------------------------------ */
#define TICKS 40500000ll
int64_t OSGetTime(void);
void mkgp2pc_os_time_hold(int hold);
typedef struct {
  int sec, min, hour, mday, mon, year, wday, yday, msec, usec;
} Calendar;
void OSTicksToCalendarTime(int64_t ticks, Calendar* td);
void mkgp2pc_os_running_calendar(int64_t ticks, void* td);

static void sleep_ms(int ms) {
  struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
  nanosleep(&ts, NULL);
}
static void clocks(void) {
  Calendar c;
  /* 2004-02-29 23:59:58.5, a Sunday */
  OSTicksToCalendarTime((1520ll * 86400 + 86398) * TICKS + TICKS / 2, &c);
  NUMBER(2004, c.year);
  NUMBER(1, c.mon);
  NUMBER(29, c.mday);
  NUMBER(23, c.hour);
  NUMBER(59, c.min);
  NUMBER(58, c.sec);
  NUMBER(0, c.wday);
  NUMBER(59, c.yday);
  NUMBER(500, c.msec);
  /* the last second before 2000 */
  OSTicksToCalendarTime(-TICKS, &c);
  NUMBER(1999, c.year);
  NUMBER(59, c.sec);

  /* the clock is local time: the same hour as the system's */
  struct timespec real;
  clock_gettime(CLOCK_REALTIME, &real); /* (`time` is a name in the game) */
  time_t now = real.tv_sec;
  int64_t t0 = OSGetTime();
  struct tm local, *tm = &local;
#ifdef _WIN32
  localtime_s(tm, &now);
#else
  localtime_r(&now, tm);
#endif
  OSTicksToCalendarTime(t0, &c);
  NUMBER(tm->tm_year + 1900, c.year);
  int off = abs((c.hour * 60 + c.min) - (tm->tm_hour * 60 + tm->tm_min));
  NUMBER(1, off <= 1 || off >= 1439);
  sleep_ms(50);
  BETWEEN(0.045, (double)(OSGetTime() - t0) / TICKS, 5.0);
  int64_t last = OSGetTime();
  int back = 0;
  for (int i = 0; i < 100000; i++) {
    int64_t t = OSGetTime();
    back += t < last;
    last = t;
  }
  NUMBER(0, back);

  /* While the game stands still (mkgp2pc_os_time_hold, the P pause and the
   * Esc menu) the clock stands nearly still: the time spent is taken out
   * of it. A wait that spins on the clock still ends (DVDLoad.cpp waits
   * 66 us between reads of one page, and the menu loads its font), and the
   * clock never goes back across the hold. */
  int64_t before = OSGetTime();
  mkgp2pc_os_time_hold(1);
  int64_t held = OSGetTime();
  sleep_ms(30);
  int64_t spin = OSGetTime(), reads = 0;
  while (OSGetTime() - spin < TICKS * 66 / 1000000 && reads < 100000000) {
    reads++;
  }
  BETWEEN(TICKS * 66 / 1000000 - 1, (double)(OSGetTime() - spin), TICKS * 66 / 1000000 + 2);
  int64_t last_held = OSGetTime();
  BETWEEN(0, (double)(last_held - held) / TICKS, 0.01); /* not the 30 ms slept */
  mkgp2pc_os_time_hold(0);
  int64_t after = OSGetTime();
  NUMBER(1, after >= last_held);
  BETWEEN(0, (double)(after - before) / TICKS, 0.02);

  /* The date of "now" is the computer's, also when the game stood still for
   * longer than the 2 s that are let go; the running calendar stays behind. */
  Calendar behind;
  mkgp2pc_os_time_hold(1);
  sleep_ms(2300);
  mkgp2pc_os_time_hold(0);
  int64_t t1 = OSGetTime();
  OSTicksToCalendarTime(t1, &c);
  mkgp2pc_os_running_calendar(t1, &behind);
  BETWEEN(2.2, ((c.min * 60 + c.sec + c.msec / 1000.0) - (behind.min * 60 + behind.sec + behind.msec / 1000.0)) +
                   (c.min < behind.min ? 3600 : 0), 4.5);
}

/* ---- threads, semaphores, messages, alarms -------------------------------- */
int OSCreateThread(void* thread, void* (*func)(void*), void* param, void* stack, uint32_t stackSize, int32_t priority, uint16_t attr);
int32_t OSResumeThread(void* thread);
int OSIsThreadTerminated(void* thread);
void OSInitSemaphore(void* s, int32_t count);
int32_t OSWaitSemaphore(void* s);
int32_t OSSignalSemaphore(void* s);
int OSDisableInterrupts(void);
int OSRestoreInterrupts(int level);
void OSInitMessageQueue(void* mq, void** msgArray, int32_t msgCount);
int OSSendMessage(void* mq, void* msg, int32_t flags);
int OSReceiveMessage(void* mq, void** msg, int32_t flags);
void OSSetPeriodicAlarm(void* alarm, int64_t start, int64_t period, void (*handler)(void*, void*));
void OSCancelAlarm(void* alarm);

static uint32_t s_thread[0x400], s_sem[8], s_queue[0x20], s_alarm[0x20];
static void* s_slots[4];
static int s_count;
static volatile int s_rings;

static void* counting(void* arg) {
  void* m = NULL;
  OSWaitSemaphore(s_sem);
  for (int i = 0; i < 20000; i++) {
    int level = OSDisableInterrupts();
    s_count++;
    OSRestoreInterrupts(level);
  }
  OSReceiveMessage(s_queue, &m, 1);
  return m == arg ? arg : NULL;
}
static void ring(void* alarm, void* context) {
  (void)alarm, (void)context;
  s_rings++;
}
static void threads(void) {
  OSInitSemaphore(s_sem, 0);
  OSInitMessageQueue(s_queue, s_slots, 4);
  NUMBER(1, OSCreateThread(s_thread, counting, s_slots, NULL, 0, 16, 0));
  OSResumeThread(s_thread);
  sleep_ms(20);
  NUMBER(0, s_count); /* it waits */
  OSSignalSemaphore(s_sem);
  for (int i = 0; i < 20000; i++) {
    int level = OSDisableInterrupts();
    s_count++;
    OSRestoreInterrupts(level);
  }
  NUMBER(1, OSSendMessage(s_queue, s_slots, 0));
  for (int i = 0; i < 500 && !OSIsThreadTerminated(s_thread); i++) {
    sleep_ms(10);
  }
  NUMBER(1, OSIsThreadTerminated(s_thread));
  NUMBER(40000, s_count);

  OSSetPeriodicAlarm(s_alarm, 0, TICKS / 100, ring); /* every 10 ms */
  sleep_ms(500);
  OSCancelAlarm(s_alarm);
  int rings = s_rings;
  BETWEEN(5, rings, 60);
  sleep_ms(50);
  BETWEEN(rings, s_rings, rings + 1);
}

/* ---- files ----------------------------------------------------------------- */
static void put32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 24), p[1] = (uint8_t)(v >> 16), p[2] = (uint8_t)(v >> 8), p[3] = (uint8_t)v; }

int DVDOpen(const char* name, void* fi);
int32_t DVDReadPrio(void* fi, void* addr, int32_t length, int32_t offset, int32_t prio);
static void* reader(void* seed) {
  unsigned r = (unsigned)(uintptr_t)seed, wrong = 0;
  uint32_t fi[0x20];
  uint8_t buf[256];
  if (!DVDOpen("/dir/numbers.bin", fi)) {
    return (void*)(uintptr_t)1;
  }
  for (int i = 0; i < 3000; i++) {
    r = r * 1103515245u + 12345u;
    uint32_t at = (r >> 8) % 60000;
    DVDReadPrio(fi, buf, sizeof(buf), (int32_t)at, 2);
    for (uint32_t k = 0; k < sizeof(buf); k++) {
      wrong += buf[k] != (uint8_t)((at + k) * 7 + ((at + k) >> 8));
    }
  }
  return (void*)(uintptr_t)wrong;
}
static void disc(void) {
  /* a disc with a folder and one file, made here: bytes that a text mode
   * would change (10, 13, 26) are among its contents */
  enum { FST = 0x500, FILE_AT = 0x1000, SIZE = 0x10000 };
  static uint8_t image[FILE_AT + SIZE];
  memcpy(image, "GNLJ82", 6);
  put32(image + 0x424, FST);
  put32(image + 0x428, 3 * 12 + 32);
  uint8_t* fst = image + FST;
  static const char names[] = "dir\0numbers.bin";
  put32(fst, 0x01000000), put32(fst + 8, 3);
  put32(fst + 12, 0x01000000), put32(fst + 20, 3);
  put32(fst + 24, 4), put32(fst + 28, FILE_AT), put32(fst + 32, SIZE);
  memcpy(fst + 36, names, sizeof(names));
  for (uint32_t i = 0; i < SIZE; i++) {
    image[FILE_AT + i] = (uint8_t)(i * 7 + (i >> 8));
  }
  /* started by the settings program (windows_ci.py): the disc image it names,
   * whose folder and name have characters no single code page holds */
  const char* named = getenv("MKGP2_ISO");
  if (named != NULL && *named != 0) {
    char what[16] = "";
    FILE* n = fopen(named, "rb");
    NUMBER(1, n != NULL && fread(what, 1, 15, n) > 0);
    mkgp2pc_selftest_text("the disc image the settings program named", what, "GNLJ82 made up");
    if (n != NULL) {
      fclose(n);
    }
  }
  FILE* f = fopen("selftest.iso", "wb");
  NUMBER(1, f != NULL && fwrite(image, sizeof(image), 1, f) == 1 && fclose(f) == 0);
#ifdef _WIN32
  _putenv("MKGP2_ISO=selftest.iso");
  _putenv("MKGP2PC_DISC_WARM=0");
  _putenv("MKGP2PC_DISC_CHECK=0"); /* made up: not the game's image */
#else
  setenv("MKGP2_ISO", "selftest.iso", 1);
  setenv("MKGP2PC_DISC_WARM", "0", 1);
  setenv("MKGP2PC_DISC_CHECK", "0", 1);
#endif
  uint32_t fi[0x20];
  NUMBER(1, DVDOpen("/DIR/numbers.bin", fi)); /* capitals do not matter */
  /* two readers of the one file handle */
  pthread_t t;
  void *a = NULL, *b;
  pthread_create(&t, NULL, reader, (void*)(uintptr_t)1);
  b = reader((void*)(uintptr_t)2);
  pthread_join(t, &a);
  NUMBER(0, (uintptr_t)a);
  NUMBER(0, (uintptr_t)b);
  uint8_t tail[64];
  memset(tail, 0xFF, sizeof(tail));
  NUMBER(64, DVDReadPrio(fi, tail, 64, SIZE - 32, 2)); /* past the end: zeros */
  NUMBER((uint8_t)((SIZE - 1) * 7 + ((SIZE - 1) >> 8)), tail[31]);
  NUMBER(0, tail[32]);
}

static void save_files(void) {
  uint8_t data[256], back[300];
  for (int i = 0; i < 256; i++) {
    data[i] = (uint8_t)i;
  }
  remove("selftest.bin");
  remove("selftest.bin.old");
  NUMBER(1, mkgp2pc_save_write("selftest.bin", data, 256, NULL) != 0);
  data[0] = 99;
  NUMBER(1, mkgp2pc_save_write("selftest.bin", data, 256, NULL) != 0); /* over the first */
  NUMBER(256, mkgp2pc_save_read("selftest.bin", back, sizeof(back)));
  NUMBER(0, memcmp(data, back, 256));
  FILE* f = fopen("selftest.bin.new", "rb");
  NUMBER(1, f == NULL); /* nothing left lying about */
  SaveLock lock;
  NUMBER(SAVE_LOCK_TAKEN, mkgp2pc_save_lock("selftest.bin", &lock));
  mkgp2pc_save_unlock(&lock);
  NUMBER(SAVE_LOCK_TAKEN, mkgp2pc_save_lock("selftest.bin", &lock));
  mkgp2pc_save_unlock(&lock);
  remove("selftest.bin");
}

__attribute__((constructor(200))) static void selftest(void) {
  const char* e = getenv("MKGP2PC_SELFTEST");
  if (e == NULL || *e == 0 || strcmp(e, "0") == 0) {
    return;
  }
  static const struct {
    const char* name;
    void (*run)(void);
  } parts[] = {{"the game's side (port/selftest/game_side.cpp)", mkgp2pc_selftest_game},
               {"the port's formats", formats},
               {"wide text", wide_text},
               {"clock", clocks},
               {"threads", threads},
               {"disc", disc},
               {"saved files", save_files}};
  for (unsigned i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
    int checked = s_checked, wrong = s_wrong;
    parts[i].run();
    printf("%s: %d checked, %d wrong\n", parts[i].name, s_checked - checked, s_wrong - wrong);
    fflush(stdout);
  }
  printf("selftest: %s\n", s_wrong == 0 ? "PASS" : "FAIL");
  fflush(NULL);
  _Exit(s_wrong != 0);
}
