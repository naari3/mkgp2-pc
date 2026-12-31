# platform/triforce

PC replacements for the Triforce board services the game uses through the
`am*` / `jvs*` / `ac*` libraries (`src/triforce`). Those libraries stay as
they are, except `amexi.c` and `dvdcmd.c`.

| File | Device |
|---|---|
| `jvs_si.c`, `jvs_controls.c` | JVS I/O board: wheel, pedals, buttons, coins, test and service switch (the values come from `port/gfx/input_pad.c`, a script or the control port) |
| `baseboard.c` | replaces `amexi.c`: backup memory kept in `backup_ram.bin` (docs/port/backup_memory.md), the serial ports |
| `card_reader.c` | magnetic card unit on a serial port; one file per card (docs/port/build.md "Magnetic card") |
| `drive_board.c` | the steering wheel's motor board |
| `mediaboard.c` | replaces `dvdcmd.c`: the media board's mailboxes |
| `netlink.c`, `netmeet.c`, `netrelay.c` | the cabinet link: the game's sockets carried in UDP datagrams, also over the internet (docs/port/cabinet_link.md, internet_play.md); the player camera's web server is answered here too, pictures from `../camera/` (docs/port/camera.md) |
| `linkflow.c` | when the link shows itself to the player: start-up, "1 PLAYER / NETWORK VS", the entry screen |

OpenGP (GPL-3) documents much of this hardware. Its facts are usable, its code
and text are not.
