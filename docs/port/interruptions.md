# What Windows does while the game runs

The display driver restarts, the computer sleeps, the headphones come off:
none of that happens on a cabinet, and the game has nothing for it. This page
says what the port does, and where that was tried. The aim: the play goes on;
where that cannot be, the card and the records are safe and the player is
told why the game ended.

| what happens | what the port does | tried |
|---|---|---|
| **The graphics device is lost**: driver restarted or updated, the card did not answer for 2 s, the card removed | Everything drawn with is gone with the device and Aurora cannot make it anew, so the game ends. `gfx.log` says `display: the graphics device is lost`, a crash folder is written, the backup memory (records, test menu settings) is brought up to date. The first process then says so in a window and offers to start again. The race is gone; the card is as the game last wrote it. | Direct3D 12 by software on CI's Windows with the device really removed (`gfxtest.py --only lost`); Linux; under Wine with the window and the second start |
| The window's surface alone is lost or out of date | Aurora makes a new one | by reading |
| **Minimized, restored, hidden, moved off the screen, covered** | The game runs on, as a cabinet would; its sound too | Under Wine, one of two linked copies in a race minimized for 5 s and another window in front for 5 s: it ran on, the link held. CI's Windows, Direct3D 12 (`gfxtest.py --only window`): 30 frames in each state, then the usual pictures. The game itself minimized for 16 s under Wine: it ran on, nothing was taken for a hang |
| **The display's mode changes** (size, rate), another monitor | The game runs on. It keeps its own 59.94 a second whatever the display does (`frame_limit`); the `pace: display` line in the log follows within 5 s | the size on CI's Windows. Not: a second monitor, another scaling, another rate |
| **The computer sleeps**, or anything stops the whole program for a while | The pace starts afresh (`frame_limit`). The log says `standstill: nothing of the program ran for N s`, and the stall watch does not take it for one of the game's. The game's own clock leaves the sleep out, and the date it shows is the computer's again afterwards ([uptime.md](uptime.md)) | Linux, every thread stopped for 4 and 15 s again and again in the attract loop, and one of two linked copies for 15 s at the entry and in a race (`standstill_check.py`): each stop logged as a standstill, none as a hang, in neither copy. Not: real sleep, what a driver does on waking (a lost device: see above) |
| **The disc image cannot be read for a while** (a network drive, a stick pulled out) | The game waits and goes on when it can be read again ([disc_image.md](disc_image.md)); the stall watch does not count the wait | Linux, 15 s without answers on the way into a race (`standstill_check.py`) |
| **Windows keeps the game's thread**: the window held by its title bar (moved), by its edge (sized, with `MKGP2PC_RESIZABLE=1`), its system menu open | The game goes on: the event pump runs on a fiber of its own, and from inside Windows' loop (SDL calls back every 10 ms) the game's fiber runs its frames (`modal_start` in `video_aurora.c`; `MKGP2PC_MODAL_FIBER=0` leaves it as it was). The log says `window: held by Windows` once. Before, the game stood for as long as the mouse button was held, and after 3 s the other cabinets of a linked game cut the link | Under Wine with its own move loop (an unmanaged window, `SC_MOVE` with the button held by xdotool), one of two linked copies in a race: 5 s held cut the link before (the game stood); after, 5, 8 and 10 s held, the game ran on at its pace and the link held. Not: a real drag on Windows |
| A driver busy, a disk spinning up (the game's thread kept elsewhere) | The picture stands. The sound plays on for 1.5 s, then it is silent until the game goes on, because nobody refills the music ([sound_delay.md](sound_delay.md)). In a linked game the others cut the link after 3 s (the game's own limit) | Linux, the thread put to sleep for 4 s by script |
| The screen is locked | The program runs on, unseen. Pressed keys are let go when the window loses the focus (SDL) | not tried |
| F8 (hires pictures on or off), F9 (dump) in a linked race | The game goes on: F8 on stands one frame while the folder's list is read (0.2 s under Wine with 5,302 pictures), F9 not noticeably | Under Wine, one of two linked copies in a race: F8 three times, F9 once, the link held |
| The screen saver, sleep for lack of input | Switched off while the game runs (Aurora: `SDL_DisableScreenSaver`): a controller does not count as input for Windows | by reading |
| **The playback device changes or goes away** | SDL plays on the system's default device and follows it. Without any it goes on asking for sound in time, so the music goes on unheard, and plays on the next one | PulseAudio with made-up devices (`audio_plug.py`). Not: WASAPI |
| No playback device at the start | The game runs silent and plays as soon as there is one (before: silent to the end) | the same |
| **The controller is pulled out**, its battery runs down | What was pressed is let go; another controller stands in if there is one that no other copy of the game uses. The first is taken again when it comes back, in whatever order Windows lists it then (before: the stand-in stayed) | SDL's test controllers (`port/tests/pad/plug.c`). Not: the check for another copy, real controllers |

## The window at the end

`port/platform/runtime/reset.c`: the first process outlives the game's. When
the game ended without wanting to, it asks "もう一度起動しますか？" with
the reason, for a lost device and for any other crash. Only with
`MKGP2PC_END_WINDOW=1`, which the launcher sets: tests and runs from a
console must not wait for an answer.

## Trying it

- `MKGP2PC_LOSE_DEVICE=<retrace>` takes the graphics device away
  (`port/gfx/dawn_lose.cpp`; with Direct3D 12 by `ID3D12Device5::RemoveDevice`,
  which leaves what a driver restart leaves).
- `python3 port/tools/gfxtest.py --exe EXE --only window,lost`: no disc image; in CI.
- `python3 port/tools/audio_plug.py --sdl ... --include ...`: head of the file.
- `vout` and `vin` in an input script pull the test controller out and put it
  back (`v2out`, `v2in` the second; controller.md, "Trying it without hardware").
- `python3 port/tools/standstill_check.py --iso ISO`: stops copies as a sleep does
  and takes the disc away, and fails on any `hang:` line. Long waits that end
  inside `VIWaitForRetrace` (pause, menu, shaders, hires pictures, a window being
  dragged) are not watched at all, so they cannot be taken for a hang.
- On a real PC, a driver restart: Win + Ctrl + Shift + B. That one usually
  leaves the device alone; updating or disabling the driver does not.
