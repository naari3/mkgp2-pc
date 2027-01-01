#ifndef MKGP2PC_SAVE_FILE_H
#define MKGP2PC_SAVE_FILE_H

/* The files the player's progress is in: the card (card_reader.c) and the
 * backup memory (baseboard.c); mkgp2-pc.ini (port_settings.cpp) is written
 * the same way. docs/port/backup_memory.md, "What can go
 * wrong". */
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The bytes of `path` in buf: how many (at most `max`), or one of these.
 * SAVE_UNREADABLE: it is there, or may be, but cannot be read. Such a file
 * must not be taken for a missing one and written over. */
enum { SAVE_MISSING = -1, SAVE_UNREADABLE = -2 };
int mkgp2pc_save_read(const char* path, uint8_t* buf, int max);

/* Puts `n` bytes under `path` so that whatever happens in between (the
 * program killed, the disk full, the power gone) `path` is the whole old
 * file or the whole new one. 1 done; 0 not, and the old file is untouched. A
 * file marked read-only is left alone (0). `keep` (NULL: none): the old file
 * is not replaced but renamed to that. */
int mkgp2pc_save_write(const char* path, const uint8_t* data, int n, const char* keep);
/* Why the last mkgp2pc_save_write of `path` failed, in words for the log
 * (read-only file, full disk, or the system's reason). */
const char* mkgp2pc_save_reason(const char* path);

/* <path>.lock, for one running copy of the game at a time. The system gives
 * it back when the process ends, however it ends. */
typedef intptr_t SaveLock; /* 0: none */
enum { SAVE_LOCK_FAILED = 0, SAVE_LOCK_TAKEN = 1, SAVE_LOCK_IN_USE = 2 };
int mkgp2pc_save_lock(const char* path, SaveLock* lock);
void mkgp2pc_save_unlock(SaveLock* lock);

/* What cannot be saved now, for the window's title. NULL: all is well.
 * SAVE_SETTINGS: mkgp2-pc.ini, written by the menu's settings. */
enum { SAVE_CARD, SAVE_BACKUP, SAVE_SETTINGS };
void mkgp2pc_save_set_problem(int which, int on);
const char* mkgp2pc_save_problem(void);

#ifdef __cplusplus
}
#endif

#endif
