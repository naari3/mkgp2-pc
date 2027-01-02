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
| **The display's mode changes** (size, rate), another monitor | The game runs on. It keeps its own 59.94 a second whatever the display does (`frame_limit`); the `pace: display` line in the log follows within 5 s. Another scale: SDL resizes the window's pixels, Aurora makes the surface anew (the same path as a resize) | the size on CI's Windows. Linux and under Wine (`display_check.py`): the screen made two monitors, a second added, the window moved onto it, the first and then both taken away, minimized, restored: it ran on through each. Not: another scaling, another rate, a real monitor unplugged |
| **Memory runs out**: the 4 GB of the 32-bit program, or the graphics card's | Graphics memory: Aurora's fatal message, the log says `display: the graphics card has no memory left`, the window says what to switch off. The program's own 4 GB: whatever then fails (a library's abort, a null pointer) is a crash; the report adds `crash: memory: N MB of the program's 4 GB free, the largest piece M MB` and, with less than 128 MB free or no piece of 64 MB, "nearly all taken, most likely why it ended", and the window says so and what to switch off (hires textures, anti-aliasing). The card and the records as last saved | Graphics memory: Direct3D 12 by software on CI's Windows (`gfxtest.py --only full`). The program's: Linux, `MKGP2PC_SPACE_TAKEN=2300` and `2700` (a `std::bad_alloc` and a shader compiler's own error, both named so) |
| **The crash report itself stands** (a part of it waits for ever: seen once for 10 minutes on CI's Windows with no graphics memory left) | A watch thread made at the start ends the program when a part of the report takes more than 30 s (`MKGP2PC_REPORT_PART_S`) or the whole more than 120 s: `crash: the report stood N s in "<part>"`, the folder keeps what was written before, and the first process is told the report is incomplete (it says so and keeps a copy of the log). The last part brings the backup memory up to date and waits for a card write still going on | Linux and under Wine, `MKGP2PC_REPORT_STAND=memory` (a test: that part stands); CI's Windows too (`gfxtest.py --only stand`) |
| **The computer sleeps**, or anything stops the whole program for a while | The pace starts afresh (`frame_limit`). The log says `standstill: nothing of the program ran for N s`, and the stall watch does not take it for one of the game's. The game's own clock leaves the sleep out, and the date it shows is the computer's again afterwards ([uptime.md](uptime.md)) | Linux, every thread stopped for 4 and 15 s again and again in the attract loop, and one of two linked copies for 15 s at the entry and in a race (`standstill_check.py`): each stop logged as a standstill, none as a hang, in neither copy. Not: real sleep, what a driver does on waking (a lost device: see above) |
| **The disc image cannot be read for a while** (a network drive, a stick pulled out) | The game waits and goes on when it can be read again ([disc_image.md](disc_image.md)); the stall watch does not count the wait | Linux, 15 s without answers on the way into a race (`standstill_check.py`) |
| **Windows keeps the game's thread**: the window held by its title bar (moved), by its edge (sized, with `MKGP2PC_RESIZABLE=1`), its system menu open | The game goes on: the event pump runs on a fiber of its own (`modal_start` in `video_aurora.c`). SDL's callback from inside Windows' loop starts a timer of the thread's own (10 ms), and from that timer the game's fiber runs its frames; its next pump goes back into the loop. (Not from SDL's callback itself: SDL holds the lock of its event watchers while it calls one.) The log says `window: held by Windows` once. Keys pressed while the window is held are Windows' (Esc ends the move), not the game's. No fiber (`MKGP2PC_MODAL_FIBER=0`, or Windows gives none; `MKGP2PC_MODAL_FIBER=fail` tries that): the log says so and the game stands while the window is held, as before, when after 3 s the other cabinets of a linked game cut the link. A crash, a stack overflow or a hang on either fiber, held or not, leaves its crash or hang folder and ends the game as any other (below) | Under Wine with its own move loop (an unmanaged window, `SC_MOVE` with the button held by xdotool): one of two linked copies in a race, 5 s held cut the link before; after, 5, 8, 10 s held, the link held. One copy alone held 75 s: 2,938 frames meanwhile. Held while: `quit` (ends, code 0), the port's menu opened and closed, the disc unreadable for 4 s and back, `crash` / `overflow` / `hang` on the game's fiber and `pumpcrash` / `pumpoverflow` / `pumphang` on the pump's (crash folder and code, hang folder). No fiber: runs, stands while held. CI on Windows: `gfxtest.py --only window` holds the button down on the title bar (SendInput) for 1.5 s, moves the window by the keyboard and opens its menu; where Windows' loop ran (GetGUIThreadInfo) no frame may take 700 ms. Under Wine (unmanaged window) it passes, and fails with `MKGP2PC_MODAL_FIBER=0` (a frame of 1.5 s) |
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
- `python3 port/tools/gfxtest.py --exe EXE --only window,lost,stand`: no disc image; in CI.
- `python3 port/tools/display_check.py --iso ISO [--exe port/tools/wine_gfx.sh]`:
  monitors added and taken away, the window moved, minimized and restored,
  while the game runs (Xvfb, openbox, xdotool, xrandr).
- `MKGP2PC_SPACE_TAKEN=<MB>` takes that much of the program's address space
  at the start; `MKGP2PC_REPORT_STAND=<part>` makes that part of a crash
  report stand (with `MKGP2PC_REPORT_PART_S=<s>`).
- `python3 port/tools/audio_plug.py --sdl ... --include ...`: head of the file.
- `vout` and `vin` in an input script pull the test controller out and put it
  back (`v2out`, `v2in` the second; controller.md, "Trying it without hardware").
- `python3 port/tools/standstill_check.py --iso ISO`: stops copies as a sleep does
  and takes the disc away, and fails on any `hang:` line. Long waits that end
  inside `VIWaitForRetrace` (pause, menu, shaders, hires pictures, a window being
  dragged) are not watched at all, so they cannot be taken for a hang.
- On a real PC, a driver restart: Win + Ctrl + Shift + B. That one usually
  leaves the device alone; updating or disabling the driver does not.
