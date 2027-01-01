/*
 * Scripted input for the bring-up executable, so that it can be driven past
 * the attract screens without a window.
 *
 *   MKGP2PC_SCRIPT="4500 coin; 5000 an1=ffff; 5100 an1=0; 6000 sw=00,80,00; period 2000"
 *
 * Each entry is "<retrace> <command>"; "period N" repeats the whole script
 * every N retraces. MKGP2PC_SCRIPT_FILE=<path> reads the entries from a file
 * instead, one per line (the input.txt of a dump, port/gfx/video_aurora.c),
 * of any length. Commands:
 *   coin          one coin in slot 1
 *   an<ch>=<hex>  analog channel (0 steering, 1 accelerator, 2 brake), 16 bits
 *   sw=<hex>,...  JVS switch bytes: system, player 1 (two bytes), player 2
 *   op=<hex>      baseboard operator switches (0x80 service, 0x40 test, 0x01 DIP)
 *   card          the card file is put into the card unit's slot
 *   back          one selection screen back (port/platform/nav/nav.c)
 *   flow=<n>,<e>  go to top-level flow n, the menu flow beginning at entry e
 *                 (numbers in port/platform/include/mkgp2pc/nav.h)
 *   pause, step, dump   the P, O and F9 keys of the rendering executable
 *   menu          the port's menu opens or closes (rendering executable)
 *   quit          ends the program (exit code 0)
 *   ctl:<command> a command of the control port (docs/port/control.md), '_'
 *                 for a blank: ctl:press_item_4, ctl:autodrive_on
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void mkgp2pc_jvs_set_switches(const uint8_t* bytes, int count);
void mkgp2pc_jvs_set_analog(int channel, uint16_t value);
void mkgp2pc_jvs_add_coin(int slot);
void mkgp2pc_baseboard_set_operator_switches(uint8_t pressed);
void mkgp2pc_card_insert(void);
void mkgp2pc_nav_request_back(void);
void mkgp2pc_control_script(const char* cmd); /* port/platform/debug/control.c */
void mkgp2pc_nav_request_flow(int flow, int entry);

/* Set by the rendering executable: commands that are not inputs. */
int (*mkgp2pc_script_extra)(const char* cmd);
/* Set by the rendering executable: told every input the script applies. */
void (*mkgp2pc_script_record)(uint32_t at, const char* cmd);
static uint32_t s_now;

typedef struct {
  uint32_t at;
  char cmd[40];
} Entry;

static Entry s_fixed[512];
static Entry* s_entries = s_fixed;
static int s_count = -1;
static int s_next; /* file scripts are in time order: next entry to run */
static int s_fromFile;
static uint32_t s_period;

static void parse_file(const char* path) {
  FILE* f = fopen(path, "r");
  int cap = 0;
  char line[128];
  s_entries = NULL;
  if (f == NULL) {
    fprintf(stderr, "input script: cannot open %s\n", path);
    return;
  }
  while (fgets(line, sizeof(line), f) != NULL) {
    unsigned at;
    char cmd[40];
    if (sscanf(line, " %u %39s", &at, cmd) != 2) {
      continue;
    }
    if (s_count == cap) {
      cap = cap ? cap * 2 : 4096;
      s_entries = (Entry*)realloc(s_entries, (size_t)cap * sizeof(Entry));
      if (s_entries == NULL) {
        s_count = 0;
        break;
      }
    }
    s_entries[s_count].at = at;
    strcpy(s_entries[s_count++].cmd, cmd);
  }
  fclose(f);
  /* By retrace, in the file's order within one (a recording with lines
   * of another file after it, a "dump" at the end): the tick runs the
   * entries in this order and stops at the first one still ahead. Nearly
   * in order already, so an insertion sort. */
  for (int i = 1; i < s_count; i++) {
    Entry e = s_entries[i];
    int j = i;
    while (j > 0 && s_entries[j - 1].at > e.at) {
      s_entries[j] = s_entries[j - 1];
      j--;
    }
    s_entries[j] = e;
  }
  s_fromFile = 1;
  fprintf(stderr, "input script: %d entries from %s\n", s_count, path);
}

static void parse(void) {
  const char* e = getenv("MKGP2PC_SCRIPT");
  const char* file = getenv("MKGP2PC_SCRIPT_FILE");
  s_count = 0;
  if (file != NULL && *file != 0) {
    parse_file(file);
    return;
  }
  while (e && *e && s_count < 512) {
    char item[64];
    size_t n = strcspn(e, ";");
    snprintf(item, sizeof(item), "%.*s", (int)(n < 63 ? n : 63), e);
    e += n + (e[n] == ';');
    unsigned at;
    char cmd[40];
    if (sscanf(item, " period %u", &at) == 1) {
      s_period = at;
    } else if (sscanf(item, " %u %39s", &at, cmd) == 2) {
      s_entries[s_count].at = at;
      strcpy(s_entries[s_count++].cmd, cmd);
    }
  }
}

/* 1: the command was known */
static int run(const char* cmd) {
  unsigned a, b;
  int flow, entry;
  if (strcmp(cmd, "coin") == 0) {
    mkgp2pc_jvs_add_coin(0);
  } else if (strcmp(cmd, "card") == 0) {
    mkgp2pc_card_insert();
  } else if (strcmp(cmd, "back") == 0) {
    mkgp2pc_nav_request_back();
  } else if (sscanf(cmd, "flow=%d,%d", &flow, &entry) == 2) {
    mkgp2pc_nav_request_flow(flow, entry);
  } else if (sscanf(cmd, "an%u=%x", &a, &b) == 2) {
    mkgp2pc_jvs_set_analog((int)a, (uint16_t)b);
  } else if (sscanf(cmd, "op=%x", &a) == 1) {
    mkgp2pc_baseboard_set_operator_switches((uint8_t)a);
  } else if (strncmp(cmd, "sw=", 3) == 0) {
    uint8_t bytes[5] = {0};
    int n = 0;
    for (const char* p = cmd + 3; n < 5 && *p;) {
      bytes[n++] = (uint8_t)strtoul(p, (char**)&p, 16);
      p += *p == ',';
    }
    mkgp2pc_jvs_set_switches(bytes, 5);
  } else if (mkgp2pc_script_extra != NULL && mkgp2pc_script_extra(cmd)) {
    return 1;
  } else if (strncmp(cmd, "ctl:", 4) == 0) {
    mkgp2pc_control_script(cmd + 4);
    return 1;
  } else if (strcmp(cmd, "quit") == 0) {
    fprintf(stderr, "input script: quit at retrace %u\n", (unsigned)s_now);
    fflush(NULL);
    exit(0);
  } else {
    fprintf(stderr, "nogfx: unknown script command '%s'\n", cmd);
    return 0;
  }
  if (mkgp2pc_script_record != NULL) {
    mkgp2pc_script_record(s_now, cmd);
  }
  return 1;
}

/* One command from outside the script (a key, the port's menu), for the
 * development control port), for the frame `at`: applied now and recorded
 * like the script's own. */
int mkgp2pc_script_try(const char* cmd, uint32_t at) {
  uint32_t now = s_now;
  int known;
  s_now = at;
  known = run(cmd);
  s_now = now;
  return known;
}
void mkgp2pc_script_run(const char* cmd, uint32_t at) { mkgp2pc_script_try(cmd, at); }

void mkgp2pc_script_tick(uint32_t retrace) {
  if (s_count < 0) {
    parse();
  }
  if (s_count == 0) {
    return;
  }
  s_now = retrace;
  if (s_fromFile) {
    while (s_next < s_count && s_entries[s_next].at <= retrace) {
      run(s_entries[s_next++].cmd);
    }
    return;
  }
  uint32_t t = s_period ? retrace % s_period : retrace;
  for (int i = 0; i < s_count; i++) {
    if (s_entries[i].at == t) {
      run(s_entries[i].cmd);
    }
  }
}
