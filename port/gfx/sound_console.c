/*
 * Where the library's sound differs from the console's.
 *
 * port/extern/musyx is MusyX with a software mixer in place of the sound DSP.
 * Run side by side with main.dol and the DSP's own program
 * (port/tools/sound_check.py, docs/port/census.md section 99) it is the same
 * sound but for the three things put right here, where the game installs its
 * reverb and chorus (the link wraps sndSetAuxProcessingCallbacks,
 * port/tools/link_census.py).
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/*
 * 1. The filter for playing a sound at another speed. Every voice (effects,
 * engine, voices, music) is brought to 32 kHz with a filter of four samples.
 * On the console it is the "12 kHz" table of the sound DSP's coefficient ROM,
 * which MusyX selects for each voice (hwSetPolyPhaseFilter(v, 1)); it takes
 * the highs down. The library has a table of its own that lets more of them
 * through. The numbers are those of rsmpTab12khz in
 * src/musyx/runtime/chorus_fx.c, where the game's chorus has the same table;
 * its second half is the first one backwards.
 */
/* the library's table, a row a phase of 1/128 (hw_pc.c); 1.0 is 1 << 23 */
extern const int32_t* salPCRateCoefficients(uint32_t input, uint32_t output, uint32_t fraction);

static const int16_t s_half[64][4] = {
    {3195, 26287, 3329, -32}, {3064, 26281, 3467, -34}, {2936, 26270, 3608, -38}, {2811, 26253, 3751, -42},
    {2688, 26230, 3897, -46}, {2568, 26202, 4046, -50}, {2451, 26169, 4199, -54}, {2338, 26130, 4354, -58},
    {2227, 26085, 4512, -63}, {2120, 26035, 4673, -67}, {2015, 25980, 4837, -72}, {1912, 25919, 5004, -76},
    {1813, 25852, 5174, -81}, {1716, 25780, 5347, -87}, {1622, 25704, 5522, -92}, {1531, 25621, 5701, -98},
    {1442, 25533, 5882, -103}, {1357, 25440, 6066, -109}, {1274, 25342, 6253, -115}, {1193, 25239, 6442, -121},
    {1115, 25131, 6635, -127}, {1040, 25018, 6830, -133}, {967, 24899, 7027, -140}, {897, 24776, 7227, -146},
    {829, 24648, 7430, -153}, {764, 24516, 7635, -159}, {701, 24379, 7842, -166}, {641, 24237, 8052, -174},
    {583, 24091, 8264, -181}, {526, 23940, 8478, -187}, {472, 23785, 8695, -194}, {420, 23626, 8914, -202},
    {371, 23462, 9135, -209}, {324, 23295, 9358, -215}, {279, 23123, 9583, -222}, {236, 22948, 9809, -230},
    {194, 22769, 10038, -237}, {154, 22586, 10269, -243}, {117, 22399, 10501, -250}, {81, 22208, 10735, -258},
    {47, 22015, 10970, -265}, {15, 21818, 11206, -271}, {-16, 21618, 11444, -277}, {-44, 21415, 11684, -283},
    {-71, 21208, 11924, -290}, {-97, 20999, 12166, -296}, {-121, 20786, 12409, -302}, {-143, 20571, 12653, -306},
    {-163, 20354, 12898, -311}, {-183, 20134, 13143, -316}, {-201, 19911, 13389, -321}, {-218, 19686, 13635, -325},
    {-234, 19459, 13882, -328}, {-248, 19230, 14130, -332}, {-261, 18998, 14377, -335}, {-273, 18765, 14625, -337},
    {-284, 18531, 14873, -339}, {-294, 18295, 15121, -341}, {-302, 18057, 15369, -341}, {-310, 17817, 15617, -341},
    {-317, 17577, 15864, -340}, {-323, 17335, 16111, -340}, {-328, 17092, 16357, -338}, {-332, 16848, 16603, -336},
};

static void console_filter(void) {
  for (int phase = 0; phase < 128; phase++) {
    int32_t* row = (int32_t*)salPCRateCoefficients(0, 0, (uint32_t)phase << 9);
    for (int i = 0; i < 4; i++) row[i] = (phase < 64 ? s_half[phase][i] : s_half[127 - phase][3 - i]) * 256;
  }
}

/*
 * 2. The reverb's delay before it sets in. The game asks for 0.1 s, but the
 * console's HandleReverb (0x802BC168) keeps the position in the delay line at
 * the wrong address, so it stays at the start of the line and the delay is one
 * sample. The library's version in C does what was meant. A line of one sample
 * gives what the cabinet plays.
 */
typedef struct {
  uint8_t lines[0x1A4]; /* _SND_REVHI_WORK, include/musyx/musyx.h */
  int32_t pre_delay;    /* samples */
} ReverbHead;
_Static_assert(sizeof(void*) != 4 || offsetof(ReverbHead, pre_delay) == 0x1A4, "the reverb's work area");

/*
 * 3. The effects run on the console's main processor, and the DSP adds their
 * sound to the output a cycle of 5 ms later than the library does. Heard with
 * the sound itself this decides which frequencies the two take from each other.
 */
#define CYCLE 160
typedef struct {
  int32_t *channel[3]; /* left, right, surround */
} AuxBuffers;
typedef void (*AuxCallback)(uint8_t reason, void* info, void* user);
typedef struct {
  AuxCallback effect;
  void* user;
  int32_t held[3][CYCLE];
  uint32_t cycles;
} AuxBus;
static AuxBus s_bus[2];

/*
 * 4. Not a difference of the sound, but of its cost. When everything is quiet
 * the reverb's lines keep a tail that grows smaller each pass, and after some
 * seconds its numbers are so small that the x86 processor takes a slow path
 * for each (denormals): the reverb then costs about 80 times as much, for
 * as long as the silence lasts. The console's processor counts them as 0.
 * Every 32 cycles (0.16 s) the numbers below 2^-64 in the reverb's own lines
 * become 0. Such a number changes no sample (a line value decays from 2^-64 to
 * a denormal only over tens of seconds, and an int sample is far from it);
 * only the reverb's memory is touched, not the floating-point mode of the
 * game. Checked with port/tools/sound_check.py: the same samples.
 */
typedef struct {
  int32_t in, out, length; /* length in bytes */
  float* inputs;
  float last;
} ReverbLine;
typedef struct {
  ReverbLine allpass[9], comb[9];
  float coef[10], lowpass[3], level, damping;
  int32_t pre_delay;
  float crosstalk;
  float* pre_line[3];
} ReverbWork;
_Static_assert(sizeof(void*) != 4 || offsetof(ReverbWork, pre_delay) == offsetof(ReverbHead, pre_delay), "the reverb's work area");

static void to_zero(float* p, int32_t n) {
  for (int32_t i = 0; i < n; i++) {
    uint32_t bits;
    memcpy(&bits, &p[i], sizeof bits);
    if (((bits >> 23) & 0xFF) < 127 - 64) p[i] = 0.0f;
  }
}

static void reverb_tail(ReverbWork* w) {
  for (int i = 0; i < 9; i++) {
    ReverbLine* line[2] = {&w->allpass[i], &w->comb[i]};
    for (int j = 0; j < 2; j++) {
      if (line[j]->inputs != NULL) to_zero(line[j]->inputs, line[j]->length / (int32_t)sizeof(float));
      to_zero(&line[j]->last, 1);
    }
  }
  to_zero(w->lowpass, 3);
  for (int k = 0; k < 3; k++) {
    if (w->pre_line[k] != NULL) to_zero(w->pre_line[k], w->pre_delay);
  }
}

extern void sndAuxCallbackReverbHI(uint8_t reason, void* info, void* user);

static void cycle_later(uint8_t reason, void* info, void* user) {
  AuxBus* bus = (AuxBus*)user;
  bus->effect(reason, info, bus->user);
  if (reason != 0) return; /* 0: the buffers */
  if (bus->effect == (AuxCallback)sndAuxCallbackReverbHI && (++bus->cycles & 31) == 0) reverb_tail((ReverbWork*)bus->user);
  AuxBuffers* b = (AuxBuffers*)info;
  for (int c = 0; c < 3; c++) {
    int32_t now[CYCLE];
    memcpy(now, b->channel[c], sizeof now);
    memcpy(b->channel[c], bus->held[c], sizeof now);
    memcpy(bus->held[c], now, sizeof now);
  }
}

extern void __real_sndSetAuxProcessingCallbacks(uint8_t studio, AuxCallback a, void* user_a, uint8_t midi_a, uint32_t seq_a,
                                                AuxCallback b, void* user_b, uint8_t midi_b, uint32_t seq_b);
void __wrap_sndSetAuxProcessingCallbacks(uint8_t studio, AuxCallback a, void* user_a, uint8_t midi_a, uint32_t seq_a,
                                         AuxCallback b, void* user_b, uint8_t midi_b, uint32_t seq_b) {
  console_filter();
  if (a == sndAuxCallbackReverbHI && ((ReverbHead*)user_a)->pre_delay > 1) ((ReverbHead*)user_a)->pre_delay = 1;
  memset(s_bus, 0, sizeof s_bus);
  s_bus[0].effect = a, s_bus[0].user = user_a;
  s_bus[1].effect = b, s_bus[1].user = user_b;
  __real_sndSetAuxProcessingCallbacks(studio, a != NULL ? cycle_later : NULL, &s_bus[0], midi_a, seq_a,
                                      b != NULL ? cycle_later : NULL, &s_bus[1], midi_b, seq_b);
}
