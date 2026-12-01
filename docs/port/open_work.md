# Open port work, cut for parallel agents

Written 2026-11-30 from the state of `main` on 2026-11-13 (`c17a050`), the
pages of this folder and naari3's project notes. There were no open issues or
pull requests on that day. Items go stale: reproduce before fixing, and
search [`census.md`](census.md) for the symptom first. Rules and how to avoid
collisions: [`agents.md`](agents.md). Matching and source-restoration work is
listed in naari3/mkgp2-decomp, `docs/open_work.md`.

One piece = one issue = one branch = one pull request. "Files" names where
the piece most likely lands, so that two agents can see whether they meet.

## A. Confirm on Windows what only ran on Linux

Most features were built in the cloud and checked on 32-bit Linux (often
headless) or under Wine. Each row is a small, independent piece for someone
with a Windows PC and the disc image: build `main` with
`.\port\docker\wsl-build.ps1`, try the feature, and write the result into the
page (system, GPU, what was done, what was seen). A fault found here becomes
its own piece in section B. These do not collide with each other except in
the docs page they update.

| Feature | Switch / where | Page |
| --- | --- | --- |
| Magnetic card (create, save, reload, item list) | launcher, key I | build.md "Magnetic card" |
| Mario cup courses load; ura cup rounds load | play | census.md 33, 35 |
| Test button (F1) restarts instead of crashing | F1 | census.md 37 |
| Attract demo guide pictures | wait in attract | census.md 40 |
| Thrown-item streak near the driver's hand | play with items | census.md 41 |
| Giant pale polygons on Mario cup courses | play | census.md 38, 39 |
| Japanese text after a time attack (ranking password screen) | time attack | text_encoding.md |
| Backup memory kept between launches (time attack records) | `backup_ram.bin` | backup_memory.md |
| No white band around the picture | fixed-size window | build.md |
| Esc menu, settings pages, Backspace | Esc | menu.md, game_ui.md |
| 16:9 picture, HUD at centre or edge | `MKGP2PC_ASPECT`, `MKGP2PC_WIDE_HUD` | widescreen.md |
| Anti-aliasing | `MKGP2PC_MSAA`, `MKGP2PC_SSAA` | antialiasing.md |
| Controller and wheel, analog | `MKGP2PC_PAD` | controller.md (no real controller was tried) |
| Physical webcam photo and race portrait | launcher | camera.md (Windows device list and HDMI input checked; see #92) |
| Boot check skipped; network mode from the launcher | `MKGP2PC_BOOT_CHECK`, `MKGP2PC_LINK_MODE` | cabinet_link.md |
| LAN play, two copies on one PC and two PCs | launcher 通信 page | cabinet_link.md (never run on Windows) |
| Internet play by room name | `MKGP2PC_LINK_SERVER` | internet_play.md |
| Network thread at boot | boot | census.md |
| High-resolution textures, 2D and course | `MKGP2PC_HIRES`, F8 | hires_textures.md |
| Launcher pages on Windows 11 | `mkgp2-launcher.exe` | launcher.md (Wine-verified) |
| Vulkan back end | `MKGP2PC_BACKEND=vulkan` | census.md 36 (untested on Windows) |

## B. Open faults

Independent of each other unless the Files column repeats. Each wants a dump
(F9) or a crash folder and a script that reaches it.

| Piece | What is known | Files |
| --- | --- | --- |
| Crash in the second race, `Collision_RegisterSpecialFaces`+65 (null + 0x28) | Windows only so far, after the developers' "Game" set-up screen; not reproduced on Linux | game data set-up; a patch under `port/patches/src/game` |
| Crash in `fn_801DF010` via `AIItemController::ApplyIncomingItem` | same sessions as above; unexplained | same area: give both to one agent first |
| Crash in `clCrsDisp::UpdateMarkers` (null + 0x24c) on `pc_land_long` | same sessions; unexplained | same agent |
| Kart shadows sometimes missing | reported from play; not the groove case of census.md 34 | `port/gfx/gx_shim.cpp`, shadow path |
| White smoke quads, cut-out edges, road colour blow-out | census.md 28; rendering differences against the cabinet | `port/gfx/video_aurora.c`, `gx_shim.cpp`, possibly Aurora |
| Thin red horizontal quads at the grid on the night Mario course | seen on Linux; whether the cabinet shows them is not known | census.md 38 family, CPU vertex writers |
| "coins until next prize" popup | worked around by replacing the resource list at load (census.md 31); how the cabinet gets the Japanese list is not found | `port/platform/data` |
| Some F9 dumps have a black picture | seen on the Windows PC; not written up in a page yet | `port/gfx/shot_win32.c`, dump code |
| Lag: one 1.1 s stall, about 40 ms disk hitches | census.md 36; stall folders `dumps\stall_f<n>` | `port/gfx/video_aurora.c`, pipeline cache |
| Window resize or maximize ends in `webgpu_dawn.dll` | worked around with a fixed size (`MKGP2PC_SCALE`); cause unknown | `port/gfx/video_aurora.c`, Aurora |
| Exit code 0xC0000005 after `MKGP2PC_FRAMES` on Windows | build.md, shutdown path, not verified | shutdown in `port/gfx` |
| Aurora `GXSetChanMatColor` behaviour | found during bring-up; not reported to Aurora yet (ask naari3 before filing upstream) | Aurora |

The three rendering rows that name `video_aurora.c` / `gx_shim.cpp` can run
in parallel only if each agent keeps its change local; expect conflicts.

## C. Features not done

| Piece | Notes | Files |
| --- | --- | --- |
| Force feedback of the wheel (`StrPcb`) | controller.md "Not done" | `port/platform/triforce`, `port/gfx/input_pad.c` |
| Second player's controls, more controller mappings | controller.md | `port/gfx/input_pad.c`, launcher |
| Relay for internet play when hole punching fails | internet_play.md; no relay exists | `port/server/rendezvous`, `port/platform/triforce/netlink.c` |
| Choose the network mode inside the game instead of in the launcher | today the launcher decides before the start | `port/gfx/port_menu.cpp`, netlink |
| Widescreen: goal, time attack and versus HUD, effects still cut at 4:3 | widescreen.md Census | wide-picture code, patches |
| Port screens with the game's frames | game_ui.md; the frame texture chosen by naari3 was in progress | `port/platform/ui/gameui.c` |
| Dump tools: decode GX register fields, heap walker, typed views | dumps.md "Not done" | `port/tools/gx_fifo.py`, `dump_inspect.py` (new files, no collision) |
| Visual Studio generator, clang-cl | build.md "Not tried" | `port/CMakeLists.txt` |
| 64-bit build | 64bit.md: decided to stay 32-bit; only as an experiment, not for `main` | - |

## D. Work that is done in mkgp2-decomp and arrives by merge

Byte-identical under MWCC, so it follows mkgp2-decomp's rules and claims.

| Piece | Notes |
| --- | --- |
| Upstream request 10: 317 names that reach another unit's object under a second, address-derived name | [`upstream_requests.md`](upstream_requests.md); the link stubs them today, so those reads see zeros. Batch by owning unit; each batch is independent |
| Hand-written vtables to real classes (159 of 416 left) | each one removes a piece of the C++ ABI bridge (`port/tools/mwcc_cxx_abi.py`, [`cxx_abi_decision.md`](cxx_abi_decision.md)); onmokoworks's workers do these in rounds, coordinate through claims there |
| Equivalent C for the 30 inline-asm game functions is complete but below 100 % | a wrong C side is a silent port fault: `python3 tools/nonmatching_audit.py UNIT FN` there |
| Merge `upstream/main` into this repository | 21 commits behind on 2026-11-30 (before the merge that brings this page's sibling). One agent, own PR, full Linux and Windows cross build, patches re-checked |
