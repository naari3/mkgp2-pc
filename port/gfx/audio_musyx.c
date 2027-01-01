/*
 * Sound output for the rendering executable.
 *
 * The game's MusyX calls (snd*) go to the PC target of the MusyX
 * decompilation (port/extern/musyx, CC0), built as a library without a
 * device layer; its renderer mixes in software what the DSP mixes on the
 * console and reads the game's sound data as it is on the disc. This file
 * is the device layer: an SDL audio stream that pulls from sndPCRender.
 *
 * The link wraps sndInit (port/tools/link_census.py), which is where the
 * game brings the sound system up.
 */
#include <SDL3/SDL.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mkgp2pc/usage.h>

/* include/musyx/pc.h of the library; `bool` is the game's 4-byte one there
 * (the library is built with it, docs/port/build.md) */
typedef struct SND_PC_CONFIG {
  uint32_t mixRate;
  uint32_t channels;
} SND_PC_CONFIG;
unsigned long sndPCConfigure(const SND_PC_CONFIG* config);
unsigned long sndPCSetSynchronization(void (*enter)(void), void (*leave)(void));
unsigned long sndPCRender(int16_t* output, size_t frames);

int OSDisableInterrupts(void);
int OSRestoreInterrupts(int);

#define MIX_RATE 32000
#define CHANNELS 2

/* MusyX's critical section is the game's "interrupts off": the game's own
 * stream callbacks run inside the renderer, on the audio thread. */
static _Thread_local int s_levels[32];
static _Thread_local int s_depth;
static void sync_enter(void) {
  int was = OSDisableInterrupts();
  if (s_depth < 32) {
    s_levels[s_depth] = was;
  }
  s_depth++;
}
static void sync_leave(void) {
  s_depth--;
  OSRestoreInterrupts(s_depth < 32 ? s_levels[s_depth] : 0);
}

/* include/musyx/pc.h: how far the renderer has got (the sound library's
 * state moves only in its 5 ms control steps, controlTicks) */
typedef struct SND_PC_RENDER_INFO {
  uint64_t outputFrames;
  uint64_t renderedFrames;
  uint64_t controlTicks;
  uint32_t mixRate;
  uint32_t channels;
} SND_PC_RENDER_INFO;
SND_PC_RENDER_INFO sndPCGetRenderInfo(void);

/* The real-time trail (port/nogfx/os_min.c, docs/port/crash_trail.md): the
 * steps of the sound library each render ran, and after how many of the
 * main thread's takings of the lock. The lock is held for the whole render,
 * as the renderer itself does. */
extern volatile uint64_t mkgp2pc_main_locks;
void mkgp2pc_trail_sound(uint64_t mainLocks, uint32_t steps);
int mkgp2pc_trail_playing(void);
int mkgp2pc_trail_sound_over(void);
extern void (*mkgp2pc_trail_sound_hook)(uint32_t steps);
static bool render_kept(int16_t* buffer, size_t frames) {
  const int level = OSDisableInterrupts();
  const uint64_t before = sndPCGetRenderInfo().controlTicks;
  const bool ok = sndPCRender(buffer, frames);
  mkgp2pc_trail_sound(mkgp2pc_main_locks, (uint32_t)((sndPCGetRenderInfo().controlTicks - before) / 5));
  OSRestoreInterrupts(level);
  return ok;
}
/* Playback: run `steps` steps now, on the main thread, which holds the lock.
 * A render runs a step when it starts on a new one: the rest of the current
 * step's frames and one frame more each time. Nothing is heard. */
static void trail_steps(uint32_t steps) {
  int16_t scratch[1024 * CHANNELS];
  for (uint32_t i = 0; i < steps; i++) {
    const SND_PC_RENDER_INFO info = sndPCGetRenderInfo();
    size_t frames = (size_t)(info.renderedFrames - info.outputFrames) + 1;
    while (frames > 0) {
      const size_t n = frames > 1024 ? 1024 : frames;
      sndPCRender(scratch, n);
      frames -= n;
    }
  }
}

static void SDLCALL audio_callback(void* userdata, SDL_AudioStream* stream, int additional, int total) {
  int16_t buffer[1024 * CHANNELS];
  (void)userdata, (void)total;
  while (additional > 0) {
    int frames = additional / (int)(CHANNELS * sizeof(int16_t));
    if (frames > 1024) {
      frames = 1024;
    }
    if (frames <= 0) {
      break;
    }
    if (!render_kept(buffer, (size_t)frames)) {
      memset(buffer, 0, (size_t)frames * CHANNELS * sizeof(int16_t));
    }
    SDL_PutAudioStreamData(stream, buffer, frames * (int)(CHANNELS * sizeof(int16_t)));
    mkgp2pc_usage_audio(frames);
    additional -= frames * (int)(CHANNELS * sizeof(int16_t));
  }
}

/*
 * MKGP2PC_AUDIO_DUMP=<file>: no device; every video frame renders exactly
 * one frame's worth of sound (32000 / 59.94 samples) into a raw file
 * (16-bit stereo, 32 kHz). The result has the game's own timing whatever
 * the speed of the machine, which a recording from a device does not when
 * the game runs slower than real time (software rendering).
 */
static FILE* s_dump;
static bool s_ready;
static SDL_AudioStream* s_stream;
static bool s_held;
static bool s_trailPlay; /* MKGP2PC_TRAIL_FILE: the sound steps come from the trail */

/*
 * While the game stands still (the P pause, the port's menu) no frame of it
 * runs, so nothing refills the music's ring of four buffers
 * (clStream::updateAll) and nothing ends a sound. A device that kept pulling
 * would play the last 2.2 s of the music again and again and hold every
 * engine and effect voice on. The device is stopped instead, and the sound
 * goes on where it stopped when the game does.
 */
void mkgp2pc_audio_hold(bool hold) {
  if (hold == s_held) {
    return;
  }
  s_held = hold;
  if (s_stream != NULL) {
    if (hold) {
      SDL_PauseAudioStreamDevice(s_stream);
    } else {
      SDL_ResumeAudioStreamDevice(s_stream);
    }
  }
}

void mkgp2pc_audio_frame(void) {
  static double owed;
  int16_t buffer[1024 * CHANNELS];
  if (s_trailPlay && s_ready && !s_held && mkgp2pc_trail_sound_over()) {
    /* past the recorded run's end: a frame's worth a frame, unheard */
    owed += MIX_RATE * 1001.0 / 60000.0;
    for (; owed >= 1.0; owed -= owed > 1024.0 ? 1024 : (int)owed) {
      render_kept(buffer, owed > 1024.0 ? 1024 : (size_t)owed);
    }
    return;
  }
  if (s_dump == NULL || !s_ready || s_held) {
    return;
  }
  owed += MIX_RATE * 1001.0 / 60000.0;
  while (owed >= 1.0) {
    int frames = owed > 1024.0 ? 1024 : (int)owed;
    if (!sndPCRender(buffer, (size_t)frames)) {
      memset(buffer, 0, (size_t)frames * CHANNELS * sizeof(int16_t));
    }
    fwrite(buffer, CHANNELS * sizeof(int16_t), (size_t)frames, s_dump);
    owed -= frames;
  }
}

/*
 * Which device: the system's default one, also when it changes. SDL moves the
 * stream over by itself when another device becomes the default or the one in
 * use goes away; without any it goes on pulling in time, unheard, so the
 * music and the voices go on, and plays on the next one that comes. Only a
 * start without any device is left to do here (mkgp2pc_audio_event).
 */
static bool s_wanted;
static bool open_device(void) {
  const SDL_AudioSpec spec = {SDL_AUDIO_S16, CHANNELS, MIX_RATE};
  s_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, audio_callback, NULL);
  if (s_stream == NULL) {
    return false;
  }
  if (!s_held) {
    SDL_ResumeAudioStreamDevice(s_stream);
  }
  fprintf(stderr, "audio: %d Hz, %d channels\n", MIX_RATE, CHANNELS);
  return true;
}
/* Devices coming and going: into the log, and the first one there is. */
void mkgp2pc_audio_event(const SDL_Event* e) {
  if (e->type == SDL_EVENT_AUDIO_DEVICE_ADDED && !e->adevice.recording) {
    if (s_wanted && s_stream == NULL && open_device()) {
      fprintf(stderr, "audio: there is a playback device now\n");
    } else if (s_stream != NULL) {
      const char* name = SDL_GetAudioDeviceName(e->adevice.which);
      fprintf(stderr, "audio: device added: %s\n", name != NULL ? name : "?");
    }
  } else if (e->type == SDL_EVENT_AUDIO_DEVICE_REMOVED && !e->adevice.recording && s_stream != NULL) {
    int left = 0;
    SDL_free(SDL_GetAudioPlaybackDevices(&left));
    fprintf(stderr, "audio: device removed, %d left\n", left);
  }
}

int32_t __real_sndInit(uint8_t voices, uint8_t music, uint8_t sfx, uint8_t studios, uint32_t flags, uint32_t aramSize);
int32_t __wrap_sndInit(uint8_t voices, uint8_t music, uint8_t sfx, uint8_t studios, uint32_t flags, uint32_t aramSize) {
  const SND_PC_CONFIG config = {MIX_RATE, CHANNELS};
  sndPCConfigure(&config);
  sndPCSetSynchronization(sync_enter, sync_leave);
  int32_t result = __real_sndInit(voices, music, sfx, studios, flags, aramSize);
  if (result != 0 || s_stream != NULL || s_ready) {
    return result;
  }
  if (mkgp2pc_trail_playing()) {
    /* a playback of a recorded run: the sound library moves on where it did
     * in that run (os_thread.c calls trail_steps), no device */
    s_trailPlay = s_ready = true;
    mkgp2pc_trail_sound_hook = trail_steps;
    fprintf(stderr, "audio: the sound steps come from the trail; nothing is heard\n");
    return result;
  }
  const char* dump = getenv("MKGP2PC_AUDIO_DUMP");
  if (dump != NULL && dump[0] != 0) {
    s_dump = fopen(dump, "wb");
    s_ready = s_dump != NULL;
    fprintf(stderr, "audio: frame-locked dump to %s%s\n", dump, s_ready ? "" : " failed");
    return result;
  }
  if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
    fprintf(stderr, "audio: no audio subsystem (%s); the game runs silent\n", SDL_GetError());
    return result;
  }
  s_wanted = true;
  if (!open_device()) {
    fprintf(stderr, "audio: no playback device (%s); the game runs silent until there is one\n", SDL_GetError());
  }
  return result;
}
