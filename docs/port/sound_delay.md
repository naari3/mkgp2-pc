# How late the sound is, and where it breaks off

Measured 2027-01-01 with `port/tools/sound_delay.py` on Linux (PulseAudio
without a device) and with the Windows program under Wine (WASAPI on the same
server), at normal speed, drawn by the processor. Nothing here was measured on
a real Windows PC; what it needs to tell us is in its `gfx.log` ("The log").

## The delay

The cabinet's is calculated from MusyX's `hw_dolphin.c` and `hardware.c`, not
measured. The sound runs in steps of 5 ms (160 samples at 32 kHz). At each
step's interrupt MusyX mixes the voices it has, and only then starts what the
game asked for, so a sound waits for the next interrupt (0 to 5 ms) and one
step more. The mix goes into the buffer two after the one just set up
(`salAiGetDest`), with one playing: it is heard 15 ms later.

| from the game's call of `sndFXStartEx` | cabinet (calculated) | PC |
|---|---|---|
| until its first sample is mixed and handed over | 5 to 10 ms, 7.5 on average | 7 to 14 ms on average per part of a play, longest 18.6 (measured; the same order of mixing and starting, plus the wait for the device to ask) |
| in the buffers after that | 15 ms | 10 to 20 ms with WASAPI's usual period of 10 ms: one piece plays, one waits (from SDL's code; Wine gave 441 frames at 44.1 kHz). PulseAudio as SDL opens it: 17 ms |
| together | 20 to 25 ms | about 20 to 35 ms, plus what Windows' mixer and the device itself add |

The picture: on the cabinet a frame's picture is shown from the next retrace,
16.7 ms after the frame began, and is in the middle of the screen 8 ms later,
about when the sound of the same frame is heard. Here the picture is shown at
the first refresh after it is drawn (census.md section 85), one refresh later
when the desktop composes the window. Both come out within about a frame of
the cabinet, so the delay was left as it is. A shorter device period (SDL's
`SDL_AUDIO_DEVICE_SAMPLE_FRAMES`) would take some milliseconds off and leave
less to play when the computer is busy. Bluetooth headphones add 100 ms and
more of their own, which no program sees.

## Where it broke off

Recorded at the device and searched for silence that begins or ends at once:

| | Linux | Windows program under Wine |
|---|---|---|
| attract, race, full speed (F10), back from it | none | none |
| menus and a race's loading | 3 holes of 6 to 35 ms: the processor was busy (no wait for the game) | none |
| P pause, the port's menu, 3 times each | silent while it stands still, goes on from there | the same |

About 0.65 s of silence before the race's music is the game's own (it is in
the frame-locked dump as well).

Two causes were found and repaired:

- **A slow disc image** (a disk that has to seek, a network folder, a stick).
  `clStream::updateAll` reads the music with the interrupts off. On the
  console the reading thread sleeps and the interrupts run meanwhile; here the
  lock stayed taken and the sound's thread waited for the disc. Now
  `DVDReadPrio` gives the lock back while it reads
  (`mkgp2pc_interrupts_open`). With every read made 60 ms longer
  (`MKGP2PC_DISC_SLOW=60`), 8 s of a race had 16 holes of 29 to 52 ms before
  and none after; the longest wait for the lock went from 108 to 6 ms. By
  reading: the window for a disc that cannot be read stops the sound device,
  which would have waited for that same lock forever.
- **The game's thread kept from outside for longer than 1.6 s** (the window
  held by its title bar, a driver busy, a long read): nobody refills the
  music's ring of four buffers, and the last 2.2 s came again and again. Now
  nothing is rendered from 1.5 s on until the game goes on. `stand=4000` in a
  script does it on purpose: before, the recording repeated itself 2.18 s
  apart; after, silence. By Windows' rules a window being dragged keeps the
  thread; that was not tried itself.

## The log

- `audio: device: wasapi, NAME, 48000 Hz, 2 channels, 480 frames (10.0 ms) at a time`:
  at the start and when the sound moves to another device.
- `audio: race: N fills, longest time between two X ms, L too late (K by the
  game's lock); longest wait for the lock ..., longest mixing ...; E effects
  handed over after A ms (longest B ms)`: after each race, and `outside races`
  at each return to the title, like the `pace:` lines.
- `audio: gap: ...`: one fill that came later than the device holds sound (two
  pieces; one with PulseAudio), 10 lines at most between two reports. One or
  two milliseconds over is usually not heard (under Wine none of them left a
  hole).
- `audio: the game goes on after X s; silent since 1.5 s into it`.

## Trying it

    python3 port/tools/sound_delay.py --iso ISO --pulse                            # Linux, 3 min
    python3 port/tools/sound_delay.py --iso ISO --pulse --exe port/tools/wine_gfx.sh
    python3 port/tools/sound_delay.py --iso ISO --pulse --disc-slow 60             # 6 min
    python3 port/tools/sound_delay.py --iso ISO --dump                             # the game's own silences

Packages: pulseaudio, pulseaudio-utils, libpulse0:i386, xdotool; for `--pulse`
the Linux program has to be built with libpulse-dev:i386 installed (SDL leaves
PulseAudio out otherwise). `sound <name>` on the control port writes the report
line at any time ([control.md](control.md)).
