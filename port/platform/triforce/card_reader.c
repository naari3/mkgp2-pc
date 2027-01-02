/* Magnetic card unit ("CARD R/W": reader/writer, printer and dispenser in
 * one box) on the baseboard's serial port 1.
 *
 * Stand-in written from the game's side of the protocol
 * (src/game/Sci2Card.cpp and Sci2CardRW.cpp; summary in
 * upstream's docs/wip/notes/card/card_feasibility.md). The unit is a Sanwa
 * CRP-1231LR-10NAB; that model name and the meaning of the command numbers
 * are public facts (the YACardEmu project lists them). No code was taken
 * from anywhere.
 *
 *   game   02 LEN CMD 00 00 00 data.. 03 BCC     LEN = 6 + data, BCC = XOR of LEN..03
 *   unit   06                                    (ACK)
 *   game   05                                    (ENQ, may be repeated)
 *   unit   02 LEN CMD R P S data.. 03 BCC
 *
 * R: where the card is ('0' none, '1' magnetic head, '2' print head,
 * '3' just dispensed, '4' ejected and not yet taken). P: error ('0' none,
 * '2' write error). S: job ('0' none, '2' unknown command, '4' waiting for
 * a card).
 *
 * The card is one file of 69 bytes (track 1; a longer file keeps its other
 * bytes), by default card.bin in the current directory, MKGP2PC_CARD_FILE
 * names another. A write replaces the file as a whole (save_file.h): the old
 * card is there until the new one is. Every job finishes at once, so the unit never answers
 * "running". The printed face of the card is not kept.
 *
 * Inserting: mkgp2pc_card_insert() (the I key, or "card" in an input
 * script) holds the card at the slot; the unit takes it in the next time
 * the game asks for a read, as the real one does. A new card comes from the
 * dispenser when the game asks for one; the first write then creates the
 * file, and a file already there is kept as card.bin.bak<n>.
 *
 * Faults, for tests of the game's error paths (the control port's
 * `cardfault`, docs/port/control.md): mkgp2pc_card_fault() makes the unit
 * fail the next jobs of one command (or of any): it does not do them and
 * answers with other status characters, or leaves their frames
 * unanswered (no ACK, so the game sends them again and at last gives up),
 * as a broken or empty unit would. MKGP2PC_CARD_FAULT="<cmd hex|any>
 * <status|mute> <times>" sets one from the start (for the power-on check).
 *
 * MKGP2PC_CARD=0 switches the unit off: the game is started with the DIP
 * switch that skips its card, printer and camera checks, as before this
 * file existed. MKGP2PC_TRACE_CARD=1 logs every command.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mkgp2pc/camera.h>
#include <mkgp2pc/save_file.h>
#include <mkgp2pc/triforce.h>

void CameraAvailable_Set__FUc(unsigned char enable); /* src/game/BootDispatcher.cpp */

enum { kTrack = 69, kFileMax = 3 * kTrack };

static uint8_t s_tx[300]; /* frame being received from the game */
static int s_txLen;
static uint8_t s_rx[600]; /* bytes waiting for the game */
static int s_rxLen;

static uint8_t s_lastCmd;
static uint8_t s_pos = '0', s_err = '0', s_job = '0';
static int s_cameraOff;
static int s_atSlot;      /* the player holds a card at the slot */
static int s_fresh;       /* the card in the unit came from the dispenser */
static int s_ejectPolls;  /* answers left before an ejected card counts as taken */
static uint8_t s_card[kFileMax];
static int s_cardLen;

/* mkgp2pc_card_fault: for the next s_faultTimes replies to s_faultCmd
 * (-1: any), these status characters ('-' keeps the real one), or no ACK
 * at all */
static int s_faultCmd = -1, s_faultTimes, s_faultMute;
static int s_faultNow; /* the reply to the command just received carries the fault */
static int s_busyReplies; /* a "busy" fault (status --3): replies still saying the job runs */
static char s_faultStatus[3] = {'-', '-', '-'};

/* The file of the card at the slot or in the unit. A card is one object, so
 * its file belongs to one copy of the game as long as that has the card
 * (save_file.h); a second copy started from the same folder uses card.bin.2,
 * .3 and .4 meanwhile. */
static char s_path[1024];
static SaveLock s_lock;

static void path_leave(void) {
  mkgp2pc_save_wait(); /* the card's write, before another copy may take the file */
  mkgp2pc_save_unlock(&s_lock);
}

/* 0: all four are in use. */
static int path_choose(void) {
  const char* base = getenv("MKGP2PC_CARD_FILE");
  if (base == NULL || *base == 0) {
    base = "card.bin";
  }
  path_leave();
  for (int k = 1; k <= 4; k++) {
    snprintf(s_path, sizeof(s_path), k == 1 ? "%s" : "%s.%d", base, k);
    /* (no lock can be made: a folder nothing can be written to; the card can
     * still be read) */
    if (mkgp2pc_save_lock(s_path, &s_lock) != SAVE_LOCK_IN_USE) {
      return 1;
    }
    fprintf(stderr, "card: another copy of the game has %s\n", s_path);
  }
  return 0;
}

int mkgp2pc_card_enabled(void) {
  const char* e = getenv("MKGP2PC_CARD");
  return e == NULL || strcmp(e, "0") != 0;
}

static int present(void) { return s_pos == '1' || s_pos == '2' || s_pos == '3'; }

static uint8_t s_startCard[kFileMax];
static int s_startLen;
static int file_load(void) {
  uint8_t data[kFileMax + 1];
  mkgp2pc_save_wait();
  int n = mkgp2pc_save_read(s_path, data, sizeof(data));
  if (n < 0) {
    fprintf(stderr, "card: %s cannot be read\n", s_path);
    return 0;
  }
  if (n < kTrack || n > kFileMax) {
    fprintf(stderr, "card: %s is not a card (%s than %d bytes), not used\n", s_path, n < kTrack ? "shorter" : "longer",
            n < kTrack ? kTrack : kFileMax);
    return 0;
  }
  memcpy(s_card, data, (size_t)n);
  s_cardLen = n;
  if (s_startLen == 0) { /* the first card this run read: for dumps */
    memcpy(s_startCard, data, (size_t)n);
    s_startLen = n;
  }
  return 1;
}

/* The card as this run first read it, for a dump folder (card_start.bin):
 * a playback of the recorded inputs that inserts the card needs the card as
 * it was then, not as the game later wrote it. 0: no card was read. */
int mkgp2pc_card_save_start(const char* path) {
  if (s_startLen == 0) {
    return 0;
  }
  FILE* f = fopen(path, "wb");
  if (f == NULL) {
    return 0;
  }
  const int ok = fwrite(s_startCard, 1, (size_t)s_startLen, f) == (size_t)s_startLen;
  return fclose(f) == 0 && ok;
}

enum { kWriteBusy = 1 };
static char s_keptAs[1100];
static int s_writing; /* a write left to the thread, not answered yet */
static int s_writeOk;
/* On the thread of mkgp2pc_save_write_later; the game's thread waits for it
 * before it reads or writes the card file again, and before it answers the
 * write (reply). */
static void file_saved(int ok) {
  s_writeOk = ok;
  if (!ok) {
    fprintf(stderr, "card: cannot write %s (%s); it is as it was\n", s_path, mkgp2pc_save_reason(s_path));
    mkgp2pc_save_set_problem(SAVE_CARD, 1);
    return;
  }
  if (s_keptAs[0] != 0) {
    fprintf(stderr, "card: the card already there was kept as %s\n", s_keptAs);
  }
  s_fresh = 0;
  mkgp2pc_save_set_problem(SAVE_CARD, 0);
  fprintf(stderr, "card: written to %s\n", s_path);
}

static void file_save(void) {
  char bak[1100];
  uint8_t byte;
  int kept = 0;
  mkgp2pc_save_wait(); /* the last write, s_fresh */
  if (s_fresh && mkgp2pc_save_read(s_path, &byte, 1) != SAVE_MISSING) {
    for (int i = 1; i < 1000 && !kept; i++) {
      snprintf(bak, sizeof(bak), "%s.bak%d", s_path, i);
      kept = mkgp2pc_save_read(bak, &byte, 1) == SAVE_MISSING;
    }
    if (!kept) {
      fprintf(stderr, "card: no free name to keep %s under\n", s_path);
      s_err = '2';
      mkgp2pc_save_set_problem(SAVE_CARD, 1);
      return;
    }
  }
  /* The file goes to the disk on a thread of its own: the game's thread
   * waited for that (fsync) on each write. As a real unit does while it
   * writes, the next answer says the job still runs (the game asks again
   * some 160 ms later, as after the "busy" fault); the one after waits for
   * the thread if it is not done yet and gives the same answer as before
   * (an error when another program holds the file, for one). Always one,
   * whatever the disk takes, so that a playback takes the recorded turns. */
  snprintf(s_keptAs, sizeof(s_keptAs), "%s", kept ? bak : "");
  if (!mkgp2pc_save_write_later(s_path, s_card, s_cardLen, kept ? bak : NULL, file_saved)) {
    fprintf(stderr, "card: cannot write %s (%s); it is as it was\n", s_path, mkgp2pc_save_reason(s_path));
    s_err = '2';
    mkgp2pc_save_set_problem(SAVE_CARD, 1);
    return;
  }
  s_writing = 1;
  s_busyReplies = kWriteBusy;
}

static void write_answered(void) {
  if (s_writing) {
    s_writing = 0;
    mkgp2pc_save_wait();
    if (!s_writeOk) {
      s_err = '2';
    }
  }
}

int mkgp2pc_card_fault(int cmd, const char* status, int times) {
  s_faultCmd = cmd;
  s_faultTimes = times;
  s_faultMute = status == NULL;
  for (int k = 0; k < 3; k++) {
    s_faultStatus[k] = status != NULL && status[k] != 0 ? status[k] : '-';
    if (status != NULL && status[k] == 0) {
      break;
    }
  }
  return s_faultTimes;
}

int mkgp2pc_card_fault_left(void) { return s_faultTimes; }

void mkgp2pc_card_insert(void) {
  if (present()) {
    fprintf(stderr, "card: there is a card in the unit already\n");
    return;
  }
  if (s_atSlot || !path_choose()) {
    return;
  }
  uint8_t byte;
  if (mkgp2pc_save_read(s_path, &byte, 1) == SAVE_MISSING) {
    fprintf(stderr, "card: no card file %s (the game makes one when a new card is bought)\n", s_path);
    path_leave();
    return;
  }
  s_atSlot = 1;
  fprintf(stderr, "card: %s held at the slot\n", s_path);
}

/* A read job takes the card at the slot in. */
static void take_in(void) {
  if (!present() && s_atSlot && s_pos == '0') {
    s_atSlot = 0;
    if (file_load()) {
      s_pos = '1';
      s_fresh = 0;
      fprintf(stderr, "card: taken in\n");
    } else {
      path_leave();
    }
  }
}

/* A play left through the port's menu: nobody is there any more to send the
 * eject and wait for it. A new card that was never written is gone with it. */
void mkgp2pc_card_give_back(void) {
  if (s_pos == '0') {
    return;
  }
  s_pos = '0';
  if (!s_atSlot) {
    path_leave();
  }
  fprintf(stderr, "card: given back%s\n", s_fresh ? " (new, never written)" : "");
}

static void write_answered(void);
static void reply(void) {
  uint8_t data[kTrack];
  int n = 0;
  if (s_busyReplies == 0) {
    write_answered();
  }
  if (s_job == '4') {
    take_in();
    if (present()) {
      s_job = '0';
    }
  }
  if (s_lastCmd == 0x33 && present()) {
    memcpy(data, s_card, kTrack);
    n = kTrack;
  }
  if (s_rxLen + n + 8 > (int)sizeof(s_rx)) {
    return;
  }
  uint8_t* p = &s_rx[s_rxLen];
  p[0] = 0x02;
  p[1] = (uint8_t)(6 + n);
  p[2] = s_lastCmd;
  p[3] = s_pos;
  p[4] = s_err;
  p[5] = s_job;
  if (s_busyReplies > 0) {
    p[5] = '3';
    s_busyReplies--;
  } else if (s_faultNow) {
    for (int k = 0; k < 3; k++) {
      if (s_faultStatus[k] != '-') {
        p[3 + k] = (uint8_t)s_faultStatus[k];
      }
    }
  }
  memcpy(&p[6], data, (size_t)n);
  p[6 + n] = 0x03;
  uint8_t sum = 0;
  for (int i = 1; i <= 6 + n; i++) {
    sum ^= p[i];
  }
  p[7 + n] = sum;
  s_rxLen += n + 8;
  if (s_pos == '4' && --s_ejectPolls <= 0) {
    s_pos = '0';
    if (!s_atSlot) { /* (not held out again already) */
      path_leave();
    }
    fprintf(stderr, "card: ejected card taken out\n");
  }
}

/* Without a picture source there is no camera here: the game's own switch
 * turns it off, as the operator's test button would after the camera
 * check's error screen. Done when the card reader starts (command 0x10,
 * from the power-on checks) or, when those checks leave the reader out
 * (CARD R/W OFF, or a record of the English versions), from BootDispatcher
 * before the checks start (BootDispatcher.cpp.patch). */
static void camera_off_without_source(void) {
  if (!s_cameraOff && !mkgp2pc_camera_enabled()) {
    s_cameraOff = 1;
    CameraAvailable_Set__FUc(0);
  }
}

void mkgp2pc_boot_checks_without_reader(void) {
  camera_off_without_source();
}

static void command(uint8_t cmd, const uint8_t* data, int n) {
  s_lastCmd = cmd;
  write_answered(); /* (a new job without the last one's answer asked) */
  s_err = '0';
  s_job = '0';
  switch (cmd) {
  case 0x10: /* initialise */
    /* The game sends this from its power-on checks, before the camera
     * check. Without a picture source (MKGP2PC_CAMERA,
     * port/platform/camera/camera.c) there is no camera here, and the
     * check would stop with an error screen until the operator presses
     * the test button and the game turns the camera off. Do that last
     * step now, with the game's own switch. */
    camera_off_without_source();
    break;
  case 0x20: /* status */
  case 0x40: /* cancel the job */
  case 0xA0: /* cleaning */
    break;
  case 0x33: /* read; takes a card in when there is none */
    take_in();
    if (present()) {
      s_pos = '1';
    } else {
      s_job = '4';
    }
    break;
  case 0x53: /* write: three option characters, then the track */
    if (!present() || n < 3 + kTrack) {
      s_err = '2';
      break;
    }
    memcpy(s_card, &data[3], kTrack);
    if (s_cardLen < kTrack) {
      s_cardLen = kTrack;
    }
    s_pos = '1';
    file_save();
    break;
  case 0x7A: /* register a font page */
    break;
  case 0x7C: /* print a line */
  case 0x7D: /* erase lines */
    if (present()) {
      s_pos = '2';
    }
    break;
  case 0x80: /* eject */
    if (present()) {
      s_pos = '4';
      s_ejectPolls = 3;
      fprintf(stderr, "card: ejected\n");
    }
    break;
  case 0xB0: /* a new card from the dispenser */
    if (!present()) {
      if (!path_choose()) {
        s_err = '2';
        break;
      }
      s_atSlot = 0;
      memset(s_card, 0, sizeof(s_card));
      s_cardLen = kTrack;
      s_fresh = 1;
      s_pos = '3';
      fprintf(stderr, "card: new card dispensed\n");
    }
    break;
  default:
    fprintf(stderr, "card: unknown command %02x\n", cmd);
    s_job = '2';
    break;
  }
  if (getenv("MKGP2PC_TRACE_CARD") != NULL) {
    fprintf(stderr, "card: cmd %02x len %d -> %c%c%c\n", cmd, n, s_pos, s_err, s_job);
  }
}

void mkgp2pc_card_serial_write(const uint8_t* bytes, int n) {
  static int s_envDone;
  if (!s_envDone) {
    s_envDone = 1;
    const char* e = getenv("MKGP2PC_CARD_FAULT");
    char which[16], status[16];
    int times = 1;
    if (e != NULL && sscanf(e, "%15s %15s %d", which, status, &times) >= 2) {
      mkgp2pc_card_fault(strcmp(which, "any") == 0 ? -1 : (int)strtol(which, NULL, 16),
                         strcmp(status, "mute") == 0 ? NULL : status, times);
    }
  }
  for (int i = 0; i < n; i++) {
    uint8_t b = bytes[i];
    if (s_txLen == 0) {
      if (b == 0x05) {
        reply();
      } else if (b == 0x02) {
        s_tx[s_txLen++] = b;
      }
      continue;
    }
    s_tx[s_txLen++] = b;
    if (s_txLen >= 2 && (s_tx[1] < 6 || s_txLen == s_tx[1] + 2)) {
      int len = s_tx[1];
      uint8_t sum = 0;
      for (int k = 1; k <= len; k++) {
        sum ^= s_tx[k];
      }
      s_txLen = 0;
      if (len < 6 || sum != s_tx[len + 1] || s_rxLen >= (int)sizeof(s_rx)) {
        continue; /* no ACK: the game sends the frame again */
      }
      if (s_faultTimes > 0 && s_faultMute && (s_faultCmd < 0 || s_faultCmd == s_tx[2])) {
        s_faultTimes--;
        continue; /* as if the frame was lost */
      }
      s_rx[s_rxLen++] = 0x06;
      s_faultNow = 0;
      if (s_faultTimes > 0 && (s_faultCmd < 0 || s_faultCmd == s_tx[2]) && memcmp(s_faultStatus, "--3", 3) == 0) {
        /* busy: the job is done, but the unit says it still runs twice */
        s_faultTimes--;
        s_busyReplies = 2;
      } else if (s_faultTimes > 0 && (s_faultCmd < 0 || s_faultCmd == s_tx[2])) {
        /* the unit fails this job: it answers with the fault and does
         * nothing (no card read, written, printed or dispensed) */
        s_faultTimes--;
        s_faultNow = 1;
        s_lastCmd = s_tx[2];
        write_answered();
        s_err = '0';
        s_job = '0';
        continue;
      }
      command(s_tx[2], &s_tx[6], len - 6);
    }
  }
}

int mkgp2pc_card_serial_read(uint8_t* out, int max) {
  int n = s_rxLen < max ? s_rxLen : max;
  memcpy(out, s_rx, (size_t)n);
  memmove(s_rx, &s_rx[n], (size_t)(s_rxLen - n));
  s_rxLen -= n;
  return n;
}
