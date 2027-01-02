# Cabinet link (play between cabinets)

Up to four cabinets on one LAN play together. This page says how the arcade
program does it (read from the decompiled sources, file names given) and how
the PC port carries it. Port code: `port/platform/triforce/netlink.c`
(sockets), `port/platform/triforce/mediaboard.c` (the board's mailboxes).

State 2026-11-12: two and three copies of the no-graphics build on one Linux
machine find each other, connect, form one group when they take a coin, pass
the course selection and run a versus race together (scene 0x2C, race clock
running on all), also with delay, jitter and loss added between them (table
below). Since 2026-11-12 everything travels in UDP datagrams, the host's
waiting rule is the port's own and every cabinet drives its own kart
itself, all three with play over the internet in mind.
Not checked: two different PCs, a real internet connection, a race played
by people. Two rendering copies on one Windows PC linked and raced on
2026-12-22 ("Seen on Windows" below).

## Using it

What a coin does is chosen before the start: the settings program's 通信
page (ひとりで遊ぶ, 通信対戦, ゲーム内で選ぶ, アーケード方式), that is
`MKGP2PC_LINK_MODE` (table below). The default is ひとりで遊ぶ, which plays
alone and keeps the link off. With 通信対戦 a coin leads straight to the
network entry screen described next. With ゲーム内で選ぶ the game asks after
the coin "ひとりで遊ぶ" (1 PLAYER) or "通信対戦" (NETWORK VS): steer to
choose, the button or the accelerator to decide (let the accelerator go
first if it is still down from confirming the coin). The window is drawn with the game's own text and panels
([`game_ui.md`](game_ui.md)). Every copy
that chooses NETWORK VS, on this PC or on the same LAN, meets the others in
the entry screen; it shows how many are there and stays open until one of
them presses the button, then closes for all of them three seconds later. Two
to four copies become a versus group; one alone plays alone. The cabinet
number is taken automatically (the lowest one not in use). The first network
game may bring up the firewall question for the program; it has to be allowed
on private networks. How this is done: "Network versus on demand" below.

Since 2026-11-12 (owner's decision: the mode is chosen before the start for
the time being) the question only comes with `MKGP2PC_LINK_MODE=ask`. The
variable, which the launcher's 通信 choice sets, says what a coin does:

| `MKGP2PC_LINK_MODE` | a coin leads to |
|---|---|
| `solo`, or not set | a game alone, no question; the link stays asleep |
| `network` | the network entry screen described above, no question: link on at that moment, cabinet number automatic |
| `ask` | the question |
| `arcade` | the cabinet's behaviour, see below |

`MKGP2PC_LINK_MODE=arcade` gives the cabinet's behaviour instead: the link
is up from the start, there is no question, a coin leads to the entry screen
when another cabinet is connected, and each copy needs its own number:

    MKGP2PC_LINK_MODE=arcade MKGP2PC_PCB_ID=1 ...   (first PC or first copy)
    MKGP2PC_LINK_MODE=arcade MKGP2PC_PCB_ID=2 ...   (second)

| variable | meaning |
|---|---|
| `MKGP2PC_LINK_MODE=solo`, `network`, `ask`, `arcade` | what a coin does, see the table above; `arcade` is link always on and no question, as on the cabinet |
| `MKGP2PC_PCB_ID=1..4` | cabinet number at start-up, for `MKGP2PC_LINK_MODE=arcade`; a network game chosen after the coin takes its own number. Without it a copy keeps the number of the test menu's PCB ID, which is saved in the backup memory (`backup_ram.bin`, backup_memory.md; 1 on a new one) |
| `MKGP2PC_NET_CHOICE=1` or `2` | answers the question after the coin at once (1 alone, 2 network), for scripted runs |
| `MKGP2PC_BOOT_CHECK=1` | show the arcade program's 60 second screen "PCB ID : n CHECKING..." at start-up; another number is that many seconds. Without it the screen is skipped (see "Start-up without the wait") |
| `MKGP2PC_LINK=0` | no link and no question: every socket command fails, as before 2026-11-11 |
| `MKGP2PC_LINK_PEERS=2=192.168.1.20,3=pc3:29566` | where the other cabinets are, by hand: host name or address, optionally `:port`. For networks that drop broadcasts and for play over the internet. The cabinets not named are still found by their announcements |
| `MKGP2PC_LINK_PORT=29500` | base of the port numbers (see below); the same on all copies |
| `MKGP2PC_LINK_PACE=0` | the arcade program's own rule for when the host waits for a client (see "How a race is kept in step") |
| `MKGP2PC_LINK_START=0` | no cabinet holds its countdown to even out the start (see "The start") |
| `MKGP2PC_LINK_OWNKART=0` | the arcade program's way of moving a client's kart: only the host drives it (see "Every cabinet drives its own kart"). Either side can set it; the race then runs the old way for that client |
| `MKGP2PC_TRACE_LINK=1` | log connections and, every five seconds, the traffic; `2` logs every command |

Ports, with the default base 29500: UDP 29564 + (cabinet - 1) for
everything a cabinet sends and receives, and UDP 29568, where every copy
listens for announcements. No TCP.

### Two copies on one PC, from one folder

Start `mkgp2-launcher.exe` twice, choose 通信 = 通信対戦 (`network`)
with the cabinet number on 自動 in both, and start the game from each. Put a
coin into each window (5); both come to the entry screen and count each
other. No second port or folder is needed: every copy takes the lowest
cabinet number not in use on the PC, and each number has its own UDP port.

What the two copies share in the folder:

| file | what happens |
|---|---|
| `mkgp2-pc.ini` | one file; the launcher that saves last wins. Harmless when both use the same settings |
| `gfx.log` | the first game's. The second writes `gfx.2.log` (launcher; `run-gfx.cmd` started twice would write both into one file) |
| `backup_ram.bin` | the first game's. The second uses `backup_ram.bin.2` (and so on to `.4`) |
| `card.bin` | a card is in one copy at a time: while one copy has it (at the slot or in the unit), the other goes on with `card.bin.2` (and so on to `.4`), so a card inserted there finds no file unless one was made there. Give the second copy a card of its own with `MKGP2PC_CARD_FILE` (backup_memory.md, "What can go wrong") |
| shader caches in the user directory | shared SQLite files |

The keyboard goes to the window that has the focus. Controllers drive their
copy with or without the focus, and with the controller on 自動 each copy
the launcher starts takes its own: the first game the first controller, the
second game the second (controller.md, "Two players on one PC").

Checked: several copies on one Linux machine, no-graphics build; two
rendering copies on one Windows PC through five races in a row (main
`e83af8e2`, 2026-12-22, "Seen on Windows" below).

### Between two networks (not tried on a real connection yet)

Without forwarding ports: a room name and a rendezvous server, see
[internet_play.md](internet_play.md). By hand:

Each side forwards its cabinet's UDP port (29564 for cabinet 1, 29565 for
cabinet 2, ...) to the PC and names the other side:

    MKGP2PC_LINK_MODE=arcade MKGP2PC_PCB_ID=1 MKGP2PC_LINK_PEERS=2=other.example.org
    MKGP2PC_LINK_MODE=arcade MKGP2PC_PCB_ID=2 MKGP2PC_LINK_PEERS=1=first.example.org

(`MKGP2PC_LINK_MODE=arcade` because the peers are named by cabinet number;
the question after the coin takes numbers by itself and has not been fitted
to named peers yet.)

One side naming the other is enough when only that other side can forward a
port: a cabinet answers to where a datagram came from. The datagrams are
neither encrypted nor signed; whoever can send to the port can take part.

## What the arcade program does

Addresses and ports are fixed in the program:

- `g_pcbIpTable` (`src/game/Backup.cpp`, strings in
  `rodata_80310DE0.c`): cabinet 1-4 is 192.168.29.150-153, netmask
  255.255.255.0. The second address of each entry, 192.168.29.104-107, is
  that cabinet's camera (`NamCam.cpp`).
- The cabinet number is byte 0x21 of the backup record (`g_backupData`), set
  in the test menu. `GameBoot_Init` gives the board its address with
  `acModifyMyIPaddr`; `PcbIdToIpAndModify` does it again when the number
  changes.
- `PCBComm_Init` (`PCBCheck.cpp`) makes one listener and, per other
  cabinet, one outgoing and one incoming connection object. It is first
  called in `BootDispatcher.cpp` before the "PCB check" screen and
  `PCBComm_Process(1, 1)` runs every frame from then on.
- Listener (`PcbListener.cpp`, `PcbListener.cpp`): TCP socket, time
  limits 10 s, bind to port 5000 + cycle (cycle 0-8, one further after every
  close), listen with backlog 5, accept. An accepted connection is given to
  the cabinet whose address equals the peer address of the accept
  (`PCBComm_Process`): the source address is the only identification.
- Outgoing (`PcbConn.cpp`, `PcbConn.cpp`): socket, time limits 6 s,
  connect to the cabinet's address at port 5000 + cycle, cycle starting at 8
  and going down after every failure; 5 ticks between tries; after 16 closes
  the connection gives up (state 10) until a connection from that cabinet is
  accepted (`TCPConn::RecycleIfOver`). Once connected the limits become 80 s.
  So with a cabinet switched off the tries take 16 x 6 s.
- A cabinet sends on its outgoing connection and receives on the accepted
  one. Per frame (15 ms apart at least outside races) `TCPConn::PollSend`
  writes all queued messages with one `acSend` after `acSelect` says the
  socket is writable, and `TCPConn::PollRecv` reads with `acRecv` after
  `acSelect` says readable; 180 polls without data close the link.
- Messages (`PcbConn.cpp`, `TCPConn.cpp`): `u16 type, u16 size` (size
  includes the 4 header bytes), then the payload. Types
  (`PCBCheck.cpp`): 1 the cabinet's state (0x54 bytes,
  `PCBComm_BuildBroadcastSlot`: scene, role, character, class, name,
  steering, pedals, buttons), 2 input ring (0xDC), 3 a 0x200-byte block with
  its index (0x204), 4 snapshot (0x1C), 5 sync table (0x1C), 6 card record
  (0x45), 0xFFFF size 4 closes a batch.

The socket library (`src/triforce/acsocket*.c`) keeps one outstanding
request per socket. Each call becomes a media board command
(`src/triforce/amsock.c`); buffers travel through board memory, the command
carries their board addresses:

| value in `amsock.c` | call | arguments | 
|---|---|---|
| 0x104 | accept | socket, address of the peer address, address of its length; answered when a connection arrives |
| 0x204 | bind | socket, address of the socket address, length |
| 0x304 | close | socket |
| 0x404 | connect | socket, address of the socket address, length; answered when connected or failed |
| 0x604 | inet_addr | address of the text, length; the answer is not byte-swapped |
| 0x804 | listen | socket, backlog |
| 0x904 | recv | socket, board address, length, flags |
| 0xA04 | send | socket, board address, length, flags |
| 0xB04 | socket | domain 2, type 1, protocol 0 |
| 0xC04 | select | count, addresses of the read / write / except sets (256 bits each) and of the time limit, 0 for none |
| 0x1004 | set time limits | socket, send, receive, connect (milliseconds, by the values the game passes) |
| 0x1104 | last error | socket |
| 0x1504 | set own address | address of the text, length, netmask |
| 0x106 | (`NetSys_Request106`, called once at boot from `AmSrv_LinkARequest106`; purpose not known) | none; the port answers "error" as before |

Network board layout (`kNetSockCfgKind3` in `amnet.c`): per-socket
scratch at 0x89040000 + 0x1000 x socket (+0x200), send area 0x89100000,
receive area 0x89180000, 0x80000 bytes each. Socket addresses are the BSD
kind with a length byte: `u8 16, u8 2, u16 port, 4 address bytes, 8 zero`.

## What the port does

The decompiled libraries run unchanged; `mediaboard.c` receives the command
packets and `netlink.c` executes them, without threads: accept and connect
are asked about again on every retrace (`mkgp2pc_mediaboard_tick`),
everything else is answered at once. Answers leave one at a time, as the
game clears the answer mailbox.

A PC has neither the 192.168.29.x addresses nor one address per cabinet, and
the game identifies a peer by source address. So:

- Each cabinet has one real UDP port, base + 64 + k for cabinet k+1.
  Several cabinets on one PC do not collide. Everything between two
  cabinets travels between those two ports.
- Each cabinet sends a 12-byte datagram (`MKGP2PC1` and its game address)
  once a second to the broadcast address and to 127.0.0.1, to the ports of
  the other three, to the common port base + 68, and to the cabinets named
  in `MKGP2PC_LINK_PEERS`. A cabinet heard on this PC is reached through
  127.0.0.1. The address and port an announcement came from are where that
  cabinet is.
- After each announcement a 32-byte version datagram goes the same ways
  (`MKGP2PCV`, the game address, the build's commit, a hash of the disc
  image's file table). A cabinet of another build or disc image, or one
  that sends none (a build before 2026-12-30), is logged and named in the
  network entry screen; the link is made all the same (census.md 80).
- The game's TCP connections are streams inside datagrams (until 2026-11-12
  they were real TCP connections). The game still gets its bytes complete
  and in order. What changes is what a lost datagram costs: TCP holds
  everything behind it back until the retransmission, 200 ms or more; here
  every datagram with new bytes repeats the unconfirmed bytes before them
  (up to 1200 bytes a datagram, about five frames of a race), so the next
  frame's datagram, 17 ms later, makes the loss good. Only when that cannot
  work is the oldest open piece sent again, on a hint from the receiver or
  after 1.5 round trips. The header (32 bytes: connection number, game
  address of the sender, offsets of both streams, two clocks for the round
  trip time) is laid out in `netlink.c` under "connections".
- A connection is named by the cabinet that opened it and a number; the
  accepting side reports the opener's game address to the game.
- A cabinet that has not been heard from is like an address nobody answers
  at: the connect fails after the game's 6 s. A known cabinet that is not
  listening on the port refuses at once, so the walk down from port 5008 to
  5000 takes a moment. Any other address (the camera, 192.168.29.104-107)
  is never answered.
- For the game flow, `netlink.c` also offers a switch at run time
  (`mkgp2pc_netlink_set_active`), the cabinet numbers heard
  (`mkgp2pc_netlink_heard_mask`, also while the link is off or the copy has
  no number yet) and whether the number just set was free on this PC
  (`mkgp2pc_netlink_address_ok`).
- Byte order: the game stores command arguments byte-swapped for the board
  (real swaps on every host), so the port swaps them back. The descriptor
  sets of select are words the game swaps itself; the port reads them the
  same way. The port in a socket address is a plain 16-bit number in the
  game's memory.

Because of all that and because the game's messages are structs in host byte
order (bit-fields included), this links PC builds with each other. It is not
the wire format of the arcade board: a real cabinet or an emulator running
the original program speaks TCP between fixed addresses and would need every
message converted.

Dolphin (GPL, facts only, no code used) supports the same link for the
original program by redirecting the fixed addresses to configured ones.

## Start-up without the wait

The arcade program shows "PCB ID : n CHECKING..." for up to 60 seconds after
the card reader check (`BootDispatcher.cpp`: `PCBComm_Init`,
`BootPCBCheck_Init`, then `BootPCBCheck_Poll` each frame). The screen ends
early only when all four boards are connected both ways, or with two buttons
held (input bits 0x2000 and 0x400); with fewer than four cabinets it always
takes the full time.

The screen only displays. Nothing later reads a result of it:

- `PCBComm_Process(1, 1)` runs on every frame of the main loop and keeps
  trying, accepting and polling the connections; the per-cabinet flags the
  game asks about (`polled`, `receiving` in `PCBCheck.cpp`) are
  refreshed there every tick.
- A cabinet that starts later is taken in at any time: its connection is
  accepted, and the accept revives the outgoing connection that had given up
  (`TCPConn::RecycleIfOver`).
- Whether a coin leads to a linked game is decided when the coin is
  confirmed (`clFlowTitle.cpp`): with no connected cabinet the game goes
  straight on alone, otherwise to the entry screen (`clFlowEntry`, 15
  seconds, shared countdown), where two or more cabinets become a versus
  group.

So the port skips the screen: `port/patches/src/game/PCBCheck.cpp.patch`
asks `mkgp2pc_boot_check_frames()` (`port/platform/triforce/linkflow.c`) for
its length, which is 0 unless `MKGP2PC_BOOT_CHECK` is set. Checked on Linux
with the no-graphics build at 60 retraces a second: the cabinet's scene
number is 54 with the timer counting down when the variable is 1, and without
it the game is in the notice (55) and then the attract scenes while the link
is up (`g_pcbCommEnabled` 1).

### Windows boot check and launcher presets

On Windows 10 build 19045, RTX 5070 Ti, D3D12, 32-bit build `8f2898e7`,
the PCB check began at retrace 4 with the card disabled. The debugger traced
the entry to the check, its first draw and the following notice function.

| `MKGP2PC_BOOT_CHECK` | First PCB check draw | Notice entered at retrace | PCB check length |
| --- | --- | --- | --- |
| Unset | None | 4 | 0 retraces |
| `2` | 4 | 124 | 120 retraces |
| `1` | 4 | 3604 | 3,600 retraces |

The native launcher's 通信 page listed ひとりで遊ぶ, 通信対戦, ゲーム内で選ぶ
and アーケード方式. Choosing ゲーム内で選ぶ and pressing 保存 wrote
`link_mode=ask`. To repeat the game checks, use one local disc, set a
mode in the launcher and start it with `mkgp2-launcher.exe --run`. Insert
a coin, then press and release the accelerator. With one cabinet:

| Saved mode | Result |
| --- | --- |
| `solo` | Went from title screen 2 to screen 9 and on to character selection. |
| `network` | Activated the link after the coin, took cabinet 1 and entered network entry screen 7. |
| `ask` | The scripted single-player answer (`MKGP2PC_NET_CHOICE=1`) led to screen 9. Answer 2 activated the link and led to screen 7. |
| `arcade` | Set its cabinet address and bound the game port at startup. With no peer, the coin led to screen 9. |

These runs exited normally at 7,600 retraces. Windows displayed a firewall
prompt during the attempt to view the in-game question; its wording and
layout were not verified in this run.

## Network versus on demand

The arcade program has no menu for versus. With a coin confirmed in the
attract loop (`clFlowTitle.cpp`) it goes on alone when no other cabinet is
connected, and otherwise to the entry screen (`clFlowEntry`,
`clFlowEntry.cpp`, scene 7). The entry screen closes
when every connected cabinet has entered or when a timer shared by the
cabinets (15 s, counted in `PCBComm_UpdateSyncPhase1` by the lowest connected
cabinet) runs out; `PCBComm_ConfirmHostLobby` then makes the cabinets in it a
group, and `g_gameMode` becomes 2 (versus). The mode button of the class
select only switches between Grand Prix and time attack.

The port (decisions in `port/platform/triforce/linkflow.c`, game side in
patches):

- `Backup.cpp.patch` (`GameBoot_Init`): the link is switched off at start
  (`mkgp2pc_netlink_set_active(0)`); the game's link objects run as on a
  cabinet nobody answers.
- `clFlowTitle.cpp.patch` (`PollEntry`): the confirmed coin puts up the question instead
  of deciding by the connected cabinets, and the title has it
  drawn every frame (`mkgp2pc_linkflow_draw`, with the game's fonts and
  sprites through `port/platform/ui/gameui.c`; until 2026-11-12 it was the
  boot screens' `DrawText`, ASCII only). The pedal's state is what the game
  hands over as "decide", so the answer only counts once the pedal has been
  up for three frames after the window opened; before that, holding the
  accelerator a quarter of a second longer than needed for the coin answered
  "1 PLAYER" unseen. "1 PLAYER" goes on
  as the arcade program does alone. "NETWORK VS" switches the link on,
  claims the lowest cabinet number that `mkgp2pc_netlink_heard_mask()` does
  not report for half a second ("Start at the same moment" below), writes it
  where the test menu keeps the PCB ID,
  and does what the arcade program does around its test menu:
  `PcbIdToIpAndModify`, `PcbComm_Shutdown`, `PCBComm_Init`. Then the entry
  screen.
- `clFlowEntry.cpp.patch` and `PCBCheck.cpp.patch`: in a network game the
  entry screen does not close because everybody connected has entered, and
  the shared timer is held at 10 s until a cabinet in the entry screen sends
  the arcade program's "hurry" flag (its button, `g_pcbEntryPressed`),
  then runs out from 3 s. The button is not taken during the first second
  and a half, and an empty timer table right after the restart of the link
  objects does not count as run out. The same patch draws the
  number of players and the hint.
- The link is switched off again when the entry screen ends with nobody
  else, and when the attract loop starts (`clFlowTitle`). Since 2027-01-01
  the attract loop after a network game also puts the test menu's PCB ID
  back (it was saved with the next record before) and starts the game's
  link objects again as at power-on (`PortEndNetwork` in
  `port/patches/parts/clFlowTitle.inc`): without that, when the winner of a
  versus race played on with VS BONUS, the other copy still saw it entering
  a versus game, opened the versus screen (`FLOW_FIGURE_BT`) and stopped in
  the link error screen. Found and checked with `settings_check.py netcab`
  and `vsbonus` ([`settings_check.md`](settings_check.md)).

Checked 2026-11-12 with two copies of the no-graphics build on one Linux
machine, inputs from scripts: both choose NETWORK VS by steering, get
cabinets 1 and 2, connect, stay in the entry screen for 20 s, one button
press closes it on both, both are in one group (`g_gameMode` 2, the first is
host) and go on to the class and character selection; a copy that chooses
1 PLAYER sends nothing; a copy alone in the entry screen plays alone after
the button. Not checked: how the two texts look (the no-graphics build draws
nothing), the rendering build, Windows, two PCs, three or four copies, a
second network game after the first one has ended (that one failed, see "A
second network game in the same run" below).

`MKGP2PC_LINK_MODE` (`mkgp2pc_linkflow_preset`) answers in place of the
question for `solo` and `network`; `clFlowTitle.cpp.patch` then goes the
same way as after the answer. Checked 2026-11-12 on the same build: two
copies with `network` take cabinets 1 and 2 at their coins, wait in the
entry screen and become one group on a button press; a copy without the
variable, with `solo` plus `MKGP2PC_LINK=0` (what the launcher sets) or with
an unknown word plays alone without a question; `ask` gives the question.

Known gap: a copy only hears about a network game after choosing NETWORK VS
itself; the arcade program's invitation in the attract loop (scene 6) does
not appear, because the link of a waiting copy is off.

### Start at the same moment (2027-01-01)

Players who press start in the same instant ("one, two, three, go") did not
always end up in one race. The link sleeps at the title, so a copy coming to
the entry screen hears only the cabinets that are already in a game:

- on several PCs (a LAN, measured with a network namespace per copy), two
  copies that pressed start together both found every number free, both
  took cabinet 1, ignored each other's announcements (their own number) and
  each played alone: 2 of 2 tries with two copies;
- on one PC, a copy without a number looks for the numbers taken by binding
  their ports (`local_probe`), and another copy's probe holds a port for an
  instant: once in five races with four copies coining in the same second,
  the fourth copy found numbers 3 and 4 "in use", said "four cabinets are
  already there" and played alone.

Since 2027-01-01 the number is claimed before it is taken
(`mkgp2pc_linkflow_begin`, netlink.c "claiming a cabinet number"): for 30
frames the copy holds the number's port (only one copy on a PC can; a bind
that fails is tried again on later frames) and sends a claim datagram
(`MKGP2PCC`, the number and a random nonce) every 100 ms to the port every
copy listens on. A copy that hears its number claimed with a smaller nonce,
or announced, gives it up and claims the next free one; a copy that has the
number already answers a claim with its announcement at once. The title
waits those frames (`mkgp2pc_linkflow_choosing`, `PortStartNetwork` gives
-1) with the link still asleep: the claim has sockets of its own, and the
link is switched on in the frame the number is settled, just before the
link objects start again. (Switched on at the start of the claim, the
attract loop's link objects ran on it for those frames under the old
number; after the change that gives them back at the title, PR 307, the
third game in a row then had every copy's entry screen refusing the
others.) Builds from before drop the claim datagram as not understood, and the
announcement they send as soon as they take a number makes a claiming copy
give that number up, so old and new builds still meet.

`port/tools/coin_together.py` presses start on 2 to 4 copies in the same
instant (`--spread S`: up to S seconds apart), checks the numbers and that
every copy is in one race, and goes back to the title for the next try;
`--lan` puts each copy in a network namespace of its own on one bridge,
`--other-exe` runs some copies from another build. Results on Linux (no
graphics build, MKGP2PC_HZ=60):

| Copies | Where | Presses | Before | After |
|---|---|---|---|---|
| 2 | LAN | together | 0 of 2 in one race (both cabinet 1) | 3 of 3 |
| 4 | LAN | together | 0 of 3 (cabinets 1, 1, 2, 2) | 10 of 10 |
| 4 | one PC | together | 4 of 5 races (port/tools/vs_cards.py, coins in the same second) | 10 of 10 |
| 3 | LAN | within 0.4 s | | 6 of 6 |
| 4 | LAN | within 1.5 s | | 6 of 6 |
| 3 new, 1 old | LAN | together | | 6 of 6 (the old build took a number first, the new ones the others) |
| 2 new, 2 old | one PC | together | | 4 of 4 |

With two old builds on a LAN (2 new, 2 old) the two old ones still took
the same number as each other (the new ones kept clear of it): the old
build's own fault, which only updating it cures.

The first runs pressed start after the coins; a coin at the title starts
the game by itself, so those were coins a few milliseconds apart. The tool
now puts the coin in inside the simultaneous moment; LAN, 4 copies, 6 of 6
again.

What a slow copy sees (one copy without graphics, one with graphics on the
processor, started together): the entry screen of a network game stays
open until somebody presses start, then closes 3 s later. A copy that puts
its coin in within those 3 s joins the group and plays with the others. One
that comes after the entry closed sees its own entry screen, "現在の参加者
1人", "しばらくお待ちください", "他の参加者を待っています" and the START
hint, with the timer held at 10; nothing says that the others are already
in a game, and START then goes on alone (Grand Prix). This is the arcade
program's entry: the group is made when the entry closes, and a cabinet
that comes later plays alone; the port's on-demand link only adds that the
late copy cannot see the others' game before its own coin (the arcade
program's invitation in the attract loop, "Known gap" above).

### A second network game in the same run (2026-12-22)

Seen on Windows with two copies on one PC (main `eb334df9`): two network
games one after the other were fine, at the third coin both copies reached
the entry screen but only one of them connected; the other's log showed one
refused connect and then no further try, and that copy stayed "in the entry
screen" for five minutes whatever was pressed. Reproduced on Linux with the
no-graphics build (`port/tools/versus_repeat.py`): the fault needs a network
game played before in the same process. Whether a given game then fails is a
matter of which socket numbers meet; in the runs below it was the second,
third or fourth game.

Cause: the port switches the link off in the attract loop
(`mkgp2pc_netlink_set_active(0)`), which closes every socket of the board
stand-in while the game's link objects still hold their numbers. The arcade
program never loses its sockets that way, and two things of its own then
carry a dead number into the next game:

- The listener hands its socket to its successor. `PcbComm_Shutdown`
  deletes the listener; while it waits for a connection (state 5) its
  destructor stores the socket number in the backup record
  (`PcbListener.cpp`) and its close fails by design, because the
  socket library refuses a call for a socket with a request still open
  (`acClosesocket` answers -2 while the accept is pending). The next
  listener's constructor takes the number from the record and goes on
  waiting on the same socket. On the cabinet that is how a listening socket
  survives the restart around the test menu. Here the socket no longer
  exists; the new listener's accept fails at once, and it closes "its"
  socket, by a number that the board stand-in has meanwhile given to one of
  the new outgoing connections. After the link is switched off the old
  listener keeps asking with its dead number until 6000 accepts have failed
  (`PcbListener.cpp`); 130 seconds in the attract loop were not enough for
  it to give the number up (run 4 below).
- The socket library (`src/triforce/acsocket.c`) keeps one open request per
  socket number. A request whose owner was deleted (the old listener's
  accept) is never read, so the number stays busy: for the next socket with
  that number every call (`acSetTimeOuts`, `acConnect`) answers -2 without
  reaching the board, the game does not look at those answers, and
  `acPollResponse` then hands it the old request's answer as the answer to
  its connect. Such a connection counts as connected without ever having
  sent a connect; nothing arrives on the other side.

What follows depends on which numbers meet. Seen on Linux: both copies link
after a few more tries; neither does and both play alone; or one direction
only, as on Windows. In that last case the copy whose own connection is the
false one has the other cabinet in its group and loses it, which is the
arcade program's link error: `PCBCheck_ProcessLinks` sets `g_pcbLinkError`,
`FlowDispatcher::MainLoop` leaves its loop for the error screen (`DrawLinkErrorOverlay`)
and waits there for the test button. That is the screen that "did not
close": the scene number stays at 7 because no flow runs any more. It was
left as the arcade program has it.

The first network game after a start cannot run into this (no socket was
ever opened), and a copy that opens its listener later than the other is no
problem by itself: a refused connect is tried again on the next port after 5
ticks, 16 times, and a connection accepted from that cabinet starts the
tries again (`TCPConn::RecycleIfOver`).

Fix, in the place where the port restarts the link objects for a network
game (`PortStartNetwork` in `clFlowTitle_PollEntry.cpp.patch`), between
`PcbComm_Shutdown` and `PCBComm_Init`:

- the socket number in the backup record is thrown away when the board
  stand-in has no socket with that number (`mkgp2pc_netlink_socket_open`);
- for every number without a socket the socket library's open request is
  read and dropped and the number made free again
  (`mkgp2pc_acsock_forget`, `port/patches/src/triforce/acsocket.c.patch`).

In addition `netlink.c` hands socket numbers out in turn instead of lowest
free first, so that a number an object of the game might still hold is not
given to the next socket (during the attract loop the old link objects keep
using their numbers, and the camera makes sockets then).

`MKGP2PC_LINK_MODE=arcade` (link never switched off) does not go through
any of this.

Checked on Linux, no-graphics build, two copies on one machine, games in a
row in the same two processes, coin right after the return to the attract
loop:

| build | run | result |
|---|---|---|
| before | 1 | game 1 linked; game 2: one copy alone, the other in the link error screen |
| before | 2 | games 1 and 2 linked; game 3: both alone; game 4: one alone, the other in the link error screen |
| before | 3 | game 1 linked; game 2 as in run 1 |
| before, 130 s in the attract loop between games | 4 | games 1 and 2 linked; game 3: one alone, the other in the link error screen |
| after | 1 | 10 of 10 linked |
| after, second coin 300 frames after the first | 2 | 7 of 7 linked |
| after, 130 s in the attract loop between games | 3 | 3 of 3 linked |

Not run then: Windows, the rendering executable, three or four copies, two
PCs. Two rendering copies on one Windows PC ran on 2026-12-22 (above);
three or four copies and two PCs are still not run.

## How a race is kept in step

Read from `src/game/clGameBattle.cpp` (`clGameBattle::Update`) and
`PCBCheck.cpp` (`PCBCheck_RecvLinkData`, `PCBComm_SendToAllPeers`).

- One cabinet of a group is the host (`g_isCommHost`; `PCBComm_ConfirmHost*`
  picks the one whose number is the group's role number minus one, in
  practice the lowest PCB ID that joined). There is no rollback and no
  prediction: the host runs the race, the others replay it.
- Every cabinet sends its state message (type 1) each frame; the last 0x28
  bytes are its input sample: three floats (pedals and wheel, quantised),
  buttons, and `queued`, the number of host frames it holds
  (`PCBComm_BuildBroadcastSlot`).
- The host keeps a ring of 64 samples per cabinet, uses the next one each
  frame and jumps to the newest when more than 3 wait. Its own samples go
  through the same ring, two entries ahead. It builds one frame of 0xDC
  bytes: per kart the input and, after its own simulation step, the kart's
  position, a speed value and the roulette result; for the CPU karts
  position and state (0x18 bytes each); rank, laps and the race clock. That
  frame (type 2) goes to every client each frame.
- A client queues host frames (ring of 64) and takes one per frame of its
  own. For each kart it first puts the kart at the host's position, then
  runs the same step with the host's inputs; CPU karts and the race clock
  are copied. With no new frame it runs the last one again. It only stops
  and waits when its ring is empty, and then until two frames have come.
- Flow control: when a client reports `queued` of 2 or more, the host waits
  one retrace before its next step, up to 4 retraces per step. While it
  waits it keeps sending. The port replaces this rule, see "The host's
  waiting rule" below.
- Time limits: 180 polls without data close a connection; a connected
  outgoing link with no incoming one for 180 ticks is reset; the socket
  limits are 80 s. (The port makes the first two last 3 s as well, for a
  copy at full speed: "Full speed in a linked game" below.)

So a client sees its own kart move only after its input has gone to the host
and come back in a frame, and the host's player has no such wait.

### The host's waiting rule in the port (2026-11-12)

Between cabinets on one cable `queued` only grows when a client runs slower
than the host. Over a longer way it also jumps whenever frames arrive
bunched: with jitter, or when a lost datagram is made good by the next one.
The arcade rule then makes the host wait for a backlog that is gone before
the wait is over, the client runs dry, waits for two frames, reports two,
and so on; the first measurement below shows the race at 0.7 to 0.8 of real
time from that alone.

`port/patches/src/game/clGameBattle.cpp.patch` lets the host ask the
port (`mkgp2pc_link_backlog` in `netlink.c`) what a report means. A client
counts as behind only when its `queued` has stayed up without a break: at 2
or more for two seconds, 3 for two thirds of a second, 4 for a quarter, 6
for four frames. Then the host waits one retrace and the counting starts
again. What a client holds in between is its reserve against late frames.
It grows by itself, because a client that runs dry waits until two frames
have come (the arcade program's own rule, unchanged), and it shrinks through
the rule above when it is more than the connection needs. A client that
really is slower still slows the host, a few frames later than on the
cabinet. `MKGP2PC_LINK_PACE=0` gives the arcade rule back.

Since census.md 138 and 144 frames that come in a bunch (a jump of 3 or
more to 6 or more) are worked off with a wait at most every 30 frames, and
a count that climbs step by step to 6 (a PC making 50, 40 or 30 frames a
second) makes the host wait at every ask, up to four retraces a frame. A
client that drives its own kart waits for the host's next frame instead of
playing the newest again, and counts one frame less for this rule
(internet_play.md, "A slower PC, or one that stops").

### Full speed in a linked game (2027-01-01)

Full speed (F10, Tab held, `MKGP2PC_FAST=1`) runs the game's frames as fast
as the machine can. The arcade program counts in frames and expects 60 of
them a second on every cabinet, so a copy at full speed broke three of its
assumptions. All three are fixed; at the usual 60 frames a second nothing
changes, and full speed itself is not capped.

**The link did not come up (fixed numbers with card readers).** The
receive side cuts a connection that brings nothing for 180 polls, and a
linked cabinet whose incoming connection is missing for 180 frames resets
its link ("Time limits" above): 3 s on a cabinet. At full speed that was
under half a second, less than the other cabinet takes to connect back
through its nine ports. With two copies started a few seconds apart (the
card reader's start-up shifts it) each then cut the other's new connection
in turn, out of step, and they never linked: fixed numbers, card readers,
no frame limit, 3 s apart: 0 of 3 linked. Both limits now also have to
last 3 s (`TCPConn_QuietTooLong` in `port/patches/parts/PcbConn.inc`, the
`slot->timeout` test in `PCBCheck.cpp.patch`, the clock
`mkgp2pc_netlink_ms` in `netlink.c`): 3 of 3 at 3 s and at 8 s apart.

**The host ran away from its clients.** A host waits for a client that
holds two or more of its frames one retrace at a time, up to four a frame;
at full speed a retrace takes no time, and the port's rule lets a client
hold several frames for a while (above). A host at full speed ran at two to
six times the pace of a client at 60. Every cabinet drives its own kart
once per frame of its own (below), so that client's kart moved at half the
race's pace or less and never reached the goal. At full speed the host now
waits while a client holds three or more frames, at least 8 ms a wait
(`mkgp2pc_link_backlog`, `mkgp2pc_link_host_wait`; two frames let the
client run dry now and then, 0.92 to 0.97 of the race's pace).

**A client at full speed drove its kart too often.** A client that has no
newer frame plays the host's newest one again, and at full speed it did so
once for every retrace of its own. Each time its own kart moved once more:
it went round the course in 7 s, lapping the host's kart. At full speed a
client now waits for the host's next frame (`mkgp2pc_link_client_wait`,
`clGameBattle.cpp.patch`), one frame later than it would. The control
port's automatic driver also took a retrace without a step for a kart that
stands, and backed away from nothing; it now skips those.

Measured with `link_soak.py --fast WHEN:WHO` (two nogfx copies on one
machine, network versus, automatic driver; `entry`: before the coins,
`race`: 10 s into the race; the control port's `speed full`):

| full speed | race pace (median, worst second) | ranks and laps on both |
|---|---|---|
| neither | 1.00 (1.00) | agree |
| host, from the entry / in the race | 1.00 (0.73) / 1.00 (0.70) | agree |
| client, from the entry / in the race | 1.00 (1.00) / 1.00 (1.00) | agree |
| both, from the entry / in the race | 4.60 (4.08) / 4.54 (1.00) | agree |

Before: host at full speed 2.2 to 5.6 with the client's kart never at the
goal; client at full speed with its kart lapping the host's. The same with
fixed numbers (`--arcade`): host from the entry 1.00, client from the entry
1.00, client in the race 1.00, both with card readers from the entry 4.38;
and with rooms (`--room`): host from the entry 1.00, client from the entry
1.00, both in the race 4.58; ranks and laps agreed in every race. Three and four copies (`--copies 3|4`): host at full speed from the entry 1.00 (3) and 0.97 (4, worst second 0.80), one client at full speed 1.00 and 1.00, all at full speed from the entry 4.00 (3) and 2.28 (4, four copies sharing the machine's four cores); ranks and laps agreed on every copy. Verified
on Linux (nogfx build) only; the graphics build sets the same flag where it
switches its frame limit (`frame_limit` in `video_aurora.c`).

### Measured again with UDP and the port's waiting rule (2026-11-12)

Same set-up as the first measurement below (two copies, no graphics, 60
retraces a second, scripted input, 110 to 150 s a row), but the delay,
jitter and loss now act on single datagrams: jitter lets them overtake each
other and a lost one is really gone. "Stood still" counts the retraces in
which the race clock did not move on that copy.

| one way delay, jitter, loss | race speed, mean (worst second) | input delay, host | input delay, client (mean / worst) | stood still, per second (worst second) |
|---|---|---|---|---|
| 0 ms | 1.00 (1.00) | 17 ms | 81 / 84 ms | 0 |
| 20 ms, 0..10 ms | 1.00 (0.98) | 17 ms | 134 / 151 ms | 0.1 (1) |
| 20 ms, 2 % | 1.00 (0.98) | 16 ms | 136 / 151 ms | not counted |
| 50 ms, 0..20 ms, 5 % | 0.99 (0.87) | 17 ms | 230 / 318 ms | 0.6 (8) |
| 100 ms, 0..30 ms, 10 % | 0.99 (0.75) | 17 ms | 348 / 434 ms | 0.7 (15) |

With UDP alone and the arcade rule (`MKGP2PC_LINK_PACE=0`): steady delays of
0, 20, 30, 50 and 100 ms ran at 0.98 to 1.00, also with both copies started
at the same instant (the 0.72 of the first table is gone); 20 ms with
0..10 ms jitter 0.82, 20 ms with 2 % loss 0.88, 50 ms with 0..20 ms and 5 %
0.71. So the transport removes the stalls behind a lost segment and the
waiting rule removes the slow race.

Three copies with 20 ms, 0..5 ms jitter and 1 % loss: 1.00 on all three,
133 ms input delay on both clients.

What is left after these two is the input delay of a client: about 80 ms
plus twice the way, plus its reserve of frames, while the host's player has
one frame. The next section removes it.

### Every cabinet drives its own kart (2026-11-12)

In the arcade program only the host moves karts on its own account. A
client's pedals and wheel travel to the host, the host steps that kart, and
the client steps its copy when the frame with the same input comes back.
Here every cabinet steps its own kart with the input of the very frame, as
the host has always done for its own, and the kart's position travels the
other way:

- With every input sample a client reports where its kart is after its last
  step. The 18 bytes of the sample between the buttons and `queued` are
  unused on the way to the host (`pad3C` in `PCBCheck.cpp`) and the
  host copies samples whole: +0x10 three floats position, +0x1C the float
  the host sends at +0x1C of a kart's entry, +0x20 a mark (0x5A "can",
  0xA5 "does"), +0x21 a sample counter.
- The host puts its copy of that kart at the reported place before it steps
  it with that sample, once per sample (with no new sample the copy runs on
  by itself). This is what clients have always done with the positions in
  the host's frame. The host's frame carries the kart's position on to the
  other clients as before, so they need not know.
- The host answers in byte +0x23 of the kart's entry in its frame (unused,
  passed through from the sample): 0xA5 "positions are taken". A client
  drives its kart only while it sees that. A host or a client without this
  (`MKGP2PC_LINK_OWNKART=0`) leaves that client's race as it was.
- Buttons still take the long way. The host says which item a kart holds
  (+0x24 of its entry), and an item used before the host knows of it would
  come back for a moment.

Code: `mkgp2pc_link_kart` and `mkgp2pc_link_kart_done` in `netlink.c`,
called from `port/patches/src/game/clGameBattle.cpp.patch`.

Measured as above, with the wheel moved every 0.8 s as well:

| one way delay, jitter, loss | race speed, mean (worst second) | pedals and wheel reach the own kart after, host | client (mean / worst) |
|---|---|---|---|
| 0 ms | 1.00 (0.98) | 17 ms | 1 / 66 ms |
| 50 ms, 0..20 ms, 5 % | 0.99 (0.85) | 16 ms | 2 / 84 ms |

(The 1 to 2 ms are from the retrace at which the probe sees the change to
the step in the same frame; the worst cases are frames in which the client
waited for the host.) How far the host's copy of the client's kart is from
the place reported, just before it is put there: on average under a tenth of
what the kart moves in a frame (0.0 to 0.2 against 1.7 units a frame at
20 ms; 0.05 to 0.7 at 50 ms with jitter and loss), at most a few frames'
worth when samples were skipped.

What this does not solve, and what only play by people can judge:

- Each cabinet sees the other karts where they were one way (plus reserve)
  ago, and itself now. Whether a kart is hit by something moving, or two
  karts touch, is worked out on each cabinet from what it sees, as before,
  but the views now differ by that time. A hit that one cabinet sees and
  another does not shows as a kart that spins on one screen and not on the
  other; the positions stay those its own cabinet reports.
- The host judges order and the finish from what it sees, and it sees its
  own kart now and the others late. The next section evens that out at the
  start; a connection whose delay changes during the race shifts it again.
- A client that has no host frame still stands still for those retraces,
  its own kart included.

### Items seen apart (2027-01-01)

With every cabinet driving its own kart, the cabinets no longer agree on
which items hit which kart. Measured with `link_soak.py` and the control
port's `tally` (the game's own counters, kept by `RankLog.cpp`'s patch for
every kart): the automatic driver with items and hops, no graphics, 60
retraces a second, one machine. Each number is races in which every copy
counted the same items used, hits given, hits taken, shield blocks, hops
and item boxes for every kart; ranks, laps and times agreed in every race.

| copies, link | own kart (default) | `MKGP2PC_LINK_OWNKART=0` (arcade rule) |
|---|---|---|
| 2, no delay | 0 of 3 | 3 of 3 |
| 4, no delay | 0 of 3 | 0 of 3 |
| 2, 50 ms each way, 0..20 ms jitter, 5 % loss | 0 of 3 | 1 of 3 |

How far apart: with the own kart, in 4-copy races, a kart hit 16 to 18
times on three screens was hit 6 times on the screen of the cabinet that
drives it, and the items used differed by up to two for a kart (a use the
game refuses on a screen where the kart is spinning or hopping, see "Items
used apart" below). With the arcade rule
every copy counted the same items used in every race, and one copy counted
one hit more or less than the others (in the 4-copy races one copy per race,
the host in one of them); under loss one race was one hit apart and one apart only in the hops or item boxes (that run did not print which). The input
delay of a client's own pedals and wheel was 5 ms with the own kart and 83
ms (worst 418) with the arcade rule on the bad link.

Why: each cabinet steps all karts and finds an item's hit on its own copy
of every kart. With the arcade rule all copies step the same karts from the
same inputs, and clients put the karts where the host's frame says, a frame
later: the copies rarely disagree. With the own kart a client's kart is
ahead of the host's copy of it (the host puts it where the client said a
sample ago), so an item that reaches the kart on one screen can miss it on
another, and whatever follows a hit (the spin, the stop, a refused item)
then differs too. The positions still come from the kart's own cabinet, so
the race's order, laps and times agree.

Whether the arcade program's cabinets also differ by a hit now and then
could not be checked without cabinets; the rare differences with the arcade
rule are taken to be its own.

### Hits decided by the kart's cabinet (2027-01-01, on by default since 2027-01-02)

On by default since 2027-01-02, when the user chose it; `MKGP2PC_LINK_HITS=arcade`
(any value but `owner`) turns it off. It acts only when every cabinet of the
race has it: a cabinet with it off, or an older build, leaves hits as above
on every screen: an item hits a kart
only on the cabinet that drives it, which says so to the others, and the
others start the same item on their copy of the kart. Code: "Hits decided by
the kart's cabinet" in `netlink.c` (two bytes of the input sample and of
the host's frame, unused in a race), `car.cpp`'s patch
(`clCarObject::ApplyIncomingItem`: after the game's own refusals, cooldown,
damage, guard and the drift's shield, which every cabinet still judges), and
`port/patches/parts/car.inc` (the item started on the copy, made up from
its id and the kart's place, as the game itself does when it turns one item
into another).

Measured as in "Items seen apart", three races each:

| copies, link | hits taken, every copy the same | items used, every copy the same | screens: would have hit, said by the kart's cabinet, of these not hit there, hit there without a touch here |
|---|---|---|---|
| 2, no delay | 3 of 3 | 3 of 3 | 23, 30, 4, 11 |
| 4, no delay | 3 of 3 | 1 of 3 (a kart up to two uses apart) | 183, 162, 82, 61 |
| 2, 50 ms each way, 0..20 ms jitter, 5 % loss | 3 of 3 | 0 of 3 (the client's own kart one or two uses more on its own screen; also without the switch: 1, 1 and 0) | 12, 12, 9, 9 |

The last column is what a player would notice: "not hit there" is an item
that reaches a kart on this screen, where the kart is a little behind, and
does nothing because the kart's own cabinet found no hit (the item is gone
on this screen, the kart drives on); "without a touch here" is a kart that
spins on this screen with no item near it, because on its own cabinet,
where it is a little ahead, an item did reach it. Both are counted once per
second and kart; with four copies a screen sees three karts driven
elsewhere. Still apart: the hits credited to the thrower (`hit_given`,
counted on each screen where the item reached the kart) and the item boxes
a kart driven elsewhere runs through, as without the switch; and the items
used, see the next section.

### Items used apart: the hop (2027-01-01)

On the bad link above a client's own kart used one or two items more on its
own screen than on the host's, with and without `MKGP2PC_LINK_HITS=owner`.
The game lets the item button use an item only while the kart is not
hopping (`ItemSelect::Update`: `car->IsJumping() != 1`) and not damaged
(`clCarObject::UseItem`). A client's pedals act on its own kart at once, and
a hop is pedals (`InputCmd`); its item button goes through the host's frame
as before and acts in the same frame on every cabinet. The host's copy of
that kart hops when the client's pedals reach it, one way later, so in the
frame in which the button acts the kart can be in the air on one screen and
on the road on the other: the use goes through on one and is refused on the
other. The host's own kart has no such gap (its pedals and buttons travel in
the same frame). Measured with the switch on and the automatic driver's hops
off (`autodrive hops off`), same link, three races: items used the same on
both copies in all three (with hops: none of three).

Without more delay this cannot be made to agree: the host would need the
client's pedals of a frame when it steps that frame, which is what the own
kart gave up. Ways out, for naari3 to choose: the client's buttons act on
its kart at once as its pedals do and the kart's cabinet says which item
uses went through (the shape of the hits switch above), or the client's
pedals wait for the host as its buttons do (the arcade rule's delay). The
first is tried in the next section.

### Item uses decided by the kart's cabinet, a trial (2027-01-02)

The first of those ways out, under the same switch
(`MKGP2PC_LINK_HITS`, on by default since 2027-01-02): the cabinet
that drives a kart uses its item with its own newest button, in the frame it
steps, as it does with the pedals; when the use goes through it counts it in
the same two bytes as the hits (three bits of use count; the hit count keeps
three bits and the item id nine), and the other cabinets, instead of the
button, use that kart's item once for each use counted, in the first frame
in which their copy lets it (the kart holds an item and is not hopping or
damaged there), giving up after three seconds of that kart's steps (steps,
not the wall clock, so that a playback of a linked race's journal comes out
the same). A client's own kart, after a use, starts its next roulette only
once the host's frame has shown the kart empty: the host publishes a kart's
slot while its copy of the kart holds an item and 0 once it is used up there
(`clGameBattle::PublishRouletteSlots`), and a kart that used its item first
would otherwise start a roulette from the slot of the item the host's copy
still holds, and get an item the host never gave it. Code:
"Item uses" in `netlink.c`, `ItemSelect.cpp`'s patch (`ItemSelect::Update`)
and `clGameBattle.cpp`'s patch (the client's roulettes). `tally` counts, for
a cabinet's own kart, the uses and the milliseconds from the button to the
use, and, for karts driven elsewhere, the uses said by their cabinet and
never made here (`use_waits`, `use_ms`, `use_dropped`); `link_soak.py`
prints "own item button to use" and "uses said but not made".

Measured as in "Items seen apart", three races each:

| copies, link | switch | items used, every copy the same | hits taken, every copy the same | own item button to use | uses said but not made |
|---|---|---|---|---|---|
| 2, 50 ms each way, 0..20 ms jitter, 5 % loss | off | 1 of 3 (the client's kart one use apart) | 0 of 3 | 116 to 129 ms | - |
| 4, no delay | on | 3 of 3 | 3 of 3 | 0 ms | 0 |
| 2, bad link as above | on | 1 of 3 (the client's kart 1 and 2 uses fewer on the host) | 3 of 3 | 0 ms | 0, 1, 2 |
| 4, bad link as above | on | 1 of 3 (twice two karts, each one use apart on one screen) | 3 of 3 | 0 ms | 0, 6, 6 |
| 4, bad link as above, the roulette waiting for the host's empty kart (below) | on | 4 of 4 | 4 of 4 | 0 ms | 0, 0, 0, 0 |
| 2, bad link as above, the same | on | 3 of 3 | 3 of 3 | 0 ms | 0, 0, 0 |

So the item button of a client's own kart acts at once, as its pedals do
(without the switch it waits for the host's frame, as before). The rows
before the last two came from a first version whose client roulette waited
only until the host's frame carried the uses said, not until the host had
made them: logged on every screen, each use said and never made there was
of a kart with no item on that screen for the whole three seconds (the kart
had started a roulette from the slot of the item the host's copy still
held). Uses the game refuses for a while on one screen (the 30 frames
after a use in which `KartDriver::UseItem` takes no other, a hop there)
come late, about half a second, and are made.

**A fault the trial had, fixed (2027-01-02).** A hit said by the kart's
cabinet was started on the other copies with an item made up on the stack,
its place the kart's very place and its other fields whatever the stack
held. `clCarObject::ApplyImpact` divides by the distance between the item
and the kart, and `ItemStateBlock`'s `Projectile` and `Explosion` normalize
the item's velocity: the kart's velocity, then its place, became NaN on
that copy. Seen once in a race of four on the bad link: the host's copy of
a client's kart went NaN, the host's frames then carried NaN, the clients
left them out as a message no copy sends ("a number out of range") and one
client's race stood still (and the same copy earlier "stood still at 85 s",
then thought a test's doing). The made-up item is now cleared first, as the
game does where it makes up a hit, and comes from 8 units in front of the
kart, moving back against it. Not seen again in 13 races of four copies
and three of three.

**Cabinets with and without the switch.** The switch acts only when every
cabinet of the race has it: each marks its kart's word from the race's
first frame, and a cabinet that sees a kart driven elsewhere without the
mark (switched off, or an older build, which sends 0 there) does as without
the switch for the whole race, and says once in the log: `link:
MKGP2PC_LINK_HITS=owner: cabinet N is without it (switched off or an older
build); hits and item uses are judged on every screen as without the switch
in this race`. Measured with three copies, the second without the switch:
the two others logged it, and all three counted as without the switch (the
own item button to use 58 ms, hits taken apart).

**Also checked with the switch** (Linux, no graphics): `vs_cards.py`, four
copies with a card each, two plain races, one in which a copy is killed,
one more after it came back: every check of the tool held after every race
(wins and losses by the agreed ranks, the races left, the card's own
numbers); the sanitizer build (address and undefined
behaviour), four copies with cards, five races with leaving and sitting
out: nothing but the reports already in [sanitize.md](sanitize.md).

The other two counters were not made to agree this way at first; see the
next section.

### Who threw it, and item boxes (2027-01-02)

Two more things the hits switch left to each screen, both fixed under the
same switch (on by default; every cabinet of the race must have it, an
older build's kart stays as the game does it):

- **Who threw it.** Where an item reaches a kart it can hit
  (`ItemObject::CheckCollision`, `ApplyEffectToTarget`) the game credits the
  thrower: its joy pose, its "hit a rival" voice for a voiced item, and the
  hit in `clRankLog`, which four of versus' titles count (nine hits with
  thrown items, six with kart gear, six with the hammer, ten throws without
  a hit; the title is kept on the card). Each screen did that where the
  item reached its own copy of the kart, so a thrower cheered and was
  credited where the kart then drove on, and not where the kart spun with
  no item near it there (in a race of four on the bad link about 37 such
  touches without a hit and 69 hits without a touch, summed over the
  screens); a player's own title counted the touches on its own screen. Now
  only the cabinet that drives the hit kart credits the thrower, as the game
  does, and says so to the others in the four bytes of its broadcast's info
  the game leaves 0 and never reads (`PcbLinkInfo::pad_08`: a count and the
  newest two: thrower, the category `clRankLog` tells apart, voiced); the
  others leave it out for that kart and do what it said, the pose, the voice
  and the count, when its word comes (one way later, when the kart spins
  there too). The CPU karts' hits are credited by the host, which drives
  them, the same way. Code: "Who threw it" in `netlink.c`, `Item.cpp`'s
  patch, `car.inc` (`mkgp2pc_car_credit`).
- **Item boxes.** Only the host starts a roulette in versus (a client takes
  the host's slot from its frame), and a box starts one where a kart free
  for a roulette breaks it (`clCarObject::Respond`). So a client's kart got
  an item only when the host's copy broke a box while free there. With the
  item uses decided by the kart's cabinet the client's kart is free first
  (it used its item at once, the host's copy a way later): a box broken
  right after a use broke on the client's screen and gave nothing
  (measured on the bad link: 3 and 4 of 17 and 18 boxes in one race on two
  clients' screens, 0 to 1 a race with two copies), and now and then the
  host's copy took a box the kart passed beside on its own screen. Now a
  client counts the boxes its kart broke while free for a roulette and says
  the count in its broadcast's input sample (+0x24, +0x25, unused there: the
  host writes the roulette's result in those bytes of its frame); the host
  starts that kart's roulette for each, in the first step its copy is free
  (it may still be using the item), and no longer for its copy's own boxes.
  The roulette still comes to the client from the host's frame, a round trip
  after the box, as before. `tally` counts `box_ask` (a box asked for the
  kart's roulette, the kart free for one) and `roulette` for every kart, and
  `link_soak.py` prints them per copy.
- **A hit said by the kart's cabinet, stopped here by a shield.** The copy
  started the hit through the game's own refusals, the shields among them
  (`ItemEffectBus::MarkItemStruck`), and a drift's shield that the copy held
  a little earlier or later than the kart did on its own screen stopped it:
  seen by the long soak, a kart hit six times on its own screen and five
  times and once shielded on the three others. The kart's cabinet already
  judged the shields, so the copy's shield flags are cleared before the
  said hit is started.

Measured as in "Items seen apart" (four copies with cards and two copies,
100 ms round trip, 20 ms jitter, 5 % loss, three races each):

| copies | build | hits credited to the thrower, every copy the same | a client's boxes on its own screen, roulettes it got | hits taken, every copy the same | items used, every copy the same |
|---|---|---|---|---|---|
| 4 | before | 0 of 3 | 15 and 15, 17 and 14, 18 and 14 (race 1); 14 and 14, 13 and 13, 13 and 12 (race 2) | 3 of 3 | 3 of 3 |
| 2 | before | 0 of 3 | 15 and 16, 15 and 14, 16 and 16 | 3 of 3 | 3 of 3 |
| 4 | with this | 3 of 3 | the same in all 9 | 3 of 3 | 2 of 3 (one use of one kart not made on the three other screens) |
| 2 | with this | 3 of 3 | the same in all 3 | 3 of 3 | 3 of 3 |

(Also in the runs before: with four copies one race of three had a use
not made on the other screens, as in the last row but one.) Ranks, laps
and times agreed in every race. The item button of the own kart still acts
at once (0 ms), and nothing waits for the new words: they go in messages
that are sent anyway.

Still apart after this, and left so: the boxes each screen's copy of a kart
breaks (the `boxes` counter; where a kart driven elsewhere passes a box on
that screen, not on its own): the box bursts or stays on one screen and not
on another, with no item coming of it either way, since the roulette comes
from the host; making it agree would mean saying each box and the game's
boxes vanishing late on the other screens. And, rarely, a use said by the
kart's cabinet that another screen cannot make: in about one race in three
with four copies on the bad link, one use of one kart, not made on the
three other screens, whose copy of the kart held the item for the whole
three seconds without any of the game's usual refusals (a hop, damage,
sealed items, an auto-run zone). The log says `link: a use of kart N said
by its cabinet was not made here ...` with what held the copy back.

### Laps lost at a course's jumps (2026-12-22)

Found by the automatic driver's test races ([`control.md`](control.md)): on
the versus course with the rainbow road (193 path nodes, 2 laps) the host
sometimes stopped following a client's kart on the path. Its ranking kept
the kart at one node (160, 163, 44 or 59, the nodes around the course's two
jumps) while the kart drove on, so that kart's laps were no longer counted.
A client takes its laps from the host (`PathManager::UpdateAll`:
`CommBroadcast_GetKartLap`), so its cabinet never saw its own goal and the
race ended with the host's goal or with TIME.

How the arcade program follows a kart over a jump (the places where the
game carries the karts from one part of a course to another):

- `clCarObject::ProcessWarp` (`car.cpp`), part of every
  kart's step: when the kart is inside a jump's zone
  (`WarpDashMgr::FindWarpZone`) it is put at the zone's exit and
  `KartDriver::ToggleLapSegment(kart, -1)` turns a number of the kart over
  (0, 1, 0, ...; `KartDriver` +0x24C): the part of the course it is on.
- `PathManager::UpdateAll` looks for a kart's path node only among the few
  nodes around its last one (`PathCursor::FindBestAhead`, two back to four
  ahead), which cannot follow a jump. Instead, when a kart's number has
  changed, it sets the node outright: on this course 59 behind the first
  jump, 163 behind the second.

So the ranking depends on each kart's step going through each zone exactly
once. On the cabinet's host that holds: it steps every kart itself, once a
frame. (On a cabinet's client it need not hold either: a client steps a
kart from the place in the host's frame, runs the last frame again when no
new one has come and skips frames when it is behind, so a frame inside a
zone can be stepped twice or never. There it only costs the client's own
idea of the other karts' nodes, because laps and ranks come from the host.
Seen once here in 11 races, a client's copy of the host's kart left at node
59; not changed.)

In the port the host no longer steps a client's kart on its own account:
it puts the kart where the client says and then steps it ("Every cabinet
drives its own kart"). The client's kart is carried in the client's step,
so the place after the jump simply arrives. Three things can happen on the
host, by how the samples fall:

- the sample before the jump is the last one in front of the zone and the
  host's step from there enters the zone: turned once, as it should be;
- that sample is skipped or late (the host takes the newest sample when
  several wait, and its copy only runs on by itself for a frame or two):
  the place behind the jump arrives without the copy having been in the
  zone. Not turned: the node stays in front of the jump (node 160 or 44);
- the host's copy, which is a step ahead of the reported places, enters the
  zone, and the next sample puts it back in front of it: turned twice, the
  node is set to the *other* jump's exit (163 at the first jump, 59 at the
  second).

This is the port's doing, not the arcade program's. The fix, also in the
port: the client reports the number with every sample (one more unused
byte, +0x23: 0xB0 + the number), and after each step of a kart that is put
where its client says the host sets its copy's number to the reported one
(`mkgp2pc_link_kart_part` in `netlink.c`, called from
`clGameBattle.cpp.patch`). The ranking then sees the number change exactly
when the client's kart has jumped, however the samples fell. A client of an
older build does not say the number and the host leaves its own count as it
was; `MKGP2PC_LINK_OWNKART=0` (the arcade way) is not touched.

Measured on cloud Linux, no-graphics executable, two linked copies on one
machine, both with `autodrive on`, two pairs racing at a time (the
no-graphics executable does not wait for the retrace, so the copies run
several times faster than a cabinet and samples bunch more than they would
at 60 frames a second; the earlier report had 3 of 12, one of them with the
rendering executable at about 22 frames a second):

| build | races | host lost a client's kart |
|---|---|---|
| before | 11 | 6 (at nodes 160, 163 and 44, twice each) |
| with the fix | 16 | 0 |

Not run on Windows, not run with the rendering executable, and not with
three or four cabinets.

### The start (2026-11-12)

The host releases the countdown on all cabinets with one signal. It sees it
at once, a client one way later, and where the client's kart is reaches the
host another way later. With every cabinet driving its own kart, the host's
kart would leave a round trip before a client's on the host, where order
and finish are judged (measured at 50 ms one way: 166 ms, ten frames).

So every cabinet holds its countdown a little longer after the signal
(`mkgp2pc_link_start_due` in `netlink.c`, called from the same patch): all
of them one second, in which they find out who drives its own kart; then the
host by the longest trip of all clients, and a client by what its own trip
is shorter than that. A trip is the round trip the connections measure plus
50 ms for the frames in which the signal and a sample wait their turn
(measured: 150 to 167 ms at a round trip of 109 ms, 100 ms at about 50).
The host tells each client its time in the two unused bytes at +0x26 of the
kart's entry in its frame. At most 500 ms. `MKGP2PC_LINK_START=0`: nobody
holds anything.

Measured on the host (`MKGP2PC_TRACE_LINK=1` logs when each kart first
leaves its place; full throttle on all copies from before the countdown):

| network | host held | client held | on the host, the karts leave |
|---|---|---|---|
| 50 ms one way, `MKGP2PC_LINK_START=0` | 0 | 0 | client 166 ms after the host |
| 20 ms, 0..5 ms jitter | 99 ms | 0 | in the same frame |
| 50 ms | 157 ms | 0 | 15 ms apart (one frame) |
| 100 ms, 0..20 ms jitter, 3 % loss | 269 ms | 0 | in the same frame |
| three copies: one client 10 ms from the host, one 45 ms (mean) | 147 ms | 70 ms and 0 | within one frame (both clients' the frame before the host's) |

On a client's screen its own kart leaves about a round trip before the
host's: every screen shows its own kart now and the others earlier. The
host's view is the one the ranks come from.

### Measured with delay added, TCP and the arcade waiting rule (2026-11-11)

Two copies of the no-graphics build on one Linux machine, both at 60
retraces a second (`MKGP2PC_HZ=60`), the same scripted input on both (coin,
button presses, pedal changed every 1.5 s), versus race on the first course,
about 40 to 110 s of race per row. Delay, jitter and loss were added inside
the port to every send of both copies (`MKGP2PC_LINK_DELAY` and so on, see
below); the transport stays TCP on the loopback. `MKGP2PC_LINK_PROBE=1`
printed, once a second, how much the race clock advanced and how long a
change of the local input took to appear in the frame the race runs from.

| one way delay | race speed (1.00 = real time) | input delay, host | input delay, client (mean / worst) |
|---|---|---|---|
| 0 ms, copies started together | 0.72 | 20 ms | 82 / 101 ms |
| 0 ms, second copy 8 ms later | 0.98 | 17 ms | 83 / 117 ms |
| 1 ms | 1.00 | 17 ms | 74 / 99 ms |
| 5 ms | 1.00 | 18 ms | 91 / 134 ms |
| 10 ms | 1.00 | 17 ms | 100 / 131 ms |
| 20 ms | 1.00 | 17 ms | 117 / 133 ms |
| 30 ms | 0.98 | 17 ms | 148 / 200 ms |
| 50 ms | 0.70 | 22 ms | 184 / 234 ms |
| 100 ms | 0.75 | 20 ms | 287 / 317 ms |
| 20 ms + 0..10 ms jitter | 0.78 | 20 ms | 135 / 184 ms |
| 20 ms, 2 % of sends 200 ms late (a lost segment) | 0.72, worst second 0.43 | 21 ms | 199 / 467 ms |

What it shows:

- The host's player always has about one frame of input delay; a client
  has about 80 ms with no network delay at all, plus twice the one way
  delay.
- Up to about 30 ms one way with a steady delay the race runs at full
  speed. From 50 ms, or with 10 ms of jitter, or with losses, the whole
  race slows to 0.7 to 0.8 of real time for everybody: the client's
  `queued` report reaches the host late, the host waits on reports of a
  backlog that is already gone, and the two keep swinging.
- The same swing shows without any delay when the two copies' frames fall
  on the same instant (first row): it depends on the phase between the two
  machines' frames.
- Nothing is rolled back; what a client sees is its kart being put where
  the host says, every frame.

Limits of this measurement: emulated delay in the port (1 ms resolution),
one machine, no graphics, one course, scripted input, the race clock as the
measure of speed. How the arcade board itself behaves at these delays is
not known from it.

Options of the port for such measurements:

| variable | meaning |
|---|---|
| `MKGP2PC_LINK_DELAY=<ms>` | every datagram leaves that much later (2026-11-11: every send) |
| `MKGP2PC_LINK_JITTER=<ms>` | plus a random 0..ms each, so they may overtake one another (2026-11-11: order kept) |
| `MKGP2PC_LINK_LOSS=<percent>` | that share of the datagrams is not sent (2026-11-11: that share of the sends waited 200 ms or twice the delay, and everything behind it) |
| `MKGP2PC_LINK_PROBE=1` | the once-a-second line described above, since 2026-11-12 with the retraces in which the race clock stood still |
| `MKGP2PC_HZ=60` | no-graphics build only: real time instead of fast-forward; the delayed sends are released every millisecond there, once a frame in the rendering build |

## When a cabinet leaves (2027-01-02)

What happens now, as on the cabinets: when one cabinet of a linked play goes
away (closed, crashed, its network gone, or stopped for more than 3 s), every
other one loses it in `PCBCheck_ProcessLinks` (no answer for 180 frames, or
the connection cut), sets `g_pcbLinkError`, and `FlowDispatcher::MainLoop`
leaves the race for the link error screen. The arcade program waits there
for the operator's TEST button; the port also goes on from there when "to the
title" is chosen in its menu (Esc). Nothing of the race is written to the
cards. A copy that is paused (P) or has its menu open (Esc) stands still,
and the others stand with it, waiting for its frames; each of them cuts the
link after about 180 of its own frames without an answer (3 s at 60 frames a
second) and shows that screen. In the cloud, where the graphics build drew
about 20 frames a second, the host paused for 10 s held (the others were cut
only just not) and paused for 90 s was cut.

Three trials change this, each by itself and off by default (the third,
`MKGP2PC_LINK_STAY=1`, the others racing on when a client leaves, is
described in its own section below):

| Switch | What it does | Checked |
| --- | --- | --- |
| `MKGP2PC_LINK_ERROR_TITLE=<seconds>` | the link error screen goes to the title by itself after so many seconds (60 of the game's frames a second; 1 to 3599), the same way as "to the title" in the menu. The log says `nav: the link error screen has been up for N s: to the title` | see below |
| `MKGP2PC_LINK_NOSTOP=1` | in a linked play (the screens after the entry, the race, the results) P does nothing (`pause: not in a linked play` in the log) and the menu opens over the running game: it is drawn on the game's frames, the kart gets no input while it is open (keys and controller work the menu), the game and the link go on. Elsewhere both work as before. The control port's and the script's `pause` still stop the game (tests use them to stand a copy still); the script's `pausekey` is the P key with this rule | see below |

With the second switch a player who opens the menu in a race leaves the kart
without input: outside 150cc the game's own rule for a kart without pedals for 4 s
(`g_vsIdleAutoSteer`, clGameBattle.cpp) then gives it the accelerator, as on
the cabinet when a player lets go. That rule runs on every screen by the
screen's own clock, so the kart gets the accelerator at a slightly different
moment on each: in the tests below its goal time came 1 to 2 s apart between
the two copies (ranks and laps agreed; without a menu the times are 0.01 s
apart). A player who lets go of the pedals for 4 s in a linked race should
see the same without the switch (not measured).

Checked (Linux cloud, `link_soak.py`): the first switch with 2 copies and 4
copies on a bad link (rtt 100 ms, jitter 20, loss 5 %), 3 races each, the
host dropping and a client dropping (`--between drop --drop-who host|client
--error-title`): every time the others got the link error screen and were
at the title by themselves 9-10 s after it, and the copy that was ended
joined the next race. The second switch with the graphics build, 2 copies
(`--menu 30`): the host's menu for 10 s in two races and a client's for 40 s
in two, every race ended agreed; the window showed the menu over the
running race. Without it, the host paused 10 s held and 90 s was cut (see
above). Under Wine `windows_check.py --build` passed with both in the build
(switches off).

### The rest keep racing when a client leaves (a trial)

`MKGP2PC_LINK_STAY=1` (off by default): when a client leaves a linked play
(closed, crashed, its network gone), the others go on without it instead of
all showing the link error screen. When the host leaves, the others still
get the link error screen, as without the switch (see below for why).

Every remaining cabinet decides by itself, with the same rule, when its own
link to the one that left is cut (`PCBCheck_ProcessLinks`, the port's
`mkgp2pc_link_leave` in netlink.c):

- **In the entry** (the first one, or the one for the next linked race,
  while the cabinets of the play are not settled): the cabinet leaves the
  entry, as one that never pressed would; the others play without it.
- **After the entry** (the selection screens, the race, the results):
  its place stays. Its link is shut (`PCBCheck_PortGone`, parts/PCBCheck.inc)
  and its slot keeps what it last said (its role and choices), so its kart is
  in the race and counted as before. The host drives it with the game's
  driver for karts past the goal (`AutoDrive_CalcInput`, clGameBattle.cpp's
  patch) and puts that input in its frames; the others take it from there.
  Nobody waits for it any more: the host's wait for the peers' scenes
  (`PCBComm_PeersReady`), the race's pace (the host's waiting rule), and
  `MKGP2PC_LINK_HITS=owner` (its hits and item uses are judged on every
  screen as without that switch, netlink.c `gone_forget`).
- It cannot come back into that play: a connection from it is refused
  (`PCBComm_Accept`). It is in the next play once all are back at the title
  (the link starts again there and forgets who left).

**Every cabinet of the play must have the switch.** Each cabinet says
which of the port's linked-play switches it has in a settings datagram
("MKGP2PCS", after every version datagram: `MKGP2PC_LINK_STAY`,
`MKGP2PC_LINK_HITS=owner`, `MKGP2PC_LINK_NOSTOP`), and logs
`link: cabinet N has other switches: ...` when they differ from its own.
When a cabinet leaves, one with the switch goes on only if every cabinet of
the play (its role, the one that left included) said it has the switch;
otherwise it shows the link error as the ones without it do
(`link: cabinet N left; cabinet M does not have MKGP2PC_LINK_STAY: the link
error, as without it`). So a play where the switch differs ends the same
way on every screen. Builds before this one say nothing, which counts as
not having it. The other switches need no such rule:
`MKGP2PC_LINK_HITS=owner` already works only when every cabinet of the race
marks its frames (else the arcade rule everywhere), and
`MKGP2PC_LINK_NOSTOP` and `MKGP2PC_LINK_ERROR_TITLE` change only the
cabinet that has them (a cabinet without `NOSTOP` that pauses stops the
others as before).

The log says `link: cabinet N left the entry (MKGP2PC_LINK_STAY) ...`,
`link: cabinet N left the play ...` or `link: the host, cabinet N, left ...:
the link error`.

**Cards.** The player who left gets nothing written (that copy is gone). On
the others' cards the rule of the trial is that the one who left has lost:
its kart is not counted in the place that goes on the card, so a player it
beat still wins (`link: on the card place 2 counts as 1 ...`). A versus race
counts a win for the first place and a loss for everyone else
(`clRankLog::HandleRaceResult`, RankLog.cpp). The rule is one function,
`mkgp2pc_link_card_place` in netlink.c; another (the kart counts as it
finished, or a race someone left does not count at all) is a change there.
Which one is fair is for the players to decide. The places on the screens
are the game's own (the gone kart among them).

**Why not the host.** Taking over from a host that left is not made; the
estimate is in "When the host leaves: what it would take" below.

Checked (Linux cloud, no-graphics build, `port/tools/stay_check.py`):
each place a client left, with 3 copies on a good link and 4 copies on a
bad one (rtt 100 ms, jitter 20, loss 5 %, a card in each): in the entry
(3 and 4 copies), on the character screen (3, 4), as the race was loading
(3), in the race (3 twice, 4 three times), on the results screen (3, 4),
and in the entry of the next linked race, with all going on (3) and with
one of them not (3, 4). Every time no other copy showed the link error
screen, the race ended on every other copy with the same ranks and laps for
every kart, the others were at the title by themselves, and then all
(the one that left started again) raced together. A leave in an entry left
a race of one kart fewer; after it the kart drove on. That kart finished
last every time, though it left in the lead: the game's driver for karts
past the goal steers towards a point a few nodes ahead and gives only 0.9 of
the accelerator, less in bends (`AutoDrive_CalcInput`, CalcSoundDirection.cpp),
and uses no items. With one copy driving only from 115 s on (`--late`), the
kart of the one who left finished ahead of it, and its card counted place
4 as 3. Without the switch a leave is the link error as before (the switch
only changes `PCBCheck_ProcessLinks` when it is on).

All four linked-play switches together (2027-01-02, main with PR 386 and
390; `MKGP2PC_LINK_HITS=owner`, `MKGP2PC_LINK_STAY=1`,
`MKGP2PC_LINK_NOSTOP=1`, `MKGP2PC_LINK_ERROR_TITLE=10`, bad link, a card
in each): 4 copies and 2 copies, a client leaving at every place above (with
2 copies the host then races alone): every time no link error, the same
ranks and laps, the same items used and hits taken for every kart on every
other copy, all at the title by themselves, and all racing together after.
The host leaving (`link_soak.py --between drop --drop-who host
--error-title`, 4 copies twice, 2 copies twice): the link error on every
other copy, at the title by themselves 9-10 s later. Switches differing
(4 copies, bad link): one copy without `MKGP2PC_LINK_STAY`, a client
leaving in the race: the link error on all others alike (the rule above);
one copy without `MKGP2PC_LINK_HITS=owner` and one without `NOSTOP`: the
race went on after a client left, ranks and laps agreed, hits taken apart
(the arcade rule, as expected while one cabinet lacks the switch).

    python3 port/tools/stay_check.py --iso ISO --copies 3 --where all
    python3 port/tools/stay_check.py --iso ISO --copies 4 --where all --rtt 100 --jitter 20 --loss 5 --card

### When the host leaves: what it would take (not made)

An estimate from the code as decompiled, for a later decision (2027-01-02).
With `MKGP2PC_LINK_STAY=1` a host that leaves still gives every other
cabinet the link error screen (`mkgp2pc_link_leave`).

What the host does that no other cabinet does (`g_isCommHost` is read 48
times, in clGame.cpp, clGameBattle.cpp, clGameSingle.cpp,
clGameTimeAttack.cpp, clCSScenePlayDemo.cpp, PathManager.cpp,
ItemSelect.cpp, clEnemyItemDegu.cpp, clEnemyThinkBox.cpp and PCBCheck.cpp):

- it makes the race's frames: every kart's input and place, the CPU karts'
  places (`RingBuffer_GetCpuSlot`), the race's phases (`g_vsSyncPhase`, the
  countdown) and the clock;
- it counts the laps for everyone (`CommBroadcast_SetKartLap`,
  PathManager.cpp) and the ranks come from its copy;
- it runs the CPU karts' thinking and items (clEnemyThinkBox.cpp,
  clEnemyItemDegu.cpp) and starts every item roulette (ItemSelect.cpp);
- in the scenes around the race it decides when all go on
  (`PCBComm_PeersReady`, `IsSyncReached` reads its snapshot);
- the port adds: it puts the clients' karts where they say (own kart), its
  waiting rule sets the pace (`mkgp2pc_link_backlog`), and with
  `MKGP2PC_LINK_HITS=owner` its frames carry the hits and uses.

What the work would be:

1. **Choose the new host** the same way on every remaining cabinet: the
   lowest cabinet number left (the game's own rule for the group's role,
   `2 + lowest slot`), with the role of every remaining cabinet changed to
   match, in the same frame on all. About a day.
2. **The last frame all have.** Clients keep the host's frames they got;
   they differ by the frames in flight when it left (up to the pace's
   allowance, several frames on a bad link). The new host has to start from
   the newest frame every remaining cabinet has, and the others must drop
   any newer one they used. The port's frames have no number the game
   reads back, so this needs a frame count in the port's own data, and a
   step back for cabinets that ran ahead. Two to three days; this is where
   karts would jump.
3. **Host-only state on the new host.** The CPU karts' thinking, the
   roulettes running, the lap counts and the phase timers were so far only
   copied to it (or not kept at all: a client does not run the CPU karts'
   thinking). It would have to rebuild them from the last frame: the CPU
   karts from their places, the roulettes from the slots, the laps from the
   frame. One to two days, and the riskiest part: a CPU kart that thinks
   differently from then on, or an item roulette that gives another item,
   is a difference that a short test does not show.
4. **The link.** Clients connect to the new host and it accepts them (the
   game's connections run from each cabinet to each other one, so they are
   there already; what changes is who sends frames and who waits).
   The port's waits (pace, own kart, hits) change sides. About a day.
5. **Tests**: every place a host can leave (the same as for a client), 3
   and 4 cabinets, bad links, a host that comes back. Two days.

In all about a week and a half, with the risk in 2 and 3: karts jumping
back when the new host starts, and CPU karts and items that are no longer
the same as they would have been. A simpler halfway house: when the host
leaves in the entry or the selection screens (no race yet), let the others
start again from the entry without it; that needs only step 1 and is about
a day.

## Found on the way

- Course selection crashed both linked copies: the course voted for is read
  through a 16-bit view of two bytes (`flow_course.cpp`), which gave 32
  instead of 0..17 here. Upstream request 47 (`PCB_CHOICE_TRACK`,
  mkgp2-decomp 00de9ef).
- The start of a versus race never came: the string pool of
  `clGameBattle.cpp` was written as words, so `VSMode_Init` asked for the
  file "guyj_umeratsad.t" (`jyugemu_start.dat`) for ever. Upstream request
  48 (`TEXT_WORD`, mkgp2-decomp 81e7e44).
- `acConnect` was a stub in the PC build: `src/triforce/acsocket.c`
  switches to C++ with a pragma, the PC build compiles such a unit as C++
  from its first line, and `include/dolphin/card.h` had a parameter called
  `new`. The unit was listed as "NOT BUILT" and the generated stub returned
  0, so every connect "succeeded" without a command reaching the board.
  Upstream request 46 (parameter renamed, mkgp2-decomp 225c9b5).
- A crash in the board library's send thread (2026-11-12, seen once at
  boot on a busy Linux machine with `MKGP2PC_LINK=0`; NULL in
  `Net_SendChannelImpl`). amsys hands every request packet to a send thread through
  a message queue. That thread has priority 8 against the main thread's 16,
  so on the console the packet is out before `OSSendMessage` returns. The
  port's threads have no priorities (`port/nogfx/os_thread.c`): the main
  thread goes on, waits for the answer by counting 0x01000000 turns of an
  empty loop (0.47 s measured here), gives up, frees the channel, and the
  send thread then finds a channel without a device. With 0.4 s of sleep
  put in front of the send thread's work the crash comes every time, at the
  same instruction. Two port patches: `port/patches/src/triforce/amsys.c.patch` leaves
  the send hook out, so amnet sends in the calling thread (its own path for
  "no hook", and the console's order of events);
  `port/patches/src/triforce/amnet.c.patch` yields the processor on each turn of the
  wait, which makes the wait about 7 s and lets the receiving thread run.
  Checked on Linux only: no-link boot, and two linked copies behave as
  before (same connections and traffic).

### Black pictures while a cabinet waited (2027-01-02)

`clGameBattle::Update` waits with `VIWaitForRetrace` of its own: the host
while another cabinet has two or more frames queued, a client until the
host's frame is there. By then the frame is drawn and not yet copied to the
display buffer (the order is draw, update, copy). The console shows the last
buffer once more; the port ended the picture at every retrace, so it showed
an empty one and lost the drawing: a black picture for one retrace on the
machine that waited, at normal speed too. With one slow copy of two on a
machine the host went black 20 times in 12 s; at full speed the picture was
black for a fifth of the race and more, since a frame whose drawing had been
dropped was turned into a shown one at such a wait. Now a retrace without a
display copy keeps the picture and the frame (`frame_held`,
`port/gfx/video_aurora.c`). Races alone never wait there and never showed it.

## How it was checked (Linux, no-graphics build)

    MKGP2_ISO=... MKGP2PC_PCB_ID=1 MKGP2PC_TRACE_LINK=1 build/pc-census/mkgp2-nogfx   # in one folder
    MKGP2_ISO=... MKGP2PC_PCB_ID=2 MKGP2PC_TRACE_LINK=1 build/pc-census/mkgp2-nogfx   # in another

Both log "cabinet N is at 127.0.0.1", the walk down the ports, "connect:
connected" and "accept ... from cabinet N", then byte counts that grow on
both sides. With a debugger, the link slots (`g_pcbLinkSlots`,
0xA3C bytes each, the first bytes are the other cabinet's state message)
hold the other copy's state in both processes, and follow it when a scripted
coin and button presses move one copy through its menus.
