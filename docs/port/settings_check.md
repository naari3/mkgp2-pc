# The test menu settings in the running game

Written 2027-01-01. Tool: `port/tools/settings_check.py`. What the settings
should do: mkgp2-decomp `docs/behavior/test_mode_settings.md`. Where they are
kept: [`backup_memory.md`](backup_memory.md).

Earlier checks ran almost everything with the settings of a new backup
memory. This one changes each setting of the test menu away from its
default, to the ends of its range, plays the parts of the game it touches
(start-up, coin, card screen, race, continue, versus), and checks that the
change is kept when the game is closed (or killed) and started again, that
DATA CLEAR brings the defaults back, and that the bookkeeping and best-time
records count what was played.

    python3 -I port/tools/settings_check.py --iso ISO [check ...]
    python3 -I port/tools/settings_check.py --list

The no-graphics build runs under gdb (`behavior_check.py`'s `Run`); the test
menu is driven with the TEST and SERVICE buttons of the control port and read
from `clTestMode` and `g_backupData`; each check has a backup memory file of
its own (`MKGP2PC_BACKUP_FILE`), so a second start reads what the first one
saved. `--gfx --exe build/pc-gfx/cmake/mkgp2-gfx --shots DIR` takes pictures
(`prices`). Each line says "agrees" or "DIFFERS"; a run of all checks takes
about 20 minutes.

## Results (Linux only, 2027-01-01)

All lines agree, after the two fixes below.

| Check | What was done | Result |
| --- | --- | --- |
| `options` | GAME OPTIONS (JPN): every line stepped with TEST through all values; EXIT; the game killed half a second later; started again | each line steps as written (PCB ID 2, 3, 4, 1; STEERING POWER 0, 1, 2; ITEM BUTTON BLUE, RED, BLUE&RED); with a PCB ID other than 1 the cursor skips VS BONUS; EXIT saves; all kept after the kill; at boot CAMERA OFF sets `g_cameraOff`, CARD R/W OFF `g_cardRwOff`, STEERING POWER OFF leaves the wheel out of the start-up check |
| `sound` | GAME and ATTRACT stepped 17 times, left at 0 and 15 | 15 wraps to 0; kept; at boot the game volume is 0 and the attract volume 15 x 128 / 15 = 128 |
| `cost` | BUY A CARD FREE and RENEW A CARD FREE on | kept; the card purchase and renewal then cost and need no coin, a game and a next race still one |
| `prices` | COIN 100 YEN / 1 COIN with BUY A CARD FREE off / on, pictures of the card purchase question | "100円入れてください", "コインを1枚入れてください", and no price when free (picture in the project files, `port/settings_check/card_price_yen_coin_free.png`) |
| `close` | each day's hour stepped 1 ... 24, OFF; minutes 15, 30, 45, 0; SUN 24:00, TUE 23:45, SAT 12:30 set | kept; `in_window` asked for 3,696 times of the week (every minute around midnight and noon): all as the page says, the window past midnight included; every day set to the present quarter hour: the attract loop switches the reader off, and on again when the times are taken away |
| `clear` | made-up best times, names and bookkeeping, then each line of DATA CLEAR, NO first, then YES | NO changes nothing; HI-SCORE puts back the times and names only, BOOKKEEPING the counters only, BACKUP MEMORY everything; each kept over a restart |
| `book` | a Grand Prix of two races (the second paid at the continue), then a time attack | PLAY COUNT +2 and +1, TOTAL COIN +2 and +1, GP 100cc +2 (one per race), TA 100cc +1, the round's time attack plays +1, NON CARD PLAY and the character's card-less plays +1 per game, play and GP time counted; the time attack's time first of the round's 50, with a name; counters, times and names kept over a restart |
| `items` | a race per ITEM BUTTON setting, the blue (`item`) and red (`cancel`) buttons pressed in turn | items used only with the buttons the setting names (red is the cancel button) |
| `camera` | a network versus, one copy CAMERA ON, the other OFF (`MKGP2PC_CAMERA=test`) | the photo screen comes on the ON copy and is skipped on the OFF copy |
| `vsbonus` | network versus, VS BONUS on cabinet 1 only, then on cabinet 2 only | the winner plays on free only when cabinet 1's is on; both copies back in the attract loop |
| `netcab` | two network versus games in a row, both copies with PCB ID 1 | the copy that took cabinet 2 for the games has PCB ID 1 again in the attract loop and after a restart |
| `cabinets` | the arcade program's link (`MKGP2PC_LINK_MODE=arcade`): PCB IDs 1 and 3, 2 alone, 1 and 1 | 1 and 3 link and race; 2 alone plays alone; two copies with 1: the second finds the port taken (log line), both play alone; none hangs |
| `region` | a record saying ENG(A) or ENG (no menu line sets the region) | kept; ENG(A) has the GAME MODE line and card play; ENG skips the three card lines of the top menu and has no card play, its race counts as a play without card |
| `credits` | three coins in the attract loop, restart | the first coin starts a game, two are left; none after the restart (the game's boot clears them, `clearCoin`, as on the cabinet); TOTAL COIN 3 kept |

Not run: a card bought or renewed while free (the prices were read from
`CreditMgr`, the purchase itself is in `card_life.py`), the titles and the
ending rule of ENG, four cabinets, the rendering build under Wine.

## Fixed on the way (PC version only)

Both come from the PC version's network versus on demand, where the link is
off in the attract loop and a coin switches it on with a free cabinet number
(`port/patches/parts/clFlowTitle.inc`, `PortStartNetwork`). Back in the
attract loop `PortEndNetwork` now undoes what that did:

- **The PCB ID of the network game was saved.** The number taken for the game
  went where the test menu keeps the PCB ID and stayed there: it was saved
  with the next record (the race's bookkeeping) and read at the next start.
  After one network game as cabinet 2, GAME OPTIONS showed PCB ID 2 and no
  longer offered VS BONUS, and the next games alone ran as cabinet 2.
  The test menu's number now comes back, in the board's address and in the
  saved record. (Started from the launcher this was hidden at the next
  start: it passes its own PCB ID, see below.)
- **The loser of a versus race with VS BONUS was left in the link error
  screen.** The winner plays on alone; the loser went back to the attract
  loop, where the link is switched off, but the game's link objects still
  held the winner's last state ("entering a versus game",
  `PcbSync_AnyPeerConfirmed`). The attract loop then opened the versus
  screen (`FLOW_FIGURE_BT`), which found the link gone and stopped in the
  arcade program's link error screen, which waits for the test button. With
  `MKGP2PC_LINK_MODE=arcade` (link always on) the loser went back to the
  attract loop as it should. The link objects are now started again as at
  power-on, with the link asleep.

After the fix `sync_smoke.py` solo, timeout, versus, versus3 and versus4
pass (Linux).

## For the player on PC

- The launcher passes its own PCB ID (`pcb_id` in `mkgp2-pc.ini`, default 1)
  at every start (`MKGP2PC_PCB_ID`); it replaces the one the test menu saved
  and is saved in its place. A PCB ID set in the test menu therefore lasts
  until the next start from the launcher; set it in the launcher. With
  network versus the number is chosen anew for each game anyway.
- Coins put in and not played are lost when the game is closed, as on the
  cabinet.
- `*DEBUG DISPLAY` is not a line of the menu (see the decomp page); on PC the
  debug switch (F3, `MKGP2PC_DEBUG`) sets the byte instead
  (`port/platform/debug/debug.c`).
