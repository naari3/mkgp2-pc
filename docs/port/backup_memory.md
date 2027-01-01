# Backup memory: the cabinet's records and settings between runs

Written 2026-11-12, "What can go wrong" 2026-12-30. Code:
`port/platform/triforce/baseboard.c`, `port/platform/runtime/save_file.c`.

## What the cabinet keeps

The Triforce baseboard has a small battery-backed memory that the game
reaches through `amexi.c` (EXI channel 0, device 2: set address, read, write,
block write) and the `ambackup` library above it. Two records live there:

| Record | Written by | Content |
|---|---|---|
| system (`amsys.c`, at address 0) | the `am*` libraries, when credits or settings change | coin settings, credits, network settings of the board |
| game (`Backup.cpp`, id and size `0x6A20` given at boot) | `Backup_PublishShadowCopy`, `card_backup`, `FrameUpdate` | test menu settings (cabinet number, volume, calibration, ...), bookkeeping and play statistics, operation clock, and the time attack records: for each of 2 classes x 9 cups x 2 round lengths x 2 directions the 50 best times, the first 10 with name, character and title (`include/game/types/BackupData.h`) |

Each record carries the library's own header (id, length, 16-bit sum). At
boot the game reads its record; when the id, length or sum is wrong it sets
every setting and record to the defaults (`Backup_LoadFromMemoryOrInit`,
`Backup_ClearHiScores`) and writes the record anew.

Where the records show in the game: the attract loop has a page per course
with the best time of its rounds (name, character, time, title;
`DemoScene` in `clCSSceneAttract.cpp`), and the end of a time attack lists the
ten best of the round just played with the new entry marked
(`clCSPartsTARanking.cpp`, `clCSResultTA.cpp`).

## The file

`ambackup` and everything above it run unchanged; `baseboard.c` replaces
`amexi.c` with an array of 0x10000 bytes (the protocol's address is 16 bits)
and keeps that array in a file.

- Name: `backup_ram.bin` in the directory the program is started from (the
  launcher starts it in its own folder, so the file sits beside `card.bin`).
  `MKGP2PC_BACKUP_FILE=<path>` names another file. `MKGP2PC_BACKUP=0`: no
  file, the memory starts empty on every run and nothing is saved (how every
  build before this behaved; input recordings made by those builds need it
  to play back in step).
- Layout: `MKGP2BKP`, version (1) and the CRC-32 of the image, each 32 bits
  big-endian, then the 0x10000 bytes. The game's data inside is in the byte
  order of the PC build, so the file is not the memory of a real board.
- Reading: once, before the game's first access. A file of the wrong length
  or with a wrong CRC is renamed `<name>.broken` and `<name>.bak` is used
  instead; without one the memory starts empty and the game sets it up as on
  a new board. `<name>.bak` is the file as it was at the last start that
  found it good.
- Writing: every write of the game that changes a byte marks the memory
  changed. A thread of its own looks every 30 ms and, once the last change is
  60 ms old (so that a record the library writes byte by byte is saved
  whole), writes `<name>.new`, flushes it to the disk and renames it over
  the file. The game never waits for the disk. The program is ended with
  `TerminateProcess` on Windows (window closed, reset) and may be killed at
  any time; whatever the moment, the file under the real name is the old one
  or the new one, never a part. The window's close button and
  `OSResetSystem` bring the file up to date first
  (`mkgp2pc_baseboard_flush`).
- Two copies of the game from one folder (two cabinets on one PC for the
  link): the first takes `<name>.lock` and the file, the next ones find the
  lock taken and use `<name>.2`, `.3`, `.4`, each with records and settings
  of its own. The lock ends with the process.
- The log says which case applied, in lines starting `backup:`.

To start again from an empty memory delete `backup_ram.bin` and
`backup_ram.bin.bak` while the game is not running.

What changes for the player besides the records: test menu settings stay
(volume, free card, closing times, ...; every setting checked 2027-01-01 with
`port/tools/settings_check.py`, [`settings_check.md`](settings_check.md)).
The system record holds the credits too, but the game's boot clears them
(`clearCoin`, as on the cabinet): coins not played are gone at the next start
(measured). `MKGP2PC_PCB_ID` (the launcher passes its `pcb_id`, default 1)
replaces the saved cabinet number at start-up and is saved in its place; the
number a network versus game takes is not saved (`PortEndNetwork`).

## What can go wrong

For this file and for the card (`card.bin`, `card_reader.c`); both are read
and written through `save_file.c`. `port/tools/save_check.py` (`--wine` for
the Windows code) plays every line of this table with the port's own code and
without the game; CI runs it.

| What happens | Card | Backup memory |
| --- | --- | --- |
| The game is killed while it writes | the old card or the new one, whole | the same |
| No room on the disk, read-only file or folder | the unit reports a write error: the game shows its card error screen ("係員を呼んでください", E52) and waits for TEST, see below; the card stays as it was | tried again every 5 s and at the end; the file stays as it was |
| The file is empty or too short (card: also longer than 207 bytes) | not used, not touched; the game takes it as no card | set aside as `.broken` (then `.broken2`, ...), `.bak` is used |
| A changed byte | the game finds the card's sum wrong and gives it back | the same as above |
| Another program has the file open | allowing it to be deleted, as backup programs and scanners do: saved, that program keeps the old file until it closes it. Not allowing it: tried again for a tenth of a second, then as with no room | the same |
| The file is there but cannot be read | not used, not touched | the memory starts empty and is **not saved** in this run |
| A new card is bought | the file there, whatever is in it, is kept as `.bak<n>` | |
| A second copy of the game | a card in one copy (at the slot or in the unit) cannot be used by another; that one goes on with `card.bin.2`, `.3`, `.4` | `backup_ram.bin.2`, ... |

The card error screen is the game's own way, as on the cabinet: the unit's
write error gives `CARDRW_ERR_WRITE`, `CardErr_CheckRewrite` turns it into
`CARDACT_ERROR_DEVICE`, and `clCardErrCheck::UpdateScenes` gives the card back
and opens `clMnCardErr`, which has no way out: the screen is for the
operator. The port leaves it so. TEST opens the test menu, the Esc menu's
"Title" goes on without it. Seen with graphics, 2026-12-30.

While something cannot be saved, the window's title says so ("THE CARD CANNOT BE
SAVED", "RECORDS AND SETTINGS CANNOT BE SAVED", "THE MENU'S SETTINGS CANNOT
BE SAVED (mkgp2-pc.ini)", with Japanese, and together when more than one).
The log has the reason in lines starting `card:`, `backup:` and
`settings:`: "the file is marked read-only", "the disk is full" (less than
64 KB free in the file's folder) or the system's own words
(`mkgp2pc_save_reason`).

A power cut while writing: the new file is written as `<name>.new`, flushed
to the disk (`_commit`, `fsync`) and then put in place with a write-through
rename, so that after the cut the file is the old one or the new one, as
when the game is killed (checked 25 to 40 times in each run of
save_check.py). A real power cut, where a disk may lose what it reported as
written, is not checked (next_pc_build.md).

The line "open" was wrong until 2026-12-31, and only on Windows itself: Wine
replaces such a file with `MoveFileEx`, Windows refuses, so a scanner that
looked at each new file made 9 of 10 card saves fail in the test. The rename
is now asked for in the way of Windows 10 1709 as well
(`rename_open` in `save_file.c`).

Not covered: a disk that loses what it reported as written, and two copies on
two computers that share a folder.

The same table in a long folder (170 characters, Japanese, spaces and
emoji): `save_check.py --work <folder>`, in Windows CI (`save_place` in
windows_ci.py) and under Wine (2027-01-01, all pass). The launcher and the
game in awkward places: launcher.md, "Awkward places".

## Dumps and playing them back

A dump folder (`F9`, crash) holds `backup_start.bin`: the memory as that run
found it, in the format of the file. Playing `input.txt` back in step needs
the same start, so copy it somewhere and name the copy with
`MKGP2PC_BACKUP_FILE` (the run writes to it). `state.txt` records
`MKGP2PC_BACKUP` and the name of the file in use.

## What was checked

Linux, the no-graphics executable (2026-11-12):

- First run in an empty folder: the game sets the memory up, the file
  appears; the process was ended with SIGKILL.
- Next run: `backup: backup memory read from backup_ram.bin`, and the game
  accepts its record (after `GameBoot_Init` the "set up anew" countdown
  `g_backupWriteDelay` is 0 and the record's tag is 15).
- Records and settings: with a debugger a settings byte (`+0x27`), the best
  time of the first table and a name in the last table were changed in the
  game's working copy and saved by the game's own `Backup_PublishShadowCopy`;
  after SIGKILL the next run read all three back. Not done: setting a record
  by playing, or changing a setting in the test menu, by hand.
- A file cut to 30,000 bytes, and one with a single bit changed: set aside
  as `.broken`, `.bak` used, or an empty start without one. A missing file
  with a `.bak`: the `.bak` is used. A stale `.new`: overwritten.
- Two copies at once: the second uses `backup_ram.bin.2`.
- `MKGP2PC_BACKUP=0` and `MKGP2PC_BACKUP_FILE`.

Linux, the rendering executable under Xvfb: first run makes the file, the
second reads it; an `F9` dump holds `backup_start.bin` and a run given a
copy of it with `MKGP2PC_BACKUP_FILE` reads it.

Windows 10 build 19045, RTX 5070 Ti, D3D12, i686 build 8f2898e7:

- Start with an empty backup, insert a card, hold the Mario button while
  confirming the class and finish the three-lap Yoshi time attack. The first
  slot for the course held 180.44664 seconds. Exit after the ranking screen.
- Start another process with the same `MKGP2PC_BACKUP_FILE` and the card
  disabled. At the end of `GameBoot_Init` the game accepted tag 15 with the
  reinitialization countdown at zero. All 25,920 bytes of names and times
  matched the first run's on-disk tables, including the winner's name, kart
  and time. The 65,552-byte file had a valid CRC-32 and version 1. The new
  process's `.bak` matched the file left by the race byte for byte.
- Repeat with a new empty backup and the card disabled. The countdown was
  four and the same slot held the default name and 599.999 seconds.
