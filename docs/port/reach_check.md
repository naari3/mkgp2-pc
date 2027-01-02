# Late screens: the challenge invitation, the staff roll and others

A player in the arcade sees some screens only after many plays: the letter
that invites them to a challenge game during a Grand Prix, and the staff
roll. The overseas check (`region_check.md`) did not reach them. This page is
the check of the PC version on those screens, with the Japanese settings and
with the overseas ones (ENG(A), ENG), and of a few more screens a normal
player sees that no earlier check had shown (the list came from
`never_called.py` over the checker notes of 2026-12-31 and the region
plays, `checker_reach.md`).

Linux only: the no-graphics build, and the graphics build under Xvfb.

    python3 -I port/tools/reach_check.py --iso ISO [--cases NAME,...] [--gfx] [--lockstep]

`--cases` takes the names below (all of them by default). A case wins one
GP round on autodrive with the round chosen in the game's own variables at
the round screen (as `sanitize_play.py` does, with the round's own course
from the round table), in a cabinet whose record says JPN, ENG(A) or ENG
(`region_check.py backups`). After the goal the copy presses nothing; a
screen that still stands after `--idle` seconds (300) gets one pedal press,
as a player would. `--gfx` keeps a picture every `--every` seconds and at
each scene change, and the sound of the whole play; the report gives the
route of scenes after the goal, how long each stood, and the loudness of
each. `--lockstep` plays with the checker build (`float_math.md`);
`lockstep_check.py report` afterwards. `--tries` plays a case again while
the round is not won, and from the second try hands the player a triple
mushroom every few seconds.

## What the code says

From the decompiled source (`src/game/card2.cpp`
`PlayerData::RecordRoundClear`, `clCSSceneAccolade.cpp`,
`clResultType00.cpp`):

- The invitation (`clCSPartsChallenge`) comes when a round won for the
  first time raises the cup's rank to 4 (round 4) or 9 (round 8). The
  challenge game follows at once; its rule card is the letter's second page.
- The staff roll (`clCSSceneEnding`) comes with the first win of round 4 or
  round 8 of the Rainbow cup where the game has card play (JPN, ENG(A)), and
  of round 4 or 8 of any cup in ENG and in ENG(A) with CARD R/W OFF.
- Without a card the player's record starts empty each game, so one win of
  the Rainbow cup's round 4 gives both. With card play the roll is framed
  by "100cc CLEAR" before it and the ura cup message after it; without card
  play (ENG) neither appears.
- The staff roll and the message after it can be skipped with the pedal or
  the item button.

## Cases and results

| Case | Settings | Round | Seen |
|---|---|---|---|
| `jpn_rb4` | JPN | Rainbow cup round 4 | accolade, prize, title, invitation, rule card, challenge (Robo Mario), coin tally, 100cc CLEAR, whole staff roll, "Produced by" with the trademark lines, ura cup message, continue, game over, attract loop |
| `jpn_rb8` | JPN | Rainbow cup round 8 | the same with the round 8 challenge (won on the second try, mushrooms handed) |
| `enga_rb4` | ENG(A) | Rainbow cup round 4 | the same route as JPN; rule card in English ("Reach the goal faster than Robo Mario! Win and get Mario coin!"), the roll's English last lines (Dynacomware typefaces, "Produced by NAMCO BANDAI Games Inc.") |
| `eng_rb4`, `eng_rb8` | ENG | Rainbow cup round 4, 8 | invitation and rule card in English (the no-card text, "...Watch for missile attacks"), staff roll, English last lines; no 100cc CLEAR and no ura cup message (no card play, as the code says) |
| `jpn_dk3_train`, `jpn_dn2_pump` | JPN | DK cup round 3, cup 8 round 2 | the round prizes shown as more than one model: the banana train and the pump on the accolade |
| `jpn_card_pages` | JPN, a card | cup 1 round 1 | the card check after inserting a card that has played: base data, items, items per character, GP 50/100/150cc (the red button turns the pages) |
| `jpn_ta150` | JPN | time attack, 150cc | "スタッフゴーストが出現するようになりました!" after a first clear, then the name entry |
| `jpn_ta_card` | JPN, a card | time attack | the name from the card, new title offer, the internet ranking password, coin tally with a mileage prize, continue |

Every case got back to the attract loop with nothing pressed (the idle
press never fired). No stop, no crash. Each scene had sound; the only
quiet ones are the loading pauses between the race and the challenge
(loudness 0 to 150 against about 2,500 on the result screens).

Help the cases needed, all written into the game's own variables:

- The rounds are chosen by poking the round screen's variables; the
  autodrive seldom wins other cups' round 4 or 8, so every staff roll case
  uses the Rainbow cup, where it wins.
- ENG offers the kart select (no card play) and the presses take the second
  kart, with which the autodrive does not win: the first kart is poked, as a
  player choosing it.
- Round 8 was won only with mushrooms handed (from the second try).
- At 150cc the autodrive drives Mario Highway in about 2'37", over the
  disc's time to beat (122.1 s, hand-typed in the disc's record table), so
  `jpn_ta150` raises that time to 999 s before the race.
- The round's prize is picked when the round screen opens, before the
  poke; the case picks it again for the chosen round
  (`CardReward_RollRandomItem`, `CardReward_Pick`).

Found on the way in the tools: `sanitize_play.py --card` never put the card
in the reader, so each play bought a new card instead of using the one
given. Fixed: it now holds the card at the slot after the coins. The
region check's "ENG(A) GP race with a card" was one of those plays (it
played with a new card).

Not a screen a player can see, from the code: the ghost notice in the time
attack's result board (`clCSResultTA` state `STATE_GHOST`) is never
reached, the board goes straight to its wait (the banner above is
`clCSSceneAccoladeTA`'s); the kart models of the GP result
(`clCSKartModel`, the board's `on` is never set).

## Compared with main.dol

With the checker built for PR 317 (`--lockstep`; the exe and table of
`region_check.md`), every case but the pump one played again, 18 copies
in all with the earlier `jpn_rb4` play: 3,248 functions called, 2,979
compared in 50 million calls. One new difference, `RaceVoice_Update`, 4 of
39,477 calls in one copy that ran beside two graphics plays: at the end of
a voice line `VoiceStream_Poll` asks the sound thread whether the stream
still plays, and the stream ended between the port's side and the
console's, so one side started the next line a frame sooner. That is the
checker's timing, not the game's code; it is in `lockstep_known.txt` now.
Nothing else beyond the known list.

The screens' own code was compared there: `clCSPartsChallenge` (the
invitation and the rule card's `DrawCaption`), `clCSSceneEnding` and
`clStaffrollTask`, the card check pages (`clFlowCCDate`, `clFlowCCItem`,
`clFlowCCCharaItem`, `clFlowCCGP`, `clFlowCCBattle`), `TripleHolder` (the
banana train), `RecordBanner`, `TaPassword_Build`, `CoinContinue`.

## The plays that counted on `--card` (2027-01-01)

`sanitize_play.py --card` put no card in the reader until PR 331: each play
with it bought a new card at the card screen. The checks that relied on it:

- PR 233 (`checker_reach.md`): the kart screen with the coin mileage poked
  (`--poke 11:g_playerData+0x1B4=...`) and the item screen of a Koopa cup
  round. A new card is a card too, so both screens came; but the item
  screen of a new card has nothing to choose from. Done again with a card
  that owns every item (`veteran_card.py --preset maxed`, the ura cups
  cleared, 3,995 coins of mileage, one play left): item screen, the
  remaining-items prompt (`LastItemsPrompt`), the first-person view's
  unlock on the coin screen (`ShowViewUnlock`) reached and compared. Two
  differences came with it, neither the port's:
  - `clFlowCup::Draw`, the ura page's star: ORIGINAL. `Sprite::Sample` does
    not find the part it asks for (6016, it returns 0) and the star's place
    is what the stack held before (gdb on the port: x 45, 185 or 263). The
    console's star stands wherever its own stack had numbers.
  - `Sci2Card_BuildItemGetCardFaceLine` with every item owned returns a
    string of a table that main.dol has no name for: the checker cannot
    match the two results.
  Both are in `lockstep_known.txt`.
- PR 233's time attack password and coin continue, and its "card GP": the
  same screens with the card really inserted were compared in PR 331
  (`jpn_ta_card`, `jpn_card_pages`): no difference. The conclusion stands.
- `region_check.md`'s ENG(A) GP race with a card: played again with the
  card inserted (taken in, written, ejected), under the checker: nothing
  beyond the known list.

## Functions never called, counted again (2027-01-01)

Base: the never-called list of 2027-01-01 01:13 (1,381 game functions,
project files `port/lockstep/lane1-direct-2026-12-31/`). With the plays of
this page and of `region_check.md` under the checker, 118 more were called
and compared; 1,263 are left (list and the reached ones in the project
files, `port/lockstep/lane1-2027-01-01/`). Cases added for them:
`jpn_ta_fpv` (first-person view: time attack, 4,000 coins of mileage,
cancel in the race), `jpn_perfect` (every coin of the course, poked at the
goal: `clCoinPerfect`), `jpn_items_dk`, `_wario`, `_yoshi`, `_bowser`
(items whose use is an animation of the character's model: the punch, the
banana train, the tongue; `SetAnimState` refuses a state the model has no
part for, so Mario never enters them), `jpn_dn2_pump` (`PairHolder`),
`jpn_ta_continue`. All of them under the checker: no new difference but the
two above.

Found on the way: handing Bowser's flame (`ITEM_HONOO_NO_MOTO`) to another
character crashes in `Item_Tick_HonooNoMotoFlame` (a joint DK's model does
not have). The roulette gives it only to Bowser, so no play meets it; the
tool now hands only what the roulette would give.

What is left, and why:

| Group | Left | Why |
|---|---|---|
| developer screens | 372 | reached only from the debug scene list |
| not watched | 298 | no body of the port's own to count (folded into the caller, or the port supplies one) |
| race and results | 132 | below |
| operator, power-on checks, hardware | 121 | test menu lines not played, power-on check faults, JVS/JAMMA inputs, backup faults, DVD faults. The service credit (`PlayStats_IncServiceCredit`) comes from the control panel's coin switch held, a JVS switch the PC has no key for |
| card faults, old and used-up cards | 117 | the card unit's errors, renewing and rewriting old cards, printing; `cardfault` and `veteran_card.py` reach some (the card input replay is being done separately) |
| link and versus | 88 | linked battles to their next race, the link layer (being done separately) |
| effects | 56 | kart effects and steering effects: the checker's build draws nothing (`checker_reach.md`) |
| developer parts in the normal units | 41 | `clEzMenu`, the test scene's message window, course adjustment |
| attract parts | 36 | `clCSPartsNamco`, `Nintendo`, `Sales`, `Namcam`, `Ranking`: not in the attract loop's table, never made |
| dead callers | 2 | `Min<f>`, `Max<f>` of `clDNFlash` |

The 132 of the race and results:

- Never reached in a cabinet's flow, from the code: the GP result's kart
  models (`clCSKartModel`, 13: the board's `on` is never set); the time
  attack's ghost notice (`clCSPartsAppearGhost`, the board goes straight to
  its wait); the password read back in the time attack's result
  (`TaPassword_Get*`, 7: only while a password is valid, and every race's
  `clGame` constructor clears it; `jpn_ta_continue` shows it); base-class
  virtuals that every derived class replaces (`clCSPartsInerface`,
  `clMapEffect`, `clCGame`, `clTaskInterface` of the ending, about 25).
- Items acting on the player's kart or on a CPU in a given state, which
  the plays met only on CPU karts or not at all: the tornado and the
  tractor beam lifting a kart (`CarBodyDamage`, `WhirlInTornado`), Boss
  Galaga catching one, the seal missile clamping on, the Dossun drop,
  eggs and barrels rolling away, an item deflected off a kart, Bowser's
  flame on Bowser (handed, but the race ended first).
- Rare race events: a drift of 5 s (`OnDriftEnd`), a shield blocking while
  drifting (`OnShieldBlock`), overtaking voice (on one cabinet
  `rankImproved` is never 1), the time-up display, the title checks
  `FirstResult` and `UpgradedKartVsWin`.
- The Koopa player kart's animations in the Koopa challenge (throw, drop,
  jump, shell hit) that the challenge plays did not show.

## The ura page's star (2027-01-01)

`clFlowCup::DrawChosenCup` draws the star from a sample `Sprite::Sample`
never writes. What the board's stack holds there follows from main.dol:
`clFlowCup::Draw`'s frame (0x50) lies where the frame (0xa0) of
`clFlow::Draw`'s last `Sprite::Draw` was, the banner's on this screen
(`g_flowBgSprite` and `g_flowBannerSprite` are set, the guide and caption
are not: gdb on the port). So x is the banner's matrix x (0), y its m10 (0:
not turned), red the saved r31 (a heap address, a tiny negative float),
green and blue the two words of f29 and alpha f29 stored as a single.
`main`, `FlowDispatcher::MainLoop`, `Scene_Draw` and `clFlow::Draw` never
set f29, and `__OSFPRInit` clears every register before `main`, so those
are 0. The star is drawn at (-40, 42) fully transparent. The PC version now
sets the same values (`port/patches/src/game/clFlowCup.cpp.patch`; checked
with gdb: x 0, y 0, alpha 0 on every frame). This is derived from the code,
not watched on a cabinet. The checker's line for `Draw__9clFlowCupFv`
stays: its interpreter runs on another stack.

## Rare race events and direct calls (2027-01-01, later)

**Items on the player's kart.** `jpn_hit_by` lets the player lead on
mushrooms and hands every computer kart the same item every 6 s, in turn
the tornado, Boss Galaga, the Dossun, the rolling egg, the barrel and the
seal missile (`cpu_give`, `cpu_every`). Under the checker in three races it
reached the tornado lifting the player's kart (`TornadoLift`,
`clTornadoDamage::Tick` and `Work`), Boss Galaga catching it (`BossGrab`,
`clTractorBeamDamage`, `Item_BossGaraga_CaptureKart`, the computer karts'
`clEnemyHitGaraga`) and the Dossun's drop and squash (`Item_Dossun_Drop`,
`ItemEffectDesc_OnApply_Dossun`, `SetSquashY`). Still not reached: the egg
and barrel rolling away, the seal missile clamping on, an item deflected
off a kart, Bowser's flame on Bowser.

Three functions differed once each, in one race out of three, all of them
readers of the kart's 64-bit effect mask (`ItemEffectBus::mask`):
`KartDriver::GetItemCollision` (1 of 432 calls), `clFRnkDisp::UpdateReaction`
(1 of 3,001), `Item_Kumo_FollowKart` (1 of 351). The checker was wrong, not
the game: see "The checker's 64-bit integers" below.

**A drift of 5 s** (`clRankLog::OnDriftEnd`, the long-drift title) is not
reached: a drift ends as soon as the kart grips again (response 0.2 or more,
or moving within 10 degrees of where it points, `car.cpp`), and a hop by
hand (`jpn_long_drift`: the wheel held at 0.35 to 1) drifts for 1.1 s at
most before the wall or the grip ends it; the autodrive sets the wheel and
both pedals together, so it cannot hold a drift along a curve.
`OnShieldBlock` (the drift's shield taking an item) needs the same drift.
Both are called directly instead (below).

**Direct calls** (`port/tools/direct_calls.py`): functions that depend only
on their arguments, tables, or state a line of calls sets up, called in a
copy of the process (`call fork`) under the checker. 155 calls of 48
functions: the time attack password built and read back (`TaPassword_Get*`,
which no cabinet's flow calls), the old card format's reader
(`Card_VerifyChecksum`, `LegacyCardData::Unpack`, `InitDefaults`,
`OwnsAnyAlias`, `ResolveOwnedAlias`, `PlayerData::FromLegacyCard`) on a card
the game wrote, the wig name plates, the item unlock column, the display
buffers, the test card's face lines, the title checks `FirstResult` and
`UpgradedKartVsWin`, `OnDriftEnd` and `OnShieldBlock`, the PCB ID to
address functions, the backup's region and hours since saving, and the
link slot's accessors. All agree with main.dol but three of the link
layer: `PcbSlot_GetSceneByIndex`, `PcbSync_AllKartsInValidSelectState`,
`PcbSync_CountJoinedPcbsAdvancedKarts` read the slot header the cabinets
send each other, which the port keeps in the console's byte order and reads
by bytes (`PCB_HDR_SCENE`, `port/compat/mwcc_compat.h`), while the checker
takes it for a word in the port's order. That is why
`lockstep_check.py table` leaves `Pcb*` and `Backup*` out by default; they
were hooked for this run only (`--skip '^NOTHING$' --only ...`).

Functions never called: 1,263 -> 1,201 (62 more called and compared).

## The checker's 64-bit integers, and a race played again (2027-01-01, evening)

**The three differences of one race.** A 64-bit integer in an object of the
game has its high word first on the console and its low word first in the
port, so the checker reads the two words of such a member the other way
round (`WIDE` in `lockstep_check.py`, `halves` in `port/lockstep/lockstep.c`).
It knows an object by the calls of its class's methods on it. Until now an
object counted as gone when 30,000 hooked calls had passed without one, and
a race frame makes about 13,000 of them (more in a busy one). Functions of
other classes read the item flags of a kart's `ItemEffectBus` directly
(`KartDriver::GetItemCollision`, `clFRnkDisp::UpdateReaction`,
`Item_Kumo_FollowKart`), and `ItemEffectBus::BeginFrame` runs once a frame:
in a frame with more than 30,000 calls between the two, the checker read
the flags unswapped. `GetItemCollision` then saw no shield where the kart
had one: console 1 (hit), port 2 (blocked), which is the difference of the
first race.

Shown with `direct_calls.py --only checker` on the first kart of the attract
race: the shield flag is set, `ItemEffectBus::ClearMask` runs on the bus
(nothing cleared), then 0, 20,000 or 40,000 calls of `WrapInRange`, then
`GetItemCollision`. Before the fix the 40,000 case differed (console 1,
port 2) and the others agreed; after it all three agree. The fix: an object
stays known until its block is freed (`OSFreeToHeap`, as before) or the
stack frame it stands in is left; a place of one that is gone is taken by
the next new one. The game has no bug here, and the port none either.

The first race that made the differences could not be played again: the
checker's build then kept no recording. Whether a busy frame falls between
`BeginFrame` and one of those readers depends on the race, which is why one
race in three met one.

**Playing a race again under the checker.** `reach_check.py --record` keeps
what a playback needs: `frames.txt` (`MKGP2PC_FRAME_TRACE`, now also in the
build without graphics), `writes.txt` (the control port's `w32` and `call`
steps at the retrace they took effect, as script lines `ctl:...`) and
`record/` (`MKGP2PC_RECORD`: the control port, in the build without
graphics, writes the inputs it gave as `input.txt` with the backup memory,
the card and `trail.bin` of the start, like a crash folder; its command
`record` writes them out). `port/tools/replay_check.py <case folder>
[--lockstep] [--runs N]` plays it back N times and says where each
playback's `frames.txt` first differs from the recording, whether the trail
stayed in step, and with `--lockstep` what the checker found.

Two things made the first playbacks drift at the item screen, both fixed:
the control port's `status` gives the retrace done, one before the one whose
tick runs the next command; and the script ran its lines in file order and
stopped at the first one ahead, so lines of `writes.txt` after those of
`input.txt` came too late (`input_script.c` now sorts them by retrace,
keeping the file's order within one). After that, `jpn_hit_by` played back
the same on all 16,534 retraces without the checker. Under the checker:
with the checker's build of before the fix, a recording of `jpn_hit_by`
played back with the same state (flow, screen, random number, race clock,
every kart's position) on every retrace up to 12,693, through the whole
race. With the fixed checker, a new recording played back twice: the two
playbacks were the same as each other up to retrace 9,549 (the race's last
lap), but both started the race clock two retraces before the recording
did (retrace 2,410 instead of 2,412), and from retrace 2,483 the karts were
elsewhere. The checker's own differences were the known ones in all four
runs; the three functions of the first race differed in none.

Why a playback under the checker is not exact: the checker's build puts its
own clock in place of `OSGetTime` and `OSGetTick` (`lockstep_time` in
`port/lockstep/lockstep.c`, the machine's clock, so that both sides of a
comparison see the same time), so the game's time reads bypass the trail
(`T0` in its `frames.txt`). The announcer's clips are timed by them
(`VoiceStream_Poll`), and `clGameSingle::Update` lets Lakitu drop only once
the announcer is silent: how fast the run goes moves the start of the race.
Without the checker the trail keeps the times and the playback is exact.
Giving the checker's clock the trail's times would make these playbacks
exact too; not done here.

Other things to know: after the race, back in the attract loop, a playback
under the checker stood in a network socket's open (`TCPConn::PollOpen`
waiting in `NetChan_HasReply`), which the recording had not; give such
playbacks `--until` a retrace after the race. The lock takings (`L`) of a
recording made through the control port are more than its playback's (each
command takes the lock), so `replay_check.py` compares what comes before
them. In a playback under the checker three clock readers differ
(`DailyClock_GetCurrentSeconds`, `OperationClockState::StartTick` and
`CommitDelta`), for the same reason. A recording plays back only on its own
build: the trail notes callers by address, and `writes.txt` has the
addresses of the functions it called.

**Direct calls, more** (`direct_calls.py`). 52 more of the functions no
play calls are now called and compared, all agreeing with main.dol:

- the steering wheel's effects that no item of a play starts
  (`clEffectSteering::InitForDelay`, `InitForShake`, `InitForSplit`, then 40
  frames of `TickAndGet`, with the `Step` and `Reset` of their actions), on
  the first kart of the attract race;
- 23 effects no play spawns (water splashes and rings, feathers, mud, oil,
  Koopa's fire, Wario's gas, the klaxon notes, the drift blur, the toon
  smoke, the second fade to black...), spawned into the effect pool
  (`DrawEffect_SpawnDirect`) during the attract race and run for 60 frames
  by their own update; those that follow a kart get the first kart's driver;
- the name entry's and the cursor's sounds (`UiSE_*`, `PlayCursorMoveSE`,
  `PlaySelectChangeSE`), the card text's character table
  (`CardChar_ToSjis`), and small members on made-up objects
  (`ItemEffectBus::SnapshotAndClearSpawnFlags`,
  `clCSPartsContPlayerBT::CountPreparing`, `clCarObject::GetVelocity`,
  `PlayerData::MarkCourseVisited`, the setters of `clCSKartModel` and
  `G2DSprite`, and others).

One difference came out: `KartFx_DriftBlur_Update` at its first call. The
port's compiler fills its table of colours (`s_rayColors`, the second row
from `g_driftBlurKartColors`) at that call, while MWCC puts the values in
the data, so the checker read zeros there. The patch writes the values as
data (`port/patches/src/game/DrawEffectKartFx.cpp.patch`); it does not change
what the game draws. `PlaySoundDSP` opens a file on the disc and is not
compared.

Functions never called: 1,201 -> 1,149. This is where it stops, because
what is left gains little from more calls:

| what is left | why |
| --- | --- |
| card reader, printer, camera, PCB link, boot checks, backup and DVD errors (`Sci2Card*`, `PCBComm_*`, `StrPcb*`, `NamCam_*`, `Boot*`, `DVDLoad_*`) | they need the hardware's answers or read memory the checker cannot compare (the link slot header) |
| classes never made, and functions only in a table (about 185) | dead code in the game: a call would test code no cabinet runs |
| the debug and test menus (`clEzMenu`, `clTestMode`), the game's own heap (`OSAlloc_Game`) | developer only, or below what the checker hooks |
| the card screens that need a card in a state no play makes (`clFlowCard`, `MnCardRenew`, `clCSSceneCardBrowse`...) | whole screens: a direct call needs the screen's objects, which only the flow builds |
| the faces of the rival board (`clEFacePolyEffect::Upd*`), the Koopa kart's animations, a few item ticks | need a model or an item built by the game in a state no play reaches |

## The automatic driver with items and hops, under the checker (2027-01-01, night)

Since PR 344 the automatic driver uses its items and hops in the turns, and
the hop's drift holds up the shield. The checker's comparisons of whole
courses had been made with a driver that did neither. Run again with the
fixed checker (PR 342) and that driver:

- `sanitize_play.py gp --chara-cycle` under the checker's build: 17 Grand
  Prix races (the first cup's rounds 0 to 2, then the long course and the
  reverse course of each other cup), the player's character going round the
  13 (`--chara-cycle`, new: written with the course before the race, so that
  each character's own items come up). All 17 went back to the attract
  loop. The hops happened (`KartMovement::TryJump` 1,370 calls), items were
  used (`KartDriver::UseItem` 1,858), and a drift's shield took an item
  once (`clRankLog::OnShieldBlock`, which only the direct calls had reached).
- `extra_plays.py giveitems` in three parts (0x01 to 0x9E), every item handed
  to the player and to two computer karts and used, with the new driver.

Nothing new differed from main.dol: 3,418 functions called, 3,171 compared
in 54 million calls, 25 differing by themselves, all of them known
(`lockstep_known.txt`). The readers of the item flags that differed once in
PR 338 were compared often and agreed every time: `GetItemCollision` 3,861
times, `clFRnkDisp::UpdateReaction` 60,490, `Item_Kumo_FollowKart` 5,493.

Of the 1,149 functions no play had called, these plays reached 8, all
compared without a difference: `Item_BikuriPopup_Update`, the particle
burst's and the debris's draws (`Effect_ParticleBurst_Draw` and `DrawCb`,
`Effect_DebrisArray_DrawCb` and `DrawForward`, `DebrisResponder::Rebind`),
and the dropped Bagubaguti (`Item_Bagubaguti_Dropped`,
`Item_Tick_Bagubaguti`). Functions never called: 1,149 -> 1,141. One race
takes about 15 minutes under the checker with three at a time, so the other
38 Grand Prix courses were left out; `sanitize_play.py gp --chara-cycle`
without `--only` plays all 55 in about four and a half hours.

## The functions no play has called, by kind (2027-01-02)

The never-called list of 2027-01-01 with every play since (the new driver's
17 races, the 38 other Grand Prix courses as far as they have run): 1,137
game functions. Sorted into what decides whether a play can call them (list
in the project files, `port/lockstep/lane1-2027-01-01/never_called_groups_2027-01-02.tsv`):

| Kind | Functions | |
|---|---|---|
| never called by the game | 137 | virtuals of classes nothing makes, dead callers |
| only on the developers' screens | 372 | the debug scene list (`direct_scene.py` makes them) |
| only with a device, the operator or an error | 205 | card unit and printer faults, power-on checks, test menu, JVS/JAMMA, backup and DVD faults, the network layer |
| only in linked versus | 19 | the rivals' floating faces (`clEFacePolyEffect`: only over another cabinet's kart), the battle flows and their continue |
| should come in normal play | 94 | items on the player's kart, rare race events, the result's kart models; about 25 are base-class virtuals every class replaces |
| not countable | 310 | no body of the port's own to count |

New cases for the last kind:

- `jpn_timeup`: the time limit cut to 5 s once the race runs
  (`g_raceTimeRemaining`; below 150 cc a kart left alone drives on by itself,
  so a race cannot be lost by standing still). Fifth place, the continue
  screen, game over.
- `jpn_timeup_coin`: the same with one coin for the first play; on the
  continue screen no is chosen and two coins go in: the credit moves the
  cursor back to yes (`clRsContinueTask::ChooseYes`), and yes plays the round
  again. Two coins at the start leave a credit, and the screen then opens
  ready and never does it. The automatic driver has to be off on that screen:
  it holds the wheel and the accelerator, which is the decide button there.
- `jpn_roll`: the rolling egg, the barrel, the bean block, the petit monster
  and the klaxon handed to the player. The egg and the barrel rolling off
  (`RollAndFade`) need one that misses and falls or times out; this race had
  none.

Under the checker (`--lockstep`), no new difference. `ChooseYes` was compared
15 times. The time-up banner's `Draw` was not called in those races, though
its `run` was, 240 times: a Grand Prix race draws the HUD with
`HudManager::DrawMasked`, which draws the banner's sprites by layer and never
calls the task's own `Draw`; only time attack's `DrawAll` does (below).

## The 94 that normal play should call (2027-01-02, later)

The last kind above, gone through one by one: each function's callers in
main.dol (`bl` in `build/GNLJ82/asm` of mkgp2-decomp) and in the source, and a
play for every one that a play can reach, under the checker. New cases:

- `jpn_kp_challenge`: the Koopa challenge (cup 13) played by hand; reach_check
  now takes a challenge cup (9 to 16): the cup is written on the last screen
  before the race, and in the game (flow 15) the item button is pressed and
  the wheel turned to each side in turn until the game is over.
- `jpn_ta_timeup`: time attack with the time limit cut to 5 s.
- `jpn_card_idle`: a card play; the wheel moved on the character select, the
  Koopa cup written on the round screen (the item select comes only with a
  card on rounds 4 and 8, in the Koopa cup and in the Rainbow cup's first
  rounds: `IsItemSelectAllowed`), and the item select left alone until it
  goes on by itself. New option `scene_cmds` / `scene_idle`: control
  commands sent once when a screen opens, then the screen left alone.
- `jpn_hit_by2`: the computer karts throw the petit monster, the seal
  missiles, the bean block, the speaker, the fireball, the tub, the oil,
  the klaxon, Bagubaguti, the Piranha Plant and the heart while the player
  holds shields and stars.
- `jpn_teresa`: Teresa both ways; `jpn_triple`: the triple items.

Under the checker: one new difference, `DriveBehavior::Update` once (the
computer kart's `std::deque` read at +0x7C and +0x84: the port's own
`<deque>`, as `QueueItemReaction` and the destructor; added to
`lockstep_known.txt`). Nothing else.

| What | Functions | Which | Why |
|---|---|---|---|
| run: compared | 4 | `CastleDebris::TriggerNear`, `KPPlayerKart::AnimJump`, `KPPlayerKart::AnimShellHit`, `KPPlayerKart::AnimThrowShell` | the Koopa challenge played by hand (`jpn_kp_challenge`) |
| run: not reached | 3 | `DrawEffect::FlameTip_FollowItem`, `Item_Tick_HonooNoMotoFlame`, `KartDriver::TickHonooNoMoto` | Bowser's flame: handed to Bowser in `jpn_items_bowser` (only Bowser may hold it), not used in the race; the flame needs KARTANIM_FART_ATTACK playing when the item is used |
| run: not reached | 4 | `Item_DeflectFromKart`, `ItemEffectDesc_OnApply_KlaxonJump`, `Item_MameBlock_HitKart`, `RaceVoice_OnItemDeflected` | items thrown at the player's kart (`jpn_hit_by2`) |
| run: compared | 4 | `ItemSelect::CancelItem`, `Item_PetitMonster_HitRebound`, `Item_SealMissile_ClampOnJump`, `Item_SealMissile_ClampOn` | items thrown at the player's kart (`jpn_hit_by2`) |
| run: not reached | 3 | `ItemSelect::GiveItemOrQueueDrop`, `clCarObject::GrantItem`, `clEnemyThink::GrantItem` | Teresa's stolen item handed over (HandOverItem's bring-back, Item_PullIntoTeresaJoint): `jpn_teresa` threw Teresas both ways (its tick ran 20,721 times) but none came back with an item |
| run: not reached | 1 | `Item_Tick_Triple` | the triple items: five kinds handed over in `jpn_triple`, all thirteen in `giveitems` before; the tick never ran (how a held triple becomes its object was not traced) |
| run: compared | 1 | `clRsContinueTask::ChooseYes` | continue screen: no, then coins (`jpn_timeup_coin`) |
| run: compared | 1 | `FlowCaption_SetValue` | the character select's cursor moved (`jpn_card_idle`) |
| run: compared | 1 | `ItemSelectState::FillRemainingSlots` | the item select of a card play left until its time runs out, after no to the card's last items (`jpn_card_pick`) |
| run: compared | 2 | `clTimeupDisp::Draw`, `clTimeupTime::Draw` | the time-up banner's own Draw: only HudManager::DrawAll (time attack) draws the task list; the race scenes' DrawMasked draws its sprites by layer (`jpn_ta_timeup`) |
| chance | 1 | `Item_BananaTrainWhirl_Update` | a car of the banana train struck by something that is not an item (a kart) while it is pulled |
| chance | 2 | `Item_Egg_RollAndFade`, `Item_Taru_RollAndFade` | an egg or barrel that misses, falls off or times out; handed to the player 6 times each (`jpn_roll`), all hit or stayed |
| chance | 1 | `ItemObject::WhirlInTornado` | a Pooka, bean block or banana-train car caught in a tornado |
| chance | 1 | `KPPlayerKart::AnimDropShell` | the fireball hits the kart while it holds the shell, on a course that loses the shell then |
| chance | 1 | `cLNormal3DWrap_Slot::ClearMatrixSource` | a held power-up, heart or TibikkoGusuri let go (ITEM_LAUNCH_RELEASE); SetMatrixSourceEnabled ran 233,925 times, always to attach |
| not met | 1 | `clObjCollChecker::SphereBox` | measured: TestPair ran for 5,063,960 pairs in the plays, none a sphere against a box (the computer karts are boxes) |
| not met | 1 | `clStream::fade` | clSound::fadeStream ran 6 times, each with no playing stream of that id |
| not countable | 2 | `HSD_JObjGetChild`, `HSD_JObjGetNext` | the PC build calls a file-local copy of these header helpers (`_ZL16HSD_JObjGetChild`), not the global one the checker watches; their caller SetFlags ran 34,193 times |
| not countable | 3 | `SoundHeap_Alloc`, `SoundHeap_Free`, `clStream::fillCallback` | handed to the sound library as callbacks (SND_HOOKS, the stream's fill callback); the PC build's sound library does not call them through the checker |
| not countable | 1 | `GXChannel_PushChannelColors` | the PC compiler folds it into its caller GXChannel::PushTransform (7,392,446 calls compared) |
| cannot | 28 | `clCSParts::Close`, `clMapEffect::Draw`, `clMapEffect::Update`, `clAreaData::Contains`, `clCGame::Draw`, `clCGame::Update`, `clCGameDemo::Draw`, `clCGameDemo::Update`, `clCSModelInterface::Draw`, `clCSPartsInerface::Close`, `clCSPartsInerface::Draw`, `clCSPartsInerface::Render`, `clCSPartsInerface::Start`, `clCSPartsInerface::Update`, `Draw`, `IsDone`, `Release`, `Update`, `clMapEffectParts::Draw`, `clMapEffectParts::Update`, `clEnemyRunInterface::CalcSteering`, `clHitReaction::ApplyIncomingItem`, `clHitReaction::Collide`, `clHitReaction::Method3`, `clKPCharaData::Update`, `Draw`, `IsFinished`, `Update` | a base-class virtual: every class made replaces it |
| cannot | 2 | `clActionInputViscosity::Reset`, `clActionInputViscosity::Step` | no init sets ESINPUT_INPUT_VISCOSITY, so this input is never the current one |
| cannot | 1 | `Item_Tick_FreeOnLaunch` | the tick of item 0 ("test"), which no roulette or give makes |
| cannot | 2 | `KartItem_RenderCb_Green_Post`, `KartItem_RenderCb_Green_Pre` | KARTVIS_GREEN: nothing sets it |
| cannot | 2 | `MnPromptPair::MnPromptPair`, `clCSPartsMsgWindow::clCSPartsMsgWindow` | made by clCSSceneTest (developers' screen) and by the time attack result's ghost notice, a state nothing enters (see above, 2027-01-01) |
| cannot | 3 | `clRankLog::~clRankLog`, `clGame::~clGame`, `clMenu::~clMenu` | the object is made once and never deleted |
| cannot | 1 | `clCarObject::PlayOvertakeVoice` | PathManager tests entry i's rank against itself minus one (sic), which is never true; on one cabinet rankImproved is never 1 either |
| cannot | 2 | `ZoneVolume::Draw`, `clReverbCtrl::Draw` | the reverb part is added with prio 0, and PartsNode::Draw draws only parts whose prio has a bit of the mask; its Update runs (492,520 calls) |
| cannot | 2 | `DebugHook_Flush`, `DebugHook_SetPhase` | called from clEzMenu only (the debug menu) |
| cannot | 4 | `clCSKartModel::Animate`, `clCSKartModel::PlayPlacedAnim`, `clCSKartModel::PlayWinAnim`, `clCSKartModel::clCSKartModel` | clCSResultGP makes them only when `on`, which only its constructor sets, to 0; the other maker is the card browser of the developers' menu (clMiyazaki) |
| cannot | 3 | `clCSPartsSales::clCSPartsSales`, `clCSPartsSales_Create`, `clNormal3D::ReleaseAnimResource` | ATTRACT_SALES is not a step of g_attractStatusEntries (the loop plays ATTRACT_SALES2); ReleaseAnimResource is called only from clCSPartsSales |
| cannot | 1 | `clCSSceneNextRaceGP_Create` | clRsContinueGP takes the next-race route only with g_continueChosen = 1, which clResult clears and, in a Grand Prix, only the next-race screen itself sets |
| cannot | 1 | `clEnemyHitNormal::Update` | every POSTURE_NORMAL row of the computer karts' item table has time 0, and an action is updated only while its timer is above 0 |
| cannot | 2 | `clEnemyItemDegu::IsEnabled`, `clEnemyItemDegu::ResetTarget` | nothing calls them (clEnemyThink uses the other methods only) |
| cannot here | 1 | `clNoDisp::Draw` | the player-number HUD part is registered only by clGameBattle (linked versus), and its Draw is empty |
| cannot | 1 | `WaterGroup::Append` | only for a course's second water model: measured over the 38 Grand Prix courses, no course has two (clWater made 8 times) |

In short: 13 run and compared; 11 run for but not reached (the flame, the
stolen item, the triples and four ways of being hit: the plays gave the
items, the moment did not come); 6 left to chance; 2 measured not to happen;
6 not countable in the PC build; 56 that no play on one cabinet can call,
each for the reason in the last column. The list with the reasons, one line a
function, is in the project files
(`port/lockstep/lane1-2027-01-01/normal_play_94_2027-01-02.tsv`).

The card faults under the checker (`extra_plays.py cardfaults`, all but the
two power-on checks, 420 s a fault): the read faults brought in 4 functions
never called before (the card unit's error label and status code, the wait
for the printer check), the previous game's cards (`gp1_v0`, `gp1_v1`) 22 (the old card's
rewrite and the card renewal, `OldCardRewrite`, `CardRenew`,
`LegacyCardData::UnpackV1`, the dispenser), all equal. The write faults were
not met in 420 s: the write comes after the race.

## Devices, the operator, linked versus and the developers' screens under the checker (2027-01-02, later)

What `extra_plays.py` plays that had run only in the sanitizer build, now
under the checker (`MKGP2PC_LOCKSTEP`, `--exe build/pc-census-lockstep/mkgp2-nogfx`):

- `testmode`, three walks of 8 rounds (a written card, seeds 2 and 4, one
  with `--inner 400`; a new card, seed 3): 30 of the 32 pages opened
  (not 24 and 25, the renewal and the card making, which need the unit's
  answers in a given order). New: the lamp, camera, card read/write,
  dispense, data repair and reprint pages, the cleaning and the test card
  face (12 functions).
- `cardfaults` again for the write faults, 1200 s each (the write comes
  after the race): every fault met; nothing new beyond the pages above.
- `devflows` (the 14 developers' flows opened and pressed at random): 3 new
  (the attract loop's page parts of the debug list).
- `netplays continue,join,bonus` (two and three linked copies under the
  checker, each its own checker): races linked and finished. New: the
  rivals' faces `UpdBanana`, `UpdFlip`, `UpdSpin`, `UpdStar`; after the
  bonus race, the versus next race (`clCSSceneNextRaceBT`) and the change to
  a single game (`clCSSceneChangeSingle`) with the continue panel's
  `BeginClose`, `SetLayer` and `FlowPanel::SetPos`: 10 of the linked-versus
  kind, and 8 more counted above as "never called by the game" (those two
  scenes' `Update`, `Draw`, `Destroy` and destructors: the count took them
  for classes nothing makes).

No new difference in any of them.

What is left, by why:

| Kind | Left | Why |
|---|---|---|
| device, operator, error | 166 | the power-on checks' faults (`BootCheckManager`, 18: `init_system` stays on the error screen for good), the console's own link layer (`PCBCheck`, 18: replaced by the port's, `port/patches`), `clEzMenu` (22: nothing in the game makes one), the input base class (`clInputInterface`, 11: every method replaced by the pad classes), the card screens of the unit's rarer answers (`clFlowCard` 11, `PrintState` 8), heap, backup and disc faults (`OSAlloc_Game`, `Backup`, `DVDLoad`, 20), the camera (`NamCam`, 8: no camera), JVS and JAMMA (4), the network (`TCPConn`, 5), and 41 more in groups of one to four (card unit commands, stats, the ROM loader, sound) |
| linked versus | 9 | the versus continue screen (`clRsContinueTaskBT` yes and no, `PcbRole_PromoteToClientConfirmed`, `clFlowEntryBT`, `clFlowFigure`, `clFlowFigureBT`): not opened in these plays (after each race they went back to the selection screens or on to the bonus race; what opens it was not traced); three face effects (`UpdDrawing`, `UpdSquash`, `UpdWobble`) need items not used on a rival's kart in these races |
| developers' screens | 369 | the debug menu (`DbgMenu` 61) and the menus it opens (`clMnSystem`, `clMnYesNoWindow`, `clMnBackTask`, `clMnPopup` ...): opened with the developer panel's keys, which `devflows` presses at random without reaching the menu's pages |
