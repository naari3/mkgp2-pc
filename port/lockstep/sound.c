/* A stand-in for the sound library in the lockstep build, which has no sound:
 * voices that live and end, so that the game's sound code goes the ways it
 * goes in play (clSound::updateVoices starts, sets, restarts and ends them;
 * with the empty functions of the no-graphics build every voice lived for
 * ever, and every look at one stopped the comparison).
 *
 * The same calls with the same state give the same answers, so the console's
 * side gets them too, on a copy of the state (sound_console). How long an
 * effect lasts is made up: one start in four ends by itself after 40 frames,
 * the others after 1500, unless the game keys them off before.
 * What the calls were given is noted by gx_log.c and compared. */
#include <stdint.h>
#include <string.h>

#define VOICES 48 /* more than the game's own table */
uint32_t VIGetRetraceCount(void);
typedef struct { uint32_t next; struct { uint32_t id, end; } v[VOICES]; } Sounds;
static Sounds s_port, s_console;

static int find(const Sounds* s, uint32_t id) {
  for (int i = 0; i < VOICES; i++) if (s->v[i].id == id && id && (int32_t)(s->v[i].end - VIGetRetraceCount()) > 0) return i;
  return -1;
}
static uint32_t start(Sounds* s) {
  for (int i = 0; i < VOICES; i++) {
    if (s->v[i].id && find(s, s->v[i].id) >= 0) continue;
    s->v[i].id = ++s->next;
    s->v[i].end = VIGetRetraceCount() + (s->next % 4 == 0 ? 40 : 1500);
    return s->v[i].id;
  }
  return ~0u;
}
static uint32_t check(const Sounds* s, uint32_t id) { return find(s, id) >= 0 ? id : ~0u; }
static uint32_t key_off(Sounds* s, uint32_t id) {
  int i = find(s, id);
  if (i < 0) return 0;
  s->v[i].id = 0;
  return 1;
}

uint32_t mkgp2pc_own_sndFXStartEx(void) { return start(&s_port); }
uint32_t mkgp2pc_own_sndFXCheck(uint32_t id) { return check(&s_port, id); }
uint32_t mkgp2pc_own_sndFXKeyOff(uint32_t id) { return key_off(&s_port, id); }

/* The console's side, before the port's has run: begins with the port's state. */
void sound_console_begin(void) { s_console = s_port; }
int sound_console(const char* name, uint32_t* r3) {
  if (strncmp(name, "sndFX", 5) != 0 && strncmp(name, "sndStream", 9) != 0) return 0;
  if (strcmp(name, "sndFXStartEx") == 0) *r3 = start(&s_console);
  else if (strcmp(name, "sndFXCheck") == 0) *r3 = check(&s_console, *r3);
  else if (strcmp(name, "sndFXKeyOff") == 0) *r3 = key_off(&s_console, *r3);
  else if (strcmp(name, "sndFXCtrl") == 0 || strcmp(name, "sndFXCtrl14") == 0 || strcmp(name, "sndStreamMixParameter") == 0 ||
           strcmp(name, "sndStreamFrq") == 0 || strcmp(name, "sndStreamADPCMParameter") == 0 || strcmp(name, "sndStreamARAMUpdate") == 0 ||
           strcmp(name, "sndStreamActivate") == 0 || strcmp(name, "sndStreamDeactivate") == 0 || strcmp(name, "sndStreamFree") == 0) *r3 = 0;
  else return 0;
  return 1;
}
