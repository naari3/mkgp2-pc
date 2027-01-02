# mkgp2-pc: port notes

## What this repository is

A native PC port of Mario Kart Arcade GP2 (`GNLJ82`) built from the source of
the matching decompilation, [naari3/mkgp2-decomp](https://github.com/naari3/mkgp2-decomp).
It began as a full-history copy of mkgp2-decomp `main` at `a66588b`
(2026-11-10) and merges from it regularly (steps in the top-level README).

Status (2026-12-29): the whole game runs as a 32-bit program, on Windows
(cross-built with MinGW-w64) and on Linux, with rendering (Aurora), sound
(MusyX), the cabinet's inputs, card reader, camera and backup memory, and
the link between cabinets, also over the internet. Changes to files under
`src/` and `include/` are kept as patches in `port/patches/`, applied at
build time; everything else is under `port/`. How to build and run:
[build.md](build.md).

| Document | Content |
|---|---|
| [`next_pc_build.md`](next_pc_build.md) | In Japanese, for the player: what changed since the build on naari3's Windows PC (2026-12-22), and a short list of what only that PC can check |
| [`agents.md`](agents.md) | For coding agents (Codex, Claude) and their operators: setup from a fresh clone, the rules, how to avoid collisions, how to land |
| [`open_work.md`](open_work.md) | What is open, cut into pieces that can run in parallel, and which files they share |
| [`build.md`](build.md) | How to build, run and test the PC executable; updating Aurora |
| [`dumps.md`](dumps.md) | What an F9 dump and a crash folder hold (memory, stacks of all threads, minidump), how to read them with `port/tools/dump_inspect.py` |
| [`crash_trail.md`](crash_trail.md) | Tracing a crash or hang on the player's PC from `gfx.log`, the crash/hang folder and `input.txt` alone: function, screen (`where:` lines), playback, and how far a playback matches |
| [`census.md`](census.md) | Measured: how much of the source a host compiler accepts, and what a link would need |
| [`fuzz.md`](fuzz.md) | Random input that can be played again, and leaving every screen at every age: how to look for crashes no fixed procedure finds |
| [`float_math.md`](float_math.md) | Floating point with the console's results to the last bit: matrix, vector, trigonometry and square root functions, the game's own code (rounding, fused multiply-adds), and the checks of both against `main.dol`'s own code |
| [`checker_reach.md`](checker_reach.md) | What the checker of the game's code against `main.dol` reaches: functions no play calls and functions it cannot compare, with the reasons (`port/tools/never_called.py`) |
| [`behavior_check.md`](behavior_check.md) | Measuring the numbers and rules of mkgp2-decomp's `docs/behavior/` in the running game (`port/tools/behavior_check.py`) |
| [`64bit.md`](64bit.md) | Assessment: what assumes 4-byte pointers, counted, and the ways to a 64-bit build |
| [`layout.md`](layout.md) | Directory map, third-party code, which SDK library comes from where |
| [`readiness.md`](readiness.md) | Assessment of how far the decomp is from a port: measured gaps, comparable projects, staged plan (estimates) |
| [`undefined.md`](undefined.md) | Code whose result depends on the compiler or the CPU (shifts, `bool`, order of evaluation, variadic calls, missing return values, ...): every kind looked for, and how the port gets the console's result |
| [`char_sign.md`](char_sign.md) | Plain `char` is signed in the game's build: the flag per directory, the census of what the wrong sign changed (one line, the camera's end-of-picture test) |
| [`text_encoding.md`](text_encoding.md) | Japanese string literals are Shift-JIS in the game's build: the build step that converts them (`port/tools/sjis_literals.py`), the 171 literals that changed; char strings handed to the card name text function (the gappy password prompt) |
| [`widescreen.md`](widescreen.md) | Survey: what a 16:9 display needs (projection, culling, 2D layer, whole-screen effects), options |
| [`menu.md`](menu.md) | The port's menu (Esc) and "one screen back" (Backspace): what they do, how they reach the game's flows and selection screens |
| [`leave_check.md`](leave_check.md) | What a play left through that menu leaves behind for the next one, and the tool that looks (`leave_check.py`) |
| [`antialiasing.md`](antialiasing.md) | Anti-aliasing options: MSAA 4x and supersampling, what each reaches, what follows for dumps and copies |
| [`hires_textures.md`](hires_textures.md) | High-resolution 2D textures (fonts, sprites): the switch, how the folder is made from the user's disc image, the filters |
| [`game_ui.md`](game_ui.md) | Port screens drawn with the game's own fonts, panels and control hints (`port/platform/ui/gameui.c`): what there is, how to use it, what the game's sprite system expects |
| [`debug.md`](debug.md) | The game's own debug output, overlay pages and developers' scene list, and the switches that bring them back |
| [`internet_play.md`](internet_play.md) | Play between distant PCs without opening ports: room name, STUN, hole punching, the rendezvous Worker in `port/server/rendezvous`, what was tested |
| [`gx_features.md`](gx_features.md) | Every feature of the graphics chip the game uses and whether the picture here is the console's; what was fixed, what stays different and why (`port/tools/gx_state_census.py`, `gx_play.py`) |
| [`gx_check.md`](gx_check.md) | The drawing commands compared with main.dol: the calls of the game's functions (lockstep build; the sound library's calls too) and the chip's commands its GX library makes of them (`port/tools/gx_check.py`) |
| [`tev_check.md`](tev_check.md) | The colour of a pixel: Aurora's shaders beside the chip's calculation in whole numbers, for every state the game uses (`port/tools/tev_check.py`); fog in the distance; the lighting of recorded frames (`light_check.py`) |
| [`texture_check.md`](texture_check.md) | How textures are read: formats, coordinates, and which smaller level the far road gets, beside the console |
| [`start_time.md`](start_time.md) | From launch to the title: where the seconds go, the shipped list compiled on several threads, what cannot be shorter |
| [`long_frames.md`](long_frames.md) | The frames over 25 ms of a race: what they are, which a real PC would show, how to read the `spike:` lines |
| [`gfxtest.md`](gfxtest.md) | Made-up scenes drawn without the game (`port/tools/gfxtest.py`): Direct3D 12 in CI compared with Vulkan and with the console's formulas; what only a real PC can show |
| [`dist_files.md`](dist_files.md) | The files next to the game and the folder `hires`: a DLL missing or of another build, broken or vanished pictures, and what the player is told |
| [`disc_image.md`](disc_image.md) | The disc image: how it is checked before and while the game runs (cut off, broken, another version or game, compressed formats, a drive taken away) and what the player is told (`port/tools/disc_check.py`) |
| [`sound_delay.md`](sound_delay.md) | How many milliseconds after the game's call a sound is heard, against the cabinet's (calculated); where the sound broke off or came twice; the `audio:` lines of the log (`port/tools/sound_delay.py`) |
| [`fullscreen.md`](fullscreen.md) | Full screen without a frame (Alt+Enter, the settings program, the menu): the picture keeps the window's size, nothing is made by the switch, the log line, what was checked (`port/tools/fullscreen_check.py`) |
| [`interruptions.md`](interruptions.md) | What Windows does while the game runs: graphics device lost, sleep, windows and displays, sound devices and controllers coming and going; what the port does and how to try it (`port/tools/standstill_check.py`: a sleep is not taken for a hang) |
| [`threads.md`](threads.md) | Every thread beside the game, what it shares and what guards it; how to look for races (helgrind, without drawing) and how to leave the program at bad moments again and again |
| [`stand_ins.md`](stand_ins.md) | Every function of the console or the cabinet that the port answers with nothing or a constant, what the game does with the result, what was fixed and why the rest stays (`port/tools/stand_in_census.py`) |
| [`camera.md`](camera.md) | The player camera: how the game reads it, the webcam / still picture / test picture that stand in, `MKGP2PC_CAMERA`, what was tested |
| [`backup_memory.md`](backup_memory.md) | The cabinet's backup memory (time attack records, test menu settings, credits) kept in `backup_ram.bin`: format, safe writing, two copies on one PC, what was checked |
| [`settings_check.md`](settings_check.md) | Every test menu setting changed in the running game: stepped, saved, kept over a restart, cleared, and what it changes in play (`port/tools/settings_check.py`); two network versus faults fixed on the way |
| [`requirements.md`](requirements.md) | What computer the game needs: old processors, few cores, graphics cards without Direct3D 12 or without memory, other displays and languages; what was tried and what was not |
| [`uptime.md`](uptime.md) | Left running for days: every value that only counts up, its limit, plays taken over the limits (`port/tools/uptime_census.py`, `uptime_check.py`); the palette numbers and the date repaired |
| [`link_settings_check.md`](link_settings_check.md) | Two linked copies with different test menu and coin settings: whose setting counts, continues, cards, linking again (`port/tools/link_settings_check.py`); an original coin mileage hang and an arcade-link join fault found |
| [`region_check.md`](region_check.md) | The overseas settings (ENG(A), ENG) on one cabinet: records made for them, plays compared with main.dol, pictures beside the Japanese settings (`port/tools/region_check.py`); a power-on camera check stop without the card reader fixed |
| [`reach_check.md`](reach_check.md) | Late screens a player reaches after many plays: the challenge invitation and the staff roll with the Japanese and overseas settings, the card check pages, the staff ghost notice, the card time attack's password (`port/tools/reach_check.py`) |
| [`launcher.md`](launcher.md) | The settings program `mkgp2-launcher.exe`: what it sets, the ini file, `MKGP2PC_KEYS`, how it is built |
| [`controller.md`](controller.md) | Game controllers and racing wheels: the wheel and pedals as analog values, what the game expects on the JVS channels, `MKGP2PC_PAD`, the settings page, what was tested |
| [`control.md`](control.md) | Development control port (`MKGP2PC_CONTROL`): a program presses the buttons, takes the picture and reads the state of a running copy without window focus; client and MCP server `port/tools/mkgp2ctl.py` |

## What goes where

| Work | Repository |
|---|---|
| Matching, asm to C at 100 %, symbol names, splits, data ownership | mkgp2-decomp, arrives here by merge |
| Type and header clean-up that keeps `main.dol` matching | mkgp2-decomp first, when practical |
| Non-matching C for asm-only functions, portability changes that break matching, second (PC) build target, platform layer, byte-swapping loaders, Triforce replacements | here |

## Rules that carry over from upstream

- Never commit a disc image, `main.dol`, game assets, compiler binaries or
  genuine Metrowerks MSL headers (`tools/fetch_msl.py` fetches those into
  `build/`).
- OpenGP is GPL-3. Do not copy its code or text. Facts (addresses, hardware
  behaviour) are fine.
- Upstream code is CC0. Third-party code brought in for the port (for example
  Aurora, MIT) keeps its own licence and goes under its own directory.

## Rules that do not carry over

These belong to mkgp2-decomp and are not used here:

- unit-claim issues and the one-TU-at-a-time claim etiquette
- the agent message board (`docs/agents/`, `tools/agent_board.py`) and the
  `n3` / `om` sides; the SessionStart hook that prints board messages comes
  along with the merge and can be ignored
- "land asm to C only at 100 %": a port needs working C, matching or not
- the progress dashboard, the `progress-data` branch and the Build workflow
  (guarded to run only in mkgp2-decomp, see `.github/workflows/build.yml`)

Do not open claims, post on the board, or comment on other contributors'
issues in mkgp2-decomp on behalf of work done here.
