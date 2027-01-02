# Settings program (mkgp2-launcher.exe)

`mkgp2-launcher.exe` is a small Windows program that sits next to
`mkgp2-gfx.exe`. It shows the port's settings as a window (texts in
Japanese), keeps them in `mkgp2-pc.ini` in the same folder and starts the
game with them. Source: `port/launcher/launcher.c` (plain Win32, one file, no
game code and no library of the port).

State 2026-11-12: built with MinGW and tried under Wine on Linux with a
stand-in for the game program (window, all five pages, saving, the key
dialog, starting, log, exit code). Since then naari3 starts the game with
it on Windows 11 (pages, network mode, two copies; 2026-11-12 to 12-22). `MKGP2PC_KEYS`
in the game was checked by compiling and by running its parser alone, not in
a running game.
The コントローラ page (added 2026-11-12) was tried the same way under Wine,
with a controller made in software (controller.md); no real controller yet.

Checked again under Wine on 2026-12-30 with `port/tools/launcher_check.py`
(every control, damaged settings files; [fuzz.md](fuzz.md)). It needs no
disc image and takes about three minutes; run it after a change to
`launcher.c`.

## How it works

The game program reads its settings from environment variables at start-up
and has no settings file. The settings program does not change that: on
"ゲームを起動" it writes the ini file, sets the variables in its own
environment (clearing the ones that are off, so that variables left in the
shell do not leak in), and starts `mkgp2-gfx.exe` with

- the program's folder as the current folder (`card.bin`, `dumps\`),
- standard output and error going to `gfx.log` (overwritten on every start,
  as `run-gfx.cmd` does). While a game holds `gfx.log`, a second one started
  from the same folder writes `gfx.2.log`, a third `gfx.3.log`, a fourth
  `gfx.4.log` (two cabinets on one PC, cabinet_link.md),
- no console window (`CREATE_NO_WINDOW`).

It also sets `MKGP2PC_INI=mkgp2-pc.ini`: the game's menu (設定, menu.md)
writes the settings changed there into the same file. When the game has
ended and the file is no longer the one written before the start, the
settings program reads it again and shows it, so the next start does not
write the old values back (changes made in the window meanwhile and not
saved are lost then).

While the game runs the start button is disabled; when it ends the exit code
is shown and appended to `gfx.log` as `exit code N` (hexadecimal for crash
codes). `mkgp2-launcher.exe --run` starts the game with the saved settings
without showing the window (for a shortcut); it does not wait, so no exit
code is written then. `run-gfx.cmd` still works and ignores the ini file.

When the game cannot be started the window says why and what to do (PR for
the 12-22 upgrade rehearsal, next_pc_build.md): no ISO chosen yet (choose it
with ISO を選ぶ on 基本), the chosen ISO is gone (choose it again), the game
program is not next to the settings program, or the folder cannot be
written (the settings file or `gfx.log` cannot be made: move the whole
folder somewhere writable, for example under Documents, not Program Files).
Checked under Wine with a Japanese locale, including a folder and an ISO
path with Japanese letters and spaces.

## Pages and what they set

The window carries labels and controls only, no explanatory sentences (the
user's wish, 2026-11-12; the one exception is the camera's line below): what a
setting does is written here, and for the player in Japanese in the game
folder's `README.txt` (`port/gfx/package/README.txt`: start, picture,
controller, 通信対戦, files, what to do when something goes wrong). Empty
fields show their default as grey text.

| page | item | variable |
|---|---|---|
| 基本 | ISO file | `MKGP2_ISO` |
| 基本 | use the card unit (off = `0`) | `MKGP2PC_CARD` |
| 基本 | card file (empty = `card.bin` in the folder) | `MKGP2PC_CARD_FILE` |
| 基本 | skip the device check and the NOTICE at start-up (see below) | `MKGP2PC_BOOT_SKIP` |
| 基本 | close this window after starting | (launcher only) |
| 基本 | camera: なし, or one of the cameras connected when the list is opened (by name); [camera.md](camera.md). なし is the default. With a camera, the photo goes to the opponents in a linked game; a line under the list says so | `MKGP2PC_CAMERA` |
| 表示 | aspect 4:3 or 16:9 (4:3 = not set); what 16:9 does is in widescreen.md | `MKGP2PC_ASPECT` |
| 表示 | 16:9 only (grey at 4:3): race HUD and the corner parts of menu screens (title bar, timer, CREDIT) where 4:3 has them (centre, not set) or at the edges (`edge`); shown as UI は中央 / UI は両端; ini `wide_hud=center|edge` (widescreen.md) | `MKGP2PC_WIDE_HUD` |
| 表示 | window size: height 480 x factor, width from the aspect. 4:3 offers 1 to 6, 16:9 offers 1, 1.5 (1280x720), 2, 2.25 (1920x1080), 3, 4.5. | `MKGP2PC_SCALE` |
| 表示 | 全画面 (Alt+Enter), beside the window size: full screen without a frame from the start; the game's Alt+Enter and menu row change it in the file (fullscreen.md) | `MKGP2PC_FULLSCREEN` |
| 表示 | rendering backend (automatic, d3d12, d3d11, vulkan, opengl) | `MKGP2PC_BACKEND` |
| 表示 | anti-aliasing: none, MSAA 4x, SSAA 2x, both (antialiasing.md) | `MKGP2PC_MSAA`, `MKGP2PC_SSAA` |
| 表示 | smooth kart shadow (off = `1`) | `MKGP2PC_SHADOW_NEAREST` |
| 表示 | 高解像度のテクスチャ: enlarged textures (2D, and models and courses when the folder has them) from the folder `hires` (hires_textures.md says how the folder is made); on without the folder, the start asks first | `MKGP2PC_HIRES` |
| 表示 | 作成...: a window that makes the folder `hires` with `mkgp2-hires.exe` (method, size, progress, stop; hires_textures.md) | (launcher only) |
| 表示 | start at full speed | `MKGP2PC_FAST` |
| 表示 | coin tally popups as on the disc (English) | `MKGP2PC_GOODS_DISC` |
| 表示 | do not wait for pipelines | `MKGP2PC_ASYNC_PIPELINES` |
| 表示 | resizable window, marked 不安定: the crash of the first Dawn package is fixed, but dragging the frame was never tried on a PC with a graphics card (build.md) | `MKGP2PC_RESIZABLE` |
| 通信 | mode: ひとりで遊ぶ = `solo` (default; also sets `MKGP2PC_LINK=0`, the link is off), 通信対戦 = `network`, ゲーム内で選ぶ = `ask`, アーケード方式 = `arcade`. What each does is in cabinet_link.md | `MKGP2PC_LINK_MODE`, `MKGP2PC_LINK` |
| 通信 | cabinet number 1-4 (1 in a new file); 自動 leaves the variable unset. Only アーケード方式 keeps it: 通信対戦 and ゲーム内で選ぶ take a free number at the coin (a room takes it as a wish, internet_play.md) | `MKGP2PC_PCB_ID` |
| 通信 | where the other cabinets are | `MKGP2PC_LINK_PEERS` |
| 通信 | first port | `MKGP2PC_LINK_PORT` |
| 通信 | room name and rendezvous server for play between distant PCs (internet_play.md) | `MKGP2PC_LINK_ROOM`, `MKGP2PC_LINK_SERVER` |
| (file only) | `relay=`, `turn=`, `turn_user=`, `turn_pass=` in `[settings]`: the relay when direct does not get through (internet_play.md); no field in the window | `MKGP2PC_LINK_RELAY`, `MKGP2PC_LINK_TURN`, `_TURN_USER`, `_TURN_PASS` |
| キー | two keys per action | `MKGP2PC_KEYS` |
| コントローラ | game controller or wheel: on / off, which one, one source per action, steering dead zone and range, how far the pedals go down (ペダルの踏み幅), the curves of the wheel and the pedals, vibration (controller.md) | `MKGP2PC_PAD` |
| その他 | free lines `NAME=VALUE` (applied last, so they win); ログを開く opens `gfx.log`, フォルダを開く the program's folder, 記録の控えを作る... a copy of a crash or hang folder without photos and names (below) | any |

Variables for investigation (`MKGP2PC_TRACE_*`, `MKGP2PC_SCRIPT`,
`MKGP2PC_FRAMES`, ...) have no control of their own; they go into the free
lines of the last page.

## After a crash or a hang

When a game started from the window ends and left a new folder in `dumps`
(`crash_…` or `hang_f…`, [crash_trail.md](crash_trail.md)), the window says
so once: what the folder holds (the game's memory and picture, the card and
the cabinet's records with the names in them, the inputs, in a linked game
what came from the other cabinets, with their photos and names) and asks
whether to make a copy for handing on. はい makes the copy and opens it,
いいえ opens the folder, キャンセル does nothing. 記録の控えを作る... on
その他 does the same for any folder chosen in `dumps`.

The copy is made by the game program itself, `mkgp2-gfx.exe --share
<folder>` (no window, a few seconds), as `<folder>_share` next to it, with a
`share.txt` saying what was left out and replaced. What the copy holds and
what a playback of it loses: crash_trail.md, "A copy to hand on".

## Awkward places

Where the folder is put decides what can be written. What the window does
(`port/tools/place_check.py` plays each line, Wine and Windows CI):

| Place | What the window does |
| --- | --- |
| A folder of more than 179 characters (with its last `\`) | says the place is too long, with its length and the limit, and ends. Windows cannot open files past 260 characters, and the game writes files up to 80 characters deeper (`dumps\crash_…\…`); before, Wine said "ゲーム本体が見つかりません" there |
| An ISO of 259 characters or more | says so when 起動 is pressed |
| `mkgp2-pc.ini` read-only | 保存 says the settings were not saved, the old ones stay, and how to clear the mark; 起動 does not start |
| A folder nothing can be written to (Program Files, a read-only share) | the same with "このフォルダに書き込めないようです（エラー N）" and where to move the folder |
| No room on the disk | the same with "ディスクの空きがありません" |
| Another program holds the ini without sharing | the same, naming that case |
| Less than 64 MB free | saves, then asks whether to start anyway: without room the card, the records, the settings and a crash folder cannot be kept |
| The game crashed and no new folder is in `dumps` because of a full disk or a folder it could not make | says so, with the reason |
| A crash folder cut short (the log says `INCOMPLETE`, or under 1 MB free) | the usual notice says it is incomplete |
| Two starts from one folder | each runs, with logs `gfx.log`, `gfx.2.log`, ... (Windows CI only: Wine lets the second start take the first log) |

Saving writes `mkgp2-pc.ini.new`, flushes it and puts it in place with
`MoveFileEx(REPLACE_EXISTING | WRITE_THROUGH)`: a failure part of the way
leaves the old file whole, and no `.new` stays behind. Before, only the
first line's answer was looked at.

In the game the same places give lines in `gfx.log` with the reason
(`card:`, `backup:`, `settings: cannot write mkgp2-pc.ini (the disk is
full)`, `dump: … NOT written` / `INCOMPLETE`) and, for the card, the
records and the menu's settings, a word in the window's title
([backup_memory.md](backup_memory.md), [dumps.md](dumps.md)).
`place_check.py --game <exe> --iso <iso>` runs the game in a long folder, a
read-only one and on a full disk and looks for those lines (Linux).

Not checked here: real Windows with a path past 260 characters and long
paths turned on, Program Files under UAC (files redirected to
VirtualStore), antivirus holding new files, a power cut; next_pc_build.md
lists them for the PC.

## Start-up screens: `MKGP2PC_BOOT_SKIP`

Read by `port/platform/runtime/boot_skip.c`, used from
`port/patches/src/game/BootDispatcher.cpp.patch`. Off by default: the game
starts as the cabinet does.

- Device check (card reader, printer, camera): it still runs, since it also
  brings the card unit up, but without the frame limit and with only about
  60 of its frames a second drawn, like full speed (F10). It is over as fast
  as the machine does its frames.
- NOTICE (ten seconds of text): left out, the way the game itself leaves it
  out when byte 0x2A of its settings record is set.

The board check between the two (60 seconds unless `MKGP2PC_BOOT_CHECK`
handling of the cabinet link shortens it, cabinet_link.md) lies inside the
fast stretch too. The log says `boot: start-up screens begin` and `... end` (without a
retrace number: a port object that calls into the video layer does not link
on Windows). Measured 2026-11-12 with the no-graphics Linux build: the screens end
at retrace 4653 without the setting and 4054 with it (the 599 frames of the
NOTICE); the fast stretch itself needs the rendering build and has not been
run yet.

## Keys: `MKGP2PC_KEYS`

Read by `key_map_load` in `port/gfx/video_aurora.c`:

    MKGP2PC_KEYS=accel=A;brake=S,Left Shift;coin=

`action=key[,key...]` separated by `;`, up to four keys per action. Actions
not named keep their default keys; nothing after `=` leaves an action without
a key. Actions: `left right accel brake item cancel coin card test service pause
step fast fasthold dump hires menu back debug debugpage devup devdown devstart
devsub` (`menu`, `back`: the port's menu and one selection screen back,
menu.md; from `debug` on: the game's own debug output and the buttons of the
developers' scenes, debug.md). A key is an SDL scancode name (`A`, `Left`, `F9`,
`Keypad 5`) or the scancode number, which is the USB keyboard usage (4 = A).
A single character is always a name (`5` is the key 5), so numbers are
written with two digits (`04`). Scancodes name physical keys: the layout does
not matter.

The settings program writes numbers. It gets them from the scan code of the
Windows key message through its own table (`kScanToUsage`), and shows them
with its own names (Japanese keyboard legends where they differ). A key
given to one action is taken away from the action that had it. If all keys
are the defaults the variable is not set at all.

## The ini file

`mkgp2-pc.ini`, UTF-16 with a byte order mark (the Windows profile functions
keep a file in the encoding it starts with; this keeps non-ASCII paths
intact). Sections: `[settings]`, `[keys]` (`action=usage1,usage2`, 0 = none),
`[pad]` (controller.md), `[env]` (the free lines). Deleting the file gives the defaults back. The
build never writes it, so it survives rebuilding into the same folder.

### Names of files and folders

The settings program works with UTF-16 and gives the game its settings in
the environment. The game reads them, and opens files, with the functions of
the C library that take bytes, which Windows converts to the system's code
page. Until 2026-12-31 a disc image whose path had a character outside that
code page (Japanese on an English Windows, Korean on a Japanese one) could
not be opened. Both executables of the game now carry
`port/windows/game.manifest`, which makes UTF-8 their code page: any name
works. That needs Windows 10 1903; an older Windows ignores the line and
works as before.

`port/tools/launcher_check.py` tries folders and disc images with spaces,
with Japanese and with several languages in one name.

## Building

    port/launcher/build.sh [output directory]

needs only `i686-w64-mingw32-gcc` and `i686-w64-mingw32-windres` (both in
the container of `port/docker`); a few seconds. `port/docker/build-win32.sh`
runs it and puts the program into `dist`. The manifest (`launcher.manifest`)
asks for the themed common controls and system DPI awareness.

Looking at it without Windows: `wine mkgp2-launcher.exe` under Xvfb. Wine
has no Japanese font of its own; copying a Japanese font into the prefix's
`windows/Fonts` and naming it under
`HKCU\Software\Wine\Fonts\Replacements` for `Tahoma` makes the texts
readable.

## Page colour

Labels and check boxes are children of the main window, placed over the tab
control. They are painted in the colour of the tab control's page, which no
system colour names (Windows 11: 249,249,249, not the window colour; with
the window colour they stood out as white bands). `page_color_update` asks
the tab control to draw itself into a bitmap (`WM_PRINTCLIENT`) and reads
one point; it runs again on a theme change. Wine's page is plain white, so
the difference only shows on Windows.

## Why a separate program

The alternative was a menu inside the game window (Aurora carries Dear
ImGui). Window size and backend are needed before the window exists, the ISO
path before anything runs, and a menu drawn through the same renderer does
not help when rendering is what fails. A separate program also needs no
change in the game beyond the key table.
