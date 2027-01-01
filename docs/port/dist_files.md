# The game's files and the folder hires

What the player is told when the files next to the game are not what the
build made: a DLL missing or left from another build, the shader list
broken, pictures of the folder `hires` broken, cut off or taken away while
the game runs. The disc image has its own page, [`disc_image.md`](disc_image.md).

## What happens

| Case | Before | Now |
|---|---|---|
| A DLL missing (`SDL3.dll`, `webgpu_dawn.dll`, ...) | Windows' own window names the DLL; the settings program then showed only 異常終了 (0xC0000135) | The settings program names the missing files before the start and says to copy the whole build folder again. A game started some other way still gets Windows' window; the settings program explains the exit code (0xC0000135, 0xC0000138/9, 0xC000007B, 0xC0000142) in a window too |
| A file of another build (a DLL, `mkgp2-gfx.exe` copied alone or put back on purpose) | A DLL without a function the game needs: Windows' window, 異常終了. Otherwise the game ran with whatever it was | Named before the start (its size is not the one the build wrote), with the question whether to start anyway. A yes is kept (`files_accepted` in `mkgp2-pc.ini`, a sum of the names and sizes), so the same files are not asked about again |
| `initial_pipeline_cache.db` broken | A warning in the log; every shader is compiled while playing (hitches) | The same: the list leaves this file out, because copying a build merges it with the one already there (`port/docker/wsl-build.sh`) and so changes its size as it should |
| 高解像度のテクスチャ on, no folder `hires` | The game ran with the original textures and said so only in the log | The settings program asks whether to start with the original textures; the folder is made with 作成... |
| A picture in `hires` broken, cut off, or gone (folder deleted while playing) | The original texture stays, a warning in the log | The same, and: each picture is named once in the log (`hires: NAME could not be read (...)`), the note of 高解像度のテクスチャ in the game's menu says how many, and after the game the settings program's status line says so |

Nothing of this makes a start with the right files slower: the file list is
a few sizes read from the folder, and pictures are only judged when the game
loads them anyway.

## The file list

`port/tools/build_win32.py` writes `mkgp2-files.txt` next to the game: the
size of `mkgp2-gfx.exe` and of each DLL. The settings program (`files_ok`
in `port/launcher/launcher.c`) compares them before each start: a missing
file stops the start, a file of another size asks. Left out: the settings
program itself and `mkgp2-hires.exe`, which are also built alone
(`--only`), and `initial_pipeline_cache.db` (see above; lists of the first
builds with a list still name it, and it is skipped). What the player keeps
in the folder (`mkgp2-pc.ini`, `card.bin`, `hires`, logs, dumps) is not in
the list. A folder without
the list (a build from before it) is not checked. `MKGP2PC_FILES_CHECK=0` in
the environment skips the check.

## Tried

- Linux, the build with graphics under Xvfb, a copy of a `hires` folder made
  locally, in which every fifth picture was cut in half, filled with zeros
  after its header, replaced by text, given 4 KB of zeros in the middle, or
  emptied (and the same in `models`): a Grand Prix went through to its end;
  each picture the game asked for was named once, and the last line said how
  many.
- The same with the folder deleted 25 s after the start (before the race):
  73 pictures named as gone, the Grand Prix went on to its end.
- Under Wine: the game without its DLLs ends with status c0000135 (what the
  settings program now explains). `port/tools/launcher_check.py` has the
  cases `files_missing`, `files_other`, `files_same` and `hires_missing`.
- Under Wine, with the real DLLs and list (the game replaced by a stand-in):
  no question for the folder as built, for a folder of an older build (other
  sizes, no list, the player's ini, card and hires) with the new build copied
  over it, for a merged shader list, or for a changed card, hires and logs;
  the question for an older `mkgp2-gfx.exe` put back. `launcher_check.py`
  cases `files_accepted` and `files_seed`.
- The windows, photographed under Wine (a Japanese font put in for the
  missing Windows ones): the settings program's messages wrap; the status
  line after the game cut off the count of unread pictures, so it now comes
  first. The game's window for an image that cannot be read any more cut
  off its first line at the long name of the file inside the image; that
  name is now only in the log. In the game's menu (Linux, graphics build)
  the note of ハイレゾテクスチャ fits: 読めないテクスチャ 3 枚 (ランチャーで作り直せます).
- Not tried on Windows itself: Windows' own window for a missing DLL, and the
  settings program's window after it.

The broken pictures and folders are made locally and never go into the
repository or CI.
