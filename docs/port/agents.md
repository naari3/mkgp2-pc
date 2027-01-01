# mkgp2-pc: notes for coding agents (Codex, Claude, ...)

This is the page `AGENTS.md` at the repository root sends you to. It is
written so that many agents can work here at once without being told anything
else. Detail lives in the pages it links; what is open is in
[`open_work.md`](open_work.md).

mkgp2-pc is the native PC port of Mario Kart Arcade GP2 (`GNLJ82`). The game
sources under `src/` and `include/` come from the matching decompilation
naari3/mkgp2-decomp by merge and are NOT edited here. Everything the port
adds lives under `port/` and `docs/port/`.

## 1. Set up a fresh clone

Nothing copyrighted is in the repository. To build you need no disc image; to
run you need your own image of the game.

1. `git submodule update --init port/extern/aurora`
2. Linux (64-bit Ubuntu 24.04 is what was measured) or Windows with WSL 2
   and docker. The executable is a 32-bit program on both.
   - Linux: `port/docker/build-linux32.sh` builds everything in order
     (Aurora, MusyX, the game objects, `build/pc-gfx/cmake/mkgp2-gfx`). Its
     header lists the packages. About 20 minutes from an empty tree.
   - Windows executable: cross-built on Linux. On a Windows PC run
     `.\port\docker\wsl-build.ps1` (builds `origin/main`; `-Ref <branch>`
     for a branch of your clone, committed work only). Result:
     `build\pc-gfx-win\dist` with `mkgp2-launcher.exe`. On Linux:
     `port/docker/build-win32.sh` with the packages of
     `port/docker/Dockerfile`.
   - No-graphics bring-up build, the fastest loop for game-logic faults:
     `python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --link`
     then `MKGP2_ISO=/path/to.iso build/pc-census/mkgp2-nogfx`.
3. Run: `MKGP2_ISO=/path/to/the.iso build/pc-gfx/cmake/mkgp2-gfx` (Linux), or
   the launcher on Windows. Without a display: under Xvfb with
   `SDL_AUDIODRIVER=dummy`; `MKGP2PC_FRAMES=N` exits after N frames;
   `MKGP2PC_SCRIPT_FILE` feeds inputs (census.md section 16);
   `MKGP2PC_FAST=1` drops the frame limit.
4. All of it, with the settings and the reasons: [`build.md`](build.md).

The matching build of the repository root (`configure.py`, `ninja`,
`main.dol`, CodeWarrior, `tools/fetch_msl.py`) is upstream's and is not
needed for port work. Its CI workflow is switched off in this repository.

Many agents on one machine: one `git worktree` (or clone) per agent with its
own `build/`. Aurora (inside `build/pc-gfx/cmake`, `build/pc-gfx-win/cmake`)
is the slow part and does not depend on the game. The game's units are
compiled again only where their inputs changed (docs/port/build.md, "What is
rebuilt").

## 2. What to read, in this order

1. [`README.md`](README.md): what belongs here and what belongs upstream, and
   the index of every page in this folder.
2. [`open_work.md`](open_work.md): open pieces and which files they share.
3. [`build.md`](build.md) and [`census.md`](census.md). census.md is the
   running log of the bring-up: every fault found so far, its cause and the
   fix, numbered by section. Search it before diagnosing anything; many
   "new" faults are a known family (vptr position, byte fields inside word
   tables, char sign, Shift-JIS literals, data another unit reaches under a
   second name).
4. The page of the area you touch: `cabinet_link.md`, `internet_play.md`,
   `launcher.md`, `menu.md`, `game_ui.md`, `widescreen.md`,
   `hires_textures.md`, `antialiasing.md`, `controller.md`, `camera.md`,
   `backup_memory.md`, `text_encoding.md`, `char_sign.md`, `debug.md`,
   `dumps.md`, `cxx_abi_decision.md`, `64bit.md`.

## 3. Rules

- **Game sources are not edited here.** A PC-only correction to a file under
  `src/` or `include/` is a unified diff `port/patches/<source path>.patch`,
  applied to a copy at build time (`port/tools/source_patches.py`). Make the
  patch against the file as it is on `origin/main`. A patch whose context no
  longer matches stops the build on purpose. Whole functions the port adds
  go into `port/patches/parts/<unit>.inc`, which the patch includes.
- **What goes upstream instead.** A change that is also right for the
  original program and leaves the MWCC objects byte-identical (a wrong
  prototype, a type, a host-neutral rewrite, an error in the source) belongs
  in naari3/mkgp2-decomp first and arrives here by merge. Write it up as a
  numbered request in [`upstream_requests.md`](upstream_requests.md); if you
  also work in mkgp2-decomp, land it there under its rules (its
  `AGENTS.md`). PC-only behaviour never goes into mkgp2-decomp.
- **Stay 32-bit** ([`64bit.md`](64bit.md)): the game's structures and the
  disc data assume 4-byte pointers.
- **`port/platform` must not call a function defined in `port/gfx`.** Linux
  links it; the Windows link fails. The other direction is fine.
- **Names.** Port-only C identifiers start with `mkgp2pc_`, macros and
  environment variables with `MKGP2PC_`. Game and SDK names stay as upstream
  has them. A new switch is documented in the page of its area and, when a
  player would set it, added to the launcher ([`launcher.md`](launcher.md)).
- **Never commit**: a disc image, `main.dol`, any game asset or anything
  derived from one (textures, upscaled texture packs, sounds, fonts cut from
  the game), memory card or magnetic card files, dumps and crash folders
  (`dumps/`, `gfx.log`, minidumps), compiler binaries, genuine Metrowerks
  headers. This repository is public.
- **GPL sources are for facts only.** Dolphin and OpenGP are GPL: read them
  for hardware behaviour and addresses, never copy code or text, and cite
  what you learnt in the docs page. Third-party code that is brought in
  keeps its licence and its own directory (Aurora, MIT, is a submodule).
- **Say what was verified, and where.** "Linux, headless, 900 frames",
  "Wine", "Windows 11, D3D12, played one race". Never write that a fix works
  on Windows when it only ran on Linux. A Linux link does not prove the
  Windows link.
- **A build must never lose a feature an earlier build had.** If you remove
  or replace something a player could use, say so in the PR and the docs.
- **The real cabinet is the reference.** When the port and an emulator
  agree but a report from the cabinet differs, the cabinet is right.
- **Write it down.** A fault found and fixed gets a section in `census.md`
  (next free number; take the number at the last rebase before the PR, not
  when you start) or the page of its area: symptom, how to reach it, cause,
  fix, what was checked. A tool goes under `port/tools/`.
- The unit-claim issues, the agent board (`docs/agents/`,
  `tools/agent_board.py`) and the "land only at 100 %" rule are
  mkgp2-decomp's and do not apply here. Do not open claims or post on the
  board for port work.

## 4. Avoiding collisions

There are no unit claims here; the unit of work is one bug or one feature.

- **One piece = one GitHub issue = one branch = one pull request.** Before
  starting, look at the open issues and pull requests of this repository; if
  nobody has the piece, open an issue with a title that names it and assign
  yourself. Close it when the PR merges or when you stop.
- **Hot files.** Almost every piece wants one of these, so keep the edit
  small, rebase right before the PR and expect to resolve a conflict:
  `port/gfx/video_aurora.c`, `port/gfx/gx_shim.cpp`,
  `port/tools/link_census.py`, `port/launcher/launcher.c`,
  `port/platform/triforce/netlink.c`, `port/docker/build-win32.sh`,
  `docs/port/census.md`, `docs/port/build.md`, `docs/port/launcher.md`,
  `docs/port/README.md`. New code goes into a new file where it can.
- **Merging upstream** (`git merge upstream/main`, steps in the top-level
  README) touches the whole tree and can break patches. One agent at a time
  does it, as its own PR, with a full Linux and Windows cross build. Do not
  fold it into a feature PR.
- **Submodule and Dawn package bumps** are their own PR too.

## 5. Landing

Pull request against `main`, from a branch (or a fork if you have no push
access). The "Port build" workflow runs when `port/` changes. In the PR say
what the change does, how to reach it, and what was verified on which
system. naari3's own threads merge their PRs themselves once CI passes; an
outside contributor's PR is merged by naari3 or as naari3 has arranged with
that contributor.

**Before the merge, the Windows build under Wine.** Every pull request that
changes something under `port/` that goes into the executables (sources,
patches, hooks, build scripts and settings) or merges upstream passes

```
python3 port/tools/windows_check.py --iso <image> --build
```

on the commit that is merged, and the pull request says so ("passed
windows_check.py under Wine"), with what was left out and why. It starts the
Windows executables without and with graphics: the self-test, one round of
the attract loop, a solo race, a linked race of two copies, and 28
pictures (texts included; the last plays with MSAA 4x and with enlarged
textures at 16:9) compared with those of the Linux build, and the pause
and the Esc menu opened and closed where the game is busy (stop_check.py),
and the motion check: a race by script whose karts and random numbers must
be those of `port/tests/motion/gp.ref` on Linux and under Wine
(motion_check.py; a change that moves them on purpose writes a new
reference with `--update` and says why, [`crash_trail.md`](crash_trail.md),
"The motion check"); about twelve minutes after the build. CI cannot do this, as it has no disc image: from
PR 229 to PR 239 every Windows build stopped in the attract loop while CI and
all Linux checks were green. Documents, tests and tools that are not part of
a build are exempt. Without a disc image at hand, say so in the pull request
and ask a thread that has one. Passing under Wine is not passing on Windows.

A function of the C library or the system that behaves differently on the
two systems, or that a change starts to use, gets a line in the self-test
(`port/platform/debug/selftest.c`, `port/selftest/game_side.cpp`;
[`build.md`](build.md), "The self-test"): CI runs that on Windows itself.

## 6. Diagnosing

- F9 in the running game writes a dump folder (frame picture, memory, stacks
  of all threads, the input script up to that frame); a crash writes a
  crash folder. [`dumps.md`](dumps.md), `port/tools/dump_inspect.py`.
- Driving a running copy from a program, without window focus (buttons,
  picture, state; two copies side by side): `MKGP2PC_CONTROL=<port>` and
  `port/tools/mkgp2ctl.py`, [`control.md`](control.md).
- A dump replays: feed its `input.txt` through `MKGP2PC_SCRIPT_FILE`, its
  `backup_start.bin` through `MKGP2PC_BACKUP_FILE`, its `card_start.bin` as
  the card, and its `trail.bin` through `MKGP2PC_TRAIL_FILE`; with the trail
  the race comes back to the bit on the same machine, a linked copy's too,
  without the other copies ([`crash_trail.md`](crash_trail.md), Step 3).
- gdb: `port/tools/gdb_hsd.py`. Never `call` a game function from gdb; the
  process gets stuck.
- Sweeps: `port/tools/round_sweep.sh` (every cup and round of a solo Grand
  Prix, through the menus into the race; run it after a change to course
  loading), `port/tools/cup_sweep.sh` (every cup and course in the demo
  loop), `port/tools/pipeline_sweep.sh`.
- The game's own debug output, overlay pages and scene list:
  [`debug.md`](debug.md) (`MKGP2PC_DEBUG`, F3/F4).
- Census tools for whole families of faults: `port/tools/*_census.py`
  (vptr layout, tail padding, char sign, data width, pointer width, argument
  order).
