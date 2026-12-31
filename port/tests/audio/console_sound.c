/*
 * The console's sound and this version's sound for the same calls.
 *
 * Console: the MusyX inside main.dol runs in the PowerPC interpreter of
 * ../gekko, the program it hands to the sound DSP in dsp.c, and the reverb
 * and chorus where they run on the console too, on the main processor.
 * This version: the MusyX library the game is linked with (port/extern/musyx).
 *
 *   console_sound <main.dol> <folder with sounddata.*> <script> <console.raw> <pc.raw>
 *
 * Script, a command a line (slots are 0 to 63):
 *   fx SLOT EFFECT VOLUME PAN     sndFXStartEx
 *   ctrl SLOT CONTROL VALUE       sndFXCtrl
 *   ctrl14 SLOT CONTROL VALUE     sndFXCtrl14
 *   off SLOT                      sndFXKeyOff
 *   stream SLOT RATE VOLUME PAN FILE   a mono stream; FILE is 16 numbers of
 *                                 the ADPCM table (big-endian) and the data
 *   smix SLOT VOLUME PAN, sfrq SLOT RATE
 *   run N                         N cycles of 5 ms
 *   voices                        prints the voices' numbers on both sides
 * Both files are 16-bit stereo at 32 kHz.
 */
#include <stdarg.h>
#include <stdbool.h>

#include "../gekko/gekko.c"

#include "dsp.h"

/* ---- memory: the console's 24 MB, and 32 MB more for the sound files ---- */
#define FAR 0x01800000u
#define FARSIZE 0x02000000u
static uint8_t *far_mem, *aram;
static uint32_t heap = FAR;
static uint8_t* at(uint32_t a) {
  a &= 0x3FFFFFFF;
  if (a < MEMSIZE) return mem + a;
  if (a < FAR + FARSIZE) return far_mem + (a - FAR);
  fprintf(stderr, "console: address %08x\n", a);
  exit(3);
}
static uint64_t env_read(uint32_t a, int n) {
  uint8_t* p = at(a);
  uint64_t v = 0;
  while (n--) v = v << 8 | *p++;
  return v;
}
static void env_write(uint32_t a, int n, uint64_t v) {
  uint8_t* p = at(a);
  for (; n-- > 0; v >>= 8) p[n] = v;
}
static void env_stop(const char* what, uint32_t a, uint32_t b) {
  fprintf(stderr, "console: %s %08x %08x\n", what, a, b);
  exit(3);
}
static uint32_t r32(uint32_t a) { return env_read(a, 4); }
static void w32(uint32_t a, uint32_t v) { env_write(a, 4, v); }

/* main.dol (config/GNLJ82/symbols.txt) */
enum {
  dol_malloc = 0x80000020, dol_free = 0x80000024, dol_refill = 0x80000028, /* not in it: this file's */
  dol_memset = 0x8000540C, dol_memcpy = 0x800054F4, dol_PPCSync = 0x802557F8,
  dol_DCInvalidateRange = 0x80256EFC, dol_DCFlushRange = 0x80256F28, dol_DCStoreRange = 0x80256F58,
  dol_DCFlushRangeNoSync = 0x80256F88, dol_DCStoreRangeNoSync = 0x80256FB4,
  dol_OSDisableInterrupts = 0x80259A1C, dol_OSEnableInterrupts = 0x80259A30, dol_OSRestoreInterrupts = 0x80259A44,
  dol_OSInitThreadQueue = 0x8025BBF4, dol_OSGetTick = 0x8025CC80,
  dol_AIRegisterDMACallback = 0x802606A8, dol_AIInitDMA = 0x802606EC, dol_AIStartDMA = 0x80260774,
  dol_ARGetBaseAddress = 0x8026119C, dol_ARGetSize = 0x802611A4, dol_ARQPostRequest = 0x80262C58,
  dol_DSPCheckMailToDSP = 0x80262DB4, dol_DSPSendMailToDSP = 0x80262DEC, dol_DSPInit = 0x80262E00, dol_DSPAddTask = 0x80262EC4,
  dol_sndFXCtrl = 0x802A38F0, dol_sndFXCtrl14 = 0x802A3950, dol_sndFXKeyOff = 0x802A39B0, dol_sndFXStartEx = 0x802A39F0,
  dol_sndVolume = 0x802A3AC4, dol_sndSetAuxProcessingCallbacks = 0x802A3B24,
  dol_sndStreamARAMUpdate = 0x802A48B0, dol_sndStreamAllocEx = 0x802A4DCC, dol_sndStreamADPCMParameter = 0x802A52B0,
  dol_sndStreamMixParameter = 0x802A59AC, dol_sndStreamFrq = 0x802A5F10, dol_sndStreamActivate = 0x802A6C4C,
  dol_sndPushGroup = 0x802B1280, dol_sndInit = 0x802B6DCC, dol_sndSetHooks = 0x802BA6C0,
  dol_salCallback = 0x802BB460, dol_ReverbHI = 0x802BBA3C, dol_PrepareReverbHI = 0x802BBA98,
  dol_Chorus = 0x802BCAD8, dol_PrepareChorus = 0x802BCD94,
  dol_dspSlave = 0x804F9160, dol_salDspInitIsDone = 0x806D2090, dol_salDspIsDone = 0x806D20A0,
  dol_salAIBufferBase = 0x806D20A4, dol_salAIBufferIndex = 0x806D20A8, dol_rsmpTab12khz = 0x804FB040
};

static uint32_t console_alloc(uint32_t n) {
  uint32_t a = heap;
  heap += (n + 31) & ~31u;
  if (heap > FAR + FARSIZE) env_stop("out of memory", n, heap);
  return a | 0x80000000u;
}
static uint32_t mail[2];
static int mails;
static uint32_t stream_refill(uint32_t len) { return len; }
/* A request for the DMA to sound memory is done at once, its callback too. */
static int env_call(uint32_t* fn) {
  uint32_t* r = gk_r;
  switch (*fn) {
  case dol_malloc: r[3] = console_alloc(r[3]); return 1;
  case dol_free: return 1;
  case dol_refill: r[3] = stream_refill(r[4] + r[6]); return 1;
  case dol_memset: memset(at(r[3]), r[4], r[5]); return 1;
  case dol_memcpy: memcpy(at(r[3]), at(r[4]), r[5]); return 1;
  case dol_PPCSync: case dol_DCInvalidateRange: case dol_DCFlushRange: case dol_DCStoreRange:
  case dol_DCFlushRangeNoSync: case dol_DCStoreRangeNoSync: case dol_OSEnableInterrupts:
  case dol_OSInitThreadQueue: case dol_AIRegisterDMACallback: case dol_AIInitDMA: case dol_AIStartDMA:
  case dol_DSPInit: return 1;
  case dol_OSDisableInterrupts: r[3] = 1; return 1;
  case dol_OSRestoreInterrupts: w32(dol_salDspInitIsDone, 1); return 1; /* salInitDsp waits for it */
  case dol_OSGetTick: r[3] = 0; return 1;
  case dol_ARGetBaseAddress: r[3] = 0x4000; return 1;
  case dol_ARGetSize: r[3] = 0x1000000; return 1;
  case dol_DSPAddTask: return 1;
  case dol_DSPCheckMailToDSP: r[3] = 0; return 1;
  case dol_DSPSendMailToDSP: if (mails < 2) mail[mails++] = r[3]; return 1;
  case dol_ARQPostRequest: {
    /* request, owner, type (0 to sound memory), priority, source, target, length, callback */
    uint32_t to = r[8], from = r[7], n = r[9], back = r[10];
    if (r[5] == 0) memcpy(aram + (to & 0xFFFFFF), at(from), n); else memcpy(at(to), aram + (from & 0xFFFFFF), n);
    if (back) {
      /* run it inside the call: keep the processor's state */
      uint32_t kr[32], kcr = cr, klr = lr, kctr = ctr, kca = xer_ca;
      double kf[32][2];
      memcpy(kr, gk_r, sizeof kr), memcpy(kf, gk_f, sizeof kf);
      r[1] -= 256;
      gekko_call(back);
      memcpy(gk_r, kr, sizeof kr), memcpy(gk_f, kf, sizeof kf);
      cr = kcr, lr = klr, ctr = kctr, xer_ca = kca;
    }
    return 1;
  }
  }
  return 0;
}
static const GekkoEnv console_env = {.read = env_read, .write = env_write, .call = env_call, .stop = env_stop, .max_steps = 2000000000ul};
static uint32_t C(uint32_t fn, int n, ...) {
  va_list ap;
  va_start(ap, n);
  gk_r[1] = 0x817F0000;
  for (int i = 0; i < n && i < 8; i++) gk_r[3 + i] = va_arg(ap, uint32_t);
  for (int i = 8; i < n; i++) w32(gk_r[1] + 8 + 4 * (i - 8), va_arg(ap, uint32_t));
  va_end(ap);
  gekko_call(fn);
  return gk_r[3];
}
static const DspEnv dsp_env_base = {at, 0, 0xFFFFFF};
static DspEnv dsp_env;

static uint32_t load_far(const char* dir, const char* name, uint8_t** pc_copy) {
  char path[1024];
  snprintf(path, sizeof path, "%s/%s", dir, name);
  FILE* f = fopen(path, "rb");
  if (!f) { perror(path); exit(2); }
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  rewind(f);
  uint32_t a = console_alloc(n + 32);
  if (fread(at(a), 1, n, f) != (size_t)n) exit(2);
  fclose(f);
  *pc_copy = aligned_alloc(32, (n + 63) & ~31);
  memcpy(*pc_copy, at(a), n);
  return a;
}

/* ---- the library's side ---- */
typedef struct { void* (*malloc)(size_t); void (*free)(void*); } SND_HOOKS;
typedef struct { uint32_t mixRate, channels; } SND_PC_CONFIG;
int sndPCConfigure(const SND_PC_CONFIG*);
int sndPCRender(int16_t*, size_t);
void sndSetHooks(SND_HOOKS*);
int32_t sndInit(uint8_t, uint8_t, uint8_t, uint8_t, uint32_t, uint32_t);
int sndPushGroup(void*, uint16_t, void*, void*, void*);
/* port/gfx/sound_console.c; the __real_ one is the library's */
void __wrap_sndSetAuxProcessingCallbacks(uint8_t, void*, void*, uint8_t, uint32_t, void*, void*, uint8_t, uint32_t);
void __real_sndSetAuxProcessingCallbacks(uint8_t, void*, void*, uint8_t, uint32_t, void*, void*, uint8_t, uint32_t);
void sndVolume(uint8_t, uint16_t, uint8_t);
void sndAuxCallbackReverbHI(uint8_t, void*, void*);
void sndAuxCallbackChorus(uint8_t, void*, void*);
int sndAuxCallbackPrepareReverbHI(void*);
int sndAuxCallbackPrepareChorus(void*);
uint32_t sndFXStartEx(uint16_t, uint8_t, uint8_t, uint8_t);
int sndFXCtrl(uint32_t, uint8_t, uint8_t);
int sndFXCtrl14(uint32_t, uint8_t, uint16_t);
int sndFXKeyOff(uint32_t);
uint32_t sndStreamAllocEx(uint8_t, void*, uint32_t, uint32_t, uint8_t, uint8_t, uint8_t, uint8_t, uint8_t, uint8_t, uint32_t,
                          uint32_t (*)(void*, uint32_t, void*, uint32_t, uint32_t), uint32_t, void*);
void sndStreamADPCMParameter(uint32_t, void*);
void sndStreamARAMUpdate(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
void sndStreamMixParameter(uint32_t, uint8_t, uint8_t, uint8_t, uint8_t);
void sndStreamFrq(uint32_t, uint32_t);
int sndStreamActivate(uint32_t);
static uint32_t pc_refill(void* a, uint32_t n, void* b, uint32_t m, uint32_t u) { (void)a, (void)b, (void)u; return stream_refill(n + m); }

/* The work area in front of the settings (include/musyx/musyx.h) differs in
 * nothing: 32-bit pointers on both sides. */
#define REVERB_WORK 0x1C4
#define CHORUS_WORK 0x90
static uint32_t c_fx[64], p_fx[64];

int main(int argc, char** argv) {
  if (argc != 6) { fprintf(stderr, "usage: console_sound main.dol folder script console.raw pc.raw\n"); return 2; }
  far_mem = calloc(1, FARSIZE), aram = calloc(1, 0x1000000);
  if (gekko_load(argv[1])) { fprintf(stderr, "%s: no main.dol\n", argv[1]); return 2; }
  gk_env = &console_env;
  /* the bus: MusyX drops voices when its estimate of the DSP's time is over 1/400 s of it */
  w32(0x800000F8, getenv("DSP_ENDLESS") ? 1620000000u : 162000000u);
  dsp_env = dsp_env_base, dsp_env.aram = aram;
  /* The DSP's coefficient ROM is not on the disc, but the middle one of its
   * three tables, the one MusyX selects, is: the chorus has it as floats. */
  for (int i = 0; i < 512; i++) {
    int32_t c = (int32_t)lrintf(bits_f(r32(dol_rsmpTab12khz + 4 * i)) * 32768.0f);
    dsp_coef[0x200 + i] = c;
  }
  uint8_t *pool, *proj, *sdir, *samp;
  uint32_t cpool = load_far(argv[2], "sounddata.pool", &pool), cproj = load_far(argv[2], "sounddata.proj", &proj);
  uint32_t csdir = load_far(argv[2], "sounddata.sdir", &sdir), csamp = load_far(argv[2], "sounddata.samp", &samp);
  uint32_t t = console_alloc(4096);
  w32(t, dol_malloc), w32(t + 4, dol_free);
  C(dol_sndSetHooks, 1, t);
  static SND_HOOKS hooks = {malloc, free};
  sndSetHooks(&hooks);
  const SND_PC_CONFIG config = {32000, 2};
  sndPCConfigure(&config);
  uint32_t cr_ = C(dol_sndInit, 6, 64, 0, 64, 1, 0, 0xc00000), pr_ = sndInit(64, 0, 64, 1, 0, 0xc00000);
  if (cr_ || pr_) { fprintf(stderr, "sndInit: %x %x\n", cr_, pr_); return 3; }
  dsp_start(&dsp_env, at(dol_dspSlave), 0x1EC0, 0x10);
  static const int groups[22] = {19, 0, 1, 14, 13, 10, 9, 11, 18, 7, 12, 6, 8, 3, 2, 4, 5, 15, 16, 17, 20, 21};
  for (int i = 0; i < 22; i++) {
    int a = C(dol_sndPushGroup, 5, cproj, groups[i], csamp, csdir, cpool), b = sndPushGroup(proj, groups[i], samp, sdir, pool);
    if (!a || !b) fprintf(stderr, "group %d: %d %d\n", groups[i], a, b);
  }
  /* PrepareEffects of ClSound.cpp */
  uint32_t rev = console_alloc(0x400), cho = console_alloc(0x400);
  static uint32_t prev[0x100], pcho[0x100];
  static const float settings[6] = {0.9f, 0.5f, 5.0f, 0.6f, 0.1f, 0.0f};
  for (int i = 0; i < 6; i++) {
    w32(rev + REVERB_WORK + 4 + 4 * i, f_bits(settings[i]));
    memcpy((uint8_t*)prev + REVERB_WORK + 4 + 4 * i, &settings[i], 4);
  }
  static const uint32_t chorus[3] = {15, 0, 500};
  for (int i = 0; i < 3; i++) w32(cho + CHORUS_WORK + 4 * i, chorus[i]), pcho[CHORUS_WORK / 4 + i] = chorus[i];
  C(dol_PrepareReverbHI, 1, rev), C(dol_PrepareChorus, 1, cho);
  sndAuxCallbackPrepareReverbHI(prev), sndAuxCallbackPrepareChorus(pcho);
  C(dol_sndSetAuxProcessingCallbacks, 9, 0, dol_ReverbHI, rev, 255, 0, dol_Chorus, cho, 255, 0);
  (getenv("LIBRARY_ALONE") ? __real_sndSetAuxProcessingCallbacks : __wrap_sndSetAuxProcessingCallbacks)(0, sndAuxCallbackReverbHI, prev, 255, 0, sndAuxCallbackChorus, pcho, 255, 0);
  C(dol_sndVolume, 3, 127, 0, 255), sndVolume(127, 0, 255);

  FILE *in = fopen(argv[3], "r"), *co = fopen(argv[4], "wb"), *po = fopen(argv[5], "wb");
  if (!in || !co || !po) { perror("files"); return 2; }
  char line[2048], file[1024];
  unsigned a, b, c, d;
  while (fgets(line, sizeof line, in)) {
    if (sscanf(line, "fx %u %u %u %u", &a, &b, &c, &d) == 4) {
      c_fx[a] = C(dol_sndFXStartEx, 4, b, c, d, 0), p_fx[a] = sndFXStartEx(b, c, d, 0);
      if (c_fx[a] == ~0u || p_fx[a] == ~0u) printf("fx %u: console %x, pc %x\n", b, c_fx[a], p_fx[a]);
    } else if (sscanf(line, "ctrl %u %i %u", &a, (int*)&b, &c) == 3) {
      C(dol_sndFXCtrl, 3, c_fx[a], b, c), sndFXCtrl(p_fx[a], b, c);
    } else if (sscanf(line, "ctrl14 %u %i %u", &a, (int*)&b, &c) == 3) {
      C(dol_sndFXCtrl14, 3, c_fx[a], b, c), sndFXCtrl14(p_fx[a], b, c);
    } else if (sscanf(line, "off %u", &a) == 1) {
      C(dol_sndFXKeyOff, 1, c_fx[a]), sndFXKeyOff(p_fx[a]);
    } else if (sscanf(line, "stream %u %u %u %u %1023s", &a, &b, &c, &d, file) == 5) {
      uint32_t cb = console_alloc(4 * 0x35A0), table = console_alloc(32);
      uint8_t* pb = aligned_alloc(32, 4 * 0x35A0);
      int16_t ptable[16];
      FILE* f = fopen(file, "rb");
      if (!f || fread(at(table), 1, 32, f) != 32) { perror(file); return 2; }
      size_t got = fread(at(cb), 1, 4 * 0x35A0, f);
      (void)got;
      fclose(f);
      memcpy(pb, at(cb), 4 * 0x35A0);
      for (int i = 0; i < 16; i++) ptable[i] = env_read(table + 2 * i, 2);
      c_fx[a] = C(dol_sndStreamAllocEx, 14, 0xff, cb, 0x17760, 0xbb80, 0x7f, 0x40, 0x40, 0, 0, 0, 0x30001, dol_refill, 0, 0);
      p_fx[a] = sndStreamAllocEx(0xff, pb, 0x17760, 0xbb80, 0x7f, 0x40, 0x40, 0, 0, 0, 0x30001, pc_refill, 0, NULL);
      if (c_fx[a] == ~0u || p_fx[a] == ~0u) { printf("stream: console %x, pc %x\n", c_fx[a], p_fx[a]); continue; }
      C(dol_sndStreamMixParameter, 5, c_fx[a], c, d, 64, 0), sndStreamMixParameter(p_fx[a], c, d, 64, 0);
      C(dol_sndStreamFrq, 2, c_fx[a], b), sndStreamFrq(p_fx[a], b);
      C(dol_sndStreamADPCMParameter, 2, c_fx[a], table), sndStreamADPCMParameter(p_fx[a], ptable);
      C(dol_sndStreamARAMUpdate, 5, c_fx[a], 0, 0x17760, 0, 0), sndStreamARAMUpdate(p_fx[a], 0, 0x17760, 0, 0);
      int x = C(dol_sndStreamActivate, 1, c_fx[a]), y = sndStreamActivate(p_fx[a]);
      if (!x || !y) printf("stream start: console %d, pc %d\n", x, y);
    } else if (sscanf(line, "smix %u %u %u", &a, &b, &c) == 3) {
      C(dol_sndStreamMixParameter, 5, c_fx[a], b, c, 64, 0), sndStreamMixParameter(p_fx[a], b, c, 64, 0);
    } else if (sscanf(line, "sfrq %u %u", &a, &b) == 2) {
      C(dol_sndStreamFrq, 2, c_fx[a], b), sndStreamFrq(p_fx[a], b);
    } else if (sscanf(line, "run %u", &a) == 1) {
      while (a--) {
        int16_t out[320];
        mails = 0;
        w32(dol_salDspIsDone, 1);
        C(dol_salCallback, 0);
        if (mails != 2) { fprintf(stderr, "no command list\n"); return 3; }
        dsp_mail(mail[0]), dsp_mail(mail[1]);
        if (dsp_sent() != 0xDCD10002) { fprintf(stderr, "the DSP says %08x\n", dsp_sent()); return 3; }
        dsp_mail(0xCDD10003);
        uint8_t* dest = at(r32(dol_salAIBufferBase) + (env_read(dol_salAIBufferIndex, 1) + 2) % 4 * 0x280);
        /* the audio interface takes the right one first */
        for (int i = 0; i < 160; i++) {
          out[2 * i + 1] = dest[4 * i] << 8 | dest[4 * i + 1];
          out[2 * i] = dest[4 * i + 2] << 8 | dest[4 * i + 3];
        }
        fwrite(out, 4, 160, co);
        sndPCRender(out, 160);
        fwrite(out, 4, 160, po);
      }
    }
  }
  fclose(co), fclose(po);
  return 0;
}
