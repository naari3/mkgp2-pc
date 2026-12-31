# Threads: what runs beside the game, what they share, how it is guarded

Went through on 2026-12-31 (main c2bbc9de0 and the changes named below).
Checked in the cloud on Linux, with helgrind and by leaving at bad moments,
and the Windows build under Wine. Not on a real Windows.

The console runs one thread at a time and only changes when a thread waits
or a more important one becomes ready. A PC runs them at the same time on
several cores. Code of the game that is right because its thread has the
higher priority is therefore wrong here; that is the kind of fault to look
for after an upstream sync that touches `src/triforce`.

## The game's own threads

"Interrupts off" (`OSDisableInterrupts`) is one lock for the whole process,
`s_lock` in `port/nogfx/os_thread.c`, which a thread may take again while it
holds it; every sleep and semaphore waits on one condition under it.

| Thread | Shares | Guard |
|---|---|---|
| main thread | everything below | |
| `AmSys_IrqThread` (`src/triforce/amsys.c`): takes the answers of the network and media board | the channels of `g_amNet`, the board's mailboxes (`port/platform/triforce/mediaboard.c`) | `g_amNet.sem`; the mailboxes under the interrupt lock; the answer itself by its `flags`, see below |
| `AmSys_SendThread` | nothing | does not work here: the port's patch lets the main thread send by itself |
| alarms (`os_thread.c`, every 1 ms) | what the handler of the alarm touches | runs under the interrupt lock, as on the console |

## The port's threads

| Thread | Work | Shares | Guard |
|---|---|---|---|
| disc read-ahead, `warm_main` in `port/nogfx/dvd_min.c` | reads the image once so that it is in the system's cache | counters for the log | a file handle of its own |
| backup memory, `save_thread` in `port/platform/triforce/baseboard.c` | writes `backup_ram.bin` when it changed (looks every 30 ms) | the memory of the board | `s_storeLock` for the memory, `s_fileLock` for the file; written beside the old file, then renamed; written out at the end and before a restart |
| camera, `capture_thread` | pictures of the webcam | the last picture | a lock; the main thread only asks it to stop and never waits for it |
| meeting distant players, `meet_thread` in `netmeet.c` | rendezvous server, STUN | its state | a lock |
| sound, SDL's callback | MusyX, the streams of `clStream` | the sound library and the streams | the interrupt lock (the callback works under it); the main thread does not hold it when it starts or stops the device |
| stall watch in `port/gfx/video_aurora.c` | writes the stacks when a frame takes too long | frame number and time (atomic), the reports | one report at a time, see below |
| crash report in `port/gfx/diag.c` (Windows) | writes the report of the thread that died | the reports | see below |
| window picture, `shot_thread` (Windows) | asks the driver for the picture of the window | its request | a block of its own that the last user frees; a time limit |

Written by the main thread, not by one of their own: the card, the linked
play (`netlink.c`, `netrelay.c`, `linkflow.c`; from `VIWaitForRetrace`),
`input.txt`. `sources.txt` of the high-resolution textures is made by another
process (`mkgp2-hires --index-only`), under a temporary name, then renamed.

## Aurora's threads

| Thread | Work | Guard |
|---|---|---|
| graphics commands, `lib/gx/fifo.cpp` | reads the commands the game writes, and the vertices and pictures they point to, while the game goes on: as the console's graphics processor does | `sPublished` / `sProcessed` (atomic). The game waits (`GXDrawDone`, `GXSetDrawDone`) before it changes what is still read, on the console too |
| render worker | hands finished frames to Dawn | a queue; the pictures it reads belong to a frame's slot |
| shaders, `pipeline_worker` | compiles | `g_pipelineMutex` |
| shader list, `pipeline_cache_writer` | writes `pipeline_cache.db` | a queue; SQLite's journal, so that an end in between leaves a whole file |
| replacement textures, 1 to 4 | read the high-resolution files | `s_jobMutex`, `s_registryMutex`; what is switched off (F8) or not wanted any more is thrown away by its number |
| Dawn's and the driver's | | theirs |

**The draw-done callback of the game (`HSD_VIGXDrawDoneCB`) runs on the
commands' thread**, not under the interrupt lock. It only clears a flag that
the main thread waits for.

## The end

`quit_now` (`port/gfx/video_aurora.c`) writes the backup memory and the open
files out, then ends the process without a word to the other threads
(`_exit`, `TerminateProcess`). Nothing is taken down while a thread still
uses it. Aurora's own shutdown is never called. The build without graphics
ends with `exit(0)`, which does run destructors beside living threads; it is
for tests only.

A restart (test button, the test menu's EXIT) replaces the process on Linux
and starts a new one on Windows (`port/platform/runtime/reset.c`), after
writing the backup memory; no thread of the old one lives on.

## Found and repaired on 2026-12-31

| Fault | What could happen |
|---|---|
| An answer of the network board was copied (32 bytes, its `flags` in the middle) while the main thread looked at `flags`: on the console the network thread cannot be interrupted there (`Net_HandleIrqImpl`, patch of `amnet.c`) | a linked game takes an answer that is half the one before. Now the body is copied first and `flags` stored last (release), and read with acquire |
| Mailboxes of the board read without the lock with which they are written | the same, one step earlier |
| Windows: a read of the disc was "go there" and "read" on one handle | a second reader in between leaves the first with the wrong piece of the disc. Now one call (`ReadFile` with the place) |
| Reports: the stall watch, F9 and a dying thread shared the lists of `diag.c`; a second thread that died ended the process while the first wrote its report | no report, or one that breaks off, exactly in the crashes that are hard to repeat. With four threads that die at once the old build left no complete report in 4 of 4 runs, the new one a complete report in 4 of 4 (Linux) |
| `OSInitSemaphore`, the end of a thread, the counter of the sound played | written without the lock; no effect known |

## Checking

**Helgrind** (valgrind's watcher of threads) is the tool that has a 32-bit
version; ThreadSanitizer has none.

```sh
python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --link --valgrind
python3 port/tools/esc_versus.py --iso "$ISO" --exe port/tools/threadcheck.sh --work build/hg   # one of two leaves
python3 port/tools/threadcheck_report.py $(find build/hg -name 'hg.*.txt')

port/tools/threadcheck_gfx.sh build        # after port/docker/build-linux32.sh
python3 port/tools/sync_smoke.py --iso "$ISO" --exe port/tools/threadcheck_gfx.sh --work build/hg2 solo
```

The build with graphics runs with `MKGP2PC_BACKEND=null`: Dawn accepts
everything and draws nothing. All threads of the table work, and the driver
does not cost time. A race is reached after about 20 minutes, and a
frame of it takes seconds: enough for the start, the menus, the loading and
the first frames of a race, not for a race. Without helgrind the same setting runs the game at
several hundred frames a second, good for repeating something often.

**Leaving at a bad moment**

```sh
python3 port/tools/quit_check.py --iso "$ISO" --hires <folder of mkgp2-hires>     # the program ends
MKGP2PC_BACKEND=null python3 port/tools/esc_repeat.py --iso "$ISO" --exe build/pc-gfx/cmake/mkgp2-gfx   # Esc, other races
python3 port/tools/esc_versus.py --iso "$ISO"                                    # a linked copy leaves
port/tests/diag/crash_together.sh build/pc-gfx/cmake/mkgp2-gfx "$ISO"            # four threads die at once
```

Results of 2026-12-31, with the changes above:

| Check | Linux | Windows build under Wine |
|---|---|---|
| helgrind, no graphics: one of two linked copies leaves, at the selection and in the race | nothing left to explain | - |
| helgrind, graphics and sound, nothing drawn: solo from the start into a race; the same with high-resolution textures, up to the selection | nothing left to explain | - |
| `quit_check.py`, high-resolution textures on | 100 of 100, and 26 of 26 with restarts among them | 30 of 30, restarts among them |
| `esc_repeat.py`, nothing drawn, stall reports being written | 50 of 50 | 10 of 10 |
| `esc_versus.py` | 4 moments, passed | 4 moments, passed |
| `crash_together.sh` | complete every time | not made for Windows |

"Nothing drawn" also means: no driver at work. Real pictures on a real
Windows driver are open (next_pc_build.md, item 20).

## What helgrind reports without cause

`threadcheck_report.py` leaves these out (`--all` shows them):

- `std::atomic` and `__atomic_*`: helgrind does not know them. What one
  thread writes before a release and another reads after the acquire is
  reported as well, for example every graphics command.
- "race" inside a mutex itself (`sBufferMutex`, `s_fileLock` ...): the C
  library's lock is partly inlined.
- a condition that is signalled without the mutex ("dubious").
- the driver (`libvulkan_lvp`, LLVM) and Dawn.
- the network library's debug log (a ring that nothing reads) and the
  numbers `hitch_log` prints.

Anything else is a finding.

## Limits

- A loader of replacement textures that gets no more memory ends the process
  (Aurora; an exception in a function that must not throw). Not a race, but
  it dies on another thread. The reserve that makes this unlikely:
  [soak.md](soak.md).
- Direct3D 12 and a real driver have threads of their own that no check here
  has seen.
