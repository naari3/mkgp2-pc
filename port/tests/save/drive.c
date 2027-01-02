/* The backup memory (baseboard.c) and the card unit (card_reader.c) without
 * the game, driven the way the game drives them. port/tools/save_check.py
 * builds and runs this.
 *
 *   drive backup-put V      every byte of the memory becomes V, saved
 *   drive backup-get        prints "backup V" (or "backup mixed")
 *   drive backup-loop       puts 1, 2, 3 ... until it is killed
 *   drive card-put V        the card is put in, written with V, given back
 *   drive card-get          prints "card V", "card mixed" or "card none"
 *   drive card-new V        a new card from the dispenser, written, given back
 *   drive card-loop         puts 1, 2, 3 ... until it is killed
 *   drive card-hold V       card-put, but after "held" waits for a line on
 *                           stdin with the card in the unit, then writes
 * A write the unit reports as failed prints "card error". */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mkgp2pc/save_file.h>
#include <mkgp2pc/triforce.h>


int AmExi_WriteBlock(int32_t chan, uint32_t dev, uint16_t addr, void* buf, uint32_t len, int sync);
int AmExi_ReadBlock(int32_t chan, uint32_t dev, uint16_t addr, void* buf, uint32_t len, int sync);

/* of the game and of the parts not linked here */
void CameraAvailable_Set__FUc(unsigned char on) { (void)on; }
int mkgp2pc_camera_enabled(void) { return 1; }
int mkgp2pc_mediaboard_irq(void) { return 0; }

enum { MEMORY = 0x10000, TRACK = 69 };
static uint8_t s_memory[MEMORY];

static void show(const char* what, const uint8_t* p, int n) {
  for (int i = 1; i < n; i++) {
    if (p[i] != p[0]) {
      printf("%s mixed\n", what);
      return;
    }
  }
  printf("%s %d\n", what, p[0]);
}

static void backup_put(int v) {
  memset(s_memory, v, MEMORY);
  AmExi_WriteBlock(0, 2, 0, s_memory, 0x8000, 1);
  AmExi_WriteBlock(0, 2, 0x8000, s_memory, 0x8000, 1);
}

/* One command to the unit; its answer's data in `out`. The error character. */
static int unit(int cmd, const uint8_t* data, int n, uint8_t* out) {
  uint8_t f[300], r[600];
  int len = 6 + n, sum = 0;
  f[0] = 2, f[1] = (uint8_t)len, f[2] = (uint8_t)cmd, f[3] = f[4] = f[5] = 0;
  memcpy(&f[6], data, (size_t)n);
  f[6 + n] = 3;
  for (int i = 1; i <= len; i++) {
    sum ^= f[i];
  }
  f[7 + n] = (uint8_t)sum;
  mkgp2pc_card_serial_write(f, len + 2);
  f[0] = 5;
  mkgp2pc_card_serial_write(f, 1);
  int got = mkgp2pc_card_serial_read(r, sizeof(r)); /* 06, then the answer */
  /* A job still running (the third status character '3', as after a card
   * write) is asked about again, as the game does. */
  for (int k = 0; k < 10 && got >= 7 && r[6] == '3'; k++) {
    mkgp2pc_card_serial_write(f, 1);
    got = 1 + mkgp2pc_card_serial_read(&r[1], sizeof(r) - 1);
  }
  if (out != NULL) {
    memset(out, 0, TRACK);
    if (got >= 9 + TRACK) {
      memcpy(out, &r[7], TRACK);
    }
  }
  if (cmd == 0x33) {
    return got >= 9 + TRACK ? '0' : 'n';
  }
  return got >= 7 ? r[5] : 'n';
}

static int card_write(int v) {
  uint8_t d[3 + TRACK];
  memcpy(d, "000", 3);
  memset(&d[3], v, TRACK);
  int e = unit(0x53, d, sizeof(d), NULL);
  if (e != '0') {
    printf("card error\n");
  }
  return e == '0';
}

static void card_eject(void) {
  unit(0x80, NULL, 0, NULL);
  for (int i = 0; i < 4; i++) {
    unit(0x20, NULL, 0, NULL);
  }
}

int main(int argc, char** argv) {
  const char* what = argc > 1 ? argv[1] : "";
  int v = argc > 2 ? atoi(argv[2]) : 0;
  uint8_t track[TRACK];
  setvbuf(stdout, NULL, _IONBF, 0);
  setvbuf(stderr, NULL, _IONBF, 0);
  if (strcmp(what, "backup-put") == 0) {
    backup_put(v);
    mkgp2pc_baseboard_flush();
  } else if (strcmp(what, "backup-get") == 0) {
    AmExi_ReadBlock(0, 2, 0, s_memory, MEMORY, 1);
    show("backup", s_memory, MEMORY);
  } else if (strcmp(what, "backup-loop") == 0) {
    for (v = 1;; v = v % 250 + 1) {
      backup_put(v);
      mkgp2pc_baseboard_flush();
    }
  } else if (strcmp(what, "card-get") == 0 || strcmp(what, "card-put") == 0 || strcmp(what, "card-hold") == 0 ||
             strcmp(what, "card-loop") == 0) {
    mkgp2pc_card_insert();
    if (unit(0x33, NULL, 0, track) != '0') {
      printf("card none\n");
    } else if (strcmp(what, "card-get") == 0) {
      show("card", track, TRACK);
    } else if (strcmp(what, "card-loop") == 0) {
      for (v = 1;; v = v % 250 + 1) {
        card_write(v);
      }
    } else {
      if (strcmp(what, "card-hold") == 0) {
        printf("held\n");
        getchar();
      }
      card_write(v);
    }
    card_eject();
  } else if (strcmp(what, "card-new") == 0) {
    if (unit(0xB0, NULL, 0, NULL) != '0') {
      printf("card error\n");
    } else {
      card_write(v);
    }
    card_eject();
  } else {
    return 2;
  }
  const char* problem = mkgp2pc_save_problem();
  if (problem != NULL) {
    printf("problem %.12s\n", problem);
  }
  return 0;
}
