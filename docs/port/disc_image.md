# The disc image: what is checked, and what the player is told

The game reads everything from the player's own disc image (`MKGP2_ISO`,
the 基本 page of the settings program). What happens when that image is not
the one this build is made for, or stops being readable (2027-01-01):

| Image | Settings program (before the start) | Game |
| --- | --- | --- |
| right | starts the game | plays; the background pass finds every file as it should be (log `disc: the files are those of the original image`) |
| cut off (copy or download not finished) | refuses, "途中で切れています" | refuses and ends (exit 2) |
| part of a file changed | starts the game | plays; log `disc: the files differ from those of the original image`; if the game then dies, the window after the crash says the image may be broken |
| another version of this game (file table or main.dol's head differ) | asks whether to start anyway; yes sets `MKGP2PC_DISC_ANY=1` | refuses (exit 2), unless `MKGP2PC_DISC_ANY=1` |
| another game | refuses, with its id and title | refuses |
| RVZ, WIA, GCZ, CISO, WBFS, NFS, TGC | refuses, "圧縮されたディスクイメージは読めません", how to convert it back to ISO in Dolphin | refuses |
| a Wii image, anything else, too short, empty, missing | refuses, says which | refuses |
| unreadable while playing (a drive taken away, a network folder gone) | - | waits on the read and says so: a window with "もう一度読む" / "ゲームを終わる" when the settings program started the game, otherwise the log, trying again every second for a minute (then exit 3). Each try opens the file again, so a drive plugged back in is picked up. The game's clock and sound stand still while the window is up. |

The game's messages go to the log (`disc: refused (N): ...`) and, when the
settings program started it (`MKGP2PC_END_WINDOW=1`), to a window; a run
from a console or a test never waits for an answer.

## What is compared

`port/launcher/disc_check.h`, the same code in the settings program and the
game (`port/nogfx/dvd_min.c`, which both builds use):

- the first 0x440 bytes: the formats' own first bytes, the GameCube and Wii
  marks, where the file table is;
- the file table: names, folders and lengths, not where the files lie (so
  another dump that places the files elsewhere is still the right image);
- the 0x100-byte head of main.dol (section sizes, addresses, entry point);
  the port does not run main.dol, but another main.dol means other data
  files;
- whether the last file ends inside the file (cut off).

Three small reads, all of them needed anyway to open the image: a start
with the right image is not slower. The contents of every file are only
checked while the game runs, in the thread that already reads the whole
image ahead at the lowest priority (`MKGP2PC_DISC_WARM=0` leaves both out):
about half a second of that thread for the 480 MB image.

The numbers of the right image are `DISC_EXPECT_*` in disc_check.h;
`port/tests/disc/disc_print.c IMAGE --content` prints them for an image.

Compressed formats are refused rather than read: the game reads small
pieces of the image all the time (streamed music and voices), and the
conversion back to ISO in Dolphin takes a minute.

## Switches

- `MKGP2PC_DISC_CHECK=0`: no check (the self-test and the settings
  program's tests use made-up images).
- `MKGP2PC_DISC_ANY=1`: play another version of the game.
- `MKGP2PC_DISC_SLOW=MS`: every read takes so much longer ([sound_delay.md](sound_delay.md)).
- `MKGP2PC_DISC_FAULT=FILE`: every read of the image fails while FILE exists
  (for the test below).

## Trying it

`python3 port/tools/disc_check.py --iso GAME.iso` makes the images above from
the right one in `build/disc_check` (outside git: they are the game's data
and never go into the repository or CI) and starts the no-graphics game on
each: 16 cases, about two minutes. The settings program's side is in
`port/tools/launcher_check.py` (`disc_rvz`, `disc_gcz`, `disc_not_image`,
`disc_short`, made-up first bytes only).
