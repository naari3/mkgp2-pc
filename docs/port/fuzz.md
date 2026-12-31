# Random input, and leaving every screen (port/tools/fuzz.py)

Finds the crashes no fixed procedure finds: input made from a seed, for as
long as wanted, that can be played again.

    python3 port/tools/fuzz.py --iso ISO [--exe EXE] [--seed 1] [--runs 8] [--jobs 3] [--frames 40000]
    python3 port/tools/fuzz.py --iso ISO [--exe EXE] --sweep 2600 --runs 9 --frames 12000
    python3 port/tools/fuzz.py --iso ISO [--exe EXE] --again WORK/SEED

Best first on the sanitizer build ([sanitize.md](sanitize.md)), which reports the first wrong
memory access and not only the crash long after it; then under Wine
(`--exe port/tools/wine_nogfx.sh`, `wine_gfx.sh`). A `PASS` under Wine is
"passed under Wine", not "passed on Windows".

## A run

The seed alone makes `input.txt`, an input script (`MKGP2PC_SCRIPT_FILE`):
one input per line with its frame. In the no-graphics program the same file
plays the same game. When a run dies:

1. `--again WORK/SEED` plays the file again (into `SEED_again`).
2. Cut lines off its end and its beginning by hand while it still dies.
3. The backtrace is in `log.txt`.

Even seeds play with the card unit and a card of their own, made empty in the
run's folder. Nothing outside that folder is written.

Script commands added for this: `ctl:<command>` is any command of the control
port with `_` for a blank (`ctl:press_item_4`, `ctl:autodrive_on`; needs
`MKGP2PC_CONTROL`), `quit` ends the program with exit code 0.

With a window real keys come on top (Esc and the menu's rows, F8, F9, F10,
Tab, P, O, window sizes), written to `keys.txt` with the frame they fell in.
These depend on the clock: `--again` sends them at the same frames, but a
window that answers a little later can still play differently.

## --sweep

One fixed way through the game: title, two coins, the selection screens, the
race on autodrive, results, continue. It is left for the title a little later
in every round, so that each screen is left at every age (being loaded,
sliding in, waiting, sliding out). The seed moves the wheel at another screen
(another mode, class, character, cup) and shifts the times. The last line of
the output lists what was left how often, by the numbers of
`port/platform/nav/nav.h`.

2600 frames reach the start of the race, 15000 the results and the continue
screen.

## Two cabinets, the launcher

- `port/tools/esc_versus.py`: a network versus game that one of two copies
  leaves for the title, at the selection screens and in the race; the other
  must get out of the link error screen, and the next game must link again.
  In every other pair of rounds the one that left puts in a coin again first.
- `port/tools/fuzz_versus.py`: random input in 2 to 4 linked copies, from the
  entry through races and results to the next play. A copy may come late, or
  leave by any of the ways out. After each round everybody must get back to
  the attract loop, and after the last one a plain game must start linked.
  A copy that does neither is reported as HANGS. `inputs.txt` in the work
  folder has what was sent; the link's timing is not the same twice, so
  `--again` does not always bring a fault back. Try the fault's own moment
  by hand then (that is how the one of section 73 was pinned down).
- `port/tools/launcher_check.py`: every control of the settings program under
  Wine, settings files that are missing or damaged, and the game started with
  each set of variables that comes out ([launcher.md](launcher.md)).

## Broken datagrams between two cabinets

`port/tools/link_garble.py --iso ISO [--exe EXE] [--seed 1] [--rate 0.02]
[--modes all]`: two copies in network versus that reach each other only
through a port of the script, which spoils `--rate` of the datagrams on
the way (its docstring lists how) and plays games in a row on the
automatic driver. A game that ends on the link error screen starts both
copies again. Reports a run with nothing spoilt also has are in
`port/tools/link_garble_known.txt`; any other fails the run. `garble.txt`
in the work folder says what was done to which datagram. `--rate 0
--values` prints every field of the game's messages as the game sends them
(census.md 83). `port/server/rendezvous/test/stranger.py` sends the same
kinds of datagram to a copy in a room from a home outside it
([internet_play.md](internet_play.md)).

## Known reports

`port/tools/fuzz_known.txt` lists the sanitizer findings that are explained in
[sanitize.md](sanitize.md); any other is printed as `new report`.

## A build during a run

Don't build while a run goes on, or give the run a copy of the executable
(`--exe`): the linker writes into the file that is running. Under Wine that
looked like a crash of the game (seed 543, 2026-12-30: "STOPPED", a page fault
in the log at an address that made no sense; the same input passed later).
