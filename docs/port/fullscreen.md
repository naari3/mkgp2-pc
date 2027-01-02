# Full screen

Full screen without a frame, off unless the player asks for it:

- **Alt+Enter** in the game switches it on and off, in any screen, with the
  Esc menu open and while paused (P). The Enter of it goes nowhere else:
  not to the item button (Enter by default, `KEYS.txt`), not to the menu's
  "decide". Alt alone is no key of the game's, and keys set for actions
  (`MKGP2PC_KEYS`) stay as they are.
- **The settings program**: 表示, 全画面 (Alt+Enter), beside 窓の大きさ.
  It sets `MKGP2PC_FULLSCREEN=1`: full screen from the first frame.
- **The Esc menu**: 設定 > グラフィック, 全画面 Alt+Enter, at once.
- **Script and control port**: `fullscreen` (as Alt+Enter), `fullscreen=1`,
  `fullscreen=0`; `fullscreen=report` only counts (below).

Alt+Enter and the menu's row write `fullscreen=` into the settings file
(`mkgp2-pc.ini`, only when the game was started by the settings program),
so the next start is in the same state; the settings program shows the box
as the game left it when the game ends.

## What it does

The window covers the screen it is on, with no frame, and the screen's mode
is not changed: SDL's "desktop" full screen, not Direct3D's exclusive mode
(Dawn turns DXGI's own Alt+Enter off, `MakeWindowAssociation` with
`DXGI_MWA_NO_ALT_ENTER`). Other windows, the taskbar and message boxes come
up over it as over any window.

The game's picture stays the window's: before the window grows, the frame
buffer is held at the height it has in the window
(`VISetFrameBufferScale`, which supersampling uses too), and Aurora scales
that picture to the screen (the resampler of the window; with supersampling
the area resampler) with black bars where the shapes differ. So the switch
makes no render target, texture or pipeline, and the aspect, the size of the
picture, MSAA, supersampling and hires stay as they are. A 4:3 picture on a
16:9 screen has bars at the sides; a 16:9 picture on a 16:9 screen fills it.

Leaving full screen, the window comes back at its size and place. Until the
window system and Aurora both have that size again (a frame or two), the
frame buffer stays held and supersampling and the wide picture go by the
window's size: before that was done, supersampling made a frame buffer of
four times the screen for one frame at each return (3840x2160 for a
1920x1080 screen, a frame of 370 ms in the check below).

In a 4:3 picture the switch also sets Aurora's viewport policy to "fit"
once: it is Aurora's default, but its frame buffer takes the surface's
shape until the policy is set (gx.cpp, `update`); in a 4:3 window nothing
changes by it.

### The one exception

A wide picture (`MKGP2PC_ASPECT=16:9`) takes the screen's shape, because
Aurora gives a held wide frame buffer the height asked for and the width of
that height times the surface's shape. On a 16:9 screen that is the
window's shape, except one pixel for the two sizes whose width is not the
height times 16/9: 854x480 (853.3) and 1706x960 (1706.7). There the frame
buffer is made once more at each switch, one pixel narrower or wider (a few
ms). At 1920x1080 (the settings program's 2.25), 1280x720, 2560x1440 and
3840x2160 nothing is made. On a 16:10 or 21:9 screen the wide picture shows
more at the sides, as a window made wider does (widescreen.md); making it
keep 16:9 there would need a change inside Aurora.

## The log

    fullscreen: on at retrace 900 (window 640x480)
    fullscreen: on, client area 1920x1080, frame buffer 640x480 (before 640x480, changed 0 times); in 90 frames pipelines +0, textures +0, longest frame 33.6 ms

The second line comes 90 frames after each switch: the window's client
area, the frame buffer then and at the switch, how often its size changed in
between, the pipelines Aurora made and the game's texture objects made in
those frames, and the longest frame. `fullscreen=report` (script or control
port) gives the same line for 90 frames without a switch, to compare with:
the game makes texture objects of its own when it reads a scene.

## Checked

`port/tools/fullscreen_check.py` (Linux, Xvfb with a 1920x1080 screen and
openbox, the rendering build with Vulkan on the CPU):

| Case | What | Result (2027-01-02) |
|---|---|---|
| `43` | 4:3 at 640x480, on and off twice at fixed retraces | client area 1920x1080 and back to 640x480; frame buffer 640x480 throughout, changed 0 times; pipelines +0; textures as many as in the same frames without a switch; picture 1440x1080 in the middle of the screen |
| `wide` | 16:9 at 854x480, the same | frame buffer 853x480 in full screen (the one pixel above), pipelines +0, textures as without; the picture fills the screen |
| `aa` | 4:3 with MSAA 4x and supersampling 2x | frame buffer 1280x960 throughout, supersampling's scale set once at the start only; pipelines +0 |
| `start` | `MKGP2PC_FULLSCREEN=1` and a settings file | full screen from retrace 0; Esc menu opened, moved and closed in full screen (pictures); Alt+Enter twice writes `fullscreen=0` then `1`; `quit` from full screen ends with code 0 |
| `keys` | Alt+Enter and Alt+keypad Enter with the Esc menu open; Alt+Enter while paused | the switch is made, the menu stays open (Enter did not decide); paused, the switch is made and the last picture is shown at the new size |

Under Wine (`--exe port/tools/wine_gfx.sh`, the Windows build with Vulkan
on the CPU) the cases `43` and `aa` passed the same way: client area
1920x1080 and back, frame buffer unchanged, pipelines +0, textures as the
Linux reference. `windows_check.py --build` passed as a whole.

The settings program's new box was worked by `launcher_check.py` under Wine
(on: `MKGP2PC_FULLSCREEN=1`; off: nothing; as it opens: nothing). The
crash window ("もう一度起動しますか？") is shown by the supervisor process
after the game's process and its window are gone (port/platform/runtime/reset.c),
`MB_TOPMOST`; the game's own message boxes are owned by its window and come
up over it.

Not checked: Direct3D 12 and 11 on a real graphics card, a real monitor
(and two), Windows' own handling of a borderless window the size of the
screen (the taskbar, Alt+Tab, notifications), and how Dawn takes the surface
growing from 1920x1080 to a larger screen on a PC: next_pc_build.md.
