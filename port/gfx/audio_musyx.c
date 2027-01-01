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

/*
 * How late the sound is and whether it breaks off, for the log
 * (docs/port/sound_delay.md). The device asks for sound piece by piece; a
 * sound the game starts is in the first 5 ms step that begins after the next
 * one (MusyX mixes a step before it runs the step's events, as on the
 * console), and that step has to wait for the device to ask.
 *
 *   wait   from the game's call of sndFXStartEx to the moment its first
 *          sample is handed over, without what the device still holds
 *   gap    time between the ends of two fills; longer than two pieces means
 *          that the device had nothing left to play (WASAPI holds at most
 *          two, one that plays and one that waits; PulseAudio as SDL opens
 *          it holds one)
 */
#define MARKS 32
typedef struct SoundMark {
  uint64_t frame; /* of the renderer's output: where the sound begins */
  Uint64 at;
} SoundMark;
typedef struct SoundTimes {
  unsigned fills, late, lateLock;
  Uint64 gapMax, lockMax, mixMax;
  unsigned sounds;
  double waitSum, waitMax;
} SoundTimes;
/* Both threads touch the marks and the times. Not the game's lock: the trail
 * counts the main thread's takings of it, and a playback has no device. */
static SDL_SpinLock s_note;
static SoundMark s_marks[MARKS];
static unsigned s_marksIn, s_marksOut;
static SoundTimes s_times;
static Uint64 s_lastFill; /* 0: nothing to compare the next fill with */
static int s_pieceFrames; /* what the device takes at a time, and its rate */
static int s_deviceRate;
static int s_pieces = 2;
static unsigned s_gapsSaid;

static double ms(Uint64 ns) { return (double)ns / 1e6; }

uint32_t __real_sndFXStartEx(uint16_t fid, uint8_t vol, uint8_t pan, uint8_t studio);
uint32_t __wrap_sndFXStartEx(uint16_t fid, uint8_t vol, uint8_t pan, uint8_t studio) {
  const int level = OSDisableInterrupts();
  const uint32_t voice = __real_sndFXStartEx(fid, vol, pan, studio);
  const uint64_t frame = sndPCGetRenderInfo().renderedFrames + MIX_RATE / 200;
  SDL_LockSpinlock(&s_note);
  if (voice != 0xFFFFFFFFu && s_lastFill != 0 && s_marksIn - s_marksOut < MARKS) {
    s_marks[s_marksIn++ % MARKS] = (SoundMark){frame, SDL_GetTicksNS()};
  }
  SDL_UnlockSpinlock(&s_note);
  OSRestoreInterrupts(level);
  return voice;
}

/* The sounds that begin in the frames just rendered; `first` is the first of
 * those frames. */
static void marks_met(uint64_t first, uint64_t end, Uint64 now) {
  while (s_marksOut != s_marksIn) {
    const SoundMark* m = &s_marks[s_marksOut % MARKS];
    if (m->frame >= end) {
      return;
    }
    const double wait = ms(now - m->at) + (m->frame > first ? (double)(m->frame - first) * 1000.0 / MIX_RATE : 0.0);
    s_times.sounds++;
    s_times.waitSum += wait;
    if (wait > s_times.waitMax) {
      s_times.waitMax = wait;
    }
    s_marksOut++;
  }
}

/* One line for the time since the last one: each race and each return to the
 * title (video_aurora.c). */
void mkgp2pc_audio_report(const char* what) {
  SDL_LockSpinlock(&s_note);
  const SoundTimes t = s_times;
  memset(&s_times, 0, sizeof(s_times));
  s_gapsSaid = 0;
  SDL_UnlockSpinlock(&s_note);
  if (t.fills == 0) {
    return;
  }
  fprintf(stderr,
          "audio: %s: %u fills, longest time between two %.1f ms, %u too late (%u by the game's lock); "
          "longest wait for the lock %.1f ms, longest mixing %.1f ms; %u effects handed over after %.1f ms (longest %.1f ms)\n",
          what, t.fills, ms(t.gapMax), t.late, t.lateLock, ms(t.lockMax), ms(t.mixMax), t.sounds,
          t.sounds != 0 ? t.waitSum / t.sounds : 0.0, t.waitMax);
}

/*
 * The game stands still without anyone having said so: Windows keeps the
 * thread while the window is dragged by its title, a driver compiles, a disk
 * spins up. The music's ring holds four buffers of 0.54 s and is refilled by
 * the game's frames (clStream::updateAll), so after 1.6 s at the earliest
 * the oldest sound would come again. Nothing is rendered from shortly before
 * that until the game goes on, as in the pause above. "Goes on" is a frame
 * or a taking of the game's lock: a wait for the sound itself asks for its
 * state and so never stops what it waits for.
 */
#define STANDS_NS 1500000000ull
static _Atomic unsigned s_gameFrames;
static bool game_stands(Uint64 now) { /* the audio thread's only */
  static uint64_t locks;
  static unsigned frames;
  static Uint64 moved;
  static bool stands;
  const unsigned f = s_gameFrames;
  const uint64_t l = mkgp2pc_main_locks;
  if (f != frames || l != locks || moved == 0) {
    if (stands) {
      fprintf(stderr, "audio: the game goes on after %.1f s; silent since 1.5 s into it\n", ms(now - moved) / 1000.0);
    }
    frames = f;
    locks = l;
    moved = now;
    stands = false;
  } else if (now - moved > STANDS_NS) {
    stands = true;
  }
  return stands;
}

extern void (*mkgp2pc_sound_report_hook)(const char* what); /* control.c: "sound" */

static void SDLCALL audio_callback(void* userdata, SDL_AudioStream* stream, int additional, int total) {
  int16_t buffer[1024 * CHANNELS];
  (void)userdata, (void)total;
  if (additional <= 0) {
    return;
  }
  const Uint64 asked = SDL_GetTicksNS();
  Uint64 locked = 0, mixed = 0;
  const bool silent = game_stands(asked);
  while (additional > 0) {
    int frames = additional / (int)(CHANNELS * sizeof(int16_t));
    if (frames > 1024) {
      frames = 1024;
    }
    if (frames <= 0) {
      break;
    }
    if (silent) {
      memset(buffer, 0, (size_t)frames * CHANNELS * sizeof(int16_t));
      SDL_PutAudioStreamData(stream, buffer, frames * (int)(CHANNELS * sizeof(int16_t)));
      additional -= frames * (int)(CHANNELS * sizeof(int16_t));
      continue;
    }
    const Uint64 before = SDL_GetTicksNS();
    const int level = OSDisableInterrupts();
    const Uint64 in = SDL_GetTicksNS();
    const uint64_t first = sndPCGetRenderInfo().outputFrames;
    if (!render_kept(buffer, (size_t)frames)) {
      memset(buffer, 0, (size_t)frames * CHANNELS * sizeof(int16_t));
    }
    SDL_LockSpinlock(&s_note);
    marks_met(first, first + (uint64_t)frames, in);
    SDL_UnlockSpinlock(&s_note);
    OSRestoreInterrupts(level);
    locked += in - before;
    mixed += SDL_GetTicksNS() - in;
    SDL_PutAudioStreamData(stream, buffer, frames * (int)(CHANNELS * sizeof(int16_t)));
    mkgp2pc_usage_audio(frames);
    additional -= frames * (int)(CHANNELS * sizeof(int16_t));
  }
  const Uint64 done = SDL_GetTicksNS();
  SDL_LockSpinlock(&s_note);
  const Uint64 gap = s_lastFill != 0 ? done - s_lastFill : 0;
  const Uint64 held = s_deviceRate > 0 ? (Uint64)s_pieces * (Uint64)s_pieceFrames * 1000000000ull / (Uint64)s_deviceRate : 0;
  const bool late = held != 0 && gap > held;
  s_lastFill = done;
  s_times.fills++;
  if (gap > s_times.gapMax) s_times.gapMax = gap;
  if (locked > s_times.lockMax) s_times.lockMax = locked;
  if (mixed > s_times.mixMax) s_times.mixMax = mixed;
  bool say = false;
  if (late) {
    s_times.late++;
    s_times.lateLock += locked > gap / 2;
    say = s_gapsSaid++ < 10;
  }
  SDL_UnlockSpinlock(&s_note);
  if (say) {
    fprintf(stderr, "audio: gap: %.1f ms between two fills, the device holds %.1f ms; the game's lock %.1f ms, mixing %.1f ms, asked %.1f ms after the last\n",
            ms(gap), ms(held), ms(locked), ms(mixed), ms(gap - (done - asked)));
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
    SDL_LockSpinlock(&s_note);
    s_lastFill = 0; /* the stop is no gap, and what was started before it waits through it */
    s_marksOut = s_marksIn;
    SDL_UnlockSpinlock(&s_note);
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
  s_gameFrames++;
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
/* What the stream plays on now, into the log when it changed. */
static void device_note(void) {
  static char last[200];
  char text[200];
  SDL_AudioSpec spec = {0};
  int frames = 0;
  const SDL_AudioDeviceID id = SDL_GetAudioStreamDevice(s_stream);
  if (!SDL_GetAudioDeviceFormat(id, &spec, &frames) || spec.freq <= 0) {
    return;
  }
  SDL_LockSpinlock(&s_note);
  s_pieceFrames = frames;
  s_deviceRate = spec.freq;
  s_pieces = strcmp(SDL_GetCurrentAudioDriver(), "pulseaudio") == 0 ? 1 : 2;
  SDL_UnlockSpinlock(&s_note);
  const char* name = SDL_GetAudioDeviceName(id);
  snprintf(text, sizeof(text), "%s, %s, %d Hz, %d channels, %d frames (%.1f ms) at a time", SDL_GetCurrentAudioDriver(),
           name != NULL ? name : "?", spec.freq, spec.channels, frames, frames * 1000.0 / spec.freq);
  if (strcmp(text, last) != 0) {
    memcpy(last, text, sizeof(last));
    fprintf(stderr, "audio: device: %s\n", text);
  }
}
static bool open_device(void) {
  const SDL_AudioSpec spec = {SDL_AUDIO_S16, CHANNELS, MIX_RATE};
  s_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, audio_callback, NULL);
  if (s_stream == NULL) {
    return false;
  }
  device_note();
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
  } else if (e->type == SDL_EVENT_AUDIO_DEVICE_FORMAT_CHANGED && !e->adevice.recording && s_stream != NULL) {
    device_note(); /* also when SDL moved the stream to another device */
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
  mkgp2pc_sound_report_hook = mkgp2pc_audio_report;
  if (!open_device()) {
    fprintf(stderr, "audio: no playback device (%s); the game runs silent until there is one\n", SDL_GetError());
  }
  return result;
}
