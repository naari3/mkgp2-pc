# Linked cabinets with different settings

Written 2027-01-01. Tool: `port/tools/link_settings_check.py` (built on
`settings_check.py`, see [`settings_check.md`](settings_check.md)). What the
settings should do: mkgp2-decomp `docs/behavior/test_mode_settings.md`,
section "Linked cabinets with different settings".

Two copies of the no-graphics build run under gdb and link, each with its
own backup memory and card file; one or both get settings that differ from
the other, then both play: coins, entry, menus, a versus race on autodrive,
the result and continue, until both are back in the attract loop. Seen is
the mode and the host of every race (a linked race: both in versus, one
host), the link error screen, the coin mileage, the item select and
whether a card was written.

    python3 -I port/tools/link_settings_check.py --iso ISO [check ...]
    python3 -I port/tools/link_settings_check.py --list

Network versus on demand (`MKGP2PC_LINK_MODE=network`) for most checks;
`regions` and `closing` use the arcade program's link
(`MKGP2PC_LINK_MODE=arcade`, PCB IDs 1 and 2), so that copy 1 is always
cabinet 1. `--keep-cards` uses the cards a run before bought. The system's
coin setting and free play (the Triforce menu, not the game's; the PC
version has no setting for them) are written into `Coin` in memory.

## Results (Linux only, 2027-01-01)

| Check | Settings | Result |
| --- | --- | --- |
| `bonus_relink` | VS BONUS on, two games right after each other | each game one linked race; the winner plays on alone (GP), the other goes back; the second game links again |
| `continue` | copy 1 free play, copy 2 two coins a credit, VS BONUS off | both continue (no coin / two coins): the second race is versus again, linked; only copy 2 continues: it plays on alone; the next game links again |
| `cards` | each copy buys a card alone first (versus never offers one, `clFlowCard`) | copy 1 with its card and copy 2 with CARD R/W OFF; both with cards; copy 1 with its card and copy 2 with the reader on and none: each one linked race, both back, only the cards in use written |
| `closing` | copy 2 inside its closing window (reader off), both with cards | linked race, both back; only copy 1's card used |
| `local` | copy 2: ITEM BUTTON RED, STEERING POWER OFF, CAMERA OFF, prices in coins, volumes 0, mph | linked race, both back |
| `regions` | regions and GAME MODE / CARD R/W of the two cabinets different (written into the records; no menu line sets the region) | card play follows `IsCardPlayAvailable`: an ENG(A) cabinet 2 follows cabinet 1's GAME MODE, not its CARD R/W (the decomp page said CARD R/W, corrected); when cabinet 1 has no card play and cabinet 2 has it, cabinet 2 waits on the coin mileage screen for good (below) |

VS BONUS with cabinet 1 only and CAMERA on one copy were checked before
(`settings_check.py vsbonus`, `camera`). The game has no difficulty
setting.

## Found

- **Original game: cabinet 2 stays on the coin mileage screen** when it has
  card play and cabinet 1 has not. The screen waits for SYNC_COIN_MILAGE in
  cabinet 1's snapshot, and a cabinet without card play skips the screen, so
  the snapshot never comes; there is no time limit. Measured with ENG(A)
  cabinets, cabinet 1 CARD R/W OFF, and with an ENG cabinet 1 and a JPN
  cabinet 2. The PC version always makes JPN records, where every cabinet
  has card play, so a player on PC does not meet it unless a record is
  changed by hand. Left as the original does it; written in mkgp2-decomp
  `docs/notes/original_bugs.md` (`clCSSceneCoinMilage::Update`).
- **PC version, handed to the network versus thread (not fixed here):**
  with the arcade program's link and both copies with a card reader
  (`MKGP2PC_CARD=1`), two copies started three seconds apart did not count
  each other as joined within 60 s in 9 of 15 starts of the `regions`
  run and in 2 of 4 starts counted alone (with no reader: 4 of 4 joined); the trace shows them opening and closing each other's
  connection again and again. The check starts such a pair again (up to
  four times). Network versus on demand was not affected in these runs.
- **PC version, handed on as a note:** a network versus game started within
  three seconds of the last one can take cabinet 3 instead of 2, because the
  number the other copy just used still counts as heard
  (`mkgp2pc_netlink_heard_mask`); the two linked and raced normally.

Not run: three or four cabinets with different settings, the rendering
build, Windows.
