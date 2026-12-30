# Open port work

Rewritten 2026-12-30 against `main` (`8ffe90caf`), the pages of this folder
and naari3's project notes. Items go stale: reproduce before fixing, and
search [`census.md`](census.md) for the symptom first. Rules and how to avoid
collisions: [`agents.md`](agents.md). Matching and source-restoration work is
listed in naari3/mkgp2-decomp, `docs/open_work.md`.

One piece = one issue or one branch = one pull request. "Files" names where
the piece most likely lands, so that two agents can see whether they meet.

The work is in three parts: what can be done and checked in the cloud
(32-bit Linux, software rendering under Xvfb, Wine), what needs naari3's
Windows PC, a controller or the cabinet, and what is not done on purpose.

## A. Can be done in the cloud

Ordered by how much a player notices it.

| Piece | What is known | Files |
| --- | --- | --- |
| Widescreen: the few screens no run has looked at yet | [`widescreen.md`](widescreen.md) "Seen and not seen": the start dash effect, the card writing and card error screens, the link error screens. Everything else was looked at on 2026-12-30 (Linux). Drive with the control port ([`control.md`](control.md)) at `MKGP2PC_ASPECT=16:9` and compare with 4:3 | wide-picture code in `port/gfx`, patches |
| Dump tools | [`dumps.md`](dumps.md) "Not done": textures in `gx_fifo.py --picture`, HSD object pools in the heap walker; try the crash folder's picture on Windows. Only for the people who read dumps | `port/tools/gx_fifo.py`, `dump_inspect.py`, `port/gfx/shot_win32.c` (no collision) |

## B. Needs Windows, a controller, a camera or the cabinet

Each row is a small, independent piece for someone with the Windows PC
(`.\port\docker\wsl-build.ps1`, [`build.md`](build.md)). A fault found here
becomes its own piece. The cloud agents do not start the game on naari3's
PC unless asked.

**Already seen working on Windows** (naari3's PC, D3D12): the launcher and
its pages, the boot check skipped with the network mode set in the
launcher, two copies on one PC linked through five races in a row (main
`e83af8e2`, 2026-12-22), high-resolution textures with the course textures
at four times the size (peak 719 MB), the shader list prepared before the
game, the stall watch, the port's Esc menu, solo races to the title on
autodrive.

**Everything merged after `e83af8e2`** (the versus fixes of 12-22 onward,
the set-up page crashes, every sanitizer and byte-order fix, the control
port) ran on Linux only until naari3's next PC build.

| Piece | What is known | Page |
| --- | --- | --- |
| Test button (F1) restarts instead of crashing | the Windows supervisor ran only as a small test under Wine | census.md 37 |
| Controller and wheel, analog | no real controller was tried; also two controllers for two copies on one PC, each driving its window without the focus (`SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS`) | controller.md |
| Force feedback of the wheel (`StrPcb`) | not written; needs a wheel to test | controller.md "Not done" |
| The game on a real Windows | under Wine without graphics every play passes (census.md 66), with graphics (Vulkan) the Esc menu rounds (census.md 68) and random input (census.md 70); same operations in both builds, 32 ghosts pass under Wine without graphics; a real Windows with its graphics driver not tried, three steps to do | float_math.md, "The Windows build" |
| Webcam as the player camera | Windows code never run | camera.md |
| LAN play between two PCs | only two copies on one PC so far | cabinet_link.md |
| Internet play by room name | never run on a real connection | internet_play.md |
| Vulkan back end | `MKGP2PC_BACKEND=vulkan`, never run on Windows | census.md 36 |
| Races from the developers' set-up page | fixed on Linux (census.md 52, PR 122) | debug.md |
| Lag: one 1.1 s stall and about 40 ms disk hitches | the stall did not come back on 11-13; the hitches are slow small disc reads. Stall folders `dumps\stall_f<n>` | census.md 36; `port/gfx/video_aurora.c` |
| Kart shadows sometimes missing | not reproduced on main 2026-12-24 (census.md 51). Needs a dump (F9) if seen again; `port/tools/shadow_watch.py` watches a running race | `port/gfx/gx_shim.cpp` |
| Some F9 dumps have a black picture | the read-back picture was taken after the display copy had cleared the frame buffer: fixed 2026-12-30 (dumps.md), not yet tried on Windows. A black picture with MSAA on would be the window's own (`PrintWindow`) | `port/gfx/video_aurora.c`, `port/gfx/shot_win32.c` |
| Window resize or maximize ends in `webgpu_dawn.dll` | worked around with a fixed size (`MKGP2PC_SCALE`); cause unknown | `port/gfx/video_aurora.c`, Aurora |
| Exit code 0xC0000005 after `MKGP2PC_FRAMES` | build.md, shutdown path | `port/gfx` |
| Thin red horizontal quads at the grid on the night Mario course | seen on Linux; whether the cabinet shows them is not known (naari3 owns a cabinet) | census.md 38 family |
| Visual Studio generator, clang-cl | build.md "Not tried" | `port/CMakeLists.txt` |
| "Coins until next prize" popup: the cabinet's release | worked around by replacing the resource list at load. The decomp's code has no way to pick another list; this dump's animation data names English textures (census.md 31, 2026-12-30). Needs the cabinet's test menu system information page (VER line): part number and build date, against this dump's `MK2100-1-NA-MPR0-A36` and `Feb  6 2007 08:25:20` | census.md 31 |
| Aurora `GXSetChanMatColor` behaviour | found during bring-up; naari3 decides whether to report it to Aurora | Aurora |

## C. Not done on purpose

| What | Why |
| --- | --- |
| Skipping draws to hide a hitch | naari3 wants no hitch at all, not a hidden one; draws wait for their pipelines instead (census.md 36) |
| A speed cap on the frame rate | naari3 wants the true top speed (F10 / Tab) |
| Choosing the network mode inside the game | naari3: the launcher chooses it before the start for now |
| A 64-bit build | [`64bit.md`](64bit.md): the game's data layout is 32-bit; stays an experiment, not for `main` |

## Done since the 2026-11-30 list

- Upstream work that arrived by merge: every hand-written vtable is a real
  class (427 of 427), no game function is inline asm any more, and every
  address-named object of upstream request 10 has one name (the port's
  `STATIC_ALIASES` table is empty: jvsio.c's `tx` and `cmd` are
  `g_jvsTx` / `g_jvsCmd` upstream).
- Following upstream is a daily scheduled run ([`upstream_sync.md`](upstream_sync.md)).
- Looked for again and not found on 2026-12-24 (census.md 50): white smoke
  quads, cut-out edges, road colour blow-out. Open a row again only with a
  dump (F9) of the scene.
