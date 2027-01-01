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
a time-out, the linked plays of `extra_plays.py netplays`). (The checker's
build links `port/sanitize/control_host.c`, so the control port's `w32`
works there and `sanitize_play.py` drives every course; the one-course
plays found on 2026-12-31 were of sanitizer builds without `address`.)

| | functions |
|---|---|
| game functions in `main.dol` (units under `game/`) | 5,470 |
| called by some play | 4,200 |
| never called | 1,270 |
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

## Made and run without a play (`direct_scene.py`)

Since 2026-12-31 `port/tools/direct_scene.py` makes objects no play makes and
runs them for hundreds of frames under the checker, so every call is compared
with `main.dol`'s. It starts the game, lets it go to the title or into a race,
copies it with `fork()` once per scene and gives the copy the steps through
the control port's `call` (`port/platform/debug/control.c`); what one scene
does to the game no other sees, and a crash or a hang names its place. The
scenes of 0x801D0000 and above are in `port/lockstep/scenes_high.txt` (about
two and a half minutes), those of the developers' screens below it in
`scenes_dev.txt` (about four minutes):

```
python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --link --lockstep
python3 port/tools/lockstep_check.py table --iso THE.iso
python3 port/tools/direct_scene.py --iso THE.iso            # --only REGEX, --jobs N
python3 port/tools/direct_scene.py --iso THE.iso --list build/never_called.txt   # what is still left
```

Result (2026-12-31, 58 scenes, 0x801D0000 and above, Linux): no fault of the
port. Of the 781 functions there that the solo plays and tests had not
called, 113 have no body of their own in the port; of the other 668, 629 are
called now and 541 compared, each call with the same result and the same
memory (one known exception: `~clResultInterface`). The 88 called but not compared stop the console's side: they load files
(`DVDOpen`) or make arrays (`__construct_new_array`, `__destroy_new_array`),
and what they call is compared by itself. The rest was not run: the
developers' screens (`clEzTop`, the viewers), the class for the card errors at
boot, `AcLib_Shutdown` and a few helpers clang expands.

What the scenes taught:

- A difference in a scene is first of all a question to the scene. Every one
  so far came from an input the game cannot give (a cup number 0, an item kind
  above 0x9E, which `ItemObjectManager` turns into a lower one before anything
  asks `g_enemyItemTable`), from the checker, or from a wanted change of the
  port (`~clResultInterface` ends the scene in the middle).
- A freed object's table in memory that is used again (two differences on
  2026-12-31, both the checker's fault). `members` in `lockstep.c` takes a
  place in the heap for an object by the table in front of it, and reads and
  writes four bytes further on where MWCC has the table behind the members.
  1. `clGameOver::Draw`, one byte of each sprite, in one copy of a linked
     race: `SpriteHandle::tlutName`, which nobody reads, from an array that
     is not filled for textures without a palette.
  2. `HSD_MtxAlloc`, call 983 of one play: `next` and `size` of the free
     cell that `OSAllocFromHeap` cuts off stood four bytes further on.
  Neither play came to it again. Shown instead: with such a table planted
  in every freed block both kinds of difference appear in the attract loop,
  word for word shifted in the same way. That the old difference had this
  cause is an inference from its three words (the console's are the port's,
  one place on, behind a 0 for `prev`); the word in front, which would have
  to be the table, is not in the notes. The lockstep build now clears the
  tables of a block when it is freed (`__wrap_OSFreeToHeap`), and compares
  the call that freed it without that dead object. A block freed and used
  again within one compared call can still show it.
- A constructor of such a class used to differ in every member: while the
  console's side ran, the new object had no table yet. The comparison now
  looks for the member where the port's class has it as well, and nine lines
  of `lockstep_known.txt` were no longer needed.
- A constructor that loads files stops the console's side at `DVDOpen`, so the
  scenes make each class twice; when everything is still loaded the second one
  is compared. Functions it calls are compared one by one either way.
- `./item_box.dat`, which `ItemModelSet_GetInstance` loads, is not on this
  disc: the call waits for ever, on the cabinet too. The older menus
  (`clMnSystem01`) need it, so they cannot run in this version of the game;
  the scenes give them an empty set.
- `clEzMenu`'s constructor is not in `main.dol`. The scene lays the object out
  itself.
- A copy has only the game's thread. What waits for another one (a file read
  in the background, an answer of the network board) hangs there
  (`scenes_dev.txt` switches the cabinet link off, `g_pcbCommEnabled`): the two
  challenge games (`clCGameYI`, `clCGameDN`) and the last steps of the result
  screens. Those are for the plays (`sanitize_play.py --only cup15 ch` and
  `cup16`): both ran under the checker too. The
  only differences there come up from functions in `lockstep_known.txt`
  (`RunCollisionSweep`'s `std::vector<bool>`, through the kart's update).

### The developers' screens below 0x801D0000 (`scenes_dev.txt`)

`port/lockstep/scenes_dev.txt` goes through the developers' own menus: the 14
test scenes of "Hidaka" (`clHidaka`), "Miyazaki"'s console (`clMiyazaki`:
sounds, voices, streams, the model viewer, every line of the "Console" menu
and of its parts test), "Live Test", the button prompts and the pages of the
debug overlay. Below 0x801D0000 only those screens lead to 126 functions
that no play had called.

Result (2026-12-31, 66 scenes, Linux): no fault of the port. Of the 126, 121
are called and 113 compared, each call with the same result and the same
memory. The other 13:

- 8 stop the console's side at `DVDOpen` or at an array (`new[]`,
  `delete[]`): the makers of the test scenes 00, 02, 09, 11 and 12, the card
  browser's constructor and its maker, `~clHidaka_test02`. What they call is
  compared by itself.
- 4 are called by scene `small` but not watched, because the checker leaves
  the disc and link code out (`DVDLoad_GetMaxReadSec`,
  `DVDLoad_GetLastReadSec`, `PcbSyncTable_MyFlagIsSet`,
  `PcbConnStateIdToName`).
- `__sinit_DbgMenu_cpp` is the start-up code of the file; the port's compiler
  has its own.

Two of these screens go through a null pointer in `main.dol`'s own code (seen
on the console's side of the checker; the cabinet was not tried). They ended
the PC version, whose debug menu leads to them, so it asks first now
(`port/patches/`):

- "07:ScrEff Test" draws with the camera the scene before it left. With none
  (straight after the start) `PSMTXConcat` reads at 0x54; the PC version
  draws nothing (`DbgMenu.cpp.patch`).
- The console's "GetTitle" ends with `g_flashFx->Hide()`, and nothing there
  made `g_flashFx`: a write to 0x10 (`resultscene_nm1.cpp.patch`).

`clTitleDisp2`'s constructor is in `lockstep_known.txt`: it counts the letters
of a Shift-JIS name (`SJIS_WORD`), and the console's side reads the two bytes
the other way round. The port counts right (five letters for five).

## Never called

`never_called.py` puts each of the 1,270 in one group (2026-12-31, after the card plays with `--poke`):

| Group | Functions | Meaning |
|---|---|---|
| developer screens | 372 | Every called function that leads to it belongs to the developers' screens (the debug scene list: `clYokome`, `clEzTop`, `clMiyazaki`, `clHidaka`, `DbgMenu`; [`debug.md`](debug.md)). A cabinet never shows them. |
| branch | 309 | A function the plays called refers to it; the plays never took that path |
| not watched | 298 | The port has no body of its own for it (no line in the checker's table): expanded into its callers by clang (`auto_ptr` destructors, small accessors, `__sinit_*`), or replaced by the port (`OSReport`, `DebugPrintf`, `OSPanic`). Not countable. |
| virtual, class never used | 141 | Only in a virtual table of a class no play used at all |
| virtual, class used | 83 | Only in a virtual table; the class was used, that slot never called |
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
  (`clMnCardRenew`, `clRsCard::Renew`, `RewriteOldCard`), the card errors
  (`clMnCardErr`), a card ejected in the middle (`TickEject` of `CardRead`,
  `CardRenew`, `OldCardRewrite`). They need a card with that history or a
  fault at that moment.
  The card check pages (`clFlowCCDate`, `clFlowCCItem`,
  `clFlowCCCharaItem`, `clFlowCCGP`, `clFlowCCBattle`) since 2027-01-01
  (`reach_check.py --cases jpn_card_pages`, a card that played a GP race):
  compared, no difference.
- Since 2026-12-31 (`sanitize_play.py --card ... --poke`): the kart screen
  (`clFlowKart`: `clFlowChara` goes there when the card's coin mileage
  unlocks a second kart, `--poke 11:g_playerData+0x1B4=99999`) and the item
  screen (`clFlowItem`: `IsItemSelectAllowed`, a card in and an item-select
  round, i.e. the fourth round, the Koopa cup, or the first round of the
  Rainbow cup; `--poke 27:g_cupId=5`). Both compared with no difference.
- The time attack's results, which the card play reaches since 2026-12-31
  (the password, `TaPassword_Build`, and the coin continue, `CoinContinue`).
  A best record at 150 cc without the ghost (`MarkCourseCompleted`,
  `PlayStats_IncTaBestRecord`) and the banner of a first clear
  (`RecordBanner`) since the same day, with
  `--poke 38:g_ccClass=2,_ZL15taNormalRecords+12=0x4479C000` (the first
  cup's record time 999 s): compared, no difference. Still not: first
  place against the ghost (`MarkCourseVisited`, only at 150 cc after the
  course was completed, so a second time attack on the same card), the
  result screen read back from a password still held from an earlier time
  attack (`TaPassword_Get*` in `clCSSceneAccoladeTA`'s constructor, only
  while `g_taPasswordValid` is set), the ranking row (`TextRow`).
- The Grand Prix after a win: since 2026-12-31 `--more-races 3` plays
  five races in a row on one card (two coins and the item button after each;
  the automatic driver wins them): the reward item
  (`PlayerData_ApplyItemUnlockById`), the continue screen
  (`clRsContinue00`), the round screen of the same cup
  (`clFlow`'s `g_continueAfterGpClear` branch) and the fourth round's item
  screen are compared, no difference. All cups cleared
  (`PlayStats_IncAllCupsClearedFinalMilestone`) is not reached.
- The first-person view (`ToggleFirstPersonView`, `SetFirstPersonView`,
  `IsIntroPlaying`): the cancel button during a race, with a coin mileage of
  4,000 or more (`COINS_VIEW_UNLOCK`). Since 2026-12-31 with
  `--race-press cancel:20` and the mileage poke: compared, no difference.
- Linked cabinets: the faces over the other cabinets' karts react to items
  (`clEFacePoly`, `clEFacePolyEffect`: `clEnemyFace` makes faces only for
  karts of other cabinets, and `KartDriver::RecordItemHit` asks for the
  reaction when an item hits one; reached on 2026-12-31 by
  `extra_plays.py giveversus`, two linked copies, no difference); the battle's entry and next race
  (`clFlowEntryBT`, `clFlowFigureBT`, `clCSSceneNextRaceBT`,
  `clRsContinueTaskBT`'s choices).
- Effects that need a terrain or a hit: water, mud and splashes
  (`Effect_Water*`, `KartFx_Mud`, `KartFx_Water*`, `Effect_MudOrWater*`: a
  kart driving into water or mud, or an item landing in it; the kart's
  water ring and splash, `KartFx_WaterRing`, `KartFx_WaterTip`, are reached
  since 2026-12-31 with `--wander 15`, which steers off the driver's line
  now and then; the mud ones never run, see below), items hitting
  a kart or held by one (`Item_Dossun_Drop` and its press effects,
  `Item_BossGaraga_CaptureKart`, the rebounds of `Item_PetitMonster` and
  `Item_TibikkoGusuri`, `Item_MameBlock_HitKart`, `Item_DeflectFromKart`,
  `RaceVoice_OnItemDeflected`, a shield blocking an item:
  `clRankLog::OnShieldBlock`), the klaxon's notes and sparks, the steering
  effects `clEffectSteering::InitForDelay`/`Shake`/`Split`. The automatic
  driver keeps to the middle of the course and the given items mostly miss.
  The held-item animations of `KartDriver` for the conga, the boing punch and
  the tongue (`TickConga`, `TickBiyoyonPunch`, `TickBeroAttack`) were not
  reached even with those items given: not looked into further.
- An overtaking voice (`clCarObject::PlayOvertakeVoice`): the player's kart
  gains a place while more than 800 units from the kart it passed
  (`PathManager::UpdateAll`).
- The attract loop's later pages (`clCSPartsNamco`, `clCSPartsNintendo`,
  `clCSPartsSales`, `clCSPartsRanking`, `clCSPartsNamcam`): the daily play
  stops after 200 seconds. `dol_check.py --more attract` runs the whole loop
  in parts (`extra_plays.py attractparts`).
- The operator's test pages that the test play does not open (card unit
  cleaning `CardRW_CleaningTest_Page`, the card unit's read/write, dispense,
  reprint and repair tests, the camera test, the backup clear pages:
  `Backup_ClearAll`, `Backup_ClearBookkeeping`, `Backup_ClearHiScores`).
- The cabinet's hardware: the boards' faults (`nsWakeup` camera and card
  printer checkers, `StrPcb_DrawErrorScreen`, `CameraCheckFailed_Set`), the
  shutdown on leaving the game for the test menu (`Game_Shutdown`,
  `Backup_Shutdown`, `AcLib_Shutdown`, `clSound::shutdown` and the other
  `*_Shutdown`: the test button restarts the port instead,
  `OSResetSystem`), the link layer the port replaces (`PCBComm_*`,
  `PcbSync_*`, `TCPConn_*` buffers), the card unit's own commands
  (`Sci2Card_*`), the camera (`NamCam_*`), the JVS input (`JvsInput_*`:
  the port's input comes from the keyboard and pads). These are stand-ins
  in the port, so comparing them would say little.

These need a scene that makes the event (a card file with the history, a
time below the record, a kart steered into water); new plays for them are
open work.

### What a cabinet never reaches

- The developers' screens (372, above), and the functions only they lead to
  (`clCSScenePlayDemo` is made only from `clMiyazaki`'s menu, the attract
  loop has its own demo).
- The 2 "dead callers".
- The Grand Prix result's podium: `clCSResultGP::run` and `DrawModels` make
  and animate a `clCSKartModel` per place only while the member `on` is set,
  and nothing sets it (the constructor clears it, no other code writes it).
  So `clCSKartModel`'s scale, colour, rotation and win/placing animations
  are dead code in the original.
- The Grand Prix's "next race" scene (`clCSSceneNextRaceGP`,
  `clCSSceneNextRaceGP_Create`): `clRsContinueGP` goes there only when
  `g_continueAfterGpClear` and `g_continueChosen` are both set when it is
  made. In a Grand Prix `clResult` clears both, `clCSSceneAccolade` sets
  only the first (on a win; it sets both only in its versus branch, the VS
  bonus, whose results go to `clRsContinueBT` instead), and the continue
  choice sets `g_continueChosen` after the route was chosen, while every
  `clFlow` clears it again. Five won races in a row on a card never went
  there.
- Mud splashes (`KartFx_Mud_Update`, and the mud kind of
  `KartFx_MudOrWaterTip` and of the item splashes): they need a ground
  triangle with the mud-splash attribute (`TERRAINF_MUD_SPLASH`, 0x80).
  Counting the attributes of every triangle of each Grand Prix course's
  collision grid (2026-12-31, gdb at the first `Terrain_GetGroundHeight` of
  a race, all 55 GP plays) found 0x80 only on the DK cup's short course
  (118 of 4249 triangles), and on the DK cup
  `Terrain_ApplyCup2FlagPatch` turns it into water (0x40) before anything
  reads it. No other course has it (the battle stages were not counted).
  Driving off the line on all 55 courses with a breakpoint on
  `KartFx_Mud_Update` never stopped either.
- A base class's virtual function that every class made from it replaces
  (`clInputInterface`'s input functions: the game makes only
  `clInputJAMMA`); some of "virtual, class used" is of this kind.
- The 298 "not watched" are no matter of reach: most of them run (clang
  expanded them into their callers, which are compared).

## Direct calls

A function that no play reaches can still be compared: call it on its own.
`port/tools/direct_call.py` starts the lockstep build, drives it into a race
(autodrive) and then calls each function through the control port's
`call fork` (`port/platform/debug/control.c`): the call happens in a copy of
the process (fork), so a crash, a hang or a changed state ends with the copy,
and under the checker the copy writes notes of its own
(`build/lockstep/notes.<pid>` and `.sum`, `lockstep_child` in
`port/lockstep/lockstep.c`). Linux only (Windows has no fork).

    python3 port/tools/never_called.py --notes DIR ... --out never.txt
    python3 port/tools/direct_call.py --iso THE.iso --list never.txt --range 0-801D0000 [--calls 3] [--only RE]
    python3 port/tools/direct_call.py --iso THE.iso --names port/lockstep/calls_low.txt --calls 1   # dol_check's part
    python3 port/tools/direct_call.py ... --only NAME --gdb --nofork   # where a call crashes

The arguments come from the debug information of the lockstep build's
`.ll` files (`build/pc-census-lockstep/src__game__*.ll`): the function's
parameter types and names, enums, and the members of classes.

- Numbers: by type, with the name deciding the range (an index, a flag,
  a time, an angle); the first call takes the plainest value.
- A pointer to a vector, a matrix or a plain buffer: filled in the scratch
  area (`scratch`, then `w32`).
- A pointer to a class: an object the running race holds. Global objects
  and global pointers, and from them the objects their members hold or point
  to, a few steps deep (one batch of memory reads, under a minute). An object
  whose "in use" member (`inUse`, `active`, ...) is 0 is a free pool entry
  and is not taken while one in use exists. For an object that carries a
  function pointer (an item's `tick`, an effect's `callback`), one that runs
  the function, or a function that calls it, is taken first (an item's tick
  or an effect's update only on an object that runs exactly it). An item's or
  an effect's work area is the one of the object given before it.
- With none in the race, the object is made the game's way in the same copy
  before the call: an item by `ItemObject_SpawnWithAlias` of the kind whose
  tick leads to the function (`g_itemClassTable`), owned by the first kart
  (`ItemObject_SetOwner`), with the second kart as its target, ticked 30
  times (a tick itself: called 60 times); an effect by
  `DrawEffect_SpawnDirect` with the function (or the update that leads to
  it) as its callback, following the first kart, updated 30 times; any other
  class by its constructor (the port's `mkgp2pc_ct_` name, or the C++ name of
  an inline one) at the end of the scratch area, when the constructor takes
  only numbers and matrices. The answer says `(item 0x.. made, ...)`,
  `(effect made, ...)` or `(made by ...)`.

For each call the copy's notes say `[same]`, `[DIFFER n of m: functions]`,
`[same but known: ...]` (only functions of `lockstep_known.txt` differ, for
their known reason) or `[not compared: why]` (a file load or a hardware call
stops the console's side, as in "Called but never compared").

`port/lockstep/calls_low.txt` lists the functions below 0x801D0000 that
compared the same, with arguments taken this way, in every call so far;
`dol_check.py` calls each once in its daily plays (574 functions, about six
minutes, in parallel with the other plays). Lane 1 keeps it; `calls_high.txt` and the
scenes of `direct_scene.py` cover 0x801D0000 and up, and the developers' screens.

### First run (2026-12-31, below 0x801D0000)

The "branch not taken" group of an early never-called list (six plays), 1,020
functions: 73 the checker does not compare (the port has its own body:
`Backup_*`, `DVDLoad_*`, `PcbIdToIp*`, ...), 125 left out by type (they return
or take a structure by value, or have no type in the port's game units), 175
with no object of the class in a race, and 647 called three times each.

- 578 compared the same, with no difference, in at least one call; 339 of
  them in every call and with an object of the right kind (calls_low.txt).
- 4 differed; none is the port's error:
  - `DList_CountFaces`, `DList_CountVertices`, `DList_GetWorldFaces`:
    display lists keep the console's byte order in the port, the checker
    reads memory by words (already known for the first two; the third added
    to `lockstep_known.txt`).
  - `ItemObject::PropagateHitToAllDrivers`: through
    `DriveBehavior::QueueItemReaction`, the port's own `<deque>` (known).
  - `Item_Tick_Bomb` with an item that is not a bomb: its model has no
    `item_effect_joint`, so a local vector stays unwritten and the console
    and the port keep different stack words. A tool error (the input), not
    the port's.
- The crashes looked at under gdb were the tool's too: an item or an effect
  of another kind, or a free pool entry, whose pointer member is 0; the port
  then reads near address 0, which the console's memory allows. Item ticks,
  their helpers and effect updates need an object of their own kind: next,
  they are to be made through the game's own functions
  (`ItemObject_SpawnWithAlias`, `DrawEffect_SpawnDirect`) in the same copy
  before the call.
- `Game_Shutdown` and `Effect_ParticleBurst_Update` (with a random effect)
  hang; a file load (`clNormal3D`, `clRom`) stops the console's side in
  about 20 effect and model functions.

### Second run (2026-12-31 evening, below 0x801D0000)

With items, effects and constructors made as above, on a never-called list of
the day's plays (Grand Prix and time attack only in part), the groups
"branch" and "virtual": 648 functions, 81 the checker does not compare, 96
left out by type, 81 of the developer screens (handed to the thread that
does the scenes of `direct_scene.py`, port/lockstep/scenes_dev.txt). Of the
rest:

- 321 the same in every call, 15 more in some calls; `calls_low.txt` now
  has 574 functions.
- 3 differ, none the port's error:
  - `clCGame::Update`, `clCGameDemo::Update`: `int` functions with no return
    statement (the empty base of every game class, as in the original);
    what comes back is whatever the register holds. Added to
    `lockstep_known.txt`.
  - `KartFx_DriftBlur_Update`, the very first call only: its static
    `s_rayColors[2]` has a part that is no constant (a float of a const
    table). MWCC keeps `[0]` as data and writes only `[1]` behind the guard;
    clang writes the whole array behind its guard. The checker maps the
    static and (since PR 257) the guard to the port's, so on the first call
    the console's side reads the port's `[0]` before the port has written
    it. Every later call is the same.
- Not comparable, and why:
  - 31 stop at a file load (`DVDOpen`: a part of a screen loads its pictures
    the first time it draws), 3 at the card unit or the cabinet's board
    (`SITransfer`, `AmExi_WriteBlock`), 2 at the sound library's stream
    calls, 1 at `VIWaitForRetrace`.
  - 9 hang: they wait for a load or another thread (`Game_Shutdown`, the
    staff roll, the play demo scene, the course adjustment viewer); a copy
    made by fork has only the thread that called.
  - 32 crash in the copy. Where they crash (the copy's answer names the
    function and the address read) points to the input in each: the card
    flow's classes (`OldCardRewrite`, `CardRenew`, `NewCardBuy`) need
    `clFlowCard` around them, which a race does not have; the attract scene's
    pages and some parts of screens are set up by their scene's `Init`, not
    by the constructor; items that act on a kart (`BossGaraga` catching
    one, a whirl in a tornado, the banana train's whirl) need the kart in
    that state; NamCam reads the camera's picture buffers, which a cabinet
    without the camera does not have.
  - 48 with no object: classes made only by their screens (the start-up
    checks of `nsWakeup`, `AnimState` of a pump shot's model) with
    constructors that take objects.

### Counted again on 2027-01-01

1,263 of 5,470 game functions never called after the plays of
`reach_check.md` (118 more called and compared); the groups and the reasons
for what is left are there. With the rare race events and the direct calls
of `direct_calls.py` (same page) 1,201; with more direct calls (effects,
the steering wheel's effects, sounds) 1,149, where that page says why it stops; with the automatic driver's items
and hops (PR 344) 1,141.

### On the day's never-called list (2026-12-31, 19:00)

The plays of 2026-12-31 (145 plays' notes; Grand Prix to cup 4 and part of
time attack, the rest of `dol_check.py --more` in full) leave 1,409 of 5,470
game functions never called (399 "branch", 182 "virtual, class never used",
372 of the developer screens, 298 not watched, ...). Below 0x801D0000, without
the developer screens: 383 functions in "branch" and "virtual", 77 the
checker does not compare, 37 left out by type, 38 with no object; of the 279
called, 247 compared the same in some call and none differed apart from
`KartFx_DriftBlur_Update`'s first call. The list and the run's record are in
the project's files (port/lockstep/lane1-direct-2026-12-31/).

### The functions with no object (2026-12-31, 20:00)

38 functions below 0x801D0000 had no object in the race and no constructor.
`direct_call.py` now also
- finds an object held through a `std::auto_ptr` member at the depth of its
  holder, and by its plain name when the function's unit only declares the
  class (the car body's damage actions: kart -> item state -> damage actions);
- passes a zeroed object when there is still none (a plain record, or a
  class whose function reads no table of its own);
- makes the card reader a legacy card parser takes (`bitpack_init` over the
  card's bytes with the schema `LegacyCardData::Unpack` uses).

35 of the 38 are called, 34 compared the same; 31 run in the daily check.
Left:
- `DList_GetWorldQuads`: display lists keep the console's byte order (as
  `DList_GetWorldFaces`; known line).
- `Rebind__15DebrisResponder`: a zeroed one has no debris to rebind (crash
  in `DebrisBurst::Draw`); it only runs from a debris effect that no race
  makes.
- `DownloadWait` of the boot camera check: the camera's image buffer is
  hardware (the port's `NamCam_PollImage` stand-in reads it); `Entry` calls
  the DVD.
- `Asset_LoadAndDecompressByType`: a disc loader (THP), not comparable.
- `ItemEffectDesc_OnApply_Dossun`: same in 2 of 3 calls; the third gave a
  kart slot with no speed effect.

### The card flow's steps (2026-12-31, 20:10)

`direct_call.py` made the card flow's steps (`CardRenew`, `OldCardRewrite`,
`NewCardBuy`) by their constructors, which crashed: they switch the menu
input off, and the menu input singleton only exists while the card flow
runs (the console writes to address 4 and goes on). `port/lockstep/scenes_low.txt`
gives `direct_scene.py` the same steps with a zeroed stand-in for that
singleton, each started in each of its states: 41 scenes, 0 differ. Of the
card flow's never-called functions, the drawing, the updates, the choices and
the panel openings are compared; the constructors, `Finish`, the ejects and
the card writes load textures from the disc (`DVDOpen`), which the checker
does not compare.

### The calls that crashed (2026-12-31, 20:30)

The item functions that take the item's work area (`ItemWorkCommon *`) were
given some other object: `direct_call.py` only recognized work types whose
name ends in `Work`. With the item's own work area, `Item_MameBlock_HitKart`,
`Item_PetitMonster_HitRebound` and `Item_BossGaraga_CaptureKart` run and
compare the same (daily check: 611 functions). Of the 42 functions with a
crash in some call, these still crash in every call, for a reason in the
caller's state, not in the port:
- `NamCam_LoadImage`, `NamCam_PollImage`: the camera's image buffer
  (hardware).
- `Effect_DebrisArray_DrawForward`, `Rebind__15DebrisResponder`,
  `Effect_ParticleBurst_Draw`: effect draws given effects of another kind
  (no race makes debris or particle bursts).
- `WhirlInTornado__10ItemObject`, `Item_BananaTrainWhirl_Update`: need a
  tornado item in the work area.
- `Item_Tick_HonooNoMotoFlame`: the flame follows a kart model matrix that
  the item only gets from the item that drops it.
- `Close__9clCSParts`: the base parts have no animation (`clCSAnim`) until a
  scene loads one.
The card flow's steps crash because the menu input singleton is missing;
they are `scenes_low.txt` scenes now.

### All GP and time attack rounds (2027-01-01)

All 78 GP and time attack rounds (cups 1 to 8) ran under the checker, in two
plays at a time, each under two hours (Linux only). With the notes of the
earlier plays, 4,089 of 5,470 game functions are called, 1,381 never. The
plays reached 28 more functions, among them `clKPTrap` and `MapEffectFA`
(their courses), `clEnemyHitNormal`, `PathRule_GetKind`/`GetPath`,
`clDNBress::SpawnFire1` and the car damage `clDamage` start and tick. No
function came onto the list, so no new direct call was needed.

When the list is made, leave out the notes of `direct_call.py` and
`direct_scene.py`: their fork copies write `notes.<pid>.sum` into the same
`build/lockstep`. A play's `.sum` is 30 KB or more, a fork copy's under
20 KB, which separates them without the pids.

The constructors of classes whose table pointer stands behind members in
main.dol (`clAreaDataSimple`, `clAreaDataExact` of `clAreaData`,
`clCSPartsResultTimeNum` of `clCSPartsInerface`, `clModelM` of `clModel`)
differ in every call, as `clCSPartsMsgWindow`'s did: the console puts the
table at +4 or later, the port at +0. They are known lines now. The other
differences of these plays came from an executable built before PR 264: in
`MObj1_TEVStateInit`, `TObjMakeTExp`, `HSD_MObjCompileTev` and `FlowPanel`'s
constructor the values are written one word off, the checker taking a
virtual table a freed object left behind for an object with its table behind
its members, which PR 264 fixed. `Sprite::Load` (1 on the port, 0 on the
console, in the only call that does not open a file), `clFilterNode::Draw`
and `clCSSceneCoinMilage::Update` were the same. The plays were rerun on main
of 2027-01-01: `ta_cup3_round5` (`Sprite::Load`), `ta_cup5_round4`
(`FlowPanel`), `ta_cup8_round1` (`clFilterNode::Draw`,
`clCSSceneCoinMilage::Update`, the TEV functions), `ta_cup5_round1` and
`ta_cup5_round2` (`TObjMakeTExp`): no difference but the known lines.
