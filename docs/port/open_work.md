# Open port work

Rewritten 2027-01-02 against `main` 620dca87c (PR 399), the pages of this
folder and naari3's project notes (the list before was of 2026-12-31, PR 284).
Items go stale: reproduce before fixing, and search [`census.md`](census.md)
for the symptom first. Rules and how to avoid collisions: [`agents.md`](agents.md).
Matching and source-restoration work is listed in naari3/mkgp2-decomp,
`docs/open_work.md`.

One piece = one issue or one branch = one pull request. "Files" names where
the piece most likely lands, so that two agents can see whether they meet.

The work is in four parts: what can be done and checked in the cloud
(32-bit Linux, software rendering under Xvfb, Wine), what needs naari3's
Windows PC, a controller or the cabinet, what waits for naari3's answer, and
what is not done on purpose.

## A. Can be done in the cloud

Ordered by how much a player notices it. "Owner" is the thread working on
it on 2027-01-02; ask there before starting the same piece.

| Piece | What is known | Files | Owner |
| --- | --- | --- | --- |
| Pipelines the shipped list lacks outside the Grand Prix | `pipeline_cover.py` brings up the karts' tints on every Grand Prix course and the screens before a race (long_frames.md); the challenge games, the time attack and linked versus were played for it once (PR 204, 219), before the list grew by the tints, and not swept since. A pipeline met for the first time in a race leaves that draw out for 60 to 300 ms on D3D12, once per machine | `port/tools/pipeline_cover.py`, `port/gfx/package/initial_pipeline_cache.db` | lane 3 (from 2027-01-02) |
| Small differences left between linked copies | an item use seen apart once in 3 races of 4 copies on a bad line (cabinet_link.md "Item uses decided by the kart's cabinet") | `port/platform/triforce/netlink.c`, patches of the item units | its own thread |
| Linked races for two hours in a row | link_soak.py with the user's settings | `port/tools/link_soak.py` | its own thread |
| Enlarged textures made by an AI upscaler | checked against the game's own pictures | `port/tools/hires*`, hires_textures.md | its own thread |
| Players behind a symmetric router without a relay | today they meet only through a relay, and none is set up (C). Port prediction (the router's next outside port from the two STUN answers) would help routers that count ports up; the rig's routers give random ports, so it could not be shown to work here | `port/platform/triforce/netmeet.c` | none |
| Differences found by the picture and lockstep checks | screen_check.py (census.md 93), dol_check.py (float_math.md) | per finding | lane 1 |
| Review of merged changes, sanitizer runs | sanitize.md | per finding | lane 2 |
| Texture data hashed again every frame | the game calls `GXInvalidateTexAll` each frame, so gx_shim raises every texture's version: 2.6 MB hashed per frame, about 0.3 ms in the cloud (census.md 89). An exact fix has to know every write into texture memory; left as is | `port/gfx/gx_shim.cpp` | none |
| Dump tools | [`dumps.md`](dumps.md) "Not done": textures in `gx_fifo.py --picture`, HSD object pools in the heap walker. Only for the people who read dumps | `port/tools/gx_fifo.py`, `dump_inspect.py` | none |

## B. Needs Windows, a controller, a camera or the cabinet

Each row is a small, independent piece for someone with the Windows PC
(`.\port\docker\wsl-build.ps1`, [`build.md`](build.md)). A fault found here
becomes its own piece. The cloud agents do not start the game on naari3's
PC unless asked. What naari3 can look at in one session after the next
update, in the order it is met, is [`next_pc_build.md`](next_pc_build.md);
the rows here are the pieces behind it.

**Already seen working on Windows** (naari3's PC, D3D12, build `e83af8e2`
of 2026-12-22): the launcher and its pages, the boot check skipped with the
network mode set in the launcher, two copies on one PC linked through five
races in a row, high-resolution textures with the course textures at four
times the size (peak 719 MB, before textures were loaded per file), the
shader list prepared before the game, the stall watch, the port's Esc menu,
solo races to the title on autodrive.

**Everything merged after `e83af8e2`** (PR 117 to 399) ran on Linux, under
Wine and in the Windows CI (Direct3D 12 in software, no disc image) only.
The candidate for the next PC build is named at the top of
next_pc_build.md (`821a11174` on 2027-01-02). The update itself was rehearsed under Wine on 2026-12-31 and 2027-01-02
(next_pc_build.md, "更新のしかたと、予行で確かめたこと"): settings, card,
records and hi-res folder are kept, and the 12-22 build still reads what
the new one wrote.

| Piece | What is known | Page |
| --- | --- | --- |
| The first session on the new build | the five checks at the top of next_pc_build.md: a card race, the start-up log, MSAA 4x (PR 245), the usual hi-res pack at the first course load, the race logs | next_pc_build.md |
| Enlarged textures within the 32-bit address space | since PR 249 a picture is loaded only while room is left, else the game's own texture stays; under Wine the whole x4 pack gets into the race. The margin on a real PC (2.4 GB or more free) is an estimate: read the `space:` line of `gfx.log` | hires_textures.md "When the address space gets short" |
| Device lost, sleep, controllers and sound devices coming and going | handled since PR 252, tried in the Windows CI and under Wine; not real sleep, the lock screen, a second monitor, WASAPI or real controllers | interruptions.md |
| Test button (F1) restarts instead of crashing | the Windows supervisor ran only under Wine | census.md 37; issue 69 |
| Controller and wheel, analog; two controllers for two copies | no real controller tried | controller.md; issue 89 |
| Vibration of a real controller | written 2026-12-31 (PR 238), only a virtual controller has received it | controller.md "Vibration" |
| The wheel's motor (centring force) on a racing wheel | written 2027-01-02 (PR 383, `force=` in `[pad]`, off by default); only the log of the commands was seen, direction and strength on a wheel not | controller.md "Force feedback"; next_pc_build.md |
| Full screen without a frame | Alt+Enter, the settings program, the menu (PR 379, off by default); Wine and CI only | fullscreen.md |
| The player guide followed on Windows | README.txt's steps were followed under Wine (PR 399): ISO, 通信対戦 with a room, two windows in one entry screen | port/gfx/package/README.txt |
| The game with a real graphics driver | `gfxtest.py` answers the first part without the game in a minute | gfxtest.md; float_math.md "The Windows build" |
| Webcam as the player camera | Windows code never run; a crash entering frame selection is being looked at by the helper | camera.md; issues 91, 92 |
| LAN play between two PCs | only two copies on one PC so far | cabinet_link.md; issue 97 |
| Internet play by room name | never run on a real connection, nor with Cloudflare's STUN or the live Worker; the relay only against coturn in the cloud | internet_play.md; issue 101 |
| Vulkan back end | `MKGP2PC_BACKEND=vulkan`, never run on Windows | census.md 36 |
| Lag: one 1.1 s stall and about 40 ms disk hitches | the stall did not come back on 11-13; disc reads come from the file cache since PR 190. Stall folders `dumps\stall_f<n>` | census.md 36, 67 |
| Kart shadows sometimes missing | not reproduced on main 2026-12-24 (census.md 51). Needs a dump (F9) if seen again | `port/gfx/gx_shim.cpp` |
| F9 dumps with a black picture | fixed 2026-12-30 (dumps.md), not yet tried on Windows | dumps.md |
| Dragging the window's frame to resize | fixed in the Dawn package (`-r2`); a size set by the program works with D3D12 in software (CI), dragging on a PC not tried, so the window stays fixed unless `MKGP2PC_RESIZABLE=1` | build.md |
| Exit code 0xC0000005 after `MKGP2PC_FRAMES` | seen 2026-11-11, shutdown path; the game now ends without Aurora's shutdown | build.md |
| "Coins until next prize" popup: the cabinet's release | needs the cabinet's test menu system information page (VER line) against this dump's `MK2100-1-NA-MPR0-A36`, `Feb  6 2007 08:25:20` | census.md 31 |

## C. Waits for naari3's answer

Each is written as the game behaves today (the player guide, README.txt,
says the same), and nothing changes until naari3 answers.

| Question | Today | Page |
| --- | --- | --- |
| A TURN relay for players behind symmetric routers: Cloudflare's (their key, paid past 1,000 GB a month) or a server of one's own (coturn)? | no relay: such a player cannot join; the steps for either choice are written | internet_play.md "After the choice: the steps" |
| Update the rendezvous Worker (still the 2026-11-12 version; nothing deploys it on a merge) and add a rate limit rule in Cloudflare's dashboard | the old Worker works with today's builds; it lacks the check that a member names only its own address | census.md 90; internet_play.md "Updating the server" |
| The rest race on when a client leaves: switch it on by default (`MKGP2PC_LINK_STAY`)? And the card rule for the leaver (counted as last), and how fast its kart then drives | off: everybody comes to the link error screen | cabinet_link.md "When a cabinet leaves" |
| When the host leaves: build the rest racing on (about 1.5 weeks, with the risks written)? | link error screen for all | cabinet_link.md "When the host leaves" |
| In a linked play: no pause and no stop for the menu (`MKGP2PC_LINK_NOSTOP`), the link error screen back to the title by itself (`MKGP2PC_LINK_ERROR_TITLE`) | both off: a stop over 3 s ends the race for all, the error screen stays until Esc, タイトル | cabinet_link.md |
| Refuse a link with another build or disc image? | linked anyway, the entry screen says so | census.md 80 |
| Full screen and the wheel's force feedback: wanted, and on by default? | both off by default | fullscreen.md; controller.md |
| Report Aurora's `GXSetChanMatColor` behaviour upstream? | not reported | census.md |
| The results of the next PC build's checks | | next_pc_build.md |

## D. Not done on purpose

| What | Why |
| --- | --- |
| Skipping draws to hide a hitch | naari3 wants no hitch at all, not a hidden one: the shipped list is made so that a race meets no pipeline it lacks, and outside races a draw waits for its pipeline (census.md 36, start_time.md, long_frames.md) |
| A speed cap on the frame rate | naari3 wants the true top speed (F10 / Tab) |
| Choosing the network mode inside the game | naari3: the launcher chooses it before the start for now |
| A 64-bit build | [`64bit.md`](64bit.md): the game's data layout is 32-bit; stays an experiment, not for `main` |

## Done since the 2026-12-31 list (PR 285 to 399)

- Network versus: item hits decided by the kart's cabinet, on by default
  (the user's choice, PR 397); a slower PC sets everybody's pace (PR 398);
  every byte sent five times over a long way (PR 390) and no slow-down after
  a lost run (PR 386); the rest race on when a client leaves, as a trial
  (PR 388, 392); the relay when direct does not get through and a relay of
  one's own (PR 380); the delay a race stands measured (PR 383); linked
  games at full speed (PR 327); entries no longer run out of channels
  (PR 339); the cabinet number claimed before it is taken (PR 311).
- The screen: full screen without a frame (PR 379); the title first and the
  rest of the pipeline list behind it, 2,320 rows (PR 359, 365, 394); hires
  textures made while loading (PR 365).
- Crashes and hangs: a copy of a crash folder without photos and names,
  the player guide README.txt (PR 345, 399); what is left behind to trace a
  crash or a hang on the player's PC (PR 320, 324); the window kept running
  while Windows holds it (PR 330, 333); what is wrong with a disc image or a
  file of the game said instead of a hang (PR 309, 312, 315); saves in
  awkward places (PR 348); the heap after the test menu (PR 389).
- Controller: the wheel's force feedback, off by default (PR 383); a key
  let go no longer felt late, the pedals' range (PR 329).
- The overseas settings on one cabinet and the power-on camera check without
  the card reader (PR 317); the challenge invitation, the staff roll and
  other late screens played to (PR 331).
- Upstream merged to mkgp2-decomp a0a95254e (PR 350).

## Done in the list of 2026-12-31 (PR 248 to 284)

- Enlarged textures only while the address space has room, `space:` line
  in `gfx.log` (PR 249); the Esc menu no longer hangs on a held clock
  (PR 248), and the clock does not turn back after long holds (PR 253).
- Device lost, sleep, controllers and sound devices coming and going
  (PR 252, interruptions.md); checks on real Windows in CI without a disc
  image, UTF-8 paths and saving a file another program has open (PR 256).
- Sound: the console's filter, reverb and effect timing, checked sample by
  sample against main.dol's MusyX and the DSP's program (PR 281, census.md
  99); reviewed and run under the sanitizers with sound, and the reverb's
  cost in long silence (denormals, 80 times) taken away (census.md 104).
- The developers' screens: ScrEff Test and GetTitle no longer end the
  game (PR 265); card flow steps as direct scenes (PR 271).
- Checks: functions no play reaches called directly and compared with
  main.dol (PR 254, 255, 261, 266, 269, 274); lockstep on freed and new
  objects (PR 259, 264); 1,282 rows in the pipeline list (PR 260);
  hires_misses.py, only 2 textures with no picture, both made by the game
  (PR 283); docs/behavior and the original game's bugs measured in the
  running game (PR 277, 278, 284); card_life.py (PR 276).
- Clean-ups that removed nothing the Windows build, the launcher or the
  tools use (PR 257, 267, 268, 270, 272, 275); upstream merged to
  mkgp2-decomp 52368ebe1 (PR 273).

## Done since the 2026-12-30 list

- Windows build crash with a card at character select (sprintf stub, PR 239);
  MSAA building the pipeline list twice (PR 245); a game that ends without a
  crash report now leaves `ended:` in `gfx.log` (PR 245).
- Threads: what they share and the races found (PR 241, threads.md).
- `windows_check.py` before every merge of port/ (PR 242); made-up scenes
  drawn with Direct3D 12 in CI (PR 243).
- The upgrade from the 12-22 build and back, rehearsed under Wine (PR 247
  and this list's PR); the launcher says what to do when the game cannot
  start.

## Done since the 2026-11-30 list

- Upstream work that arrived by merge: every hand-written vtable is a real
  class (427 of 427), no game function is inline asm any more, and every
  address-named object of upstream request 10 has one name.
- Following upstream is a daily scheduled run ([`upstream_sync.md`](upstream_sync.md)).
- Looked for again and not found on 2026-12-24 (census.md 50): white smoke
  quads, cut-out edges, road colour blow-out. Open a row again only with a
  dump (F9) of the scene.
