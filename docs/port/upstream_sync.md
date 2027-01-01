# Following mkgp2-decomp

mkgp2-pc is mkgp2-decomp plus `port/` and `docs/port/`. The decompilation
keeps moving (units are joined and renamed, data gets names and types,
classes come back), and the port follows by merging it. This page is the
procedure; what each sync ran into is in [`census.md`](census.md)
(sections 42, 48, 49, 53 to 59, 71).

The rule for the result: the merged build gets through everything the build
before the merge got through. CI in this repository builds the port's own
code only and never links the game, so a green CI says nothing about a
sync; the checks below do.

## Steps

1. **Pin one upstream commit.** Upstream's main moves several times an hour.
   Fetch, note the commit, merge that one; later commits wait for the next
   sync.

   ```
   git fetch upstream main
   git merge <commit>
   ```

   Conflicts are almost all in files this repository does not change on
   purpose (`src/`, `include/`, `config/`, `tools/`, `docs/` outside
   `docs/port`): take upstream's side, and delete what upstream deleted.
   After the merge `git diff <commit> -- src include config tools` must be
   empty. Files of the port (`port/`, `docs/port/`, the notes at the top of
   `README.md`, `AGENTS.md` and `CLAUDE.md`, the `if:` in
   `.github/workflows/build.yml`) keep this repository's side.

2. **Build the commit before the merge in a second worktree**
   (`git worktree add ../pc-base <old main>`, then the no-graphics link of
   step 5 there). Its `build/pc-census/stubs.c` is what step 6 compares
   with.

3. **Names the port uses.** `port/` names game functions and data
   (`g_vsMyPcb`, `MainGameLoop`). What upstream renamed since the last sync:

   ```
   python3 port/tools/upstream_names.py <old main> --apply
   ```

   maps every name that left `symbols.txt` to the name now at its address
   and rewrites the port's sources. `--docs` covers `docs/port` as well;
   without `--apply` it only lists.
   In a patch only the added lines are rewritten, file names are left
   alone, and names behind the linker's `__wrap_` / `__real_` prefixes are
   found too. Read the diff afterwards all the same: a comment that names a
   file by a function's old name is now wrong in a new way, an old symbol
   with the name of an ordinary word (`dtor`, 2026-12-28) is replaced
   wherever the word stands, and a name with template brackets cannot be
   written into C source (the code that defined such a name is probably
   not needed any more; see what the link asks for).

4. **Patches.** `port/patches/<source path>.patch` name upstream files.
   Upstream's `docs/notes/unit_moves.md` and `function_renames.md` say where
   code went.

   ```
   python3 port/tools/patch_edit.py apply
   ```

   lists the patches that no longer apply.

   ```
   python3 port/tools/patch_retarget.py <old main> port/patches/src/game/X.cpp.patch ...
   ```

   merges each of those with the new source (three ways, from the file as
   it was patched before the merge) and settles what it can. For what it
   leaves (conflict markers in the file, or `GONE` for a file upstream
   removed): find the code's new place, make the same edit there by hand,
   or see that upstream has made the patch unnecessary (upstream lists
   those in its `docs/open_work.md`) and restore upstream's file. Then

   ```
   python3 port/tools/patch_edit.py save
   ```

   turns the edits back into patch files and restores the tree. Update the
   table in [`upstream_requests.md`](upstream_requests.md), "Port-side
   source patches".

   Then the functions the port defines in place of the game's
   (`port/patches/replaced.txt`):

   ```
   python3 port/tools/source_patches.py --check
   ```

   says `CHANGED` for each one whose definition upstream changed (the build
   stops on it too). Read the new definition, bring the port's (named on the
   line) along, and write the hash `--rehash` prints into replaced.txt.

5. **Compile and link without graphics.**

   ```
   python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --link
   ```

   Units that no longer compile for the host: a correction that is the same
   program under MWCC (a missing `extern "C"`, a prototype that disagrees
   with its definition) belongs upstream, and upstream checks for these
   before each push now (`tools/host_check.py` there). What only the PC
   needs is a patch here. The link stops on a unit that does not compile
   (`NOT BUILT` in the output, the compiler's text in the unit's
   `.abi-error` file in the build folder) and on constructor or destructor
   bridges with nothing behind them; those are named in its output.

6. **What the merge lost.** A link that succeeds proves little: every name
   nothing defines is filled with a stub. Four comparisons, all of which
   found faults in the 2026-12-23 sync (and `stub_diff.py` again a day
   later, [`census.md`](census.md) section 49). The two censuses that read
   the build folder read every file in it: after upstream renamed or
   removed units, delete `build/pc-*/src__*` of sources that no longer
   exist first.

   ```
   python3 port/tools/stub_diff.py ../pc-base/build/pc-census/stubs.c
   python3 port/tools/anchor_census.py
   python3 -I port/tools/arity_census.py
   python3 -I port/tools/arg_order_census.py
   ```

   - The CI job `linux-game` (since 2026-12-29) links the no-graphics build
     and compares its stubs with the list in `port/tools/stubs_nogfx.txt`.
     When a sync changes the stubs for a good reason, write the list again
     in the same pull request:
     `python3 port/tools/stub_diff.py --list build/pc-census/stubs.c > port/tools/stubs_nogfx.txt`.
   - `stub_diff.py`: LOST DATA and LOST CODE must be empty. Lost data is
     usually a compiler literal another unit refers to by its label. Better
     upstream: a named object that both units use. Until then define the
     label, with the image's value, in a C file of `port/platform/runtime`.
   - `anchor_census.py`: readers that go from one data object to its
     neighbours ("the string 0x1298 bytes after this table"). Lines marked
     MISSING are neighbours this build does not define; the reader has to
     name its object instead (upstream, or by a patch).
   - `arity_census.py`: calls with fewer arguments than the definition
     takes. New entries are mostly a struct passed by value on one side and
     by address on the other (the same call under MWCC, two different ones
     here): a patch with a `_ByValue` or `_ByAddress` wrapper.
   - `arg_order_census.py`: compare its list with the old worktree's and
     read the new entries that are not destructors.

   Then compare the build with `main.dol` itself (the disc image is needed,
   nothing is run, 15 seconds):

   ```
   python3 port/tools/dol_check.py --iso <image> --static
   ```

   For each game function it compares the functions it calls, the slots of
   virtual tables, the variables and the offsets in structures with the
   console's machine code. The decomp's own build is `main.dol` byte for
   byte, so whatever differs came in on this side: a patch taken over
   wrongly, a name wired to another symbol, a header of `port/compat`, a
   virtual slot moved by `mwcc_cxx_abi.py`. It would have shown the fault of
   the syncs from 12-28 to 12-30 (19 units asked for "held" instead of
   "pressed", census section 63) at once, with 53 lines. Read each line as follows:

   - `slot 24 only here` with `slot 20 only in main.dol`: another virtual
     function is called. Look for a class description missing in the unit
     (`.abi-notes`), then at the patch.
   - `calls X only here` / `only in main.dol`, `uses V ...`: compare the
     function with `src/` of the decomp, then its patch.
   - `offset 9c only in main.dol`: a member is never read or written here.
     Mostly a loop MWCC unrolled (offsets at equal distances); otherwise
     another member is used, or the structure's layout differs.
   - `no longer there`: take the line out of
     `port/tools/dol_census_known.txt`. After a rename upstream the same
     line comes back under the new name: rename it there.

   A difference that is none goes into `dol_census_known.txt` with its
   reason, in the same pull request. It must print 0 differences.

   Also read `build/pc-census/data_layout.notes`: objects that could not be
   put at their original distance from their neighbours, and why.

7. **Play.** The disc image is needed from here on.

   ```
   python3 port/tools/sync_smoke.py --iso <image>
   ```

   runs a solo race to the goal, a race left to run out of time and a linked
   versus race of two copies, each to the attract loop with no input after
   the goal (which passes the card question and its time-out), on the
   no-graphics executable in a few minutes. Then build the full executable
   (`port/docker/build-linux32.sh`, [`build.md`](build.md)) and run the same
   with `--exe build/pc-gfx/cmake/mkgp2-gfx`. A crash is debugged fastest on
   the no-graphics one: start it under `gdb` with `MKGP2PC_CONTROL` set and
   drive it with `port/tools/mkgp2ctl.py`.

   Then the pictures, under two minutes a build on four cores: copy the full executable of main
   from before the merge aside (build it first if there is none), and after
   the merge take the same pictures with both and compare them
   ([census.md](census.md) 93):

   ```
   python3 port/tools/screen_check.py shoot --exe <main before>/mkgp2-gfx --src <main before, a revision> --plays quick --out shots/before
   python3 port/tools/screen_check.py shoot --exe build/pc-gfx/cmake/mkgp2-gfx --plays quick --out shots/after
   python3 port/tools/screen_check.py compare shots/before shots/after
   ```

   An upstream sync should change names and types, not what the game
   does, so every picture should be the same (`0 plays differ`). Where one
   differs, look at its `*_ab.png` (before and after side by side) and
   find the change that did it before merging: some syncs of December did
   change the picture through the port's compilers (census 93: two of
   them mended screens, two moved the random numbers), so a difference is
   not by itself a fault, but it must be explained. The pictures stay on
   the machine.

   Then the game's functions against `main.dol` while the game runs
   ([`float_math.md`](float_math.md), "The check of the game's code"), on
   every sync:

   ```
   python3 port/tools/dol_check.py --iso <image>
   ```

   builds the lockstep executable and makes six plays with it at the same
   time: a solo race, a race that runs out of time with a continue, the
   attract loop, the test menu, one challenge game and a race in which the
   items that stick to a kart are handed out (`--versus` adds a linked
   race). About 15 minutes with the build. `--more` (by hand, not on
   every sync) adds the long plays. It finds what the
   comparison without a play cannot: a wrong operator or order of operands,
   two arguments swapped, another value in a table. Known differences are in
   `port/tools/lockstep_known.txt`, each with its reason; the report must
   list nothing under "new".

   Last, the Windows executables under Wine, required before the merge
   ([`agents.md`](agents.md), "Landing"; packages: heads of
   `port/tools/wine_nogfx.sh` and `wine_gfx.sh`, installed BEFORE the Windows
   link):

   ```
   python3 port/tools/windows_check.py --iso <image> --build --with card
   python3 port/tools/float_ops_diff.py
   ```

   The first line builds the four executables, then runs the self-test, one
   round of the attract loop, a solo and a linked race, the comparison of
   pictures and the motion check (a race whose karts and random numbers
   must match `port/tests/motion/gp.ref`; a sync should never move them, and
   if one does, find the upstream change that did, as for the pictures:
   [`crash_trail.md`](crash_trail.md), "The motion check"), and, with
   `--with card`, the short play with the card (a card bought, a race to the
   goal, the card written: `port/tests/motion/card.ref`; some 8 minutes more
   beside the 12 of the rest, so a pull request's check leaves it out). The second compares the float operations of the two builds (0
   must differ). Alone on the machine, or the races take
   twice as long. This is where a fault only Windows has shows: another
   calling convention, structure layout or C library. A name the Windows link
   stubs on purpose goes into `port/tools/stubs_win.txt`
   (`port/tools/stub_diff.py`), or CI fails.

8. **Pull request, CI, merge.** Say in the pull request what was run and on
   which system: "built for Windows", "runs under Wine without graphics" and
   "runs on Windows" are three different things.

## What to tell upstream

Files that carried a port patch are awkward for upstream to rename or join:
the next sync has to carry the patch over by hand. After a sync, tell the
decompilation's threads which patches were dropped (those files are free
again) and which files carry one now; the list is the directory listing of
`port/patches`.

Corrections that belong upstream (host-neutral, same objects under MWCC) go
there as a pull request, not into `port/patches`.

### What the patches are (2026-12-31, all 61 read)

- **Three went upstream** because the source could be written so that it is
  right on both machines and still matches: `clEnemyThink.cpp`
  (`Vec3c::Normalize` in place of three products under casts, which only
  said "not fused"; and a debug line whose arguments were not in the order
  of its format, which nobody sees on the PowerPC, where floats travel in
  registers of their own), `clLiveTest.cpp` and half of
  `clItemBoxManager.cpp` (`Vec3c::Dot`). A patch that only keeps MWCC from
  fusing is a sign that the source is not the original's: look for the
  inline function first.
- **One was not needed any more**: `PathCursor.cpp`, whose square root
  `mwcc_fmadd.py` gets right by now.
- **The rest is for the PC**: places that read stale registers or stack
  words, tables too short for the last characters, the byte order of loaded
  data (`PORT_DATA_LOADED`), threads that really run at the same time, the
  menu, the link over the internet, guards for the developers' pages. None
  of them has a form that matches main.dol, as they do something else than
  the arcade program.
- Functions the port adds to a file stand in `port/patches/parts/*.inc`
  since then; the patch only includes them. Compared after the preprocessor:
  the same text as before for the nine files whose code was only moved.
