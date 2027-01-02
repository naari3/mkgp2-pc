# Checking docs/behavior against the running game

mkgp2-decomp's `docs/behavior/` describes what the game does, read from the
restored source. `port/tools/behavior_check.py` measures the same numbers
and rules in the running game: the build without graphics, under gdb, with
breakpoints that log the game's own variables. An entry of those documents
marked *(measured: NAME)* was checked by the check NAME here.

The port runs the decompiled code, so a check shows what that code does
when it runs (frame by frame, with real inputs, other karts and items); it
does not show the cabinet's hardware. A difference is either a misreading
in the document (fix it in mkgp2-decomp) or a fault of the port (fix it
here).

## Running it

Build the no-graphics game first (docs/port/build.md, "The game code"):
`python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --link`.
It needs gdb (`apt install gdb`).

```sh
python3 -I port/tools/behavior_check.py --list
python3 -I port/tools/behavior_check.py --iso ISO coins walls hits
```

Each check prints one line per rule: `agrees`, `DIFFERS`, `not seen` (the
play did not reach it) or `measured` (a value with nothing to compare). The
logs stay in `build/behavior_check/<run>/` (`log.jsonl`, one JSON line per
breakpoint hit; `gdb.txt`). Most checks take one to three minutes; `cpu`,
`versus` and `link` take longer. `--control N` moves the control port
(and, for the linked checks, the link ports) so that two checks can run at
once; `--work DIR` keeps their logs apart.

| Check | Document | What it measures |
| --- | --- | --- |
| coins | kart_driving.md | the coin bonus, its easing, the distance a frame; time-attack laps with 0 and 15 coins |
| walls | kart_driving.md | coins lost on wall bumps against the 30/60-frame rule; the front-bump slowdown |
| karts | kart_driving.md | coins lost on kart contacts against the 60-frame rule |
| start | kart_driving.md | the rocket start: when the accelerator must go down |
| hop | kart_driving.md | the hop input, its lift, the drift shield and the drift end |
| drift | kart_driving.md | a race of the automatic driver's hops in curves: how each drift ends (angle, grip, wall), the grip while drifting, KartMovement's drift flag, no shake after a drift |
| lane | item_hits.md | items given to the player and used: how long each stays in ItemSecondaryLane, which hold ITEMFX_SHIELD, a drift's end confirming a held shield again |
| heavybump | kart_driving.md | the computer karts the player touches are made heavy: the player takes a hammer hit passed as 0x123 |
| terrain | kart_driving.md | round 1 of the eight cups, the wheel pulled off the line now and then: the terrain probe, spdScale and mueScale from the surface bits, the 0.7 velocity cut, the wood-road rumble (about 13 minutes) |
| cpuboost | cpu_karts.md | a computer kart handed dash mushrooms: each frame's movement against 1 + 0.0125 × boostTimer; the unit of its speed |
| coinrows | kart_driving.md | the course coins: how far away a coin is taken (magnet too), how a lost coin comes back, that a taken coin stays with its kart |
| wallfront | kart_driving.md | front corners in a wall: the turn of 1.5 × the steering, the 1 % above progress 2000, the lift over a raised ledge |
| roulette | item_roulette.md | the spin length, the stop on the shown slot, no slot twice |
| cpuitems | cpu_karts.md | which item a computer kart draws, and from which list |
| hits | item_hits.md | items sent at the player's kart: body damage, timed lanes, cooldown, the drift shield |
| cpu | cpu_karts.md | the computer karts' pace states and speed range steps |
| versus | kart_driving.md, cpu_karts.md | the versus catch-up of the trailing human kart (two linked copies) |
| flow | screen_flow.md | the menu steps of GP and time attack without a card |
| course | course_features.md | item box radius and wait; the dash zone's auto run (Rainbow cup) |
| camera | camera.md | the course intro shots and fades; none in time attack |
| challenges | challenges.md | each challenge game's time limit at 50cc; coin loss there |
| testmode | test_mode_settings.md | the boot volumes |
| voices | voices.md | the character line for each item hit, a bump and a hop; OVERTAKE never plays |
| link | link_versus.md | the host's and the client's waits in a linked race, with one copy slowed |

## How it works

`port/tools/behavior_gdb.py` runs inside gdb. `BEHAVIOR_PROBES` names a JSON
list of breakpoints: a function or `file.cpp:LINE`, an optional condition,
the expressions to log, and gdb commands to run at each hit (for example
setting the kart's coins). A probe does not stop the game. The frame number
is control.c's frame counter.

- Line numbers go by the copy of a unit the build compiled: a unit with a
  port patch is compiled from `build/pc-census/<unit>.patched.cpp`, so
  `line_of()` and `line_after()` read that copy.
- Breakpoints must not call game functions while the game runs (gdb hangs).
  A probe marked `mailbox` instead stops at its next hit when a command is
  waiting in `<log>.cmd`; the commands run there, for example `bh-inject
  ITEM_BANANA`, which builds an item and calls
  `clCarObject::ApplyIncomingItem` on the player's kart.
- Item hits must be sent in a GP race: time attack has no item visuals set
  up, and the game stops in `clRubStar::Update`.
- `g_raceEnded` can still hold the attract race's end; `race_ended()` only
  believes it well after the race began.
- The linked checks start two copies with `MKGP2PC_LINK_MODE=network` and
  `MKGP2PC_HZ` (60, or 30 for the slowed copy); the first one up is
  cabinet 1, the host.

## Guessed names

`port/tools/name_check.py` uses the same machinery to check names that
mkgp2-decomp guessed from the code. The results are in
`docs/notes/guessed_names.md` of mkgp2-decomp.

    python3 -I port/tools/name_check.py --iso ISO sync syncsolo synclink synccoin synccard
    python3 -I port/tools/name_check.py --iso ISO items --only 0x35-0x40
    python3 -I port/tools/name_check.py --iso ISO credit voice

- `sync`, `syncsolo`, `synclink`: every value written to `g_syncTarget`, with
  its name in `GameIds.h` and the function that set it: in the attract loop
  and the test menu, in a solo race up to the game over, and in two linked
  copies. `synccoin` and `synccard` are `synclink` with a coin at the continue
  screen and with the card reader on.
- `items`: hands items to the player and two computer karts, and lists which
  function makes each item object, how often it hits a kart, and per
  `ItemCategory` whether the items stay at the kart, go ahead or are left
  behind. Two items take about ten seconds.
- `credit`: what each credit slot (`CreditIds.h`) is made active and paid
  for at: a play with one coin, a race cut to 5 s, no and then two coins on
  the continue screen; a new card bought; a card of each of the first game's
  versions (renewed). About a minute.
- `voice`: the priority of every announcer line pushed in a race driven
  with items and hops (`VoiceIds.h`), with the function that pushed it.

`behavior_gdb.py` has two options for it: `every` logs only each Nth hit, and
`each` logs the used entries of an array (here the item objects).

## Results of 2026-12-31 (main de7a73a15)

All checks agree with the documents after these corrections, made in
mkgp2-decomp the same day; no fault of the port was found.

- The hop is not a button: it is the brake pressed while the accelerator
  is held (`JUMP_INPUT_ACCEL_ADD_BRAKE`, cmd.cpp).
- The rocket start: the accelerator may go down from about 1.4 s before
  the start (the speed curve keeps rising for about 80 frames).
- Boss Galaga's grab lasts 60 frames, then the damage waits for the
  landing: 75 frames in all.
- The computer karts' pace timer stands while the kart is first; their
  speed range moves its step twice a frame (AccelInterpolate, then
  UpdateMovement).
- A dash zone's auto run lasts only while the kart is in the zone (93 to 97
  frames on the Rainbow cup), not 5 seconds.
- Time attack has no course intro (the camera is made with isPlayer 0).
- In the challenge games the coin loss stays on except in YI, but those
  courses have no coins, so a bump takes none.
- A linked client waits for the host only before the first frame comes;
  after that it runs the newest frame again when no new one has come (the
  read index never reaches the write index).

## Results of 2027-01-01 (main 15bf19ccd): drifts, shields, self-used items

The checks `drift`, `lane` and `heavybump` were added while mkgp2-decomp's
item, shield and drift sources were read again (decomp PR 15080). All agree;
no fault of the port was found. What they showed, now in the documents:

- A drift ends by the angle in practice: 12 to 19 drifts a race, 0.02 to
  1.07 s long, all ended at 3.1 to 10.0 degrees. PerFrameStep compares the
  sine of the angle with 10 degrees in radians, so the limit is 10.05
  degrees. The grip (`KartMovement::response`) is 0.02 or 0.03 when a drift
  starts and at most 0.08 during it, far from the 0.2 that would also end
  it. `KartBoost::CheckDriftShake` is called at each end and answers 0.
- The items a kart uses on itself stay for the seconds ItemSecondaryLane::Handle
  gives them, to the frame: shield 420 frames, reflecting shield and heavy
  mushroom 300, giant and invisibility mushrooms 480, star 360, cake 30,
  magnet 600. The shield, the star and the cake hold ITEMFX_SHIELD.
  EndDrift clears that flag and confirms a held shield again at once.
- A plain kart touching a heavy one takes the hammer as 0x123; computer
  karts ignore the id.

The checks read two members by both names (`jumpBoost`/`drifting`,
`blend`/`secondsLeft`) until the next upstream sync brings the new ones.

## Results of 2027-01-01, later: terrain, computer kart boost, lap time

`terrain` and `cpuboost` agree (decomp PR 15081 took the numbers into
docs/behavior). `terrainL` and `terrainR` are one probe (60,787 samples);
both terrain scales matched the surface bits in every grounded sample; 28
velocity cuts to 0.7; the wheel rumbled in 263 of 276 wood-road samples.
A computer kart's dash mushroom moves it about 2.4 times its step at first,
back to 1 after two seconds. bug_check `lap-frame` (bug_check_low.py) shows
an original quirk: every lap after the first is counted one frame too long
(0.97 frame measured, the rest float rounding). No fault of the port.

`coinrows` agrees (decomp PR 15082): 154 coins taken, the farthest at
23.9 of the 24-unit radius; each of 37 lost coins reached its respawn wait
20 frames after release and was idle again 331 frames later (300 + 30 + 1);
101 of the taken coins never came back in the race, since a taken coin
returns only when it is lost. Pitfall met on the way: a killed run left its
gdb and game behind holding the control port, and the next runs talked to
that old copy (frame numbers all 0). Kill your own leftovers first.

`wallfront` agrees (decomp PR 15083): 590 front-corner hits, each turned the
kart by 1.5 × its steering, all above speed progress 2000 (of 5000), so each
also took 1 %. The lift over a ledge 5 to 15 high was not met on the time
attack course; it stays read from the code.

## Original bugs

`port/tools/bug_check.py` does the same for mkgp2-decomp's
`docs/notes/original_bugs.md`: it makes a bug of the original game happen
and measures it. It uses behavior_check's machinery (the no-graphics build
under gdb, probes at source lines, the control port), sets the roulette's
items for the race where an item is concerned, and prints "as written",
"DIFFERS" or "not seen" per bug.

    python3 -I port/tools/bug_check.py --iso ISO --list
    python3 -I port/tools/bug_check.py --iso ISO cans mic --control 29960

The versus checks run two linked copies under gdb (the first up is the host);
`last-items` needs `--card FILE`, a card the game wrote (`card_life.py
--games 2` makes one; card files stay out of the repository).

Probes name lines as the build's debug information numbers them: a patched
unit's copy in `build/pc-census` starts with `#line 1`, so its line N is
line N - 1 there (`line_of`, `line_after` in behavior_check.py; before
2027-01-01 they were one line late for patched units; the checks that used
one, roulette, flow, testmode and link, were run again and still agree).

With `--gfx` it runs the graphics build on an Xvfb display (`--display`,
default :140); `--shots DIR` keeps a picture a set number of frames after
the probe first fires (the game is photographed every few frames while a
picture is wanted, and the nearest one is kept). Run several checks at
once on different `--control` ports and displays.

| Check | Bug | Result (2026-12-31) |
|---|---|---|
| cans | The cans fall off 10 frames after they clamp on, not after 1200 | as written: held 11 frames, timer set to 1200 |
| mic | A used microphone never fades and keeps rising | as written: 14-17 used per race, none faded, heights up to about 600000 |
| tacks | The three tacks of a throw take the held item's pitch | as written: the three of each throw share one pitch |
| firecrackers | Five pieces get bends 12, 8, 4, 0, -4 degrees | as written: mean 4 degrees to one side |
| oil | The landed oil never makes its slippery pool | as written: child always 0, every hit is the blob's own kind |
| boxes | A broken item box comes back after 2 frames, not 3 seconds | as written |
| noko | Every Koopa of the DK challenge picks path point 0 | as written: 15 Koopas, point 0 each |
| bag | The laughing bag does not swing while it only hangs | as written: angle still in animation 4 |
| mushroom | The giant mushroom's first frame takes the largest stretch | as written: 1.80 tall on the first frame, about 1.1 on the next; phase stops at 101 |
| banana-voice | A banana hit is followed by the held-item announcement | as written |
| laid | Dropped items stay until more than 3 lie; the count can go below 0 | more than 3 stayed; the count did not go below 0 in the race measured |
| cpu-timers | The think box's bonk and hit timers count down once per computer kart | as written: 5 karts, the timer drops 4 between the first kart's call and the last |
| vs-cpu | Versus host: every computer kart draws from kart 0's item list; the computer-DK test never holds | as written, two linked copies; but every computer kart is given the same list in versus (the frame's shared seed), so the first changes nothing |
| vs-course | Versus course screen: with course 8 agreed and chosen the row starts from its first-page place | as written: x 742 instead of 102 |
| last-items | With a card: the three "owns the last items" checks all look at the first; the answers do not fade | as written: item ids 61, 61, 61 for last items 6, 2, 1; alpha 0 until frame 5, then 1 |
| overtake | The voice for a gained place never plays (the test compares the kart with itself) | never plays, but for an earlier reason: the ranking loop stores the new rank before comparing, so rankImproved stays 0 on one cabinet (player 7th to 1st, 14 places gained) (2027-01-01) |
| land-smoke | Every landing puff gets 0.4 or 0.45, not the size it was dealt (`--gfx`: the no-graphics build runs no kart effects) | as written: sizes 0.5, 1, 1.6 dealt, 0.4 and 0.45 set (2027-01-01) |
| flow-ring | The menus' countdown ring never picks its first sprite | as written: previous second never below -1, rings 1-3 only (2027-01-01) |
| attract-title | The attract title page does not fade in | as written: alpha 0 on its first 30 frames (2027-01-01) |
| hit-voice | Waluigi and Mametchi read g_hitMessageScales as their hit voice | as written: the build's words 0x3FA66666, 0x3F800000 (read with gdb; .mw_rodata keeps the console's order) (2027-01-01) |
| tibikko | The shrink potion's burst sound starts three times | as written: 3 per rebound (2027-01-01) |
| gummi | SE_ITEM_HIT twice at a wall; the bounce's wobble does not cancel | as written: 3 wall bounces; one turn multiplies the size by 1.15 (2027-01-01) |
| egg | The egg's contents are 0-15 modulo 3 | contents 0-2 from that line; 15 eggs (8/4/3) are too few to see 6:5:5 (2027-01-01) |
| dossun | A deflected Dossun checks its collision twice | as written (2027-01-01) |
| uso-alarm | The fake alarm's blend is 0.05 every frame | as written (2027-01-01) |
| banana-train | A banana train hit asks the announcer with no target | as written: target 0 (2027-01-01) |
| kakukaku | The kart part items' glows get alpha 0 (`--gfx`) | as written: 334 glow frames, alpha 0 (2027-01-01) |
| screen-fade | The versus "please wait" sheet gets colour 1 and alpha the low byte of 255 x (255 - level x 25) | as written on the PC too: colour (1, 1, 1), alpha 26, 51, 76, 101, 126 for levels 1-5; two linked copies (2027-01-01) |
| roulette-reels | The roulette reels stand at 160 and jump to 205 on intro frame 8 | as written; versus without a card (2027-01-01) |
| class-confirm | The class screen releases two flags as sprite handles; a 1 hides sprite handle 1 | as written (indicatorStarted 1), but pool entry 0 already had keep and visible 0, so nothing seen changed (2027-01-01) |
| cup-panel | The round screen preloads another cup's panel | as written: cup 7, row 0: preloaded 6692, shown 6764 (2027-01-01) |
| pooka | A falling or timed-out Pooka never looks up the ground | as written: directHit 0 in every fall frame (2027-01-01) |
| glow-trail | A green shell's glow past its limit lands magnitude / limit away (`--gfx`) | as written, with an addition: 230 of 240 landed 1.0-4.5 from the shell, but while the limit is still small (1.6-5.3) 10 landed 4.8-13.2 away, past the limit (2027-01-01) |
| nise-coin | The fake coin's wrap adds a turn from 0 up and takes it off again | as written: the angle ends in 0-360 degrees (2027-01-01) |
| kuppa-shell | A rolling Bowser shell drops its sideways slope | as written: rotation.z stays 0 over 205 rolling frames (2027-01-01) |
| course-preload | The course screen preloads 9 of the 16 thumbnails | as written: rows 0-8 (time attack) (2027-01-01) |
| tlut | Colour-indexed sprite textures read TLUT0 whatever TLUT their palette went to | not seen: the menus and a race load some 170 of them, all drawn as first textures, whose palette goes into TLUT0; neither other path met one (2027-01-01) |
| ranking | The attract ranking page repeats the short course's normal record in its reverse row | not seen: the attract loop's steps (g_attractStatusEntries, read with gdb) have no ranking step, so the page is never shown (2027-01-01) |
| namco | The Namco logo ends with a second Save (`--gfx`) | as written: the Draw reaches the closing Save (2027-01-01) |
| peer-course | A peer's round 127 reads the course row past the table | the port reads x, y = 0, 0 there (console 0 and 0x801D8284, a denormal): the same place for the hidden icon (read with gdb) (2027-01-01) |
| round-tile | The round screen flips the offset of tile 2 only (`--card`, veteran_card.py --preset round-2) | as written: tile 2 selected moves -10 / -15 (2027-01-01) |

No fault of the port was found: every result is the original game's.
The pictures `--shots` keeps show the moment the probe first fires, which
is often another kart's item out of view; the numbers are the evidence.
Under gdb the graphics build gets real-time signals from the renderer's
threads; behavior_gdb.py passes SIG32 to SIG50 on without stopping.

### The entries at 0x80200000 and above

Their checks are in `port/tools/bug_check_top.py`. With
`BUG_CHECK_KEPT=1` most of them judge the logs of their last run again
instead of playing (for work on the verdicts).

| Check | Bug | Result (2027-01-01) |
|---|---|---|
| hud | The race panels after the goal: the rank's last shrink goes to the slide, the face has no slide, hidden sprites are shown again, the time digits stop 1 to the left | as written; what is shown again stands off the screen (time x -158, digits -137, lap 750). The face's slide hangs on a timer nothing starts |
| lastsecs | After a small extension the first last-seconds number due is not shown | as written: time set from 3.5 back to 4.5, then 2 is the next number shown, not 3 |
| result-screens | Coins-to-go count, backdrop and dark layer vanish instead of fading | as written, with one cause corrected: the backdrop is hidden by clCSSceneCoinMilage::Update, a frame before clResultType00::Leave asks for the fade |
| coin-wait | Linked continue: the "more coins" panel is stepped twice a frame | as written on both cabinets: open for 90 frames instead of 180 |
| item-burst | The mirror's item burst is never freed when it ends | it never gets there: all 40 bursts went with their icon after 8 frames, still growing (entry corrected) |
| face-pen | The pen's tilt on a face is taken as radians | as written: 152.1 and 314.4 degrees instead of 210 and 150. The faces are asked for through EnemyFace_Request, as a hit does |
| dn-stop | The jump challenge's kart is not steered after its landing | only while it rolls to a stop: turned 15 degrees at the landing, it was steered back from 162 to 175 (entry corrected) |
| kp-flame | A flame of Bowser hits at any height | as written: in all 42 frames with a hit the flame was 8 to 15 below the kart |
| wc-left | The banana challenge leaves its bananas and edges allocated | as written |
| ship | The Mario cup's fruit ship swings back once a round | as written: z -2084, back to -656, out to -2202 |

### The entries at 0x801D0000 and above

Their checks are in `port/tools/bug_check_hi.py`; bug_check.py takes in
every `port/tools/bug_check_*.py` file's `CHECKS`, so threads adding checks
at the same time each keep a file of their own.

| Check | Bug | Result (2027-01-01) |
|---|---|---|
| crs-map | The course map tests `order[i]` but reads entry i; once hidden it releases the map again every frame | as written: in GP `order[n] == n` for all 6 karts, so the wrong index changes nothing; 0xC20 released on 336 frames in a row |
| cpu-pace | CatchUpBonus and HoldBackBonus give their bonus only on the frame the pace state starts | as written: catch-up 4012 calls, 41 starts with a bonus (46 to 407), 3971 with 0; hold-back 179 calls, all starts |
| degu | A computer kart's use cooldown is always 60, whatever g_deguItemCooldownSecs says | as written: 12 items, all 60; the table's entries would give 180 to 480 |
| rival-avoid | The two wall probes share one distance; a squared distance is compared with 1000 | DIFFERS from the note: the first probe's hit stays when only it hits (1144 of 1761 frames it hit, the second replaced it in 678); the squared distance is never below 1000 (least 2832), so the steer only says whether either probe hit a wall |
| rivals | DrawCaution twice a frame; STATE_RELEASE releases again every frame; RES_CP_FACE_MARIO never released | as written: 2 calls per face per frame over 46185 face frames; released again on 238 frames; 0xC49 loaded 3 times, released 0 |
| face-release | ~clFaceEffect releases 0x540, which it never loads | as written: 6 faces deleted, 0x540 loaded 0 times, released 6 |
| vs-faces | clEnemyFace::Sort compares by position after a swap; ~clEFacePoly releases entry 12 twelve times | the sort: not seen, two linked copies show two faces and one comparison cannot go wrong; the release: as written, 24 releases of id 0 |
| vs-faces3 | the same with three linked copies | the sort: not seen, each copy still shows only two faces (the other two cabinets') |
| vs-faces4 | the same with four linked copies | the sort: as written, 421 of 34272 frames with three faces out of order (distances 0, 0, 3834, 3753 drawn as order 3, 2, 1, 0: the nearer face first, so the farther one covers it); the release: 144 releases of id 0 |
| nose | A computer kart's nose bomb starts the pen's timer | as written: 27 uses (effect kind 22), rakugakiTimer 779 after a use, hanakusoTimer 0; a new use restarted the timer before it ran out, so the end (clearing the pen's 0x55) was not reached |
| press | The press reaction's timer starts at 30, so only its first stage runs | as written: 60 press frames on 2 karts, e 0 to 29 |
| dn-smoke | The DN start dinosaur's smoke boxes are read two points past each list | as written: the PC data equals main.dol; 57 puffs spread over (-628, -729) where (80, 279) was meant |
| flow-panel | A message asked for while the card message panel is busy is kept in pending but never shown (`--card`) | not seen: in a card game (two plays) the panel was asked for one message, while closed. Its callers wait for the panel to close (clFlowCard, clRsCard's play check) or ask again every frame (clRsCard's saving and take-card notices), so a lost message would only come later |

The nose check gives every computer kart a list of nose bombs only
(`g_aiItemLists`, three ids and the -1 end). Its `case` line has no code of
its own (the compiler shares the pen's), so it probes the item's effect
kind and the timers at the top of UpdateItemEffects. hanakusoTimer and
rakugakiTimer are never set by the constructor (original_bugs.md,
"Members the constructor leaves unset"); in the PC port they start as
whatever the heap held, so a kart that has not used an item can show
large numbers there.

`versus_n` in bug_check_hi.py starts the copies 3 seconds apart, coins only
once every copy is at the title and stops with an error if the copies did
not all end up in one race (each copy's `karts` must list every cabinet).

### The entries below 0x80140000 (lane 1)

Their checks are in `port/tools/bug_check_low.py`. Those of this range
measured before are in bug_check.py (lane 3's list).

| Check | Bug | Result (2027-01-01) |
|---|---|---|
| rank-local | IsLocalSlot's range test is never true | as written, and it changes nothing in a GP race: only the player's slot 0 asks (18 item boxes counted; no computer kart's call reaches it) |
| cam-shake | Nothing starts the race camera's shake | as written: 9,429 camera steps with the timer 0, PlayCamShake::Step never ran |
| high-beam | With a wall nearer than 5 the lamp's near light spot is neither moved nor hidden | as written: 22 frames with the wall nearer than 5, the spot unchanged in all; driving straight into the wall the height test had hidden it further out, so nothing stayed on the screen |
| demo-kp-wind | The Bowser challenge demo's wind fade test is always true | as written: the fade line ran on 374 of 380 frames outside 120-125, with the level clamped to 0 or 255 there |

Not run from this range, by reason: the end of an item pose reading
`parts[-1]` (KartDriver::ItemStateMachine) needs an item taken from the
player while held (Bagubaguti, the heart, the Pakkun flower, hand-over,
Bero) and the sanitizer build has already seen it; the Jigen bomb's height
needs a grown or shrunk kart; ItemEffectBus::Commit needs oil ending on a
punctured or snowed-on kart; DispatchHit's point is replaced by one toward
the camera, which the code alone decides. The kart and sprite effects
(side water, shield sound, hit splash, magnet glow, ink, IsOnScreen,
Resource_LoadTexUV) are small screen effects, and the input ring
(ScanDoubleAccel), the recorder (LinePath_Step), GetSlotItemId and
SpriteHandle::Draw's counter are decided by the code alone.

## Three and four linked copies (2027-01-01)

Measured on one Linux machine, every copy on 127.0.0.1.

- Photos (`photo_check.py --copies 3|4`, the first copy with the `test`
  picture, the others with striped pictures): with 3 and 4 copies, with and
  without graphics, every cabinet's photo is the same on every copy and
  each is the right cabinet's. Pictures of the race show the other cabinets'
  photos as the faces over their karts. A graphics copy on the processor is
  slow: if it reaches the entry screen after the others closed it, it plays a
  game of its own (it goes from the photo to the cup screen, not the versus
  course screen), which looks like a photo that never arrived. photo_check
  now brings every copy into the entry screen before pressing on, and fails
  if the race does not have every copy (`--hz 60,60,20` makes one copy slow
  without graphics).
- Cards (`vs_cards.py --card BASE --copies 4 --races 3`, a different card
  per copy made with veteran_card.py): in every race the four copies ran
  together, each card lost one play, the winner's card counted one win and
  the other three one loss, the mileage went up by that copy's own coins and
  ranks and laps agreed on every copy. A race a copy was killed in (the
  others show the link error) left all four cards as they were. When the
  copies split into two games, vs_cards runs the race again instead of
  checking the cards.
- The PC port's cabinet numbers: four copies on one PC that coin in the same
  second could leave one copy with no number ("four cabinets are already
  there", once in five races), and on several PCs copies that coin together
  took the same number. Fixed on 2027-01-01: the number is claimed first
  (docs/port/cabinet_link.md, "Start at the same moment").

## Cards of long players (2027-01-01)

`port/tools/veteran_card.py BASE OUT --preset NAME` writes a card of a player
who has played a long time over a card the game bought (`card_life.py
--games 1`; never a player's own card, and no card file goes in the
repository): every cup and URA cup cleared, every item, every course record,
wins and losses at 999, the play count at 50, one play left, mileage near a
milestone, near 65535 or near 99999. `card_life.py --card OUT --games 3`
then plays it (GP in two classes and time attack) and checks every write.

| Preset | Result (Linux, nogfx build) |
|---|---|
| maxed | no fault: the 4000 milestone passed (3995 -> 4009), the last play emptied the card and the renewal gave 48 more; play count stays 50 |
| front-cleared, round-2, milestones, last-play | no fault: URA rounds and round 3 played, the 1470 kart milestone passed, renewal at 0 |
| mileage-65535, mileage-high | the original game's fault: `card_unpack` keeps only the low 16 bits of COIN_MILAGE (`clrlwi r0, r0, 16` at 0x801D458C), so 65540 reads back as 4 and 99990 as 34454; the karts and the first-person view, which go by the mileage, lock again |

The streak (RANKIN-TAG, time attack top three at 100cc, up to 31) is kept as
its lowest bit only: the field is five 1-bit slots and the game writes slot
0 (the maxed card's streak 1 became 2 in the play and was saved as 0).

### Milestones, titles and versus with these cards

`port/tools/veteran_play.py --base CARD milestones|titles|versus` (Linux,
nogfx build; milestones and titles under gdb):

- **milestones**: 93 races, each from a card one coin short of a milestone,
  and two more. Every milestone opened its window of the table's kind
  (kart and tuned kart of the table's character in
  g_coinMilestoneCharas order, wig 0..9, item, first-person view), the item
  given is the one shown and is on the card with LAST-GET-ITEM, the card's
  mileage grew by the coins counted, and the "next" window named the next
  milestone. 90 coins over 1429 (the test sets g_earnedCoins) opened the
  1430 item, 1470 kart and 1510 wig windows in that order. A card with every
  item skips the 3670 item window (no item left; "Get item error" in the
  log) and names 4000 next. No fault.
- **titles**: the coin mileage titles (1470, 4000, 10000) are picked at the
  goal, before the coin screen adds the race's coins, so they come the race
  after the mileage enters the range (1480 gave 0x3C; 1469 crossing 1470 did
  not). Every front cup cleared at 100cc gave title 2 (8 with MISS-GP), a
  cup's first round 3 clear 0xF, the time attack streak 1 -> 2 title 0x1D;
  each showed the new title screen and was written to the card.
- **versus** (two linked copies, each with a card): 998/998 -> the winner
  999/998 and an item, the loser 998/999; 999/999 stays 999/999 on both
  (every item owned: no item); 99 wins and 0 losses losing -> 100 races,
  title 0x18; 2 wins and 0 losses winning -> title 1 (three wins, no loss);
  the 100th win -> title 0x14. No fault.

## The cabinet's records and the date (2027-01-01)

What the game keeps of its own (not on the card) is the time attack table
in the backup memory: per class (100, 150cc), cup, round length and
direction the 50 best times and, for the first ten, name, character and
title (`TaRecord_InsertResult`, Backup.cpp). GP places and ghosts are not
kept by the cabinet. The date is used for: the time the card record was
captured (`card_backup`, shown by the test menu), the operation clock
(seconds of the day, OperationClockState.cpp), the card reader's weekday
schedule, the title by hour of the day and the Sunday title, and the test
menu's clock. `Backup_HoursSinceSaveAtLeast` is never called.

`port/tools/record_check.py` (Linux, nogfx build under gdb): a time attack
whose table gdb fills around the race's own time just before it goes in.
Empty, 25 below (26th), 9 below (10th, the last name place), full (not
kept), three equal times (after them, 4th), all above (1st, the 50th
drops), 49 below (50th); with a card and without (the name entry). In all
14 the place, the order, the moved name records, the ten-best screen (shown
only for a place in the ten) and the table read back by a new run on the
same backup file were right.

`MKGP2PC_CLOCK="YYYY-MM-DD HH:MM:SS"` (new, nogfx build, os_min.c) starts
the game's clock at that local time; the computer's clock is not touched.
`port/tools/date_check.py` plays a GP race with a card from 40 s before a
year end, 2028-02-29, 2100-02-28 (no leap day), 2038-01-19 03:14, the
console clock's end (2136-02-07 06:28), 2200-12-31, a Sunday night, and
2030 then 2027 on the same backup: the card's capture time is the date
given plus the play, weekday and day of year right, the operation clock
grew by the play's length across midnight and after the clock went back.

`date_check.py --conversion [--wine]` compares OSTicksToCalendarTime with
Python for every day from 2000 to 2110 and 20,000 times up to 9000:

- the nogfx build read every date after 2038-01-19 03:14:07 as 1901 (its
  32-bit `time_t` went through `gmtime_r`). Fixed: the date is computed
  without `time_t` and the clock is read with a 64-bit one. Right to 9000.
- Aurora's (the build with graphics), Linux and Windows under Wine: right
  up to 2262-04-11, wrong after (`std::chrono` nanoseconds run out). Left
  as it is: far past the console's own clock (2136).

