# Game controllers and racing wheels (analog wheel and pedals)

Written 2026-11-12. Code: `port/gfx/input_pad.c` (reading the controller),
`port/platform/triforce/jvs_controls.c` (positions as the values the game
expects), `keyboard_tick` in `port/gfx/video_aurora.c` (where keys and
controller meet), the コントローラ page of `port/launcher/launcher.c`.

State: checked on 32-bit Linux with a controller made in software (an SDL
virtual joystick moved by the input script), down to the three numbers the
game itself computes from the inputs; the settings page was tried under
Wine with the same kind of device. **No real controller, no real wheel and
no Windows machine has run this yet.**

## What the cabinet has and what the game does with it

The wheel and the two pedals are potentiometers on the JVS board's analog
channels 0 (wheel), 1 (accelerator) and 2 (brake), 16 bits each.
`JvsInput_Poll` copies them, `clInputJAMMA::Read`
(`src/game/clInputJAMMA.cpp`) turns them into three floats:

| control | value | from |
|---|---|---|
| wheel | -1 .. 1 | `(raw - centre) / range`, range `0x5000` |
| accelerator, brake | 0 .. 1 | `(raw - centre) / range`, range `0x4000`, centre = released reading + `0x800` |

Centre and released reading come from the calibration in the game's
settings record (test menu; `JvsInput_Set*Calibration`). A fresh record has
wheel centre `0x7FFF` and pedals released at 0, so the wheel's full lock is
`0x7FFF +- 0x5000` and a pedal is to the floor at `0x4800`: the game uses
well under half of the 16 bits. The first `0x800` of a pedal (a ninth of
its travel) is free play. The floats are used as they are (steering angle,
throttle); the game also derives buttons from them (wheel beyond 0.6 = left /
right in the menus, pedal beyond 0.7 = pressed).

The keyboard's wheel turns 0x0C00 a frame to the side held, up to the game's
full lock (7 frames), and 0x1000 a frame back to the centre (5 frames); its
pedals are 0 or `0xFFFF`, which the game clips to 0 or 1.

### Measured against the cabinet

`python3 port/tools/input_check.py --iso ISO` (about a minute, Linux) moves
SDL's made-up controllers over their travel and reads what the game's own
`clInputJAMMA` makes of it; the keys are read frame by frame. 2027-01-01:

| | cabinet (its code) | here |
|---|---|---|
| wheel's full lock | `0x5000` either side of the centre | reached at both ends of the stick or wheel axis, and by the keys; left and right equal to one step of 20480 |
| centre | the calibrated reading, no dead zone | 0; a stick's 10 % and a wheel's 0 % are the port's `deadzone` |
| pedals | 0 up to `0x800`, full at `0x4800` above the released reading | the same free play (the first ninth), full at the end of the axis |
| steps | 16 bits on the channel; the lock is 20480 steps, a pedal 16384. What the board itself resolves is not known | no step of the game's is skipped by a 16-bit axis |
| how fast the lock is reached | the player's arms | keys: 7 frames from the centre, 14 from the other lock |

Two faults were repaired:

- **A key let go was felt 3 frames late.** The keys' wheel ran on past the
  game's lock to the end of the 16 bits and had to come back first: 4 frames at
  full lock after the release, now 1 (the frame every input takes); from lock to
  lock 19 frames, now 15. Turning in from the centre is as before. With nothing
  held the wheel was one step right of the centre (0.00005), now 0.
- **A wheel's pedals that had not moved yet counted as half pressed**, both
  of them (0.44): such an axis reads 0, its middle, until its first report.
  Now it is released until it says something else.

A worn pedal or one with a stiff brake may never reach the end of its axis, and
then the throttle is never full. That is now a setting: `pedalrange=`
(ペダルの踏み幅), as `range=` for the wheel. Default 100: as before.
Not tried: a real controller, wheel or pedal.

## What a controller does

`input_pad.c` reads one SDL joystick every frame. Its wheel position
(-1 .. 1) and pedal positions (0 .. 1) are laid onto the game's window by
`jvs_controls.c`, which reads the game's own centre and range, so a position
arrives as the same float whatever the calibration is: half lock is 0.5.
The pedals keep the cabinet's free play (a pedal at one half arrives as
0.4375), and a calibration run in the test menu with a controller attached
reads back the values it is given.

Keys and controller work side by side: the keys' wheel adds to the
controller's, a pedal key is the pedal to the floor, and a controller's
buttons do what the keys of the same action do. A controller gives nothing
until it has been touched (a button, or an axis moved by more than a seventh
of its travel), so one that merely lies there does not disturb a script.
Controllers may be attached and removed while the game runs. Unlike the
keys, a controller drives its game also while another window has the focus
(`background=0` turns that off): two cabinets on one PC are two windows, and
only one of them can have the focus.

### Vibration

What shakes the cabinet's wheel runs the controller's two motors: kerbs,
bumps and splashing water, landing after a jump, the end of a long drift,
karts bumping into each other (`clCarObject` in `car.cpp`). The game sends the wheel
board one packet per frame with a level of -127..127, already scaled by the
test menu's steering power (off, half, full; full is the default);
`drive_board.c` keeps it and `input_pad.c` hands its size to
`SDL_RumbleJoystick`, both motors alike. A shake swings to one side for two
frames and rests for one; the controller holds a level three frames longer,
so that it feels like one shake. When the game stops sending (pause), the
motors stop after a fifth of a second. `rumble=<percent>` in `MKGP2PC_PAD`
makes it weaker, `rumble=0` turns it off (the launcher's 縁石や衝突で振動させる).
A controller without motors gives one line in the log.

Checked 2026-12-31 (Linux, test gamepad, a race on autodrive): the packets
have levels 88 and 127 in the rhythm the game's code gives them, the test
gamepad receives strength 45410 of 65535 for level 88 and 0 after it, and
nothing with `rumble=0`. **No real controller has vibrated yet.**

### Wheel force

The cabinet's wheel has a motor on its own board (the "STR PCB" on the
baseboard's serial port 0, `StrPcbDevice.cpp`). The board is a position
servo. Each frame the game sends it one 10-byte packet, and the board pulls
the wheel to a position with a spring and damps it. What the game sends,
and what the PC does with it (since 2027-01-02, census.md 135):

| what | in the packet | set by the game (decomp) | PC, default | PC with `force=` |
|---|---|---|---|---|
| position: where the wheel is held, 0..0x3FF, 0x1FF straight | bytes 2-3 | the calibrated centre (`SetPositionTarget`: boot, test menu's HANDLE, the volume calibration), moved aside by `SetPositionOffset` (`clCarObject::SetWheelPosition`, only from the steering effects' shake and lock, which the game never starts: stand_ins.md) | dropped | the spring's centre |
| spring: how hard it pulls there, 0..127 | byte 4 | 45 at ForceRun, 40 for a kart in the race (`ResetWheel`), 0..127 from the steering effects (`SetWheelForce`; never started) | dropped | SDL spring, strength level/127 |
| damper, 0..127 | byte 6 | 20 at ForceRun, 30 in the race, the steering effects (never started) | dropped | SDL damper |
| vibration, -127..127 | byte 8 | `StartShake` (kerbs and wooden roads ±88 for 3 frames, the end of a drift and being hit ±127), `StartPulse` (touching a kart, ±76 for 12 frames), `SetWheelVibration` (the vibrate effect, never started) | the controller's rumble motors (above) | a constant force that follows it, in place of rumble |
| the motor on or off | JVS output bit 0x80 | on for a human kart in the race (`ForceRun` in its constructor, the system menu), off in the attract loop and menus; the levels ramp over 60 frames both ways | the stand-in answers as the board would | effects only while on |
| steering power OFF / half / full | (scales bytes 4 and 8) | test menu, `SetIntensityMode` | as the game scales | as the game scales; OFF leaves the motor off |

`force=<percent>` in `MKGP2PC_PAD` (ini `[pad]` `force=`, no field in the
window yet) turns it on; the default 0 is off. With it, the wheel gets
SDL's spring and damper effects and a constant force (`input_pad.c`,
`force_tick`). Each effect is updated only when its value changed. All
stop when the motor bit goes low or no packet came for 12 frames (pause,
end). The wheel's own autocentre is switched off so that the game's spring
does the centring. A controller without force feedback (most gamepads) gets
one line in the log (`pad: force: '<name>' has no force feedback; nothing
changes`) and keeps its rumble.

`MKGP2PC_PAD_FORCE_TEST=1` sends nothing and writes each change to the log
(`pad: force: spring centre C strength S, damper D, shake V`). Checked that
way on 2027-01-02 (Linux, the test wheel, a solo race on autodrive):
- At the start of the race the spring and damper rise from 0 to 10320 and
  7740 (levels 40 and 30) over a second.
- Kerbs give ±22704 (88) and the end of a drift ±32767.
- After the goal the values fall back to 0, and the motor is off in the
  menus.
- The test wheel without that setting says it has no force feedback.

Not seen on a real wheel: whether a larger position is to the right (the
spring's centre could be mirrored), and how strong level 40 feels
(next_pc_build.md item 22).

### Two players on one PC

Two cabinets on one PC are two copies of the game (cabinet_link.md, "Two
copies on one PC"), and each takes a controller of its own: with the
controller on 自動 the first game the launcher starts takes the first
controller of the default order below, the second game the second one, and
so on. The launcher passes the copy's number (the one of its log,
`gfx.2.log` for the second) as `MKGP2PC_PAD_PLAYER`; without the launcher,
`MKGP2PC_PAD=player=2` says the same. A copy whose number is higher than the
count of controllers has none (the log says so). A controller chosen by name
or number (`device=`) is taken whatever the copy's number.

The keyboard still goes to the window that has the focus: one player can
drive with the keys and the other with a controller, or both with
controllers.

### Defaults

Which controller: the first wheel SDL reports, else the first gamepad, else
the first joystick. The log lists all of them (`pad: #1 '...'`) and says
which one is used.

| | controller SDL knows the layout of (gamepad) | anything else |
|---|---|---|
| wheel | left stick, left / right | axis 0 |
| accelerator | right trigger | axis 1, upper half pushed forward (`a1-`) |
| brake | left trigger | axis 1, pulled back (`a1+`) |
| item (decide) | A, Start | button 0 |
| cancel | B | button 1 |
| coin | Back | button 2 |
| card | Y | button 3 |
| wheel left / right as keys | D-pad left / right | |

Wheels with pedals differ too much to guess (which axis, which end is
released, one shared axis or two), so they are meant to be set on the
settings page. Steering dead zone: 10 % of the stick, none for a device SDL
reports as a wheel.

### `MKGP2PC_PAD`

    MKGP2PC_PAD=off
    MKGP2PC_PAD=device=G29;steer=a0;accel=a2~;brake=a3~;item=b0,b4;range=30

Entries separated by `;`; what is not named keeps its default.

| entry | meaning |
|---|---|
| `device=<text>` | the controller whose name contains the text (letter case ignored), or `#<n>` for the n-th in the log's list |
| `steer=<axis>` | the wheel |
| `<action>=<source>[,<source>...]` | an action of `MKGP2PC_KEYS` (launcher.md), up to four sources. For `accel` and `brake` an axis gives the pedal's position; for any other action an axis counts as pressed beyond half its travel. Nothing after `=`: no source |
| `deadzone=<n>` | percent of the steering axis around its centre that counts as centre |
| `range=<n>` | percent of the steering axis' travel that is full lock (default 100). The cabinet's wheel turns about 270 degrees; a 900 degree wheel set to 30 turns the same way |
| `curve=<x>` | how the wheel follows the axis beyond the deadzone: position = travel ^ x (0.2 .. 5, default 1 = a straight line). 2 gives a stick finer control around the centre: at half its travel it turns a quarter, full travel is still full lock |
| `pedalcurve=<x>` | the same for the accelerator and the brake (default 1) |
| `pedalrange=<n>` | percent of a pedal axis' travel that is the floor (default 100). For pedals that do not reach the end of their axis: with 90 the last tenth is full as well. `MKGP2PC_PAD_LOG=1` shows how far they go |
| `player=<n>` | without `device=`: the n-th controller of the default order instead of the first (two players on one PC, below). Default `MKGP2PC_PAD_PLAYER`, else 1 |
| `rumble=<n>` | percent of the vibration (default 100, 0 = none) |
| `force=<n>` | percent of the cabinet wheel's motor on a wheel with force feedback (default 0 = off; "Wheel force" above) |
| `background=0` | the controller counts only while the game window has the focus (default 1: also without it) |

Sources:

| source | meaning |
|---|---|
| `a<n>` | joystick axis n, its whole travel; lowest value = pedal released / wheel left |
| `a<n>~` | the same, the other way round |
| `a<n>+`, `a<n>-` | the upper / lower half of the axis from its centre (two pedals on one axis, a stick) |
| `b<n>` | joystick button n |
| `h<n>u`, `h<n>d`, `h<n>l`, `h<n>r` | a direction of hat n |
| `leftx lefty rightx righty lefttrigger righttrigger` (also with `~ + -`) | named axis of a gamepad |
| `a b x y back start guide leftshoulder rightshoulder leftstick rightstick dpup dpdown dpleft dpright` | named button of a gamepad |

The numbers are SDL's. `MKGP2PC_PAD_LOG=1` prints every axis and button of
the controller in use as it changes (`pad: a2 = -32768`, `pad: b3 down`),
which is the way to find them without the settings page.

## The settings page (コントローラ)

| item | writes |
|---|---|
| コントローラを使う (off) | `MKGP2PC_PAD=off` |
| デバイス: 自動 or a name; 再検索 looks again | `device=` |
| the list: one source per action. 変更 asks for it (turn the wheel to the right / press the pedal / press the button), 外す leaves the action without one, 既定に戻す gives the default back | `steer=`, `<action>=` |
| 縁石や衝突で振動させる (off) | `rumble=0` |
| ハンドルの遊び (%) | `deadzone=` |
| ハンドルの切れ幅 (%) | `range=` |
| ペダルの踏み幅 (%) | `pedalrange=` |
| ハンドルの曲線 | `curve=` |
| ペダルの曲線 | `pedalcurve=` |

Only what differs from the defaults is written; with nothing changed the
variable is not set. Ini file: section `[pad]` (`on`, `rumble`, `force`, `device`, `deadzone`,
`range`, `pedalrange`, `curve`, `pedalcurve`, `steer` and the action names; empty = default, `-` = none).

The numbers have to be the game's, and the game gets them from SDL, so the
page reads the controllers through the `SDL3.dll` that lies next to the game
program, loaded when the page is first shown (the settings program still
builds without any library). 変更 takes the first button or hat direction
that goes down or the first axis that moves by a quarter of its travel, and
works out the form from where the axis was at rest: at its lowest value
`a<n>`, at its highest `a<n>~`, in the middle `a<n>+` or `a<n>-`. For the
wheel it is `a<n>` or `a<n>~` by the direction turned. With 自動 and several
controllers attached, the one that answered is chosen in the list, since the
numbers belong to it.

## Trying it without hardware

`MKGP2PC_PAD_TEST=wheel` (4 axes, 12 buttons, 1 hat, reported as a wheel) or
`=gamepad` (standard layout) adds an SDL virtual joystick to the game; the
script commands `vax<n>=<value>` (-32768 .. 32767), `vbt<n>=<0|1>` and
`vhat<n>=<bits>` move it, `vout` pulls it out and `vin` puts it back. Checked 2026-11-12 (Linux, `MKGP2PC_START_SCENE=4`):

| setting | script | channels 0, 1, 2 | the game's floats |
|---|---|---|---|
| `steer=a0;accel=a2;brake=a3~;range=50`, wheel | `vax0=4096 vax2=8192 vax3=-16384` | `93ff 2d00 3600` | 0.25, 0.578125, 0.71875 |
| defaults, gamepad | left stick x -20000, right trigger three quarters, left trigger full | `52a2 3600 4800` | -0.567, 0.71875, 1 |

(read from the running program with gdb: `g_jvsOperatorBits[4..6]` and the
three floats at 0x1C of the input object). The settings program takes
`MKGP2PC_PAD_TEST=<axis>,<from>,<to>` or `b<n>`: a virtual wheel whose axis
moves, or whose button goes down, a second after 変更. Under Wine that gave
`a0` (wheel), `a2` (axis resting at its lowest), `a3~` (resting at its
highest), `a1-` (from the middle downwards) and `b5`, and the game program's
stand-in received `MKGP2PC_PAD=deadzone=5;range=30;steer=a0;accel=a2;brake=a3~;item=b5;cancel=a1-;`.

Two test controllers: `MKGP2PC_PAD_TEST=wheel,gamepad` adds both;
`v2ax<n>=`, `v2bt<n>=`, `v2hat<n>=` move the second. Checked 2026-12-30
(Linux, input_pad.c with SDL 3 alone, no game): `MKGP2PC_PAD_PLAYER=2` takes
`#2 'mkgp2pc test gamepad'` and its button 0 fires `item`; player 3 has none
("only 2 controllers found"); `device=#1` takes the wheel whatever the
player; `SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS` is `1` (`0` with
`background=0`). Not checked: two game windows, one without the focus,
each driven by its controller; real controllers (part B of open_work.md).

Curves, checked 2026-12-30 the same way (Linux, input_pad.c with SDL 3
alone), test gamepad, left stick x 16384 and right trigger 0: straight
steer 0.444 and accelerator 0.5; `curve=2` steer 0.198 (0.444 squared);
`curve=2;pedalcurve=0.5` accelerator 0.707; `curve=9` is taken as 5. The
log's `using` line names the curves when they are not 1. Whether a
controller counts as touched still goes by the axis itself. The launcher's
two fields were compiled (MinGW), not looked at.
