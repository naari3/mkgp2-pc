# What the checker of the game's code reaches

The checker of [`float_math.md`](float_math.md) ("The check of the game's
code") compares a game function only when a play calls it, and only when the
console's code for it can run to its end under the interpreter. This page
lists what is left out, and why, so that a function missing from the
comparison is a known case and not a surprise. Linux, no graphics.

    python3 port/tools/lockstep_check.py report             # called, compared, differing
    python3 port/tools/lockstep_check.py report --stopped   # why the rest were given up
    python3 port/tools/never_called.py                      # game functions no play called, grouped

`never_called.py` reads the plays' `notes.*.sum` (by default those in
`build/lockstep/`; `table` empties it, so keep copies of earlier plays' notes
and name them with `--notes`) and `main.dol` itself:
which functions and tables of `main.dol` refer to each function, found by
address (branches, `lis`/`addi` pairs, words in data, small data through
`r2`/`r13`), so it needs no listing from the decomp and no names that
match. Its full list goes to `build/never_called.txt`, one line per
function with the called functions that lead to it.

## Numbers (2026-12-31, main after PR 223)

All the plays of `dol_check.py --more` and the linked ones together (every
Grand Prix course, the time attack once per cup, every item, the challenge
games, the developers' flows, the test pages with the hidden ones, the
card faults with and without a card, versus with two and four cabinets and
a time-out, the linked plays of `extra_plays.py netplays`). The Grand Prix
and time attack plays of `sanitize_play.py` went to one course only: in a
build without the address sanitizer its write of the course choice was
refused, and the result lines looked normal (found 2026-12-31). The other
courses' own functions (their gimmicks, map effects) are among the never
called until those plays are run again:

| | functions |
|---|---|
| game functions in `main.dol` (units under `game/`) | 5,470 |
| called by some play | 4,154 |
| never called | 1,316 |
| functions the checker watches that some play called | 3,147 |
| of those, compared at least once | 2,854 |
| called, never compared | 293 |

(The first three rows count the game's units only; the last three every
function the checker watches, the libraries included.)

## Called but never compared

`report --stopped`, by the first thing that stopped the console's side:

| Reason | Functions | What it is | Can it be compared? |
|---|---|---|---|
| calls `DVDOpen` | 153 | The loaders (`TEXLoadPalette`, `ResourceSlot::Load`, the `clRom` constructor, item panels) | No. The port converts what it loads in place (`PORT_DATA_LOADED`, the patched `DVDLoad.cpp`); the console's code would read the bytes before that. |
| calls `DVDReadAbsAsyncPrio`, `__DVDGetIssueCommandAddr`, `exi_connect2`, `__DVDSetOptionalCommandChecker` | 58 | The network library (`AcSock`, `NetSock`), which reaches the cabinet's network board through the disc interface | No. The port's link layer (`port/platform/triforce/netlink.c`) takes its place. |
| calls `__construct_new_array`, `__destroy_new_array` | 29 | `new T[n]` and `delete[]` of classes with a destructor (`DigitPanel`, `InputCmd`, `clNormal3DNodeManager`, the effect pool) | No. MWCC puts 16 bytes (element size, count) in front of the array, clang its own cookie; the two sides allocate other sizes and return other addresses ([`../notes/port_abi.md`](../notes/port_abi.md), request 20). |
| calls `SIIsChanBusy`, `AmExi_WaitIdle`, `DVDClose` | 25 | Waits for the inputs and the boards; closing a file | Since 2026-12-31 the interpreter answers them as the port does (not busy, done, closed). Most of these functions then stop at the transfer itself: `SITransfer` (the input board) and `AmExi_ReadBlock`/`AmExi_WriteBlock` (the backup memory), which the port's stand-ins answer (`port/platform/triforce/`); not comparable. |
| calls `VIWaitForRetrace` | 8 | The end of a frame (`Frame_PostDrawOverlay`) | No: the port's `VIWaitForRetrace` runs the retrace callbacks, which change `HSD_VIData`; answered as a plain wait, `Frame_PostDrawOverlay` differed on every call. |
| uses `protopool$140` | 1 | `ZlibInflate_BufferToBuffer` (over a thousand calls in a play): zlib allocates through MSL's `malloc`, whose pool the port does not have (it uses the C library's) | Not yet. It would need the interpreter to take memory for `malloc` from the port's heap and give it back on `free`. |
| uses `lbl_806D1904` | 1 | `DriveBehavior`'s constructor: a static of MSL's `<deque>` | No: the port has its own `<deque>` (see the known differences). |
| calls `OSInitFont`, `PPCMfhid0`, `ARInit`, `sndStreamAllocEx` | 5 | Once at start: the boot checks, the sound system | No: hardware and the sound library, which the port supplies itself. |
| more arguments than the registers hold | 1 | `SprScene::Draw` (nine floats; over six thousand calls in a play) | Yes, since 2026-12-31: a float past `f8` goes to the stack as MWCC puts it (0 differences in the daily plays). |
| calls through a pointer, steps to address 0 | 13 | Calls through a pointer the interpreter cannot follow yet | The HSD side's work (pointer calls). |

## Never called

`never_called.py` puts each of the 1,316 in one group:

| Group | Functions | Meaning |
|---|---|---|
| developer screens | 374 | Every called function that leads to it belongs to the developers' screens (the debug scene list: `clYokome`, `clEzTop`, `clMiyazaki`, `clHidaka`, `DbgMenu`; [`debug.md`](debug.md)). A cabinet never shows them. |
| branch | 331 | A function the plays called refers to it; the plays never took that path |
| not watched | 298 | The port has no body of its own for it (no line in the checker's table): expanded into its callers by clang (`auto_ptr` destructors, small accessors, `__sinit_*`), or replaced by the port (`OSReport`, `DebugPrintf`, `OSPanic`). Not countable. |
| virtual, class never used | 165 | Only in a virtual table of a class no play used at all |
| virtual, class used | 81 | Only in a virtual table; the class was used, that slot never called |
| data only | 53 | Only in a table of the game's (a state machine, a list of callbacks) |
| unwatched | 12 | Referred to only by functions the checker does not watch |
| dead callers | 2 | Referred to only by functions that are themselves never called and that nothing called leads to (`Min<f>`, `Max<f>` of `clDNFlash`) |

Nothing in the game's units has no reference at all in `main.dol`.

### What a cabinet can reach but the plays did not

The "branch", "virtual" and "data only" groups, by what leads to them:

- The cabinet's boot checks and power-on paths (`BootDispatcher`, the
  `nsWakeup` checkers of camera, card printer, steering): faults of the
  boards that the port's stand-ins never report.
- The link between cabinets (`PCBComm_*`, `PcbSync_*`, the battle flows
  `clFlowEntryBT`, `clFlowFigureBT`, `clCSSceneNextRaceBT`): the port's link
  layer takes over part of it (`port/patches/src/game/PCBCheck.cpp.patch`),
  and the rest needs a battle between linked cabinets that goes on to a
  next race.
- The card: the card check after inserting a card that has played Grand
  Prix, items or battles (`clFlowCCGP`, `clFlowCCItem`,
  `clFlowCCCharaItem`, `clFlowCCBattle`), renewing an old card
  (`clMnCardRenew`), the card errors (`clMnCardErr`). They need a card with
  that history, which the plays' cards do not have.
- The time attack's results past the ranking and the name entry, which the
  plays reach: the banner of a first clear (`RecordBanner`, shown when
  `RoundResult::firstClear` is set), the password and the coin continue
  (`TaPassword_*`, `CoinContinue`), a best record
  (`PlayStats_IncTaBestRecord`), the ghost's appearance (`clCSPartsAppearGhost`).
- The next race of a cup (`clCSSceneNextRaceGP`), all cups cleared
  (`PlayStats_IncAllCupsClearedFinalMilestone`). Not looked into further.
- Effects that need a terrain or a hit: water, mud and splashes
  (`Effect_Water*`, `KartFx_Mud`), items hitting a kart or held by one
  (`Item_Dossun_*`, `Item_BossGaraga_*`, `Item_Tick_BikuriHako`'s burst,
  the Koopa fire), the enemy face effects of the challenge games
  (`clEFacePolyEffect`), the klaxon. The automatic driver keeps to the middle
  of the course and the given items mostly miss.
- The attract loop's later pages (`clCSPartsNamco`, `clCSPartsNintendo`,
  `clCSPartsSales`, `clCSPartsRanking`, `clCSPartsNamcam`): the daily play
  stops after 200 seconds. `dol_check.py --more attract` runs the whole loop
  in parts (`extra_plays.py attractparts`).
- The operator's test pages that the test play does not open (card unit
  cleaning, some settings pages).

These need a scene that makes the event (a card file with the history, a
time below the record, a kart steered into water); new plays for them are
open work.

### What a cabinet never reaches

- The developers' screens (374, above), and the functions only they lead to
  (`clCSScenePlayDemo` is made only from `clMiyazaki`'s menu, the attract
  loop has its own demo).
- The 2 "dead callers".
- The Grand Prix result's podium: `clCSResultGP::run` and `DrawModels` make
  and animate a `clCSKartModel` per place only while the member `on` is set,
  and nothing sets it (the constructor clears it, no other code writes it).
  So `clCSKartModel`'s scale, colour, rotation and win/placing animations
  are dead code in the original.
- A base class's virtual function that every class made from it replaces
  (`clInputInterface`'s input functions: the game makes only
  `clInputJAMMA`); some of "virtual, class used" is of this kind.
- The 298 "not watched" are no matter of reach: most of them run (clang
  expanded them into their callers, which are compared).
