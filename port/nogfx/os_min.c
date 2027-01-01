/* Minimal Dolphin OS for the no-graphics bring-up executable. */
#define _GNU_SOURCE
#ifndef _WIN32
/* a 64-bit time_t in the 32-bit build (glibc 2.34+): the wall clock past 2038 */
#define _TIME_BITS 64
#define _FILE_OFFSET_BITS 64
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <pthread.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

/*
 * Main memory at the console's own addresses. A 32-bit process on a 64-bit
 * kernel owns the whole 4 GB, so 0x80000000..0x83000000 can be mapped where
 * the game expects it; address comparisons and the low-memory globals in the
 * decompiled SDK code then keep working unchanged.
 */
#define MEM1_BASE 0x80000000u
/* 48 MB: the Triforce board has twice the GameCube's main memory (the SDK
 * code in src/dolphin/os/OSMemory.c has the 48 MB configuration). With
 * 24 MB the heap was 14.6 MB and the attract mode ran out of it when it
 * loaded its third scene (HSD_InitMemAlloc, initialize.c:458). Where the
 * board's boot program puts the top of the arena is not known; 1 MB below
 * the end is this port's choice. */
#define MEM1_SIZE 0x03000000u
/* The arena starts where it does on the console: the end of the image's
 * last section (.sbss2 ends at 0x806DCF90) plus the 64 KB stack, rounded up
 * to 32 bytes. The race scenes need the heap to be as large as it was; with
 * the arena 1.1 MB shorter the first real race ran out of memory. */
#define ARENA_LO 0x806ECFA0u
#ifdef MKGP2PC_SANITIZE
/* The sanitizer build (link_census.py --sanitize) puts red zones round every
 * heap block and keeps freed blocks back for a while
 * (port/sanitize/heap_redzones.c): 16 MB more of mapped memory for the
 * arena. The game is still told it has 48 MB. */
#define MEM1_MAP 0x04000000u
#define ARENA_HI 0x83F00000u
#else
#define MEM1_MAP MEM1_SIZE
#define ARENA_HI 0x82F00000u
#endif

static void* s_arenaLo = (void*)ARENA_LO;
static void* s_arenaHi = (void*)ARENA_HI;

#ifdef _WIN32
/* The executable is linked large-address-aware, so a 32-bit process on
 * 64-bit Windows owns the upper 2 GB as well. */
static void* map_fixed(uintptr_t at, size_t size) {
  return VirtualAlloc((void*)at, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
}
static void unprotect_image(void) {
  uint8_t* base = (uint8_t*)GetModuleHandleA(NULL);
  IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
  IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
  for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++) {
    DWORD old;
    if (sec->Misc.VirtualSize != 0) {
      VirtualProtect(base + sec->VirtualAddress, sec->Misc.VirtualSize, PAGE_EXECUTE_READWRITE, &old);
    }
  }
}
#else
static void* map_fixed(uintptr_t at, size_t size) {
#ifdef MKGP2PC_VALGRIND /* it does not know MAP_FIXED_NOREPLACE */
  int fixed = MAP_FIXED;
#else
  int fixed = MAP_FIXED_NOREPLACE;
#endif
  void* p = mmap((void*)at, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | fixed, -1, 0);
  return p == MAP_FAILED ? NULL : p;
}
static void unprotect_image(void) {
  extern char __executable_start[], _end[];
  uintptr_t lo = (uintptr_t)__executable_start & ~0xFFFu;
  uintptr_t hi = ((uintptr_t)_end + 0xFFFu) & ~0xFFFu;
  mprotect((void*)lo, hi - lo, PROT_READ | PROT_WRITE | PROT_EXEC);
}
#endif

/* (priority 101: before every other start-up function, the game's static
 * initialisers included) */
__attribute__((constructor(101))) static void map_mem1(void) {
  if (map_fixed(MEM1_BASE, MEM1_MAP) != (void*)MEM1_BASE) {
    fprintf(stderr, "nogfx: cannot map MEM1 at 0x%08X\n", MEM1_BASE);
    exit(2);
  }
  /* Hardware registers, write-gather pipe (0xCC008000) included: plain
   * memory here, so direct accesses do nothing instead of faulting. */
  map_fixed(0xCC000000u, 0x10000);
  /* The console has no read-only memory: the game writes to objects that the
   * decompiled sources define as const (.sdata2 pointers and the like). */
  unprotect_image();
  /* Low-memory globals the game reads directly (host byte order). */
  *(uint32_t*)(MEM1_BASE + 0x28) = MEM1_SIZE;   /* physical memory size */
  *(uint32_t*)(MEM1_BASE + 0xF0) = MEM1_SIZE;   /* simulated memory size */
  *(uint32_t*)(MEM1_BASE + 0xF8) = 162000000u;  /* bus clock */
  *(uint32_t*)(MEM1_BASE + 0xFC) = 486000000u;  /* CPU clock */
}
uint32_t OSGetPhysicalMemSize(void) { return MEM1_SIZE; }
uint32_t OSGetConsoleSimulatedMemSize(void) { return MEM1_SIZE; }

void* OSGetArenaLo(void) { return s_arenaLo; }
void* OSGetArenaHi(void) { return s_arenaHi; }
void OSSetArenaLo(void* p) { s_arenaLo = p; }
void OSSetArenaHi(void* p) { s_arenaHi = p; }

/* OSGetSavedRegion, OSSetSaveRegion: port/platform/runtime/reset.c */

uint32_t PPCMfhid0(void) { return 0; }
void PPCMthid0(uint32_t v) { (void)v; }

void DCFlushRange(void* p, uint32_t n) { (void)p, (void)n; }
void DCStoreRange(void* p, uint32_t n) { (void)p, (void)n; }
void DCInvalidateRange(void* p, uint32_t n) { (void)p, (void)n; }

/* Timer ticks: bus clock 162 MHz / 4. */
#define TICKS_PER_SEC 40500000ll
/* Seconds from 1970-01-01 to 2000-01-01. */
#define EPOCH_2000 946684800ll

/* Days from 1970-01-01 to the given date (proleptic Gregorian). */
static int64_t days_from_civil(int64_t y, int m, int d) {
  y -= m <= 2;
  int64_t era = (y >= 0 ? y : y - 399) / 400;
  int64_t yoe = y - era * 400;
  int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

/* The console's time base counts from 2000-01-01 00:00 local time: the IPL
 * sets it from the real-time clock, so OSTicksToCalendarTime(OSGetTime())
 * is today's date (the graphics build's Aurora OSTime.cpp does the same).
 * Here: the local wall clock at the first call, then a steady clock. */
/* the retrace count, kept by video_min.c / video_aurora.c (port/platform code
 * must not call into the video files: the Windows link fails) */
volatile uint32_t mkgp2pc_os_retrace;

/* MKGP2PC_FRAME_CLOCK=1 (port/tools/screen_check.py): the time base follows
 * the frame counter instead of the wall clock, from 2026-01-01 00:00, one
 * 59.94 Hz period a retrace, plus one tick for each call the thread makes
 * within the retrace (so that a loop waiting for time still moves on). The
 * game asks the time in many places (commentary choice, menus, battle
 * timers); with the wall clock, a run at full speed depends on how fast the
 * machine was, and two runs of one build drift apart. */
static int clock_override(int64_t* local);
static int frame_clock(void) {
  static int on = -1;
  if (on < 0) {
    const char* e = getenv("MKGP2PC_FRAME_CLOCK");
    on = e != NULL && e[0] != 0 && e[0] != '0';
  }
  return on;
}

/* While the game stands still on the PC (the P pause, the port's menu, the
 * wait for hi-res textures: video_aurora.c), its clock stands still too.
 * The console has no such stops, and the game measures some waits in time
 * rather than in frames: the commentary (RaceVoice.cpp), the 4 s of both
 * pedals up before the automatic accelerator (clGameSingle.cpp,
 * clGameBattle.cpp), the "challenger wanted" sound every 4 s
 * (clFlowFigure.cpp), the 60 s answer timeout of the drive board
 * (StrPcbDevice.cpp). With the wall clock, all of that ran out during a
 * stop. The time spent standing still is taken out of the clock for good,
 * so the date the game reads (records, the test menu's clock) is behind the
 * wall clock by the time paused since the start.
 *
 * Only the main thread holds and lets go; any thread reads. While held,
 * the clock moves one tick (25 ns) a read, never past the wall clock: the
 * port's menu draws with the game's text code, which can load a font from
 * the disc, and DVDLoad_ReadFileTimed spins on OSGetTick until 66 us have
 * passed since the read before (WaitIfSamePage); with a clock that stood
 * quite still, the first menu of a run hung there. The ticks a hold gave
 * out are kept on release, so the clock never goes back. */
static int64_t s_heldTicks, s_holdStart;
static int s_holding;
static uint32_t s_holdReads; /* reads while held: ticks given out */
static unsigned s_holdSeq;   /* odd while the main thread changes the four above */

/* One more read while held; the count stops at its top (some 106 s of
 * ticks) instead of starting again from 0, which would turn the clock back. */
static uint32_t hold_read(void) {
  uint32_t n = __atomic_load_n(&s_holdReads, __ATOMIC_RELAXED);
  while (n != UINT32_MAX && !__atomic_compare_exchange_n(&s_holdReads, &n, n + 1, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
  }
  return n == UINT32_MAX ? n : n + 1;
}

/* Ticks a hold has given out by now, at most the time it has lasted. */
static int64_t hold_moved(int64_t raw, uint32_t reads) {
  int64_t lasted = raw - s_holdStart;
  return lasted < 0 ? 0 : reads < lasted ? (int64_t)reads : lasted;
}

static int64_t held_clock(int64_t raw) {
  for (;;) {
    unsigned seq = __atomic_load_n(&s_holdSeq, __ATOMIC_ACQUIRE);
    if (seq & 1) {
      continue;
    }
    int64_t t = s_holding ? s_holdStart - s_heldTicks + hold_moved(raw, hold_read())
                          : raw - s_heldTicks;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (__atomic_load_n(&s_holdSeq, __ATOMIC_RELAXED) == seq) {
      return t;
    }
  }
}

static int64_t raw_clock(void);

void mkgp2pc_os_time_hold(int hold) {
  if (frame_clock() || !hold == !s_holding) {
    return;
  }
  int64_t now = raw_clock();
  __atomic_store_n(&s_holdSeq, s_holdSeq + 1, __ATOMIC_RELAXED);
  __atomic_thread_fence(__ATOMIC_RELEASE);
  if (hold) {
    s_holdStart = now;
    __atomic_store_n(&s_holdReads, 0, __ATOMIC_RELAXED);
  } else if (now > s_holdStart) {
    s_heldTicks += now - s_holdStart - hold_moved(now, __atomic_load_n(&s_holdReads, __ATOMIC_RELAXED));
  }
  s_holding = hold != 0;
  __atomic_store_n(&s_holdSeq, s_holdSeq + 1, __ATOMIC_RELEASE);
}

/*
 * The real-time trail (docs/port/crash_trail.md, "Playing it back"). Two
 * things the game's thread sees depend on the machine's speed rather than on
 * the inputs: the times OSGetTime hands it (voice clips are timed by them,
 * the 4 s of both pedals up, the coin streak) and how far the sound has got,
 * which the sound library moves on in 5 ms steps on the audio thread (a
 * voice that ends lets Lakitu start the countdown; the music's ring of
 * buffers). Both are kept for the whole run, a few bytes a frame:
 *   - every value OSGetTime gave the game's main thread;
 *   - each time the audio thread ran the sound library's steps: how many,
 *     and after how many of the main thread's takings of the "interrupts"
 *     lock (port/nogfx/os_thread.c), which is the lock those steps hold;
 *   - which of the main thread's questions for an answer of the media board
 *     found one (the answers come on the board's own thread);
 *   - in a linked game, what the link gave the game: each board request's
 *     answer with what it wrote into the board's memory (the other
 *     cabinets' data), and the answers to the game's own questions to the
 *     link (port/platform/triforce/linkjournal.c).
 * A dump or crash folder carries them as trail.bin; MKGP2PC_TRAIL_FILE=
 * trail.bin hands the same times back to the main thread, runs the sound
 * steps on the main thread at the same places, gives the media board's
 * answers at the same questions and the link's recorded answers without a
 * network, so that a playback of input.txt sees what the recorded run saw.
 * Nothing changes in a normal run but the recording.
 */
typedef struct {
  uint8_t* blocks[1024]; /* 64 KB each, never moved: a dying thread may read them */
  uint32_t used;         /* bytes */
} TrailLog;
static TrailLog s_timeLog, s_soundLog, s_replyLog, s_linkLog, s_tailLog;
static void trail_put(TrailLog* log, uint8_t byte) {
  const uint32_t block = log->used >> 16;
  if (block >= 1024) {
    return; /* 64 MB (some 6 hours of play, 2 of linked play): the rest is not kept */
  }
  if (log->blocks[block] == NULL && (log->blocks[block] = (uint8_t*)malloc(1 << 16)) == NULL) {
    return;
  }
  log->blocks[block][log->used & 0xffff] = byte;
  log->used++;
}
/* The logs together stop at 64 MB (some 6 hours of play, 2 linked) or at
 * MKGP2PC_TRAIL_KB, between two entries: a playback then goes by the wall
 * clock from where the kept part ends. */
static int s_trailFull = -1; /* -1: the limit not read yet */
static uint32_t s_trailLimit;
static int trail_room(void) {
  if (s_trailFull < 0) {
    const char* e = getenv("MKGP2PC_TRAIL_KB");
    const unsigned long kb = e != NULL && e[0] != 0 ? strtoul(e, NULL, 10) : 65536;
    s_trailLimit = (uint32_t)((kb < 65536 ? kb : 65536) * 1024);
    s_trailFull = 0;
  }
  if (!s_trailFull && s_timeLog.used + s_soundLog.used + s_replyLog.used + s_linkLog.used + 64 > s_trailLimit) {
    s_trailFull = 1;
    fprintf(stderr, "trail: %u KB kept, the limit; the rest of this run is not kept (a playback goes by the wall clock after retrace %u)\n",
            (unsigned)((s_timeLog.used + s_soundLog.used + s_replyLog.used + s_linkLog.used) >> 10), (unsigned)mkgp2pc_os_retrace);
  }
  return !s_trailFull;
}
static void trail_varint(TrailLog* log, uint64_t v) {
  while (v >= 0x80) {
    trail_put(log, (uint8_t)(v | 0x80));
    v >>= 7;
  }
  trail_put(log, (uint8_t)v);
}

static pthread_t s_mainId;
static __thread int s_isMain = -1;
int mkgp2pc_on_main_thread(void) {
  if (s_isMain < 0) {
    s_isMain = pthread_equal(pthread_self(), s_mainId) != 0;
  }
  return s_isMain;
}

/* the playback side: the file's three logs, read from the front */
static uint8_t* s_play;
static size_t s_playTime, s_playTimeEnd, s_playSound, s_playSoundEnd, s_playReply, s_playReplyEnd;
static uint64_t s_nextReplyAt = UINT64_MAX; /* the main thread's question that saw the next answer */
static const uint8_t* s_playLink; /* the link journal (linkjournal.c) */
static uint32_t s_playLinkBytes;
static int64_t s_lastTime;      /* the last value recorded (or handed back) */
static uint64_t s_nextSoundAt;  /* the main thread's lock count of the next sound steps */
static uint32_t s_nextSoundSteps;
static int s_playing = -1;
static int play_varint(size_t* at, size_t end, uint64_t* v) {
  uint64_t r = 0;
  for (int shift = 0; *at < end && shift < 64; shift += 7) {
    const uint8_t b = s_play[(*at)++];
    r |= (uint64_t)(b & 0x7f) << shift;
    if (!(b & 0x80)) {
      *v = r;
      return 1;
    }
  }
  return 0;
}
static void play_next_sound(void) {
  uint64_t gap, steps;
  if (play_varint(&s_playSound, s_playSoundEnd, &gap) && play_varint(&s_playSound, s_playSoundEnd, &steps)) {
    s_nextSoundAt += gap;
    s_nextSoundSteps = (uint32_t)steps;
  } else {
    s_nextSoundSteps = 0;
    s_nextSoundAt = UINT64_MAX;
  }
}
static int trail_playing(void) {
  if (s_playing < 0) {
    s_playing = 0;
    const char* path = getenv("MKGP2PC_TRAIL_FILE");
    FILE* f = path != NULL && path[0] != 0 ? fopen(path, "rb") : NULL;
    if (f == NULL) {
      if (path != NULL && path[0] != 0) {
        fprintf(stderr, "trail: %s cannot be read; the run goes by the wall clock\n", path);
      }
      return 0;
    }
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    s_play = n > 16 ? (uint8_t*)malloc((size_t)n) : NULL;
    if (s_play != NULL && fread(s_play, 1, (size_t)n, f) == (size_t)n && n > 24 && memcmp(s_play, "MKTRL3\0\0", 8) == 0) {
      uint32_t bytes[4];
      for (int k = 0; k < 4; k++) {
        const uint8_t* b = s_play + 8 + 4 * k;
        bytes[k] = (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
      }
      if (24ull + bytes[0] + bytes[1] + bytes[2] + bytes[3] <= (unsigned long long)n) {
        s_playTime = 24;
        s_playTimeEnd = s_playTime + bytes[0];
        s_playSound = s_playTimeEnd;
        s_playSoundEnd = s_playSound + bytes[1];
        s_playReply = s_playSoundEnd;
        s_playReplyEnd = s_playReply + bytes[2];
        s_playLink = s_play + s_playReplyEnd;
        s_playLinkBytes = bytes[3];
        s_playing = 1;
        play_next_sound();
        uint64_t gap;
        if (play_varint(&s_playReply, s_playReplyEnd, &gap)) {
          s_nextReplyAt = gap;
        }
        fprintf(stderr, "trail: times, sound steps, answers and link of the recorded run from %s (%u + %u + %u + %u bytes)\n",
                path, (unsigned)bytes[0], (unsigned)bytes[1], (unsigned)bytes[2], (unsigned)bytes[3]);
      }
    }
    if (!s_playing) {
      fprintf(stderr, "trail: %s is no trail (trail.bin of a dump folder); the run goes by the wall clock\n", path);
    }
    fclose(f);
  }
  return s_playing;
}
int mkgp2pc_trail_playing(void) { return trail_playing(); }
uint32_t mkgp2pc_trail_time_bytes(void) { return s_timeLog.used; }
uint32_t mkgp2pc_trail_sound_bytes(void) { return s_soundLog.used; }

/* The link journal (port/platform/triforce/linkjournal.c): entries it makes
 * whole, from the main thread and from the media board's threads. */
static pthread_mutex_t s_linkLock = PTHREAD_MUTEX_INITIALIZER;
void mkgp2pc_trail_link_put(const uint8_t* entry, uint32_t n) {
  pthread_mutex_lock(&s_linkLock);
  if (trail_room()) {
    for (uint32_t i = 0; i < n; i++) {
      trail_put(&s_linkLog, entry[i]);
    }
  }
  pthread_mutex_unlock(&s_linkLock);
}
/* Playback: the recorded journal (NULL when this run plays no trail) */
const uint8_t* mkgp2pc_trail_link_play(uint32_t* n) {
  if (!trail_playing()) {
    return NULL;
  }
  *n = s_playLinkBytes;
  return s_playLink;
}

/* the audio thread ran `steps` steps of the sound library while holding the
 * lock, after the main thread had taken it `mainLocks` times */
static uint64_t s_lastSoundAt;
void mkgp2pc_trail_sound(uint64_t mainLocks, uint32_t steps) {
  if (steps == 0 || !trail_room()) {
    return;
  }
  trail_varint(&s_soundLog, mainLocks - s_lastSoundAt);
  trail_varint(&s_soundLog, steps);
  s_lastSoundAt = mainLocks;
}
/* Playback: the steps due now that the main thread has the lock for the
 * time after `mainLocks` takings; 0 when none (os_thread.c asks each time). */
uint32_t mkgp2pc_trail_sound_due(uint64_t mainLocks) {
  if (!trail_playing() || s_nextSoundAt > mainLocks) {
    return 0;
  }
  uint32_t steps = 0;
  while (s_nextSoundAt <= mainLocks && s_nextSoundSteps != 0) {
    steps += s_nextSoundSteps;
    play_next_sound();
  }
  mkgp2pc_trail_sound(mainLocks, steps); /* the playback's own trail */
  return steps;
}
/* The media board's answers (amnet.c NetChan_HasReply, patched): they come
 * on the board's own thread, and the main thread asks in a loop or once a
 * frame (the boot waits for the board's address that way). The trail keeps
 * which of the main thread's questions saw an answer (varints: questions
 * since the last one that did); a playback says no to the others and, at
 * those, waits for the answer. `has` is whether it is there now. */
static uint64_t s_replyAsked, s_replyLast;
static int s_outOfStep;
static void out_of_step(uintptr_t ra, const char* why);
int mkgp2pc_interrupts_open(void);        /* os_thread.c */
void mkgp2pc_interrupts_close(int depth);
int mkgp2pc_trail_reply(int has, const volatile uint16_t* flags) {
  if (!mkgp2pc_on_main_thread()) {
    return has;
  }
  const uint64_t asked = s_replyAsked++;
  if (trail_playing() && !s_outOfStep) {
    if (asked != s_nextReplyAt) {
      has = 0;
    } else {
      uint64_t gap;
      s_nextReplyAt = play_varint(&s_playReply, s_playReplyEnd, &gap) ? asked + gap : UINT64_MAX;
      if (!has) {
        const int depth = mkgp2pc_interrupts_open(); /* the board's thread may need the lock */
        for (int ms = 0; ms < 10000 && !(has = __atomic_load_n(flags, __ATOMIC_ACQUIRE) != 0); ms++) {
          struct timespec w = {0, 1000000};
          nanosleep(&w, NULL);
        }
        mkgp2pc_interrupts_close(depth);
        if (!has) {
          out_of_step(0, "the media board's answer did not come in 10 s");
        }
      }
    }
  }
  if (has && trail_room()) {
    trail_varint(&s_replyLog, asked - s_replyLast);
    s_replyLast = asked;
  }
  return has;
}
/* Playback: the recorded sound steps have all been run */
int mkgp2pc_trail_sound_over(void) { return trail_playing() && s_nextSoundAt == UINT64_MAX; }

static int64_t time_now(void);

/* Which code asked: the game's profiling timers (ScopedTimer, AccumTimer)
 * read the tick a thousand times a frame and only for the profiler's page;
 * they are not kept. The sound output's side decides by the executable's
 * symbols (mkgp2pc_trail_quiet_hook); each return address is asked once. */
int (*mkgp2pc_trail_quiet_hook)(uintptr_t returnAddress);
static struct {
  uintptr_t ra;
  int quiet;
} s_callers[512];
static int caller_quiet(uintptr_t ra) {
  unsigned h = (unsigned)(ra >> 2) * 2654435761u >> 23; /* 0..511 */
  for (unsigned i = 0; i < 512; i++, h = (h + 1) & 511) {
    if (s_callers[h].ra == ra) {
      return s_callers[h].quiet;
    }
    if (s_callers[h].ra == 0) {
      s_callers[h].ra = ra;
      s_callers[h].quiet = mkgp2pc_trail_quiet_hook != NULL && mkgp2pc_trail_quiet_hook(ra);
      return s_callers[h].quiet;
    }
  }
  return 0;
}

/* The callers, by the order they first asked: an entry names its caller by
 * that number, a new one by 0 and its address. */
static uintptr_t s_raTable[4096];
static uint32_t s_raCount;
static uint32_t ra_index(uintptr_t ra, int* isNew) {
  for (uint32_t i = s_raCount; i-- > 0;) {
    if (s_raTable[i] == ra) {
      *isNew = 0;
      return i + 1;
    }
  }
  *isNew = 1;
  if (s_raCount < 4096) {
    s_raTable[s_raCount++] = ra;
  }
  return s_raCount;
}

/* A run: reads by one caller one after the other within one retrace and
 * without the lock taken in between, a busy wait: kept as the count, the
 * first value and the last. A playback hands the first value to all but the
 * last read and the last value to that: a wait for "so much time passed"
 * ends on the same read. */
typedef struct {
  uintptr_t ra;
  uint64_t count;
  int64_t first, last;
  uint32_t retrace;
  uint64_t locks;
} TimeRun;
static TimeRun s_run;
extern volatile uint32_t mkgp2pc_os_retrace;
extern volatile uint64_t mkgp2pc_main_locks;
static void run_encode(TrailLog* log, const TimeRun* r, int64_t* last) {
  int isNew;
  if (log != &s_tailLog && !trail_room()) {
    return;
  }
  const uint32_t index = ra_index(r->ra, &isNew);
  trail_varint(log, isNew ? 0 : index);
  if (isNew) {
    trail_varint(log, (uint64_t)r->ra);
  }
  trail_varint(log, r->count);
  const int64_t d = r->first - *last;
  trail_varint(log, ((uint64_t)d << 1) ^ (uint64_t)(d >> 63));
  if (r->count > 1) {
    trail_varint(log, (uint64_t)(r->last - r->first));
  }
  *last = r->last;
}
static int64_t s_encodedLast; /* the last value of the last run written */

/* playback: the run being handed out */
static TimeRun s_playRun;
static uint64_t s_playLeft;
static uintptr_t s_playRa[4096];
static uint32_t s_playRaCount;
static int64_t s_playLast;
static int play_run(void) {
  uint64_t index, ra, count, zz, span = 0;
  if (!play_varint(&s_playTime, s_playTimeEnd, &index)) {
    return 0;
  }
  if (index == 0) {
    if (!play_varint(&s_playTime, s_playTimeEnd, &ra)) {
      return 0;
    }
    if (s_playRaCount < 4096) {
      s_playRa[s_playRaCount++] = (uintptr_t)ra;
    }
  } else {
    ra = index <= s_playRaCount ? s_playRa[index - 1] : 0;
  }
  if (!play_varint(&s_playTime, s_playTimeEnd, &count) || !play_varint(&s_playTime, s_playTimeEnd, &zz) ||
      (count > 1 && !play_varint(&s_playTime, s_playTimeEnd, &span))) {
    return 0;
  }
  s_playRun.ra = (uintptr_t)ra;
  s_playRun.first = s_playLast + (int64_t)((zz >> 1) ^ (~(zz & 1) + 1));
  s_playRun.last = s_playRun.first + (int64_t)span;
  s_playLast = s_playRun.last;
  s_playLeft = count;
  return count > 0;
}
static void out_of_step(uintptr_t ra, const char* why) {
  s_outOfStep = 1;
  fprintf(stderr, "trail: out of step at retrace %u: %s (caller %p, the recorded run's %p); the wall clock from here on\n",
          (unsigned)mkgp2pc_os_retrace, why, (void*)ra, (void*)s_playRun.ra);
}

static int64_t main_time(uintptr_t ra) {
  int64_t t;
  if (trail_playing() && !s_outOfStep) {
    if (s_playLeft == 0 && !play_run()) {
      out_of_step(ra, "the recorded times are used up");
      t = time_now();
    } else if (s_playRun.ra != ra) {
      out_of_step(ra, "another caller than in the recorded run");
      t = time_now();
    } else {
      t = --s_playLeft > 0 ? s_playRun.first : s_playRun.last;
    }
    if (s_outOfStep && t <= s_lastTime) {
      t = s_lastTime + 1;
    }
  } else {
    t = time_now();
    if (s_outOfStep && t <= s_lastTime) {
      t = s_lastTime + 1;
    }
  }
  s_lastTime = t;
  /* the run this read belongs to */
  if (s_run.count > 0 && s_run.ra == ra && s_run.retrace == mkgp2pc_os_retrace && s_run.locks == mkgp2pc_main_locks) {
    s_run.count++;
    s_run.last = t;
  } else {
    if (s_run.count > 0) {
      run_encode(&s_timeLog, &s_run, &s_encodedLast);
    }
    s_run.ra = ra;
    s_run.count = 1;
    s_run.first = s_run.last = t;
    s_run.retrace = mkgp2pc_os_retrace;
    s_run.locks = mkgp2pc_main_locks;
  }
  return t;
}

/* trail.bin for a dump or crash folder: "MKTRL3\0\0", the byte counts of
 * the four logs (4 each, little-endian), then the logs: the main thread's
 * times (varints of the zigzag difference to the time before, the first to
 * 0), the sound steps (varint pairs: lock takings since the last entry,
 * steps), the media board's answers (varints: the main thread's questions
 * since the last one that saw an answer) and the link journal
 * (linkjournal.c). May run in a dying
 * thread: no allocation. 0 when not written. */
int mkgp2pc_trail_save(const char* path) {
  FILE* f = fopen(path, "wb");
  if (f == NULL) {
    return 0;
  }
  /* the run still open, written after the rest (a copy of the encoder's
   * state: the real one goes on) */
  uint8_t tail[64];
  uint32_t tailBytes = 0;
  if (s_run.count > 0 && trail_room()) {
    TrailLog* scratch = &s_tailLog;
    scratch->used = 0;
    int64_t last = s_encodedLast;
    const uint32_t raCount = s_raCount;
    run_encode(scratch, &s_run, &last);
    s_raCount = raCount; /* a caller named first in the tail stays new for the log */
    tailBytes = scratch->used < sizeof(tail) ? scratch->used : 0;
    if (tailBytes != 0) {
      memcpy(tail, scratch->blocks[0], tailBytes);
    }
  }
  const uint32_t soundBytes = s_soundLog.used, replyBytes = s_replyLog.used, linkBytes = s_linkLog.used;
  const uint32_t bytes[4] = {s_timeLog.used + tailBytes, soundBytes, replyBytes, linkBytes};
  uint8_t head[24] = "MKTRL3";
  for (int k = 0; k < 4; k++) {
    for (int i = 0; i < 4; i++) {
      head[8 + 4 * k + i] = (uint8_t)(bytes[k] >> (8 * i));
    }
  }
  int ok = fwrite(head, 1, 24, f) == 24;
  const TrailLog* logs[4] = {&s_timeLog, &s_soundLog, &s_replyLog, &s_linkLog};
  const uint32_t sizes[4] = {s_timeLog.used, soundBytes, replyBytes, linkBytes};
  for (int k = 0; k < 4 && ok; k++) {
    for (uint32_t at = 0; at < sizes[k] && ok; at += 1 << 16) {
      const uint32_t n = sizes[k] - at < (1u << 16) ? sizes[k] - at : 1u << 16;
      ok = logs[k]->blocks[at >> 16] != NULL && fwrite(logs[k]->blocks[at >> 16], 1, n, f) == n;
    }
    if (k == 0 && tailBytes != 0) {
      ok = ok && fwrite(tail, 1, tailBytes, f) == tailBytes;
    }
  }
  return fclose(f) == 0 && ok;
}

int64_t OSGetTime(void) {
  if (mkgp2pc_on_main_thread()) {
    const uintptr_t ra = (uintptr_t)__builtin_return_address(0);
    if (!caller_quiet(ra)) {
      return main_time(ra);
    }
  }
  return time_now();
}
/* OSGetTick is the low word of the time. */
uint32_t OSGetTick(void) {
  if (mkgp2pc_on_main_thread()) {
    const uintptr_t ra = (uintptr_t)__builtin_return_address(0);
    if (!caller_quiet(ra)) {
      return (uint32_t)main_time(ra);
    }
  }
  return (uint32_t)time_now();
}

static int64_t time_now(void) {
  if (frame_clock()) {
    static __thread uint32_t seen;
    static __thread int64_t calls;
    uint32_t r = mkgp2pc_os_retrace;
    if (r != seen) {
      seen = r;
      calls = 0;
    }
    static int64_t start = -1;
    if (start < 0 && !clock_override(&start)) {
      start = days_from_civil(2026, 1, 1) * 86400;
    }
    return (start - EPOCH_2000) * TICKS_PER_SEC + (int64_t)r * TICKS_PER_SEC * 1001 / 60000 + ++calls;
  }
  return held_clock(raw_clock());
}

/* A steady clock that does not count the time the computer sleeps. Linux's
 * CLOCK_MONOTONIC does not. On Windows, MinGW's CLOCK_MONOTONIC is the
 * performance counter, which does: after a night of sleep every wait the
 * game measures in time would be over at once (the drive board's 60 s
 * without an answer, StrPcbDevice.cpp, then counts as a broken board).
 * QueryUnbiasedInterruptTimePrecise (Windows 10, 100 ns units) leaves the
 * sleep out; without it, the performance counter as before. */
static int64_t steady_ticks(void) {
#ifdef _WIN32
  typedef void(WINAPI * Unbiased)(PULONGLONG);
  static Unbiased unbiased;
  static int looked;
  if (!looked) {
    HMODULE k = GetModuleHandleA("kernelbase.dll");
    FARPROC f = k != NULL ? GetProcAddress(k, "QueryUnbiasedInterruptTimePrecise") : NULL;
    if (f == NULL && (k = GetModuleHandleA("kernel32.dll")) != NULL) {
      f = GetProcAddress(k, "QueryUnbiasedInterruptTimePrecise");
    }
    unbiased = (Unbiased)(void (*)(void))f;
    looked = 1;
  }
  if (unbiased != NULL) {
    ULONGLONG t100;
    unbiased(&t100);
    return (int64_t)(t100 / 10000000ull) * TICKS_PER_SEC + (int64_t)(t100 % 10000000ull) * TICKS_PER_SEC / 10000000ll;
  }
#endif
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * TICKS_PER_SEC + (int64_t)ts.tv_nsec * TICKS_PER_SEC / 1000000000ll;
}

/* MKGP2PC_CLOCK="YYYY-MM-DD HH:MM:SS" (port/tools/date_check.py): the game's
 * clock starts at that local time instead of the computer's, then runs on
 * as usual. Only the time handed to the game changes, not the computer's. */
static int clock_override(int64_t* local) {
  const char* e = getenv("MKGP2PC_CLOCK");
  int y, mo, d, h = 0, mi = 0, sec = 0;
  if (e == NULL || sscanf(e, "%d-%d-%d %d:%d:%d", &y, &mo, &d, &h, &mi, &sec) < 3) {
    return 0;
  }
  *local = days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + sec;
  return 1;
}

/* The computer's local time now, in ticks since 2000. With MKGP2PC_CLOCK the
 * time given there, moved on by as much as the computer's since the start. */
static int64_t computer_clock(void) {
  static int64_t moved;
  static int looked, given;
  struct timespec rt;
  struct tm tm;
  int64_t local, from;
  clock_gettime(CLOCK_REALTIME, &rt);
  time_t now = rt.tv_sec;
  if (!looked) {
    given = clock_override(&from);
    if (given) {
      moved = from - (int64_t)now;
    }
    looked = 1;
  }
  if (given) {
    local = (int64_t)now + moved;
  } else {
#ifdef _WIN32
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    local = days_from_civil(tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday) * 86400 + tm.tm_hour * 3600 +
            tm.tm_min * 60 + tm.tm_sec;
  }
  return (local - EPOCH_2000) * TICKS_PER_SEC + (int64_t)rt.tv_nsec * TICKS_PER_SEC / 1000000000ll;
}

/* The wall clock: the local time at the first call, then a steady clock. */
static int64_t raw_clock(void) {
  static int64_t base;
  static int have;
  int64_t mono = steady_ticks();
  if (!have) {
    base = computer_clock() - mono;
    have = 1;
  }
  return base + mono;
}
/* Fix the base before any thread starts. */
__attribute__((constructor)) static void time_base_init(void) {
  s_mainId = pthread_self();
  (void)time_now();
}

/* Calendar time of a tick count, as the SDK's OSTicksToCalendarTime: the
 * count is local time since 2000-01-01. */
typedef struct {
  int sec, min, hour, mday, mon, year, wday, yday, msec, usec;
} PortCalendarTime;
static void calendar(int64_t ticks, PortCalendarTime* td) {
  /* By arithmetic, not gmtime: the 32-bit build's time_t ends in 2038. */
  int64_t us = ticks / TICKS_PER_SEC * 1000000ll + ticks % TICKS_PER_SEC * 1000000ll / TICKS_PER_SEC;
  int64_t sec = us / 1000000ll;
  us %= 1000000ll;
  if (us < 0) {
    us += 1000000ll;
    sec--;
  }
  int64_t days = sec / 86400, rest = sec % 86400;
  if (rest < 0) {
    rest += 86400;
    days--;
  }
  days += 10957; /* 2000-01-01 is day 10957 from 1970-01-01 */
  /* civil_from_days (H. Hinnant) */
  int64_t z = days + 719468;
  int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  int64_t doe = z - era * 146097;
  int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  int64_t mp = (5 * doy + 2) / 153;
  int d = (int)(doy - (153 * mp + 2) / 5 + 1);
  int m = (int)(mp < 10 ? mp + 3 : mp - 9);
  int64_t y = yoe + era * 400 + (m <= 2);
  td->sec = (int)(rest % 60), td->min = (int)(rest / 60 % 60), td->hour = (int)(rest / 3600);
  td->mday = d, td->mon = m - 1, td->year = (int)y;
  td->wday = (int)(((days % 7) + 11) % 7); /* 1970-01-01 was a Thursday (4) */
  td->yday = (int)(days - days_from_civil(y, 1, 1));
  td->msec = (int)(us / 1000), td->usec = (int)(us % 1000);
}

/* The game's clock leaves out the time the computer sleeps and the time the
 * game stands still (above), and it does not follow when the computer's own
 * clock is set. A game left open for days then showed yesterday's date, in
 * the test menu, on the records and the card, and in what goes by the hour.
 * The game turns a time into a date only for "now" (every call in src/ does
 * it with OSGetTime()), so such a time gets the computer's date instead. Any
 * other time is turned into the date it stands for. */
void OSTicksToCalendarTime(int64_t ticks, PortCalendarTime* td) {
  if (!frame_clock()) {
    int64_t age = OSGetTime() - ticks;
    if (age >= 0 && age < TICKS_PER_SEC / 10) {
      int64_t now = computer_clock();
      if (now - ticks > 2 * TICKS_PER_SEC || ticks - now > 2 * TICKS_PER_SEC) {
        ticks = now;
      }
    }
  }
  calendar(ticks, td);
}

/* For a stretch of time measured in hours of the day (OperationClockState.cpp,
 * the cabinet's hours of operation): the game's own clock, which never goes
 * back. With the computer's, a clock set back by a minute would count as a
 * day, and the hours asleep as operation. */
void mkgp2pc_os_running_calendar(int64_t ticks, void* td) { calendar(ticks, (PortCalendarTime*)td); }
int64_t __OSGetSystemTime(void) { return OSGetTime(); }

void* OSAllocFromArenaLo(uint32_t size, uint32_t align) {
  uintptr_t p = ((uintptr_t)s_arenaLo + align - 1) & ~(uintptr_t)(align - 1);
  s_arenaLo = (void*)((p + size + align - 1) & ~(uintptr_t)(align - 1));
  return (void*)p;
}
void* OSAllocFromArenaHi(uint32_t size, uint32_t align) {
  uintptr_t p = ((uintptr_t)s_arenaHi & ~(uintptr_t)(align - 1)) - size;
  p &= ~(uintptr_t)(align - 1);
  s_arenaHi = (void*)p;
  return (void*)p;
}

/* The disc ID lives at the very start of main memory on the console. */
void* DVDGetCurrentDiskID(void) { return (void*)MEM1_BASE; }

#ifndef MKGP2PC_GFX /* the rendering executable has Aurora's */
/* GXInit hands back the FIFO object; nothing reads its fields here. */
void* GXInit(void* base, uint32_t size) {
  static char fifo[0x80];
  (void)base, (void)size;
  return fifo;
}
#endif

void HSD_Panic(const char* file, int line, const char* msg) {
  fprintf(stderr, "HSD_Panic: %s:%d: %s\n", file ? file : "?", line, msg ? msg : "");
  abort();
}

/* sysdolphin's assert handler (baselib/debug.c, which holds PowerPC assembly
 * and is not built here). Without this definition the game's calls bind to
 * the C library's __assert, which takes (expression, file, line). */
void __assert(const char* file, uint32_t line, const char* expr) {
  fprintf(stderr, "assertion \"%s\" failed\n", expr ? expr : "");
  HSD_Panic(file, (int)line, "");
}
