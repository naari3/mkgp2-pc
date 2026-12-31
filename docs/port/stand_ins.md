# Stand-ins that do nothing or return a constant

Written 2026-12-31. The game calls about 410 names that its own sources do
not define: the console's libraries (GX, OS, VI, DVD, SI/EXI), the boards of
the cabinet, and a few functions of its own that the port replaces. A
stand-in that does nothing, or always answers the same, can leave a part of
the game silently switched off, as the lens flare was (gx_features.md). This
page goes through all of them: what the game does with the result, and
whether a player sees, hears or feels a difference.

The list comes from `python3 port/tools/stand_in_census.py` (reads the
objects of the last rendering build, no ISO). Run it again after an upstream
sync; a name that is new there belongs into a table below. The patches
(`port/patches/`) were read as well: none of them switches off a part of the
game. They fix faults, skip boot screens on request (`boot_skip`), and lead
into the network game.

## Found and fixed

| what | what the game does with it | what was wrong | now |
|---|---|---|---|
| Wheel drive board, motor on / off (`port/platform/triforce/drive_board.c`) | raises output bit 0x80 before a race, waits for "C01" (started), then lets the strength of its commands grow from 0 to full in a second | the stand-in answered "C06" (stopped) once more after the bit was asked for, because the bit travels a frame later than the packet; the game took the motor for stopped, and the strength stayed at 1/60 for every race | "C06" is said once when the motor stops, then only the wheel's position |
| Wheel vibration (the same packets) | kerbs, bumps and splashing water (level 88 of 127, two frames of every three or four), landing after a jump and the end of a long drift (127), karts bumping into each other (76) | dropped | the vibration motors of the controller follow it, controller.md "Vibration" |

Before that, 2026-12-31: `GXPeekZ` (the lens flare) and the photos of a
linked game, gx_features.md and camera.md.

## Left as they are

### Would need hardware a PC does not have

| what | what the game does with it | why it stays |
|---|---|---|
| The wheel's motor: position, strength, damper | pulls the wheel to the centre (strength 40, damper 30 of 127 in a race) | Only a wheel with a motor could do it. SDL can (`SDL_haptic`: a constant force, a spring and a damper), but the direction, the strength and what a given wheel supports cannot be checked without one, and a wrong sign pushes the wheel away from the centre. A gamepad stick centres itself. The wheel's position comes back as "in the centre", which the test menu stores as the neutral position; the steering itself comes from the JVS analog channel |
| `clEffectSteering` lock, shake, viscosity, delay and so on | steering effects of items | the game never starts any of them (no caller of its Init functions), on the cabinet either |
| Button lamps, blink patterns (`Rumble.cpp`, `clButtonLamp.cpp`) and the cabinet number on the outputs | lights on the item and Mario buttons | no lamps. The screen shows the same moments (item slot, card screens) |
| JVS analog output, coin counters, payout, hopper | meters inside the cabinet | nothing to count |
| The picture printed on the card's face | the card unit prints name, rank and so on | card.bin has the data; nothing prints. The game waits for the answer "printed", which it gets |
| Media board and baseboard: versions, serial numbers | shown in the test menu | constants, documented in census.md; nothing else reads them |
| JVS inputs beyond the ones read (rotary, screen position, analog channels 3 to 7) | never read by the game | constant 0 |

All buttons the game reads outside the developers' screens are on keys and
on the controller: item / decide (0x20) and cancel / view (0x02) of player
1, test, service, coin, wheel, both pedals. 0x80, 0x40 and 0x10 (up, down,
second button) are read by developers' screens only and work there
(debug.md).

### Nothing a player could notice

| what | what the game does with it |
|---|---|
| `AIInit`, `AIReset`, `ARInit`, `ARQInit`, `ARReset` | start the console's sound hardware. The sound goes through MusyX's PC target (`port/gfx/audio_musyx.c`), checked against the disc in census.md 69 |
| `salBuildCommandList` in MusyX, empty for PC | writes the console's DSP commands; the PC target mixes the voices itself |
| `VISetBlack` | black picture while the video starts and at a reset. The window is black then anyway |
| `VISetNextFrameBuffer`, `VIGetNextField`, `GXWaitDrawDone`, `GXAbortFrame` | hand the frame to the television. The window does that itself |
| `GXCopyDisp` settings: flicker filter, gamma, field mode | smooth an interlaced picture; the port's picture is progressive (gx_features.md) |
| `GXInitFogAdjTable` | fog range adjustment, which the game never turns on |
| `GXClearBoundingBox`, `HSD_EraseRect`, `DEMOPuts` | only called by functions that nothing calls |
| `THPDecDecode`, `...Planar`, `...YUYV` | other output formats of the camera's decoder; the game asks for RGBA8, which is there (camera.md) |
| `clDroppedScene` | a scene cut from the game; its flow entry is never reached |
| `__DVDSet...`, `__DVDGetIssueCommandAddr` | the media board's own disc commands; the port's file functions take their place and do the reading |
| `DCFlushRange`, `DCInvalidateRange`, `PPC...`, `__OSMaskInterrupts` | caches and registers of the console's processor |
| ROM font (`OSInitFont`): kana and kanji are blank | the game prints only digits and Latin letters with it (test menu, debug texts). Its Japanese text is pictures from the disc |
| `kind 10 is not converted yet` in the log | the sound files, which MusyX's PC target converts itself. The line is gone |

Functions that wait for hardware (`SIIsChanBusy`, `AmExi_WaitIdle`, the
second after opening the drive board's port) answer at once.
