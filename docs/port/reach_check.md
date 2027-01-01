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
