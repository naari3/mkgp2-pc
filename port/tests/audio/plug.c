/* For port/tools/audio_plug.py: port/gfx/audio_musyx.c alone, with a tone in
 * place of the game's sound (level 1000 while it runs), for so many seconds.
 * For port/tools/device_check.py "now" follows: the device is there, or not,
 * from the start. */
#include <SDL3/SDL.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mkgp2pc/usage.h>

void mkgp2pc_audio_event(const SDL_Event* e);
void mkgp2pc_audio_frame(void);
int32_t __wrap_sndInit(uint8_t, uint8_t, uint8_t, uint8_t, uint32_t, uint32_t);

typedef struct SND_PC_CONFIG SND_PC_CONFIG;
static _Atomic unsigned s_rendered;
unsigned long sndPCConfigure(const SND_PC_CONFIG* c) { return (void)c, 1; }
unsigned long sndPCSetSynchronization(void (*enter)(void), void (*leave)(void)) { return (void)enter, (void)leave, 1; }
typedef struct SND_PC_RENDER_INFO {
  uint64_t outputFrames, renderedFrames, controlTicks;
  uint32_t mixRate, channels;
} SND_PC_RENDER_INFO;
SND_PC_RENDER_INFO sndPCGetRenderInfo(void) { return (SND_PC_RENDER_INFO){s_rendered, s_rendered, 0, 32000, 2}; }
unsigned long sndPCRender(int16_t* out, size_t frames) {
  for (size_t i = 0; i < frames; i++) {
    out[2 * i] = out[2 * i + 1] = (s_rendered + i) / 32 % 2 ? 1000 : -1000;
  }
  s_rendered += (unsigned)frames;
  return 1;
}
int32_t __real_sndInit(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint32_t e, uint32_t f) {
  return (void)a, (void)b, (void)c, (void)d, (void)e, (void)f, 0;
}
uint32_t __real_sndFXStartEx(uint16_t a, uint8_t b, uint8_t c, uint8_t d) { return (void)a, (void)b, (void)c, (void)d, 0; }
void (*mkgp2pc_sound_report_hook)(const char* what);
int OSDisableInterrupts(void) { return 1; }
int OSRestoreInterrupts(int level) { return level; }
void mkgp2pc_usage_audio(int frames) { (void)frames; }
/* the real-time trail (port/nogfx/os_min.c): nothing is kept here */
volatile uint64_t mkgp2pc_main_locks;
void (*mkgp2pc_trail_sound_hook)(uint32_t steps);
void mkgp2pc_trail_sound(uint64_t locks, uint32_t steps) { (void)locks, (void)steps; }
int mkgp2pc_trail_playing(void) { return 0; }
int mkgp2pc_trail_sound_over(void) { return 0; }

/* No device can be opened in the first 3 s (without "now"). (Not by a server without any
 * sink: SDL's PulseAudio driver of 3.2 ends the process there.) */
static bool s_now;
SDL_AudioStream* __real_SDL_OpenAudioDeviceStream(SDL_AudioDeviceID, const SDL_AudioSpec*, SDL_AudioStreamCallback, void*);
SDL_AudioStream* __wrap_SDL_OpenAudioDeviceStream(SDL_AudioDeviceID id, const SDL_AudioSpec* spec, SDL_AudioStreamCallback f, void* data) {
  if (!s_now && SDL_GetTicks() < 3000) {
    SDL_SetError("none yet");
    return NULL;
  }
  return __real_SDL_OpenAudioDeviceStream(id, spec, f, data);
}

int main(int argc, char** argv) {
  const Uint64 end = (Uint64)atoi(argc > 1 ? argv[1] : "10") * 1000;
  setvbuf(stdout, NULL, _IONBF, 0);
  setvbuf(stderr, NULL, _IONBF, 0);
  s_now = argc > 2 && strcmp(argv[2], "now") == 0;
  SDL_Init(SDL_INIT_EVENTS);
  __wrap_sndInit(0, 0, 0, 0, 0, 0);
  if (s_now) {
    int n = 0;
    SDL_free(SDL_GetAudioPlaybackDevices(&n));
    const char* driver = SDL_GetCurrentAudioDriver();
    printf("driver %s, %d playback devices\n", driver != NULL ? driver : "none", n);
  }
  unsigned said = 0;
  while (SDL_GetTicks() < end) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
      mkgp2pc_audio_event(&e);
    }
    mkgp2pc_audio_frame(); /* the game goes on */
    SDL_Delay(10);
    if (SDL_GetTicks() / 1000 != said) { /* a second's worth is 32000 */
      static unsigned before;
      const unsigned now = s_rendered;
      said = (unsigned)(SDL_GetTicks() / 1000);
      printf("pulled %u\n", now - before);
      before = now;
    }
  }
  printf("end\n");
  return 0;
}
