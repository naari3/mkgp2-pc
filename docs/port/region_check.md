# The overseas settings on one cabinet

The disc is the Japanese version, but the game holds the settings of the two
overseas versions too: ENG(A) (card play, prices in coins, km/h) and ENG (no
card, coins, mph). This page is the check of the PC version with those
settings: the usual one-cabinet plays compared with main.dol, and pictures
next to the Japanese settings. Linux only; the PC change found here also
passed under Wine (`windows_check.py --build`).

Tool: `port/tools/region_check.py`.

    python3 -I port/tools/region_check.py backups --iso ISO   # the two records
    python3 -I port/tools/region_check.py boot --iso ISO      # power-on check without the reader
    python3 -I port/tools/region_check.py plays --iso ISO [--card F] [--only eng:ta,...]

## Making an overseas record

No test menu line sets the region, and this disc's game always makes a JPN
record: `Backup_LoadFromMemoryOrInit` sets `REGION_JPN` before it asks for
the region's defaults. `backups` starts a new record, writes the region and
the defaults that region would get (`SetRegionOptions`; ENG also sets
`b28`) into `g_backupData`, lets the game save it, and reads it back from a
second start:

| File | region | CARD R/W | card reader | prices | speed |
|---|---|---|---|---|---|
| `build/region_check/backup_enga.bin` | 1 ENG(A) | ON | present | coins | km/h |
| `build/region_check/backup_eng.bin` | 2 ENG | OFF | absent | coins | mph |

`sanitize_play.py`, `extra_plays.py` and `screen_check.py` take
`--backup FILE`: the play's folder gets a copy as `backup_ram.bin`.

## Fixed: the power-on check stopped at CAMERA CHECKING

With the card reader on (`MKGP2PC_CARD=1`) the game runs the power-on device
check. The PC has no camera unless `MKGP2PC_CAMERA` gives a picture source,
so the card reader's start command (0x10) turns the camera off with the
game's own switch, as the operator's test button would after the camera
check's error screen (`port/platform/triforce/card_reader.c`). But when the
record has no card play (an ENG record, or CARD R/W OFF in any record) the
check leaves the reader out, the command never comes, and the camera check
waited for the camera: the screen stayed on "CAMERA CHECKING" (about 50 s,
then the camera error screen until TEST). Measured before the change: a JPN
record with CARD R/W OFF and the reader on was still in the check after
120 s; with CARD R/W ON it was in the attract loop after 2 s.

Now `BootDispatcher` (its port patch) calls the same step before the check
starts when the check will leave the reader out. `region_check.py boot`:
ENG(A), ENG and JPN with CARD R/W OFF, reader on, each in the attract loop
after 1 to 2 s.

## Pictures

`screen_check.py shoot --plays boot,gp,card,test --backup ...` with the
graphics build, once per region, the same frames side by side with the JPN
record. Nothing missing or broken was seen. What differs, all as the code
says:

- The insert-coin line, the menus, the GP screens and the result texts stay
  Japanese under both overseas settings. The sprite table that would swap in
  the English pictures (`g_spriteAnimRegionRemap`, `Sprite.cpp`) is empty on
  this disc, and `CreditMgr_DrawCoinCreditBanner` has no region branch. The
  English logos of the attract loop are separate sprites
  (`clCSSceneAttract`).
- ENG: no card badge, no card screens, no CARD TEST, CARD COST SETTING and
  CLOSE SETTING in the test menu (the reader is absent); speed shown in
  MPH; no new item or title after the round (no card play).
- ENG offers the kart select after the character (without card play every
  character has its first kart variant, `clFlowChara`, where JPN and ENG(A)
  without a card go by the card's coin mileage). So the ENG plays run about
  200 frames behind the others from there on, and drive another kart.

## Compared with main.dol

`plays` under the checker (`MKGP2PC_LOCKSTEP`, docs/port/float_math.md),
once per region: GP cup 1 round 3, cup 5 round 1, cup 3 last round, time
attack cup 2, a continue, the test menu pages, the attract loop for 15
minutes, the challenge games, and for ENG(A) a GP race with a card (that
race, it was found later, bought a new card at the card screen instead of
using the one given: `sanitize_play.py --card` did not put the card in the
reader until `reach_check.md`).

With the checker built just before PR 317 (Linux; the change there only
touches the power-on check with the reader on, which these plays leave off): every play got round to the attract loop in both
regions (the ENG jump challenge was not won by the driver once, the game
went on as usual). The checker, over these 45 copies: 3,522 functions
called, 3,194 compared in 86 million calls, nothing beyond the known
differences (`lockstep_known.txt`). The region's own code was among them:
`IsCardPlayAvailable`, `DetermineTitle`, `PlayerData::RecordRoundClear`.

Not reached: the challenge invitation's rule card (`clCSPartsChallenge::
DrawCaption`, where the English rules with their filled-in numbers are
drawn) comes only within a GP when the invitation arrives, which these
plays do not reach; the challenge plays start the games directly. The
English staff roll needs a cup won to its end. Both were reached later: `reach_check.md`.
