# The game's own debug facilities

The arcade program still contains most of what its developers used: about
670 `DebugPrintf` calls, an on-screen text overlay with 13 pages, a list of
all scenes with the developers' test scenes and viewers. The retail build
did not remove the callers, it emptied the ends of the paths. The port fills
those ends in again, behind a switch. Code: `port/platform/debug/debug.c`,
`port/gfx/debug_overlay.cpp`, and the patches of `src/game/Debug.cpp`,
`src/game/Profiler.cpp` and `src/game/main.cpp` under `port/patches`.

## What the retail program does

| Facility | In the game | Retail state |
|---|---|---|
| `OSReport`, `OSPanic` | the game's own definitions in `src/game/Debug.cpp` (the SDK's are not linked) | both empty |
| `DebugPrintf(fmt, ...)` | formats and calls `OSReport` when the debug byte is set | byte never set, `OSReport` empty |
| `DebugTextOutput(channel, fmt, ...)` | same, with a channel test | same |
| `OverlayText(layer, column, row, fmt, ...)` | text on a character grid over the picture | formats the string, the drawing is gone |
| debug byte | `g_backupData.debugDisplay` (byte 0x2A), part of the backup settings | set to 0 at initialisation, written nowhere else; the test menu's GAME OPTIONS table still has a `*DEBUG DISPLAY` row that the cursor skips |
| overlay pages | `FlowDispatcher::DrawDebugOverlay`, called every frame by `FlowDispatcher::MainLoop`; page 0 = nothing, 1..13 | page changes only with the debug byte set |
| scene list | class `clMenu` (`src/game/clMenu.cpp`), drawn with `OverlayText`; shown when a scene returns -4 | `main` always starts scene 3 (normal flow) or 12 (test mode) |

## Switches

| Switch | Effect |
|---|---|
| `MKGP2PC_DEBUG=1` | debugging on from the start |
| key `debug` (F3) | debugging on / off while running |
| key `debugpage` (F4, with Shift backwards) | next overlay page; works with debugging off too, but nothing is drawn then |
| `MKGP2PC_START_SCENE=N` | `main` starts with entry N of the scene table; -4 = the scene list |

Both keys can be reassigned with `MKGP2PC_KEYS` or in the settings program
(docs/port/launcher.md), whose page その他 takes the two variables as
`MKGP2PC_DEBUG=1` and `MKGP2PC_START_SCENE=-4`.

With debugging on:

- the debug byte is 1 (written every retrace, and written back to 0 when
  debugging is off, since the byte is saved with the settings);
- `OSReport` output, and with it `DebugPrintf` and `DebugTextOutput`, goes to
  standard error (`gfx.log` when started by the launcher) with `game: ` in
  front of each line, converted from Shift-JIS to UTF-8;
- `OverlayText` strings are drawn over the picture, and listed in
  `state.txt` of a dump (F9);
- the game's own input for the overlay page works: brake held and the item
  button pressed (input bit 0x80) is the next page.

`OSPanic` is reported always, debugging on or not (`game: OSPanic file:line:
message`), the first three times for each place when debugging is off. As in
the retail program it returns and the game goes on.

The log gets long: several scenes print every frame.

## Overlay pages

From `FlowDispatcher::DrawDebugOverlay` (`src/game/FlowDispatcher.cpp`):

| Page | Content |
|---|---|
| 1 | update / draw / other times, averaged over 60 frames |
| 2 to 6, 8, 9 | profiler lines (time of a section as a fraction of 1/60 s); page 2 adds the active object counts |
| 7 | heap: total, used (KB), block count |
| 10 | `ClSound_DrawDebugEvents` |
| 11 | state of the link between cabinets (`DebugOverlay_DumpPcbState`) |
| 12 | kart physics of the local player, with the terrain flags under the left and right wheels |
| 13 | a string and one byte of the player data |

The cell size of the grid is not known: the drawing code is not in the
retail program. The port assumes 8 by 16 pixels of the 640 by 480 picture
(80 columns, 30 rows) and draws with Dear ImGui's built-in fixed-width font,
which has ASCII only.

## The scene table

`MKGP2PC_START_SCENE` and the scene list use the table `main` hands to
`FlowDispatcher_Create` (`g_sceneDefs`):

| N | Name in the table | Constructor |
|---|---|---|
| 0 | Title | `GameMode_Title_Ctor` (a developers' title screen, not the attract title) |
| 1 | (stage select) | `GameMode_StageSelect_Ctor` |
| 2 | Game | `clEzTop_Create` |
| 3 | kart2 | `clFlow_Create`: the normal flow, the default |
| 4 | GameMain | `GameMode_DispatchSceneInit` |
| 5 | Cab | `VolumeCalibration_Ctor` |
| 6 | Miyoshi | `VSModeIntro_Ctor` |
| 7 | Miyoshi->main | `clMiyoshi_Create` |
| 8 | Yamana | `clFlow_Create` |
| 9 | Hidaka | `clHidaka_Create`: `DbgMenu` with 14 sub-scenes (sprite, map, TPL, animation, screen effect, attribute tests) |
| 10 | Yokome | `clYokome_Create` (item viewer among others) |
| 11 | Miyazaki | `clMiyazaki_Create` (map object tests, sound test, model viewer) |
| 12 | TestMode | `OpenFullServiceMenu`: the test menu |
| 13 | result | `clResult_Create` |
| 14 | miyazaki>cdemo | `ChallengeDemo_Create` |
| 15 | miyazaki>cmain | `MiniGame_CreateByCupId` |
| 16 | Sprite Viewer | `clSpriteViewer_Create` |
| 17 | Flash  Viewer | `clFlashViewer_Create` |
| 18 | Live Test | `clLiveTest_Create` |
| 19 | Ending | `GameMode_Ending_Ctor` |

On the cabinet the list shows 13 of the 20: an entry's third word is read
as bytes, and the byte that hides an entry is set in 0x10000 on a big-endian
machine (Title, the stage select, GameMain, Miyoshi->main, result and the two
miyazaki entries). On the PC that byte is another one of the word, so all 20
are listed. Left as it is: the hidden ones are wanted here.

## Buttons inside the developers' scenes

The scenes read input bits that the cabinet's controls never produce. The
game's table `kRawGameMap_Raw0` maps five bits of player 1's JVS switch word
to input bits; the cabinet wires one (the item button). The port has a key
for each of the other four, passed on only while debugging is on:

| Key action (default) | JVS switch bit | Input bits | Use in the scenes |
|---|---|---|---|
| `item` (Space) | 0x2000 | 0x6001 | select, change a value, next |
| `devup` (PageUp) | 0x8000 | 0x40 | cursor up |
| `devdown` (PageDown) | 0x4000 | 0x80 | cursor down |
| `devstart` (End) | 0x0200 | 0x8400 | start / leave / previous. The same switch is the cabinet's cancel ("Mario") button: the key action `cancel` (Left Shift; not Backspace, which the port menu work uses for "one screen back") sends it without debugging on |
| `devsub` (Home) | 0x1000 | 0x6002 | second button (Miyazaki's scenes) |
| `service` (F2) | operator | 0x800 | cursor down in some lists, play / stop in viewers |
| brake held + `item` | | 0x80 | the game's own combination for "down" |

Input bits 4 and 8, which some of Miyazaki's scenes test, come from none of
these (probably a controller of the development machine).

With the debug byte set, `FlowDispatcher::MainLoop` also changes the overlay page on
0x40 and 0x80: moving a cursor up or down turns the pages. F4 turns them
back; page 0 is none.

| Scene | Inside it | Leave |
|---|---|---|
| scene list | PageDown / F2 down, PageUp up, Space selects | selecting |
| 0, 1 | go on to 2 by themselves | |
| 2 race set-up | PageUp / PageDown / F2 choose the line, Space changes the value (held: repeats on the three item lines), End starts | End |
| 5 Cab | shows wheel and pedal values | Space or End: back to the scene list |
| 6 Miyoshi | PageUp / PageDown line, Space changes stage / type / player | End: next scene of the table |
| 9 Hidaka | PageUp / PageDown, Space opens the sub-scene | End: scene list; End inside a sub-scene: back to this list |
| 10 Yokome | PageUp / PageDown, Space runs the entry | End: scene list |
| 11 Miyazaki | console menu; its pages use Space, Home and bits 4 / 8 | End: scene list |
| 16 Sprite Viewer | Space next, End previous, steering steps with repeat, accelerator held: steps of 50, F2 back to number 0 | none (use the port's menu) |
| 17 Flash Viewer | Space next, End previous, steering steps, accelerator held: steps of 10, F2 play / stop | none |
| 18 Live Test | steering or F2 changes the clip, accelerator / brake lengthen / shorten it, Space plays, End stops | none |
| 19 Ending | plays | by itself, to the scene list |

Read from the sources; tried on Linux: the scene list (up, down, select),
Yokome's list (up, down, leave), the race set-up page with End (the race
loads and runs).

### What the race set-up page can ask for and the game cannot do

The page offers every stage, character, kart type and item number, also the
combinations the normal game never builds. Those that ended the program are
caught by the port now, each with a line in the log (`OSPanic` or `nav:`):

- kart type GOLD with WALUIGI or MAMETCH: `gold_waluigi.dat` and
  `gold_mametch.dat` on the disc are copies of `gold_mario.dat` (same size,
  joints named `mario_cart_*`). `KartDriver::InitFull` looks for
  `waluigi_cart_*`, finds no joint and reads through a null pointer. The
  port gives these two the normal kart
  (`port/patches/src/game/clGame.cpp.patch`).
- an item whose number reaches the AI's hit reaction table unconverted:
  `g_enemyItemTable` has 159 entries, the callers accept numbers up to
  0x114, and a number past the end read the kart tuning floats behind the
  table as a steering action number (`SteerMgr::ApplyItemHit`, the old
  `HitPostureMgr::ApplyItemHit`, called from `ApplyIncomingItem`). The port treats such a
  number as entry 0, no reaction
  (`port/patches/src/game/EnemyItemTable.cpp.patch`). The log line names the
  item number.
- a stage without course data: stage 00 "TEST" names no collision file (an
  empty string), and "DN stadium" LONG at the fourth time zone names
  `dn_stadium__long.bin`, which is not on the disc. The loader does not look
  at the result and `Collision_RegisterSpecialFaces` reads through the null
  pointer (address 0x28). The port does not start such a race: the normal
  flow begins instead, with `nav: flow 4 not started, the course of stage N
  has no data (...)` in the log (`FlowDispatcher.cpp.patch`).
- "enemy max 00": the announcer looks up the kart at the second rank and
  reads through the null pointer some seconds into the race
  (`RaceVoice_TickReactionCalls`). The port answers such a lookup with an
  entry that takes part in nothing (`voice/RaceVoice.cpp.patch`).
- "enemy max" 06 or 07 (eight karts; the normal game has six): the player
  starts from grid place 7 or 8. On stage 03 reverse those places lie where
  the path's first nodes count as passed, and stage 04 LONG has no eighth
  place at all (its table parks it at (10000, 850), off the course). The
  kart got no path node, the course map found no kart of the player and
  read through a null pointer (`clCrsDisp::UpdateMarkers`, address 0x24c).
  The port puts such a kart at the path's node 0 (`PathManager.cpp.patch`);
  the race runs and counts its laps.
- no character set (-1), which the page shows as it finds it: the kart's
  constructor indexes a table with -1. The port does not start the race
  ([`menu.md`](menu.md), "Going to another flow").

All of these are in the arcade program itself; whether the cabinet would
stop the same way was not tried.

`port/tools/setup_page_sweep.py` starts a race from the page for each line of
a list of settings and says which copies died and where; its built-in list
has 134 lines (every stage, both lengths, reverse, the time zones, time
attack, every character with the gold kart, 0 to 7 opponents, eight karts on
every course, the levels, items past the table, the page used several times
in a run, the page after a normal play). What the list does not answer:
"BATTLE" as game mode waits for other cabinets and never starts (alive);
stages 09 to 16 ("Challenge") run the mini games and return by themselves.
Results: [`census.md`](census.md) section 52.

A scene started from here gets none of the state the normal flow sets up
before it (player data, course, card).

## Tried (Linux, 2026-11-12)

Each entry started with `MKGP2PC_START_SCENE=N MKGP2PC_DEBUG=1`, card
service off, and looked at after about 40 seconds at full speed:

| N | Result |
|---|---|
| -4 | scene list shown; cursor and selection work (entered Hidaka, then one of its sub-scenes) |
| 0, 1, 2 | a race set-up page drawn with the overlay (stage, direction, time zone, character, kart, mode, class, items...) with item icons |
| 3 | the normal game |
| 4 | goes straight into a race |
| 5 | "Volume caribration" page: wheel and pedal values |
| 6 | stage / type / player selection page |
| 7 | crash at the first frame: the scene's `Draw` slot is null |
| 8 | the normal game (attract) |
| 9 | Hidaka's list of 14 sub-scenes |
| 10 | Yokome's list (Menu Disp, Menu test, Result Disp, Item Setting, Cup Select Viewer, TEV Setting test, Game parameter, Screen Adjust, GameFont test, Ez title, Particle test, Performance test, New sprite test, Old sprite sample) |
| 11 | Miyazaki's console menu (item names are Japanese and do not show with the ASCII font) |
| 12 | the test menu |
| 13 | the attract sequence |
| 14, 15 | crash: the constructor returns null unless a challenge game is selected (`g_cupId` 9..), as it would on the cabinet |
| 16 | sprite test mode, shows `adjust.tpl` |
| 17 | flash test mode, plays `ani_100cc_nonsel_end.bin` |
| 18 | plays `live_A01.dsp` and shows the play time |
| 19 | the ending scene, then back to the scene list |

Overlay pages 1, 2, 7 and 12 were looked at during a race.

Scene 11 crashed before this work for a reason of the port's link:
`src/game/mapobject/clMiyazaki.cpp` declares the same data labels inside
eleven namespaces (`view9::lbl_806D15FC` ...), one per type, and every such
name had become a stub. `link_census.py` now wires a data name inside a
namespace to the plain name (133 names, all of that unit).

Not tried: the sub-scenes of scenes 9, 10 and 11 one by one, the Windows
build.
