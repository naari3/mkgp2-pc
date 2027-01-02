/*
 * Frame hand-shake with Aurora for the rendering executable (replaces
 * port/nogfx/video_min.c). The game's loop ends every frame in
 * VIWaitForRetrace; that is where the frame is presented, window events
 * are read and the next frame begins.
 */
#include <aurora/aurora.h>
#include <aurora/event.h>
#include <aurora/gfx.h>
#include <SDL3/SDL.h>
#include <dolphin/gx.h>
#include <dolphin/vi.h>
#include <math.h>

#include "port_settings.h"
#include "mkgp2pc/control.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <string.h>

int OSDisableInterrupts(void);
int OSRestoreInterrupts(int);
void mkgp2pc_mediaboard_tick(void); /* port/platform/triforce/mediaboard.c */
#include <mkgp2pc/nav.h>
#include <mkgp2pc/save_file.h>
#include <mkgp2pc/secret_env.h>
#include <mkgp2pc/usage.h>

/* port/platform/triforce/baseboard.c: the backup memory and its file */
void mkgp2pc_baseboard_flush(void);
int mkgp2pc_baseboard_save_start(const char* path);
const char* mkgp2pc_baseboard_file(void);
void mkgp2pc_script_tick(uint32_t retrace); /* port/nogfx/input_script.c */

void mkgp2pc_jvs_set_switches(const uint8_t* bytes, int count);
void mkgp2pc_jvs_set_analog(int channel, uint16_t value);
uint16_t mkgp2pc_jvs_steer_raw(float position); /* port/platform/triforce/jvs_controls.c */
uint16_t mkgp2pc_jvs_pedal_raw(int brake, float position);
/* input_pad.c: a game controller or wheel, with positions between the ends */
void mkgp2pc_pad_init(const char* const* names, int count, void (*fire)(int action, bool down));
void mkgp2pc_pad_start(void);
void mkgp2pc_pad_event(const SDL_Event* e);
void mkgp2pc_pad_poll(void);
bool mkgp2pc_pad_axes(float* steer, float* accel, float* brake);
int mkgp2pc_pad_script(const char* cmd);
void mkgp2pc_jvs_add_coin(int slot);
void mkgp2pc_baseboard_set_operator_switches(uint8_t pressed);
void mkgp2pc_card_insert(void);
int mkgp2pc_card_enabled(void);

typedef void (*RetraceCallback)(uint32_t retraceCount);

/*
 * Keyboard as the cabinet's controls (the window has to have the focus):
 *   left / right   steering wheel (turns and returns gradually)
 *   up or Z        accelerator pedal
 *   down or X      brake pedal
 *   space, enter   item button (also "decide" in the menus)
 *   left shift     cancel button ("Mario button")
 *   5 or C         coin
 *   I              put the card (card.bin) into the card unit
 *   F1 / F2        test / service button of the cabinet
 *   P              pause / resume
 *   O              while paused: advance one frame
 *   F9             dump (see "Dumps" below); works paused or running
 *   Esc            the port's menu (port_menu.cpp); the game stands still
 *   Backspace      one selection screen back (port/platform/nav/nav.c)
 *   F8             high-resolution 2D textures on / off (docs/port/hires_textures.md)
 * These are the defaults; MKGP2PC_KEYS changes them (see key_event).
 * Once a key has been used the keyboard owns the inputs; until then a
 * script (MKGP2PC_SCRIPT) may drive them.
 * A game controller or wheel gives the wheel and the pedals every position
 * in between and has buttons for the same actions (input_pad.c,
 * MKGP2PC_PAD); keys and controller work side by side.
 */
static bool s_keyLeft, s_keyRight, s_keyAccel, s_keyBrake, s_keyItem, s_keyTest, s_keyService;
/* buttons the cabinet does not have: the developers' scenes read them (docs/port/debug.md) */
static bool s_keyDevUp, s_keyDevDown, s_keyDevStart, s_keyDevSub;
static bool s_keyCancel;
static bool s_keyboardUsed;
static int s_wheel; /* the keys' wheel, -KEY_LOCK .. KEY_LOCK */
/* what the game takes as full lock (SetSteeringCalibration__12clInputJAMMAFi) */
#define KEY_LOCK 0x5000

/*
 * Dumps. F9 writes a folder dumps/<n>_f<retrace>/ under the current
 * directory (MKGP2PC_DUMP_DIR names another place):
 *   frame.png   the frame buffer of the next frame drawn (one frame after
 *               the key when paused: the game is stepped once for it)
 *   input.txt   every input since the start, in the MKGP2PC_SCRIPT syntax.
 *               MKGP2PC_SCRIPT_FILE=<that file> plays it back, which brings
 *               another machine to the same retrace with the same inputs
 *   state.txt   retrace number, whether paused, where the game is (the
 *               where line), the build, the environment settings
 *   card_start.bin  the card as this run first read it, if one was read
 *   frame_small.jpg  the same picture, at most 640 wide
 *   stacks.txt, memory.txt, mem1.bin.gz, image.bin.gz, symbols.txt.gz
 *               where every thread was and the game's memory (diag.c)
 * The retrace count does not advance while paused, so a recording made with
 * pauses plays back without them.
 */
static bool s_paused, s_step, s_dumpWanted, s_hangWanted;
static unsigned s_standWanted; /* ms: "stand=" in a script */
/* input.txt grows for the whole run (10 MB an hour with a wheel): blocks that
 * never move. One piece grown by doubling was copied in the middle of a race
 * and asked for ever larger holes in the 32-bit address space. */
#define REC_BLOCK 0x10000u
static char* s_recBlocks[16384]; /* 1 GB: never full */
static size_t s_recLen;
static uint32_t s_retrace;

/* at: the retrace whose script tick has to apply the entry on playback */
static void rec(uint32_t at, const char* fmt, unsigned a, unsigned b) {
  char line[64];
  int n = snprintf(line, sizeof(line), "%u ", (unsigned)at);
  n += snprintf(line + n, sizeof(line) - (size_t)n, fmt, a, b);
  line[n++] = '\n';
  for (int i = 0; i < n; i++) {
    const size_t block = s_recLen / REC_BLOCK;
    if (block >= SDL_arraysize(s_recBlocks) ||
        (s_recBlocks[block] == NULL && (s_recBlocks[block] = (char*)malloc(REC_BLOCK)) == NULL)) {
      return;
    }
    s_recBlocks[block][s_recLen % REC_BLOCK] = line[i];
    s_recLen++;
  }
}

/* Inputs that came from a script are part of the session too. */
extern void (*mkgp2pc_script_record)(uint32_t at, const char* cmd);
static void rec_script(uint32_t at, const char* cmd) {
  char fmt[48];
  snprintf(fmt, sizeof(fmt), "%.40s%%.0u%%.0u", cmd);
  rec(at, fmt, 0, 0);
}

static void rec_analog(int channel, uint16_t value) {
  static int last[3] = {-1, -1, -1};
  if (last[channel] != value) {
    last[channel] = value;
    rec(s_retrace, "an%u=%x", (unsigned)channel, value);
  }
  mkgp2pc_jvs_set_analog(channel, value);
}
static void rec_switch(uint8_t p1) {
  static int last = -1;
  uint8_t sw[5] = {0, 0, p1, 0, 0};
  if (last != p1) {
    last = p1;
    rec(s_retrace, "sw=00,00,%02x%.0u", p1, 0);
  }
  mkgp2pc_jvs_set_switches(sw, 5);
}
static void rec_operator(uint8_t pressed) {
  static int last = -1;
  if (last != pressed) {
    last = pressed;
    rec(s_retrace, "op=%x%.0u", pressed, 0);
  }
  mkgp2pc_baseboard_set_operator_switches(pressed);
}

/* PNG with stored (uncompressed) blocks: no library needed. */
static uint32_t crc_table[256];
static uint32_t crc_update(uint32_t c, const uint8_t* p, size_t n) {
  if (crc_table[1] == 0) {
    for (uint32_t i = 0; i < 256; i++) {
      uint32_t v = i;
      for (int k = 0; k < 8; k++) {
        v = v & 1 ? 0xEDB88320u ^ (v >> 1) : v >> 1;
      }
      crc_table[i] = v;
    }
  }
  while (n--) {
    c = crc_table[(c ^ *p++) & 0xFF] ^ (c >> 8);
  }
  return c;
}
static void png_chunk(FILE* f, const char* type, const uint8_t* data, uint32_t len) {
  uint8_t head[8] = {(uint8_t)(len >> 24), (uint8_t)(len >> 16), (uint8_t)(len >> 8), (uint8_t)len,
                     (uint8_t)type[0],     (uint8_t)type[1],     (uint8_t)type[2],    (uint8_t)type[3]};
  uint32_t c = crc_update(0xFFFFFFFFu, head + 4, 4);
  c = crc_update(c, data, len) ^ 0xFFFFFFFFu;
  uint8_t tail[4] = {(uint8_t)(c >> 24), (uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c};
  fwrite(head, 1, 8, f);
  fwrite(data, 1, len, f);
  fwrite(tail, 1, 4, f);
}
/* zlib without its header (see port/gfx/diag.c) */
unsigned long compressBound(unsigned long sourceLen);
int compress2(unsigned char* dest, unsigned long* destLen, const unsigned char* source, unsigned long sourceLen, int level);
static bool png_write(const char* path, const uint8_t* rgba, uint32_t w, uint32_t h) {
  FILE* f = fopen(path, "wb");
  if (f == NULL) {
    return false;
  }
  const uint32_t row = 1 + w * 3;
  const uint32_t raw = row * h;
  unsigned long zlen = compressBound(raw);
  uint8_t* z = (uint8_t*)malloc(zlen);
  uint8_t* scan = (uint8_t*)malloc(raw);
  if (z == NULL || scan == NULL) {
    fclose(f);
    free(z);
    free(scan);
    return false;
  }
  for (uint32_t y = 0; y < h; y++) {
    uint8_t* d = scan + y * row;
    *d++ = 0;
    for (uint32_t x = 0; x < w; x++) {
      const uint8_t* s = rgba + ((size_t)y * w + x) * 4;
      *d++ = s[0];
      *d++ = s[1];
      *d++ = s[2];
    }
  }
  if (compress2(z, &zlen, scan, raw, 6) != 0) {
    fclose(f);
    free(z);
    free(scan);
    return false;
  }
  static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
  uint8_t ihdr[13] = {(uint8_t)(w >> 24), (uint8_t)(w >> 16), (uint8_t)(w >> 8), (uint8_t)w,
                      (uint8_t)(h >> 24), (uint8_t)(h >> 16), (uint8_t)(h >> 8), (uint8_t)h,
                      8,                  2,                  0,                 0,
                      0};
  fwrite(sig, 1, 8, f);
  png_chunk(f, "IHDR", ihdr, 13);
  png_chunk(f, "IDAT", z, (uint32_t)zlen);
  png_chunk(f, "IEND", ihdr, 0);
  const bool ok = fflush(f) == 0 && !ferror(f); /* a full disk */
  free(z);
  free(scan);
  if (fclose(f) != 0 || !ok) {
    remove(path);
    return false;
  }
  return true;
}

bool mkgp2pc_window_shot(SDL_Window* window, uint8_t** rgba, uint32_t* width, uint32_t* height); /* shot_win32.c */
bool mkgp2pc_window_shot_bounded(SDL_Window* window, uint8_t** rgba, uint32_t* width, uint32_t* height, unsigned ms);
bool mkgp2pc_jpeg_write(const char* path, const uint8_t* rgba, uint32_t w, uint32_t h, uint32_t maxWidth, int quality); /* jpeg_min.c */
/* diag.c: stacks and memory for a dump, and the same when the program dies */
void mkgp2pc_diag_install(void);
void mkgp2pc_diag_crash_check(void);
void mkgp2pc_diag_dump(const char* dir);
void mkgp2pc_diag_fatal(const char* why);
extern void (*mkgp2pc_diag_extra)(const char* dir);
static SDL_Window* s_window;
static int s_shotWait; /* polls left before the window's own picture is taken instead */
static AuroraReadbackStream s_shotStream;
static uint8_t* s_shotPixels;
static uint32_t s_shotW, s_shotH;
static char s_shotPath[600];
static int s_dumpCount;
static uint64_t s_shotKey;
/* A picture alone, asked for through the development control port
 * (control.c): the frame goes to the file named, .jpg (at most 1280 wide)
 * or .png (as drawn), and nothing else is written. */
static bool s_pictureWanted, s_pictureOnly;
static char s_picturePath[600];
static int s_pictureState; /* 0 on its way, 1 written, -1 failed */
static bool s_fast, s_fastHeld; /* F10 and Tab: no frame limit */
extern int mkgp2pc_boot_fast;   /* the same during start-up (port/platform/runtime/boot_skip.c) */

void mkgp2pc_shadow_record_frame(void);  /* gx_shim.cpp */
void mkgp2pc_gxlog_frame_end(void);      /* gx_shim.cpp: the frame's draw commands, for dumps */
void mkgp2pc_gxlog_frame_next(void);
void mkgp2pc_gxlog_write(const char* dir, int withLast);
void mkgp2pc_shadow_record_write(FILE* f);
/* the game's own debug facilities: port/platform/debug/debug.c, debug_overlay.cpp */
int mkgp2pc_debug_on(void);
void mkgp2pc_debug_set(int on);
void mkgp2pc_debug_frame(void);
void mkgp2pc_debug_page(int step);
int mkgp2pc_debug_overlay_get(int index, int* layer, int* column, int* row, const char** text);
void mkgp2pc_debug_overlay_clear(void);
void mkgp2pc_debug_overlay_draw(void);

extern const char mkgp2pc_build_id[]; /* build_id.c */
int mkgp2pc_card_save_start(const char* path); /* card_reader.c */
int mkgp2pc_trail_save(const char* path);      /* os_min.c */
static void dump_text(const char* dir) {
  char path[600];
  snprintf(path, sizeof(path), "%s/input.txt", dir);
  FILE* f = fopen(path, "wb");
  if (f != NULL) {
    for (size_t at = 0; at < s_recLen; at += REC_BLOCK) {
      fwrite(s_recBlocks[at / REC_BLOCK], 1, s_recLen - at < REC_BLOCK ? s_recLen - at : REC_BLOCK, f);
    }
    fclose(f);
  }
  /* the backup memory as this run found it (a file MKGP2PC_BACKUP_FILE can
   * name): with input.txt, what a replay needs to start from the same
   * records and settings */
  snprintf(path, sizeof(path), "%s/backup_start.bin", dir);
  mkgp2pc_baseboard_save_start(path);
  /* the card as it was when this run first read it (card_reader.c) */
  snprintf(path, sizeof(path), "%s/card_start.bin", dir);
  const int card = mkgp2pc_card_save_start(path);
  /* the times and sound steps the game's thread saw (os_min.c) */
  snprintf(path, sizeof(path), "%s/trail.bin", dir);
  mkgp2pc_trail_save(path);
  snprintf(path, sizeof(path), "%s/state.txt", dir);
  f = fopen(path, "w");
  if (f != NULL) {
    static const char* const names[] = {"MKGP2PC_SCRIPT", "MKGP2PC_SCRIPT_FILE", "MKGP2PC_NOLIMIT", "MKGP2PC_FRAMES",
                                       "MKGP2PC_CARD", "MKGP2PC_CARD_FILE", "MKGP2PC_BACKUP"};
    char where[400];
    mkgp2pc_where(where, sizeof(where), (unsigned)s_retrace);
    fprintf(f, "retrace %u\npaused %d\nframe.png shows retrace %u\n", (unsigned)s_retrace, (int)s_paused,
            (unsigned)s_retrace + 1);
    fprintf(f, "where %s\nbuild %s\n", where, mkgp2pc_build_id);
    for (int i = 0; i < 7; i++) {
      const char* v = getenv(names[i]);
      fprintf(f, "%s=%s\n", names[i], v ? v : "");
    }
    fprintf(f, "backup memory file=%s\n", mkgp2pc_baseboard_file());
    fprintf(f, "card at its first insertion=%s\n", card ? "card_start.bin" : "none (no card was read in this run)");
    /* every setting the game was started with (the settings program passes
     * them all as MKGP2* variables): a playback needs the same */
    char** vars = SDL_GetEnvironmentVariables(SDL_GetEnvironment());
    for (char** e = vars; e != NULL && *e != NULL; e++) {
      if (strncmp(*e, "MKGP2", 5) == 0 && mkgp2pc_env_secret(*e)) {
        fprintf(f, "hidden %.*s\n", (int)strcspn(*e, "="), *e); /* a password or key */
      } else if (strncmp(*e, "MKGP2", 5) == 0) {
        fprintf(f, "env %s\n", *e);
      }
    }
    SDL_free(vars);
    mkgp2pc_shadow_record_write(f);
    /* what the game's debug overlay says on this frame */
    for (int i = 0;; i++) {
      int layer, column, row;
      const char* text;
      if (!mkgp2pc_debug_overlay_get(i, &layer, &column, &row, &text)) {
        break;
      }
      fprintf(f, "overlay layer %d column %d row %d: %s\n", layer, column, row, text);
    }
    fclose(f);
  }
}

/* diag.c calls this for a crash folder */
/* The window's picture for a crash folder: frame.png and frame_small.jpg,
 * what the window last showed. Only where the system can draw a window into
 * a bitmap (shot_win32.c); Aurora's read back needs frames the dying program
 * no longer makes. Elsewhere `gx_fifo.py <folder> --picture` draws the
 * geometry of the frame the program died in. */
static void crash_picture(const char* dir) {
  uint8_t* pixels = NULL;
  uint32_t w = 0, h = 0;
  if (!mkgp2pc_window_shot_bounded(s_window, &pixels, &w, &h, 3000)) {
    fprintf(stderr, "crash: no picture of the window\n");
    return;
  }
  char path[600];
  snprintf(path, sizeof(path), "%s/frame_small.jpg", dir);
  mkgp2pc_jpeg_write(path, pixels, w, h, 640, 80);
  snprintf(path, sizeof(path), "%s/frame.png", dir);
  fprintf(stderr, "crash: frame.png %ux%u %s\n", (unsigned)w, (unsigned)h, png_write(path, pixels, w, h) ? "written" : "not written");
  free(pixels);
}

static bool s_deviceLost;
static void crash_extra(const char* dir) {
  char where[400];
  mkgp2pc_where(where, sizeof(where), (unsigned)s_retrace);
  fprintf(stderr, "crash: where: %s\n", where);
  dump_text(dir);
  mkgp2pc_gxlog_write(dir, 1);
  if (!s_deviceLost) { /* nothing can be read back from it */
    crash_picture(dir);
  }
}

/* Asks for the picture of the frame drawn and not yet handed over; it goes
 * to s_shotPath when it arrives (dump_poll). */
static void shot_begin(void) {
  if (s_shotStream == 0) {
    s_shotStream = AuroraReadbackCreateStream();
  }
  free(s_shotPixels);
  s_shotPixels = NULL;
  /* A key of its own for every picture: a stream keeps the result of its
   * last finished capture, and with one fixed key the second dump was
   * handed the first dump's picture at once. */
  if (AuroraReadbackCaptureColor(s_shotStream, ++s_shotKey, &s_shotW, &s_shotH) && s_shotW != 0 && s_shotH != 0) {
    s_shotPixels = (uint8_t*)malloc((size_t)s_shotW * s_shotH * 4);
  }
  s_shotWait = 40;
}

/* A dump: the folder and its picture are begun where the picture is taken
 * (start_wanted_shot), the files at the end of that frame (dump_files), so
 * that the frame's command list holds the display copy too. */
static char s_dumpDir[512];
static bool s_dumpFilesDue;
int mkgp2pc_dump_verify(const char* dir, const char* tag); /* diag.c */
static void dump_capture(void) {
  const char* base = getenv("MKGP2PC_DUMP_DIR");
  if (base == NULL || *base == 0) {
    base = "dumps";
  }
  SDL_CreateDirectory(base);
  snprintf(s_dumpDir, sizeof(s_dumpDir), "%s/%03d_f%u", base, ++s_dumpCount, (unsigned)s_retrace);
  SDL_CreateDirectory(s_dumpDir);
  snprintf(s_shotPath, sizeof(s_shotPath), "%s/frame.png", s_dumpDir);
  s_pictureOnly = false;
  shot_begin();
  s_dumpFilesDue = true;
}

/* Called with the frame drawn and not yet handed over. */
static void dump_files(void) {
  if (!s_dumpFilesDue) {
    return;
  }
  s_dumpFilesDue = false;
  dump_text(s_dumpDir);
  mkgp2pc_gxlog_write(s_dumpDir, 0);
  mkgp2pc_diag_dump(s_dumpDir);
  if (mkgp2pc_dump_verify(s_dumpDir, "dump")) {
    fprintf(stderr, "dump: %s (inputs, state, stacks and memory written)\n", s_dumpDir);
  }
}

/* The picture arrives when the GPU has finished with that frame. Where
 * Aurora cannot read back (it says so in the log at start-up) the window's
 * own picture is taken after a short wait: the frame on screen then, which
 * is the dumped one when paused and a slightly later one when running. */
static bool shot_write(const uint8_t* rgba, uint32_t w, uint32_t h) {
  char small[640];
  size_t n = strlen(s_shotPath);
  if (s_pictureOnly) {
    if (n > 4 && (SDL_strcasecmp(s_shotPath + n - 4, ".jpg") == 0 || SDL_strcasecmp(s_shotPath + n - 4, "jpeg") == 0)) {
      return mkgp2pc_jpeg_write(s_shotPath, rgba, w, h, 1280, 85);
    }
    return png_write(s_shotPath, rgba, w, h);
  }
  /* beside frame.png: at most 640 wide, some tens of KB */
  snprintf(small, sizeof(small), "%.*s_small.jpg", (int)(n > 4 ? n - 4 : n), s_shotPath);
  mkgp2pc_jpeg_write(small, rgba, w, h, 640, 80);
  return png_write(s_shotPath, rgba, w, h);
}
/* One picture at a time: a dump asked for while the last one's picture is
 * still on its way is made on the first frame after it. */
static void start_wanted_shot(void) {
  if (s_dumpWanted && s_shotWait == 0) {
    s_dumpWanted = false;
    dump_capture();
  } else if (s_pictureWanted && s_shotWait == 0) {
    s_pictureWanted = false;
    s_pictureOnly = true;
    snprintf(s_shotPath, sizeof(s_shotPath), "%s", s_picturePath);
    shot_begin();
  }
}

/* port/gfx/gx_shim.cpp, right before the game's GXCopyDisp: the picture is
 * read from the frame buffer the game has finished. The copy clears it
 * (GXCopyDisp(..., GX_TRUE), HSD_VICopyEFB2XFBPtr) and Aurora goes on in a
 * new pass that starts with that clear, so a picture asked for after the
 * copy, at the end of the frame, was the clear colour: black. */
static bool s_inFrame;
extern bool mkgp2pc_skip_draw;
void mkgp2pc_video_before_copy_disp(void) {
  if (s_inFrame && !mkgp2pc_skip_draw) {
    start_wanted_shot();
  }
}

/* A retrace for which the game copied nothing to its display buffer: it
 * waits inside its own frame, after the drawing and before the copy (the
 * host of a linked race for the other cabinets' inputs, a client for the
 * host's frame, clGameBattle::Update). The console goes on showing the last
 * buffer. Ending Aurora's frame here showed an empty one and lost the
 * drawing, so the picture was black for that retrace: the frame is kept open
 * instead, the window keeps its picture, and at full speed a frame whose
 * drawing was dropped is not turned into one that is shown. */
extern bool mkgp2pc_display_copied; /* gx_shim.cpp */
static bool frame_held(bool menuFrame) {
  static bool first; /* before the game's first picture there is none to keep */
  const bool copied = mkgp2pc_display_copied;
  first |= copied;
  mkgp2pc_display_copied = false;
  return s_inFrame && !copied && first && !menuFrame;
}

static void dump_poll(void) {
  if (s_shotWait == 0) {
    return;
  }
  bool ok = false;
  if (s_shotPixels != NULL) {
    AuroraReadbackDest dest = {s_shotKey, s_shotPixels, s_shotW * s_shotH * 4, GX_FALSE};
    if (AuroraReadbackGet(s_shotStream, &dest, 1) && dest.found) {
      ok = shot_write(s_shotPixels, s_shotW, s_shotH);
      s_shotWait = 1;
    }
  }
  if (--s_shotWait != 0) {
    return;
  }
  if (!ok) {
    uint8_t* pixels = NULL;
    uint32_t w = 0, h = 0;
    if (mkgp2pc_window_shot(s_window, &pixels, &w, &h)) {
      ok = shot_write(pixels, w, h);
      free(pixels);
    }
  }
  if (s_pictureOnly) {
    s_pictureState = ok ? 1 : -1;
  } else {
    fprintf(stderr, "dump: %s %s\n", s_shotPath, ok ? "written" : "not written (no way to read the picture here)");
  }
  free(s_shotPixels);
  s_shotPixels = NULL;
}

/* port_menu.cpp, port_ui.cpp */
bool mkgp2pc_menu_is_open(void);
void mkgp2pc_menu_set_open(bool open);
void mkgp2pc_menu_key(int key);
void mkgp2pc_menu_draw(void);
void mkgp2pc_ui_init(const AuroraWindowSize* size);
void mkgp2pc_script_run(const char* cmd, uint32_t at); /* port/nogfx/input_script.c */

/* The menu is drawn by the game itself, with its fonts and panels
 * (port/platform/ui/gamemenu.c), when the game's main loop runs: that loop
 * then makes the frames of the stopped game. Otherwise, and with
 * MKGP2PC_MENU=plain, the game waits inside VIWaitForRetrace and the menu is
 * drawn over its last picture (port_ui.cpp). */
static bool s_menuByGame;
/* MKGP2PC_LINK_NOSTOP=1 (a trial, off by default): in a linked play the
 * menu does not stop the game. It is drawn over the running game's frames,
 * and the kart gets no input while it is open; the pause key does nothing
 * there. Without the switch both stop this copy, and after 3 s the other
 * cabinets cut the link (docs/port/cabinet_link.md, "When a cabinet
 * leaves"). */
static bool s_menuLive;
static bool link_nostop(void) {
  static int on = -1;
  if (on < 0) {
    const char* v = getenv("MKGP2PC_LINK_NOSTOP");
    on = v != NULL && v[0] == '1';
  }
  return on && mkgp2pc_nav_linked_play();
}
static bool s_menuFrame; /* the frame that ends now was one of the stopped game */
static int s_menuUnserved;
static bool s_mainLoopRuns;

bool mkgp2pc_video_menu_frame(void) {
  if (!s_menuByGame) {
    return false;
  }
  s_menuFrame = true;
  s_menuUnserved = 0;
  return true;
}

static void menu_open(bool open) {
  if (open && !mkgp2pc_menu_is_open()) {
    const char* style = getenv("MKGP2PC_MENU");
    s_menuLive = link_nostop();
    s_menuByGame = !s_menuLive && s_mainLoopRuns && (style == NULL || strcmp(style, "plain") != 0);
    s_menuUnserved = 0;
    if (s_menuLive) {
      fprintf(stderr, "menu: opened over the running game at retrace %u (linked play, MKGP2PC_LINK_NOSTOP)\n",
              (unsigned)s_retrace);
    }
  }
  if (open) {
    /* nothing stays held down behind the menu */
    s_keyLeft = s_keyRight = s_keyAccel = s_keyBrake = s_keyItem = s_keyTest = s_keyService = false;
    s_fastHeld = false;
  }
  mkgp2pc_menu_set_open(open);
}

/* For the menu: a script command applied to the frame that follows, and
 * written into the recording by the script module. */
void mkgp2pc_video_command(const char* cmd) { mkgp2pc_script_run(cmd, s_retrace + 1); }

/* The game's main loop asks for flow requests once per frame; before it (the
 * boot checks) and in loops of its own (test mode) nobody would take one. */
bool mkgp2pc_video_main_loop_runs(void) { return s_mainLoopRuns || (mkgp2pc_menu_is_open() && s_menuByGame); }
unsigned mkgp2pc_nav_flow_ticks(void);

/* The pause key. The control port's and the script's `pause` stop the game
 * in a linked play too: tests use them to stand a copy still. */
static void pause_key(void) {
  if (!s_paused && link_nostop()) {
    fprintf(stderr, "pause: not in a linked play (MKGP2PC_LINK_NOSTOP) at retrace %u\n", (unsigned)s_retrace);
    return;
  }
  s_paused = !s_paused;
  fprintf(stderr, "%s at retrace %u\n", s_paused ? "paused" : "resumed", (unsigned)s_retrace);
}

extern int (*mkgp2pc_script_extra)(const char* cmd);
/* For the script command `overflow`: every call keeps a page of stack, and
 * the use of the callee's result after the call keeps it from being a loop. */
__attribute__((noinline)) static int script_overflow(volatile char* outer) {
  volatile char page[4096];
  page[0] = outer != NULL ? outer[0] : 0;
  return script_overflow(page) + page[0];
}
void mkgp2pc_video_quit(void);
int mkgp2pc_pump_script(const char* cmd);
static void fullscreen_toggle(void);
static void fullscreen_report_start(void);
void mkgp2pc_fullscreen_set(int on);
static int script_extra(const char* cmd) {
  if (strcmp(cmd, "quit") == 0) {
    fprintf(stderr, "script: quit at retrace %u\n", (unsigned)s_retrace);
    mkgp2pc_video_quit();
  } else if (strcmp(cmd, "menu") == 0) {
    menu_open(!mkgp2pc_menu_is_open());
  } else if (strcmp(cmd, "pause") == 0) {
    s_paused = !s_paused;
    fprintf(stderr, "script: %s at retrace %u\n", s_paused ? "paused" : "resumed", (unsigned)s_retrace);
  } else if (strcmp(cmd, "pausekey") == 0) { /* the P key itself, with its rule in a linked play */
    pause_key();
  } else if (strcmp(cmd, "step") == 0) {
    s_step = true;
  } else if (strcmp(cmd, "fullscreen") == 0) { /* as Alt+Enter */
    fullscreen_toggle();
  } else if (strcmp(cmd, "fullscreen=report") == 0) {
    fullscreen_report_start();
  } else if (strcmp(cmd, "fullscreen=1") == 0 || strcmp(cmd, "fullscreen=0") == 0) {
    mkgp2pc_fullscreen_set(cmd[11] == '1');
    mkgp2pc_settings_save_int("fullscreen", cmd[11] == '1');
  } else if (strcmp(cmd, "dump") == 0) {
    s_dumpWanted = true;
  } else if (strcmp(cmd, "crash") == 0) {
    /* to try the crash folder (docs/port/dumps.md): a write to address 8 */
    *(volatile int*)8 = 1;
  } else if (strcmp(cmd, "abort") == 0) {
    abort();
  } else if (strcmp(cmd, "hang") == 0) {
    /* to try the stall watch and the supervisor on a game that stops
     * answering (docs/port/crash_trail.md): once VIWaitForRetrace has handed
     * the frame to the game, the game's thread never comes back */
    s_hangWanted = true;
  } else if (sscanf(cmd, "stand=%u", &s_standWanted) == 1) { /* the same for so many ms only */
  } else if (strcmp(cmd, "overflow") == 0) {
    /* the same for a stack overflow: a function that calls itself */
    script_overflow(NULL);
  } else if (mkgp2pc_pump_script(cmd)) { /* the same on the pump's fiber (Windows) */
  } else if (mkgp2pc_pad_script(cmd)) { /* the test controller (input_pad.c) */
  } else if (strcmp(cmd, "debug") == 0) {
    mkgp2pc_debug_set(!mkgp2pc_debug_on());
  } else if (strcmp(cmd, "debugpage") == 0) {
    mkgp2pc_debug_page(1);
  } else {
    return 0;
  }
  return 1;
}

/* What the development control port asks of this executable (control.c). */
int mkgp2pc_diag_symbol(const char* name, uintptr_t* addr); /* diag.c */
size_t mkgp2pc_diag_readable(uintptr_t addr);
static int control_paused(void) { return s_paused; }
static int control_menu_open(void) { return mkgp2pc_menu_is_open(); }
static int control_shot(const char* path) {
  if (s_pictureWanted || s_dumpWanted || s_shotWait != 0) {
    return 0;
  }
  snprintf(s_picturePath, sizeof(s_picturePath), "%s", path);
  s_pictureState = 0;
  if (s_paused) {
    /* The stopped game's picture is the one in the window: taken from
     * there where the system can (shot_win32.c), so that the game does not
     * move. Elsewhere one frame is made for it, as for a dump. */
    uint8_t* pixels = NULL;
    uint32_t w = 0, h = 0;
    if (mkgp2pc_window_shot(s_window, &pixels, &w, &h)) {
      s_pictureOnly = true;
      snprintf(s_shotPath, sizeof(s_shotPath), "%s", s_picturePath);
      s_pictureState = shot_write(pixels, w, h) ? 1 : -1;
      free(pixels);
      return 1;
    }
    s_step = true;
  }
  s_pictureWanted = true;
  return 1;
}
static int control_shot_state(void) { return s_pictureWanted ? 0 : s_pictureState; }
void mkgp2pc_video_quit(void);
static void control_quit(void) { mkgp2pc_video_quit(); }
static const Mkgp2pcControlHost s_controlHost = {1, &control_paused, &control_menu_open, &control_shot, &control_shot_state,
                                                 &control_quit, &mkgp2pc_diag_symbol, &mkgp2pc_diag_readable};

/*
 * Which key does what. MKGP2PC_KEYS replaces the keys of the actions it
 * names and leaves the others as they are:
 *   MKGP2PC_KEYS="accel=A;brake=S,Left Shift;coin="
 * action=key[,key...] separated by ';'. A key is an SDL scancode name
 * ("A", "Left", "F9", "Keypad 5"; a physical key, whatever the layout
 * prints on it) or its number (the USB keyboard usage, 4 for A). Nothing
 * after '=' leaves the action without a key. One character is always a
 * name ("5" is the key 5); the settings program (port/launcher) writes
 * numbers with two digits or more ("04").
 */
enum {
  KEY_LEFT, KEY_RIGHT, KEY_ACCEL, KEY_BRAKE, KEY_ITEM, KEY_TEST, KEY_SERVICE,
  KEY_COIN, KEY_CARD, KEY_PAUSE, KEY_STEP, KEY_FAST, KEY_FASTHOLD, KEY_DUMP,
  KEY_MENU, KEY_BACK, KEY_HIRES, KEY_DEBUG, KEY_DEBUGPAGE,
  KEY_DEVUP, KEY_DEVDOWN, KEY_DEVSTART, KEY_DEVSUB, KEY_CANCEL,
  KEY_ACTIONS
};
#define KEYS_PER_ACTION 4
static const char* const s_actionNames[KEY_ACTIONS] = {
    "left", "right", "accel", "brake", "item", "test", "service",
    "coin", "card", "pause", "step", "fast", "fasthold", "dump", "menu", "back", "hires",
    "debug", "debugpage",
    "devup", "devdown", "devstart", "devsub", "cancel"};
static int s_keyMap[KEY_ACTIONS][KEYS_PER_ACTION] = {
    {SDL_SCANCODE_LEFT}, {SDL_SCANCODE_RIGHT}, {SDL_SCANCODE_UP, SDL_SCANCODE_Z},
    {SDL_SCANCODE_DOWN, SDL_SCANCODE_X}, {SDL_SCANCODE_SPACE, SDL_SCANCODE_RETURN},
    {SDL_SCANCODE_F1}, {SDL_SCANCODE_F2}, {SDL_SCANCODE_5, SDL_SCANCODE_C},
    {SDL_SCANCODE_I}, {SDL_SCANCODE_P}, {SDL_SCANCODE_O}, {SDL_SCANCODE_F10},
    {SDL_SCANCODE_TAB}, {SDL_SCANCODE_F9}, {SDL_SCANCODE_ESCAPE}, {SDL_SCANCODE_BACKSPACE},
    {SDL_SCANCODE_F8}, {SDL_SCANCODE_F3}, {SDL_SCANCODE_F4},
    {SDL_SCANCODE_PAGEUP}, {SDL_SCANCODE_PAGEDOWN}, {SDL_SCANCODE_END}, {SDL_SCANCODE_HOME},
    {SDL_SCANCODE_LSHIFT}};

static int s_keyDefaults[KEY_ACTIONS][KEYS_PER_ACTION]; /* the table before MKGP2PC_KEYS */
void mkgp2pc_hires_init(void); /* gx_shim.cpp */
void mkgp2pc_hires_toggle(void);
void mkgp2pc_hires_flow_changed(void);
void mkgp2pc_space_report(void);
void mkgp2pc_gpu_report(void); /* dawn_memory.cpp */
int mkgp2pc_gpu_is_cpu(char* name, size_t size);
void mkgp2pc_device_lose(void); /* dawn_lose.cpp */

static void key_map_load(void) {
  const char* p = getenv("MKGP2PC_KEYS");
  memcpy(s_keyDefaults, s_keyMap, sizeof(s_keyMap));
  while (p != NULL && *p != 0) {
    size_t len = strcspn(p, ";");
    const char* eq = memchr(p, '=', len);
    int action = -1;
    for (int i = 0; eq != NULL && i < KEY_ACTIONS; i++) {
      if (strlen(s_actionNames[i]) == (size_t)(eq - p) && strncmp(s_actionNames[i], p, (size_t)(eq - p)) == 0) {
        action = i;
      }
    }
    if (action < 0) {
      if (len != 0) fprintf(stderr, "MKGP2PC_KEYS: unknown entry '%.*s'\n", (int)len, p);
    } else {
      const char* k = eq + 1;
      const char* end = p + len;
      int n = 0;
      memset(s_keyMap[action], 0, sizeof(s_keyMap[action]));
      while (k < end) {
        char name[32];
        size_t klen = strcspn(k, ",;");
        char* stop;
        long code;
        snprintf(name, sizeof(name), "%.*s", (int)klen, k);
        code = strtol(name, &stop, 10);
        if (*stop != 0 || stop == name || klen == 1) {
          code = SDL_GetScancodeFromName(name);
        }
        if (code <= 0 || code >= SDL_SCANCODE_COUNT) {
          if (klen != 0) fprintf(stderr, "MKGP2PC_KEYS: unknown key '%s'\n", name);
        } else if (n < KEYS_PER_ACTION) {
          s_keyMap[action][n++] = (int)code;
        }
        k += klen;
        if (k < end) k++;
      }
    }
    p += len;
    if (*p == ';') p++;
  }
}

/* ---- the key table for the menu's settings (port_settings.h) ---- */

static struct {
  bool on;
  int action, slot;
} s_capture;
void (*mkgp2pc_keys_changed)(void);

int mkgp2pc_keys_actions(void) { return KEY_ACTIONS; }
const char* mkgp2pc_keys_action_name(int action) { return s_actionNames[action]; }
int mkgp2pc_keys_get(int action, int slot) { return s_keyMap[action][slot]; }
void mkgp2pc_keys_set(int action, int slot, int scancode) {
  if (scancode != 0) {
    for (int a = 0; a < KEY_ACTIONS; a++) {
      for (int i = 0; i < KEYS_PER_ACTION; i++) {
        if (s_keyMap[a][i] == scancode) {
          s_keyMap[a][i] = 0;
        }
      }
    }
  }
  s_keyMap[action][slot] = scancode;
}
void mkgp2pc_keys_reset(void) { memcpy(s_keyMap, s_keyDefaults, sizeof(s_keyMap)); }
void mkgp2pc_keys_capture(int action, int slot) {
  s_capture.on = true;
  s_capture.action = action;
  s_capture.slot = slot;
}
int mkgp2pc_keys_capturing(void) { return s_capture.on; }

/* e: a key going down or up. NULL: a controller's button for padAction. */
static void input_event(const SDL_Event* e, int padAction, bool padDown) {
  bool down = e != NULL ? e->type == SDL_EVENT_KEY_DOWN : padDown;
  bool press = e != NULL ? down && !e->key.repeat : padDown;
  bool control = false;
  if (e != NULL && press && !s_capture.on && (e->key.mod & SDL_KMOD_ALT) != 0 &&
      (e->key.scancode == SDL_SCANCODE_RETURN || e->key.scancode == SDL_SCANCODE_KP_ENTER)) {
    /* Alt+Enter: full screen on and off (fullscreen_frame). The Enter of it
     * is not passed on: not to the item button (Enter by default), not to
     * the menu's "decide". Keys set for actions are taken as they are, so
     * Alt can be one of them. */
    fullscreen_toggle();
    return;
  }
  if (mkgp2pc_menu_is_open()) {
    /* The menu has the keyboard: the arrow keys, Enter and Esc always work,
     * and so do the keys and controller buttons given to accelerator /
     * brake (up / down), the wheel's keys (left / right), item (decide),
     * menu and back (one level up, or close). */
    int key = 0;
    bool repeat = e != NULL && e->key.repeat;
    if (s_capture.on) {
      /* a key for an action is being asked for (設定 > キー入力) */
      if (e != NULL && press) {
        if (e->key.scancode != SDL_SCANCODE_ESCAPE) {
          mkgp2pc_keys_set(s_capture.action, s_capture.slot, (int)e->key.scancode);
          if (mkgp2pc_keys_changed != NULL) {
            mkgp2pc_keys_changed();
          }
        }
        s_capture.on = false;
      }
      return;
    }
    if (down) {
      static const int same[][2] = {{KEY_ACCEL, 1}, {KEY_BRAKE, 2}, {KEY_ITEM, 3}, {KEY_MENU, 4},
                                    {KEY_BACK, 4},  {KEY_LEFT, 5},  {KEY_RIGHT, 6}};
      if (e != NULL) {
        switch (e->key.scancode) {
        case SDL_SCANCODE_UP: key = 1; break;
        case SDL_SCANCODE_DOWN: key = 2; break;
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: key = 3; break;
        case SDL_SCANCODE_ESCAPE: key = 4; break;
        case SDL_SCANCODE_LEFT: key = 5; break;
        case SDL_SCANCODE_RIGHT: key = 6; break;
        default: break;
        }
      }
      for (int a = 0; key == 0 && a < 7; a++) {
        if (e == NULL) {
          if (same[a][0] == padAction) {
            key = same[a][1];
          }
          continue;
        }
        for (int i = 0; i < KEYS_PER_ACTION; i++) {
          if (s_keyMap[same[a][0]][i] != 0 && s_keyMap[same[a][0]][i] == (int)e->key.scancode) {
            key = same[a][1];
          }
        }
      }
    }
    if (key != 0 && (!repeat || key <= 2 || key >= 5)) {
      mkgp2pc_menu_key(key);
      if (s_paused && !mkgp2pc_menu_is_open()) {
        /* The menu can be opened while the game is paused (the pause key),
         * and nothing on the screen tells the two apart: "back to the game"
         * that leaves the game standing looks like a choice that did
         * nothing, and a choice that changes the flow would wait for the
         * pause key too. Leaving the menu ends the pause. */
        s_paused = false;
        fprintf(stderr, "resumed at retrace %u (menu closed)\n", (unsigned)s_retrace);
      }
    }
    return;
  }
  for (int action = 0; action < KEY_ACTIONS; action++) {
    bool hit = e == NULL && action == padAction;
    for (int i = 0; e != NULL && i < KEYS_PER_ACTION; i++) {
      hit |= s_keyMap[action][i] != 0 && s_keyMap[action][i] == (int)e->key.scancode;
    }
    if (!hit) {
      continue;
    }
    switch (action) {
    case KEY_LEFT: s_keyLeft = down; control = true; break;
    case KEY_RIGHT: s_keyRight = down; control = true; break;
    case KEY_ACCEL: s_keyAccel = down; control = true; break;
    case KEY_BRAKE: s_keyBrake = down; control = true; break;
    case KEY_ITEM: s_keyItem = down; control = true; break;
    case KEY_DEVUP: s_keyDevUp = down; control = true; break;
    case KEY_DEVDOWN: s_keyDevDown = down; control = true; break;
    case KEY_DEVSTART: s_keyDevStart = down; control = true; break;
    case KEY_DEVSUB: s_keyDevSub = down; control = true; break;
    case KEY_CANCEL: s_keyCancel = down; control = true; break;
    case KEY_TEST: s_keyTest = down; control = true; break;
    case KEY_SERVICE: s_keyService = down; control = true; break;
    case KEY_COIN:
      if (press) {
        rec(s_retrace + 1, "coin%.0u%.0u", 0, 0);
        mkgp2pc_jvs_add_coin(0);
      }
      control = true;
      break;
    case KEY_CARD:
      if (press) {
        rec(s_retrace + 1, "card%.0u%.0u", 0, 0);
        mkgp2pc_card_insert();
      }
      control = true;
      break;
    case KEY_PAUSE:
      if (press) {
        pause_key();
      }
      break;
    case KEY_STEP:
      if (down && s_paused) {
        s_step = true;
      }
      break;
    case KEY_FAST: /* as fast as the machine goes, until pressed again */
      if (press) {
        s_fast = !s_fast;
        fprintf(stderr, "frame limit %s at retrace %u\n", s_fast ? "off" : "on", (unsigned)s_retrace);
      }
      break;
    case KEY_FASTHOLD: /* the same while held */
      s_fastHeld = down;
      break;
    case KEY_MENU:
      if (press) {
        menu_open(true);
      }
      break;
    case KEY_BACK:
      if (press) {
        mkgp2pc_video_command("back");
      }
      break;
    case KEY_DUMP:
      if (press) {
        s_dumpWanted = true;
        if (s_paused) {
          s_step = true; /* a frame has to be drawn for the picture */
        }
      }
      break;
    case KEY_HIRES: /* high-resolution 2D textures on and off (gx_shim.cpp) */
      if (press) {
        mkgp2pc_hires_toggle();
      }
      break;
    case KEY_DEBUG: /* the game's own debug output and overlay (docs/port/debug.md) */
      if (press) {
        mkgp2pc_debug_set(!mkgp2pc_debug_on());
      }
      break;
    case KEY_DEBUGPAGE:
      if (press) {
        mkgp2pc_debug_page((SDL_GetModState() & SDL_KMOD_SHIFT) != 0 ? -1 : 1);
      }
      break;
    }
  }
  if (control) {
    s_keyboardUsed = true;
  }
}

static void key_event(const SDL_Event* e) { input_event(e, -1, false); }
static void pad_action(int action, bool down) { input_event(NULL, action, down); }

static void keyboard_tick(void) {
  float padSteer = 0.0f, padAccel = 0.0f, padBrake = 0.0f;
  bool pad = mkgp2pc_pad_axes(&padSteer, &padAccel, &padBrake);
  if (pad && mkgp2pc_menu_is_open()) {
    /* the menu over the running game (MKGP2PC_LINK_NOSTOP): the controller
     * works the menu, the kart gets nothing */
    padSteer = padAccel = padBrake = 0.0f;
  }
  /* What the development control port holds down counts like keys held
   * down (control.c): a button is down when either says so, and a wheel or
   * pedal position given there is taken like a controller's. */
  Mkgp2pcControlInputs ctl;
  bool remote = mkgp2pc_control_inputs(&ctl) != 0;
  if (!s_keyboardUsed && !pad && !remote) {
    return;
  }
  bool keyLeft = s_keyLeft || ctl.button[MKGP2PC_CONTROL_LEFT], keyRight = s_keyRight || ctl.button[MKGP2PC_CONTROL_RIGHT];
  bool keyAccel = s_keyAccel || ctl.button[MKGP2PC_CONTROL_ACCEL], keyBrake = s_keyBrake || ctl.button[MKGP2PC_CONTROL_BRAKE];
  if (ctl.axisSet[0] || ctl.axisSet[1] || ctl.axisSet[2]) {
    pad = true;
    padSteer += ctl.axis[0];
    padAccel = padAccel > ctl.axis[1] ? padAccel : ctl.axis[1];
    padBrake = padBrake > ctl.axis[2] ? padBrake : ctl.axis[2];
  }
  int target = keyLeft == keyRight ? 0 : keyRight ? KEY_LOCK : -KEY_LOCK;
  int step = target == 0 ? 0x1000 : 0x0C00; /* full lock in 7 frames, back in 5 */
  if (s_wheel < target) {
    s_wheel = s_wheel + step > target ? target : s_wheel + step;
  } else if (s_wheel > target) {
    s_wheel = s_wheel - step < target ? target : s_wheel - step;
  }
  /* The keys' wheel adds to the controller's. It stops at the game's lock
   * and is laid on the game's own centre: until 2027-01-01 it ran on to the
   * ends of the 16 bits, so that a key let go was felt 3 frames later. */
  rec_analog(0, mkgp2pc_jvs_steer_raw(padSteer + (float)s_wheel / (float)KEY_LOCK));
  if (pad) { /* a pedal key is the pedal to the floor */
    rec_analog(1, keyAccel ? 0xFFFF : mkgp2pc_jvs_pedal_raw(0, padAccel));
    rec_analog(2, keyBrake ? 0xFFFF : mkgp2pc_jvs_pedal_raw(1, padBrake));
  } else {
    rec_analog(1, keyAccel ? 0xFFFF : 0);
    rec_analog(2, keyBrake ? 0xFFFF : 0);
  }
  /* Second switch byte of player 1: the item button (0x20) and the cancel
   * button (0x02, the "Mario button" by the user's word 2026-11-12; game
   * bits 0x8400 in kRawGameMap_Raw0, "leave / previous" in the developers'
   * scenes). The table also knows 0x80, 0x40 and 0x10, which the
   * developers' scenes use as up, down and a second button; those and the
   * End key's 0x02 are passed on only while debugging is on, so that a
   * stray key cannot do anything in a normal game. */
  uint8_t dev = 0;
  if (mkgp2pc_debug_on()) {
    dev = (uint8_t)((s_keyDevUp || ctl.button[MKGP2PC_CONTROL_DEVUP] ? 0x80 : 0) |
                    (s_keyDevDown || ctl.button[MKGP2PC_CONTROL_DEVDOWN] ? 0x40 : 0) |
                    (s_keyDevSub || ctl.button[MKGP2PC_CONTROL_DEVSUB] ? 0x10 : 0) |
                    (s_keyDevStart || ctl.button[MKGP2PC_CONTROL_DEVSTART] ? 0x02 : 0));
  }
  rec_switch((uint8_t)((s_keyItem || ctl.button[MKGP2PC_CONTROL_ITEM] ? 0x20 : 0) |
                       (s_keyCancel || ctl.button[MKGP2PC_CONTROL_CANCEL] ? 0x02 : 0) | dev));
  /* 0x01: the DIP switch that skips the card reader, printer and camera */
  rec_operator((uint8_t)((mkgp2pc_card_enabled() ? 0 : 0x01) | (s_keyTest || ctl.button[MKGP2PC_CONTROL_TEST] ? 0x40 : 0) |
                         (s_keyService || ctl.button[MKGP2PC_CONTROL_SERVICE] ? 0x80 : 0)));
}

static RetraceCallback s_pre, s_post;
static long s_frameLimit = -1;

static char s_cacheMarker[1024]; /* see cache_check */
static char s_cpuAdapter[200];    /* the adapter Aurora passed over because it is the processor */
/* Aurora's or Dawn's words for "no memory left on the card" (WebGPU error 3
 * is ErrorType::OutOfMemory) */
static bool says_gpu_full(const char* message) {
  return strncmp(message, "WebGPU error 3", 14) == 0 || strstr(message, "OUTOFMEMORY") != NULL ||
         strstr(message, "OUT_OF_DEVICE_MEMORY") != NULL || strstr(message, "out of memory") != NULL ||
         strstr(message, "Out of memory") != NULL;
}
static void log_callback(AuroraLogLevel level, const char* module, const char* message, unsigned int len) {
  static const char* const names[] = {"DEBUG", "INFO", "WARNING", "ERROR", "FATAL"};
  (void)len;
  fprintf(stderr, "[%s] %s: %s\n", names[level], module, message);
  /* What the start-up check did not catch: both caches are replaced at the
   * next start (cache_check). Aurora itself goes on without the cache. */
  if (level >= LOG_ERROR && s_cacheMarker[0] != 0 && strstr(module, "cache") != NULL &&
      strstr(message, "malformed") != NULL) {
    FILE* f = fopen(s_cacheMarker, "w");
    if (f != NULL) {
      fclose(f);
      fprintf(stderr, "cache: damaged while running; both cache files are replaced at the next start\n");
    }
    s_cacheMarker[0] = 0;
  }
  if (strncmp(message, "Ignoring CPU adapter: ", 22) == 0) {
    snprintf(s_cpuAdapter, sizeof(s_cpuAdapter), "%s", message + 22);
  }
  if (level == LOG_FATAL) {
    if (says_gpu_full(message)) {
      fprintf(stderr, "display: the graphics card has no memory left; the game cannot draw any more and ends\n");
      mkgp2pc_reset_gpu_full();
    } else if (strncmp(message, "Device lost", 11) == 0) {
      /* The driver was restarted or updated, or the card did not answer for
       * 2 s. Everything drawn with is gone with the device, and Aurora cannot
       * make it anew: the game ends, and the first process says so and offers
       * to start again (runtime/reset.c, docs/port/interruptions.md). */
      s_deviceLost = true;
      fprintf(stderr, "display: the graphics device is lost (driver restarted or updated, or the card did not answer); "
                      "the game cannot draw any more and ends\n");
      mkgp2pc_reset_device_lost();
    }
    mkgp2pc_baseboard_flush();
    /* where the game was when the library gave up: the log and a crash folder */
    char why[400];
    snprintf(why, sizeof(why), "fatal message of %s: %s", module, message);
    mkgp2pc_diag_fatal(why);
    abort();
  }
}

/* The link wraps main (ld --wrap, port/tools/link_census.py): Aurora has to
 * be up before the game's start-up calls GXInit and VIInit, and after the
 * C++ static objects of Aurora itself exist (so not from a constructor). */
int __real_main(int argc, char** argv);

/* Aurora compiles a draw's pipeline on a worker thread the first time the
 * draw's state is seen and, by default, drops the draw until that is done:
 * after a scene change the models, each with new state, appeared one after
 * another over the first frames. Blocking draws wait for the pipeline
 * instead, which makes the first frame of a scene complete, and makes a
 * pipeline first met in the middle of a race a stall of 60 ms and more
 * (docs/port/census.md section 36). So draws wait only around loading: at
 * the start and for WAIT_FRAMES frames after the game last read a
 * substantial amount from the disc (a scene being loaded reads hundreds of
 * kilobytes and more a frame, a running race next to nothing). At any other
 * time a draw whose pipeline is not ready is left out for the few frames the
 * compilation takes, once per pipeline and machine.
 *   MKGP2PC_PIPELINE_WAIT=always   wait for every pipeline (before 2026-11-12)
 *   MKGP2PC_PIPELINE_WAIT=never    never wait (Aurora's own behaviour);
 *                                  MKGP2PC_ASYNC_PIPELINES=1 says the same
 * The setting is GX state, sent with each frame. */
extern uint64_t mkgp2pc_perf_dvd_bytes; /* port/nogfx/dvd_min.c */
static bool s_drawsWait;                /* this frame's setting, for the frame-time log */
static int s_pipelineMode = -1; /* 0 never, 1 always, 2 around loading */
static int pipeline_mode(void) {
  if (s_pipelineMode < 0) {
    const char* text = getenv("MKGP2PC_PIPELINE_WAIT");
    s_pipelineMode = 2;
    if (getenv("MKGP2PC_ASYNC_PIPELINES") != NULL || (text != NULL && strcmp(text, "never") == 0)) {
      s_pipelineMode = 0;
    } else if (text != NULL && strcmp(text, "always") == 0) {
      s_pipelineMode = 1;
    }
  }
  return s_pipelineMode;
}
/* for the menu's setting (port_settings.h) */
int mkgp2pc_video_pipeline_async(void) { return pipeline_mode() == 0; }
void mkgp2pc_video_pipeline_async_set(int async) { s_pipelineMode = async ? 0 : 2; }
static Uint64 s_listFrom; /* shader_wait */
static bool race_live(void);
static void begin_frame_state(void) {
  enum { WAIT_FRAMES = 120, LOAD_BYTES = 128 << 10 };
  int mode = pipeline_mode();
  static uint64_t seenBytes;
  static int left = WAIT_FRAMES;
  if (mkgp2pc_perf_dvd_bytes - seenBytes >= LOAD_BYTES) {
    left = WAIT_FRAMES;
  } else if (left > 0) {
    left--;
  }
  seenBytes = mkgp2pc_perf_dvd_bytes;
  /* while the list is made behind the title and the menus a picture there
   * waits for what it lacks instead of leaving it out */
  s_drawsWait = mode == 1 || (mode == 2 && (left > 0 || (s_listFrom != 0 && !race_live())));
  if (s_inFrame) {
    AuroraSetDrawsBlocking(s_drawsWait);
  }
}
/*
 * Aurora keeps two SQLite files in the user directory (%APPDATA%\mkgp2-pc,
 * ~/.local/share/mkgp2-pc): pipeline_cache.db, the list of pipelines seen so
 * far (compiled in the background at the next start), and dawn_cache.db, the
 * compiled shaders and pipelines themselves. When a file is damaged Aurora
 * says so once in the log and goes on WITHOUT that cache, at every start:
 * with dawn_cache.db gone every shader is compiled again in every run, and
 * since draws wait for their pipeline (begin_frame_state) each compilation
 * the game runs into is a stall (found 2026-11-12 on Windows: "database disk
 * image is malformed", docs/port/census.md section 36). So the files are
 * checked before Aurora opens them; a damaged one is set aside as
 * <name>.broken and Aurora starts a new one. sqlite3 is in the link for
 * Aurora; the four declarations stand for its header.
 */
typedef struct sqlite3 sqlite3;
int sqlite3_open_v2(const char* filename, sqlite3** db, int flags, const char* vfs);
int sqlite3_exec(sqlite3* db, const char* sql, int (*callback)(void*, int, char**, char**), void* arg, char** error);
int sqlite3_close(sqlite3* db);
const char* sqlite3_errmsg(sqlite3* db);
static int cache_check_row(void* state, int count, char** values, char** names) {
  (void)names;
  *(int*)state = count >= 1 && values[0] != NULL && strcmp(values[0], "ok") == 0 ? 1 : 2;
  return 0;
}
/* s_cacheMarker: a file whose existence tells the next start that Aurora
 * reported a damaged cache during the run (log_callback). */
/* keepCopy (pipeline_cache.db, the list of pipelines seen so far): a file
 * that passes the check is copied to <name>.backup, and a damaged one is
 * replaced by that copy instead of an empty file. With the list back, the
 * pipelines are compiled in the background at the start, as always, and not
 * one by one when the game first draws with them. */
static void cache_check_file(const char* dir, const char* name, bool reported, bool keepCopy) {
  char path[1024], other[1040], copy[1040];
  sqlite3* db = NULL;
  int state = 0; /* 1: the check said ok */
  char why[200] = "";
  snprintf(path, sizeof(path), "%s%s", dir, name);
  if (!SDL_GetPathInfo(path, NULL)) {
    return; /* first start */
  }
  /* integrity_check, not quick_check: the quick one leaves the indexes
   * out, and a file that passed it failed on the first row written
   * (pipeline_cache.db, Windows 2026-11-12). */
  if (reported) {
    snprintf(why, sizeof(why), "reported by Aurora in the last run");
    state = 2;
  } else if (sqlite3_open_v2(path, &db, 2 /* SQLITE_OPEN_READWRITE */, NULL) != 0 ||
             sqlite3_exec(db, "PRAGMA integrity_check(1);", cache_check_row, &state, NULL) != 0) {
    snprintf(why, sizeof(why), "%s", db != NULL ? sqlite3_errmsg(db) : "cannot open");
    state = 2;
  }
  snprintf(copy, sizeof(copy), "%s.backup", path);
  if (state == 1 && keepCopy && strchr(path, '\'') == NULL) {
    /* VACUUM INTO writes a compact file of its own from the rows; it does
     * not replace an existing one, so: new file first, then swap. */
    char sql[2200];
    snprintf(other, sizeof(other), "%s.backup.new", path);
    SDL_RemovePath(other);
    snprintf(sql, sizeof(sql), "VACUUM INTO '%s';", other);
    if (sqlite3_exec(db, sql, NULL, NULL, NULL) == 0) {
      SDL_RemovePath(copy);
      SDL_RenamePath(other, copy);
    } else {
      fprintf(stderr, "cache: no backup of %s (%s)\n", name, sqlite3_errmsg(db));
    }
  }
  if (db != NULL) {
    sqlite3_close(db);
  }
  if (state == 1) {
    return;
  }
  snprintf(other, sizeof(other), "%s.broken", path);
  SDL_RemovePath(other);
  bool moved = SDL_RenamePath(path, other);
  if (!moved) {
    moved = SDL_RemovePath(path);
  }
  snprintf(other, sizeof(other), "%s-wal", path);
  SDL_RemovePath(other);
  snprintf(other, sizeof(other), "%s-shm", path);
  SDL_RemovePath(other);
  if (moved && keepCopy && SDL_GetPathInfo(copy, NULL) && SDL_CopyFile(copy, path)) {
    fprintf(stderr, "cache: %s is damaged (%s); set aside as .broken and replaced by the backup of the last good start\n",
            path, why[0] ? why : "failed the check");
    return;
  }
  fprintf(stderr, "cache: %s is damaged (%s); %s\n", path, why[0] ? why : "failed the check",
          moved ? "set aside as .broken, a new one is started (shaders are compiled again once)"
                : "and could not be moved away: this run has no shader cache");
}
/*
 * One game at a time per cache folder. Two copies running together (two
 * cabinets on one PC for the link) used to share the two files; SQLite is
 * meant to cope with that, but the copies are also ended with
 * TerminateProcess (quit_now, a reset) in the middle of whatever they are
 * writing, and the files did get damaged on the one PC where both happened
 * (2026-11-12, cause not proven). The first copy takes a lock file in the
 * user directory and uses the directory itself; a copy that finds the lock
 * taken uses the sub-folder copy2 (then copy3, copy4) with caches of its
 * own. The operating system drops the lock when the process ends, however
 * it ends.
 */
#ifdef _WIN32
__declspec(dllimport) void* __stdcall CreateFileA(const char* name, unsigned long access, unsigned long share,
                                                  void* security, unsigned long creation, unsigned long flags,
                                                  void* templateFile);
static bool cache_lock(const char* path) {
  /* GENERIC_WRITE, no sharing, OPEN_ALWAYS; the handle is kept for good */
  return CreateFileA(path, 0x40000000ul, 0, NULL, 4, 0x80, NULL) != (void*)(intptr_t)-1;
}
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
static bool cache_lock(const char* path) {
  int fd = open(path, O_RDWR | O_CREAT, 0644);
  if (fd < 0) {
    return true; /* cannot tell: behave as the only copy */
  }
  if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
    close(fd);
    return false;
  }
  return true;
}
#endif
/* The folder for this copy's caches; NULL when it is Aurora's default (the
 * user directory). The string stays allocated: Aurora keeps the pointer. */
const char* mkgp2pc_user_dir; /* this copy's folder, ending in a separator (gx_shim.cpp) */
static const char* cache_check(const char* appName) {
  char* base = SDL_GetPrefPath(NULL, appName); /* what Aurora uses when no cache path is given */
  char* dir = base;
  char lock[1100];
  if (base == NULL) {
    return NULL;
  }
  for (int copy = 1; copy <= 4; copy++) {
    if (copy > 1) {
      size_t size = strlen(base) + 16;
      dir = (char*)SDL_malloc(size);
#ifdef _WIN32
      snprintf(dir, size, "%scopy%d\\", base, copy);
#else
      snprintf(dir, size, "%scopy%d/", base, copy);
#endif
      SDL_CreateDirectory(dir);
    }
    snprintf(lock, sizeof(lock), "%srunning.lock", dir);
    if (cache_lock(lock)) {
      break;
    }
    if (copy > 1) {
      SDL_free(dir);
    }
    dir = NULL;
  }
  if (dir == NULL) {
    fprintf(stderr, "cache: four copies are running already; this one shares the first one's caches\n");
    dir = base;
  } else if (dir != base) {
    fprintf(stderr, "cache: another copy is running; this one keeps its caches in %s\n", dir);
  }
  if (getenv("MKGP2PC_NO_CACHE_CHECK") == NULL) {
    Uint64 start = SDL_GetTicksNS();
    snprintf(s_cacheMarker, sizeof(s_cacheMarker), "%scache_damaged", dir);
    bool reported = SDL_GetPathInfo(s_cacheMarker, NULL);
    cache_check_file(dir, "dawn_cache.db", reported, false);
    cache_check_file(dir, "pipeline_cache.db", reported, true);
    SDL_RemovePath(s_cacheMarker);
    fprintf(stderr, "cache: %s checked in %.0f ms\n", dir, (double)(SDL_GetTicksNS() - start) / 1e6);
  }
  return dir != base ? dir : NULL;
}

/*
 * Borderless full screen (docs/port/fullscreen.md). Off unless asked for:
 * Alt+Enter, the settings program's 全画面 (MKGP2PC_FULLSCREEN=1 at the
 * start), the menu's row, the script command `fullscreen [on|off]`. The
 * window covers its screen without a frame and without a change of the
 * screen's mode (SDL's "desktop" full screen, no exclusive mode).
 *
 * The picture the game draws stays what it is in the window: before the
 * window grows, the frame buffer is held at the height it has in the window
 * (VISetFrameBufferScale, the means supersampling uses too), and the
 * library scales that picture up to the screen with bars where the shapes
 * differ. So no render target, texture or pipeline is made by the switch,
 * and the aspect, size, anti-aliasing and hires stay. One exception: a wide
 * picture (MKGP2PC_ASPECT=16:9) takes the screen's shape, as in a window
 * made wider, because the library gives a wide frame buffer the surface's
 * shape; on a 16:9 screen that is the window's shape.
 *
 * The switch is made at the start of a frame, never from inside the event
 * pump. Each switch is followed 90 frames later by a line in the log: the
 * window's client area, the frame buffer before and after, and the
 * pipelines and textures made in between (both 0 when nothing was made).
 */
static bool s_fullscreen;           /* in force */
static int s_fullscreenWanted = -1; /* asked for: 0 or 1; -1 nothing */
static bool s_fullscreenPinned;     /* the frame buffer scale set here */
static bool s_fullscreenHold;       /* full screen, or left and the window not yet back to its size */
static int s_windowedW, s_windowedH; /* the client area before the switch */
static struct {
  long retrace; /* of the switch; -1: nothing to report */
  uint32_t fbW, fbH, pipelines;
  uint64_t textures;
  double worstMs;
  unsigned fbChanges; /* frames whose frame buffer size differed from the one before */
  unsigned frames;    /* counted here: retraces do not advance while the game stands */
  uint32_t lastW, lastH;
} s_fsReport = {-1};
static void fullscreen_report_start(void);
void mkgp2pc_texture_counts(uint64_t out[3]); /* gx_shim.cpp */
int mkgp2pc_fullscreen_get(void) { return s_fullscreenWanted >= 0 ? s_fullscreenWanted : s_fullscreen; }
void mkgp2pc_fullscreen_set(int on) { s_fullscreenWanted = on ? 1 : 0; }
static void fullscreen_toggle(void) {
  mkgp2pc_fullscreen_set(!mkgp2pc_fullscreen_get());
  /* kept for the next start when the settings file is in use (Alt+Enter and
   * the menu's row alike); the settings program shows it when the game ends */
  mkgp2pc_settings_save_int("fullscreen", mkgp2pc_fullscreen_get());
}
static double s_ssaa;
static bool s_wide;
static void fullscreen_frame(void) {
  if (s_fullscreenHold && !s_fullscreen && s_fullscreenWanted < 0) {
    /* Left: the window takes its size again a frame or two later (the
     * window system answers when it has), and the library's size follows
     * the frame after. Until both have it the frame buffer stays held and
     * supersampling and the wide picture go by the window's old size, or
     * they would make a frame buffer of the screen's size for a frame. */
    AuroraWindowSize size = aurora_get_window_size();
    if (size.native_fb_width == (uint32_t)s_windowedW && size.native_fb_height == (uint32_t)s_windowedH) {
      s_fullscreenHold = false;
      if (s_fullscreenPinned) {
        /* the frame buffer follows the window again, as before the first switch */
        VISetFrameBufferScale(0.0f);
        s_fullscreenPinned = false;
      }
    }
  }
  if (s_fullscreenWanted < 0 || s_window == NULL) {
    return;
  }
  const bool on = s_fullscreenWanted == 1;
  s_fullscreenWanted = -1;
  if (on == s_fullscreen) {
    return;
  }
  if (on && !s_fullscreenHold) {
    SDL_GetWindowSizeInPixels(s_window, &s_windowedW, &s_windowedH);
    /* supersampling holds the frame buffer itself (ssaa_frame) */
    if (s_ssaa <= 1 && s_windowedH > 0) {
      VISetFrameBufferScale((float)s_windowedH / 480.0f);
      s_fullscreenPinned = true;
    }
    if (!s_wide) {
      /* A 4:3 picture: the library's policy is "fit" from the start, but
       * its frame buffer takes the surface's shape until the policy is set
       * once (gx.cpp, update); set, the frame buffer keeps 4:3 and the
       * screen gets bars at the sides. The same in a 4:3 window. */
      AuroraSetViewportPolicy(AURORA_VIEWPORT_FIT);
    }
  }
  if (!SDL_SetWindowFullscreen(s_window, on)) {
    fprintf(stderr, "fullscreen: could not be %s: %s\n", on ? "entered" : "left", SDL_GetError());
    return;
  }
  s_fullscreen = on;
  s_fullscreenHold = true; /* until the window has its size again (above) */
  fullscreen_report_start();
  fprintf(stderr, "fullscreen: %s at retrace %u (window %dx%d)\n", on ? "on" : "off", (unsigned)s_retrace,
          s_windowedW, s_windowedH);
}
/* the counts of the next 90 frames; `fullscreen=report` alone gives them
 * for frames without a switch, to compare with */
static void fullscreen_report_start(void) {
  AuroraWindowSize size = aurora_get_window_size();
  uint64_t tex[3];
  mkgp2pc_texture_counts(tex);
  s_fsReport.retrace = (long)s_retrace;
  s_fsReport.fbW = size.fb_width;
  s_fsReport.fbH = size.fb_height;
  s_fsReport.pipelines = aurora_get_stats()->createdPipelines;
  s_fsReport.textures = tex[0];
  s_fsReport.worstMs = 0;
  s_fsReport.fbChanges = 0;
  s_fsReport.frames = 0;
  s_fsReport.lastW = size.fb_width;
  s_fsReport.lastH = size.fb_height;
}
/* frameMs: the frame just ended */
static void fullscreen_report(double frameMs) {
  if (s_fsReport.retrace < 0) {
    return;
  }
  if (frameMs > s_fsReport.worstMs) {
    s_fsReport.worstMs = frameMs;
  }
  {
    AuroraWindowSize now = aurora_get_window_size();
    if (now.fb_width != s_fsReport.lastW || now.fb_height != s_fsReport.lastH) {
      s_fsReport.fbChanges++;
      s_fsReport.lastW = now.fb_width;
      s_fsReport.lastH = now.fb_height;
    }
  }
  if (++s_fsReport.frames < 90) {
    return;
  }
  int w = 0, h = 0;
  SDL_GetWindowSizeInPixels(s_window, &w, &h);
  AuroraWindowSize size = aurora_get_window_size();
  uint64_t tex[3];
  mkgp2pc_texture_counts(tex);
  fprintf(stderr,
          "fullscreen: %s, client area %dx%d, frame buffer %ux%u (before %ux%u, changed %u times); in 90 frames "
          "pipelines +%u, textures +%u, longest frame %.1f ms\n",
          s_fullscreen ? "on" : "off", w, h, (unsigned)size.fb_width, (unsigned)size.fb_height, (unsigned)s_fsReport.fbW,
          (unsigned)s_fsReport.fbH, s_fsReport.fbChanges, (unsigned)(aurora_get_stats()->createdPipelines - s_fsReport.pipelines),
          (unsigned)(tex[0] - s_fsReport.textures), s_fsReport.worstMs);
  s_fsReport.retrace = -1;
}

/* Wide picture (MKGP2PC_ASPECT, docs/port/widescreen.md). The rendering
 * library is told to let the frame buffer take the window's shape and to
 * spread the game's 640x480 over it; gx_shim.cpp narrows the game's
 * projections again by mkgp2pc_wide_k, which follows the frame buffer's
 * real shape every frame. */
static bool s_wide;
void mkgp2pc_wide_frame(float k); /* gx_shim.cpp */
extern unsigned mkgp2pc_wide_retrace; /* for its trace lines */
void mkgp2pc_copy_target(unsigned width, unsigned height); /* gx_shim.cpp: texture copies */
static void wide_frame(void) {
  AuroraWindowSize size = aurora_get_window_size();
  mkgp2pc_copy_target(size.fb_width, size.fb_height);
  if (!s_wide) {
    return;
  }
  mkgp2pc_wide_retrace = (unsigned)s_retrace;
  if (size.fb_width == 0 || size.fb_height == 0) {
    return;
  }
  /* A window made narrower than 4:3 (MKGP2PC_RESIZABLE, or any resize on
   * Linux) would get the 4:3 picture stretched to its height: the policy
   * goes back to the library's own "fit" (bars above and below) while the
   * window is not wider than 4:3, and to "stretch" when it is again. The
   * shape is taken from the window, not from the frame buffer, which under
   * "fit" keeps 4:3. */
  static bool s_fit;
  if (s_fullscreenHold) {
    /* the window's shape decides, not the screen's (fullscreen_frame) */
    size.native_fb_width = (uint32_t)s_windowedW;
    size.native_fb_height = (uint32_t)s_windowedH;
  }
  const bool fit = size.native_fb_width * 3 <= size.native_fb_height * 4;
  if (size.native_fb_width != 0 && size.native_fb_height != 0 && fit != s_fit) {
    s_fit = fit;
    AuroraSetViewportPolicy(fit ? AURORA_VIEWPORT_FIT : AURORA_VIEWPORT_STRETCH);
    fprintf(stderr, "wide picture: window %ux%u, %s\n", (unsigned)size.native_fb_width,
            (unsigned)size.native_fb_height, fit ? "4:3 with bars" : "stretched again");
  }
  float k = ((float)size.fb_width / (float)size.fb_height) / (4.0f / 3.0f);
  mkgp2pc_wide_frame(k > 1.001f && !fit ? k : 1.0f);
}
/* One line in the log when the window's client area is not the size of the
 * picture drawn into it (the band around the picture is then not ours to
 * paint): looked at once, two seconds in, when the window has settled. */
static void window_size_check(void) {
  if (s_retrace != 120 || s_window == NULL) {
    return;
  }
  int w = 0, h = 0;
  SDL_GetWindowSizeInPixels(s_window, &w, &h);
  AuroraWindowSize size = aurora_get_window_size();
  if ((uint32_t)w != size.native_fb_width || (uint32_t)h != size.native_fb_height) {
    fprintf(stderr, "window: client area %dx%d, picture %ux%u\n", w, h, (unsigned)size.native_fb_width,
            (unsigned)size.native_fb_height);
  } else {
    fprintf(stderr, "window: client area %dx%d\n", w, h);
  }
}
/* Anti-aliasing (docs/port/antialiasing.md). Two means, both the rendering
 * library's own, both off unless asked for:
 *   MKGP2PC_MSAA=4  four samples per pixel at the edges of polygons;
 *   MKGP2PC_SSAA=F  the whole picture drawn F times as wide and as high as
 *                   the window (1 < F <= 4, fractions allowed) and brought
 *                   down to it when shown.
 * The frame buffer's size is given to the library as a multiple of the
 * game's own frame buffer height, so the factor is worked out from the
 * window's real height, again whenever that changes. */
static double s_ssaa = 1; /* declared above, for fullscreen_frame */
static void ssaa_frame(void) {
  static uint32_t wantW, wantH;
  static float scaleSet;
  static int tries;
  if (s_ssaa <= 1) {
    return;
  }
  AuroraWindowSize size = aurora_get_window_size();
  if (s_fullscreenHold) {
    /* the picture keeps the window's size (fullscreen_frame) */
    size.native_fb_width = (uint32_t)s_windowedW;
    size.native_fb_height = (uint32_t)s_windowedH;
  }
  if (size.native_fb_height == 0 || size.fb_height == 0) {
    return;
  }
  uint32_t want = (uint32_t)(size.native_fb_height * s_ssaa + 0.5);
  if (size.native_fb_height != wantH || size.native_fb_width != wantW) {
    wantH = size.native_fb_height;
    wantW = size.native_fb_width;
    tries = 0;
  }
  uint32_t off = size.fb_height > want ? size.fb_height - want : want - size.fb_height;
  if (off <= 1 || tries >= 4) {
    return;
  }
  /* the game's frame buffer height, seen through the scale in force */
  double base = scaleSet > 0 ? size.fb_height / (double)scaleSet : 480.0;
  scaleSet = (float)(want / base);
  tries++;
  VISetFrameBufferScale(scaleSet);
  fprintf(stderr, "anti-aliasing: frame buffer %ux%u for a window of %ux%u (factor %g)\n",
          (unsigned)(size.native_fb_width * s_ssaa + 0.5), want, size.native_fb_width, size.native_fb_height, s_ssaa);
}
static void quit_with(int code);
/* A disc image that cannot be played or read (port/nogfx/dvd_min.c):
 * a window says so, only when the settings program started the game
 * (MKGP2PC_END_WINDOW=1, as the window after a crash): tests and runs from
 * a console must not wait for an answer. The game stands still meanwhile. */
extern int (*mkgp2pc_disc_box_hook)(const char* text, int canRetry);
extern void (*mkgp2pc_disc_quit_hook)(int code);
static SDL_AtomicInt s_stallBeat;
/* ms tick the pump's fiber was entered at, 0: not in it (modal_start); the
 * stall watch's for the pump, which Windows' own loops leave every 10 ms */
static SDL_AtomicInt s_pumpSince;
static void stand_still(bool hold);
static int disc_box(const char* text, int canRetry) {
  SDL_SetAtomicInt(&s_stallBeat, 0); /* not a stall of the game's, with the window or without */
  const char* wanted = getenv("MKGP2PC_END_WINDOW");
  if (wanted == NULL || strcmp(wanted, "1") != 0) {
    return -1;
  }
  const SDL_MessageBoxButtonData retry[] = {
      {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "もう一度読む"},
      {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "ゲームを終わる"},
  };
  const SDL_MessageBoxButtonData end[] = {
      {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "ゲームを終わる"},
  };
  SDL_MessageBoxData box;
  memset(&box, 0, sizeof(box));
  box.flags = canRetry ? SDL_MESSAGEBOX_WARNING : SDL_MESSAGEBOX_ERROR;
  box.window = s_window;
  box.title = "mkgp2-pc";
  box.message = text;
  box.numbuttons = canRetry ? 2 : 1;
  box.buttons = canRetry ? retry : end;
  int pressed = -1;
  if (canRetry) {
    stand_still(true);
  }
  const bool shown = SDL_ShowMessageBox(&box, &pressed);
  if (canRetry) {
    stand_still(false);
  }
  if (!shown) {
    fprintf(stderr, "disc: the window could not be shown: %s\n", SDL_GetError());
    return -1;
  }
  return pressed == 1 ? 1 : 0;
}
static void quit_now(void);
/* No back end took a graphics card: Aurora then goes on with one that draws
 * nothing, and the player has a black window and no word. On somebody else's
 * computer that is a missing driver, a virtual machine or a remote session
 * (Windows then offers WARP, which draws with the processor and is far too
 * slow), or a card older than Direct3D 11. Says so and ends; not when
 * MKGP2PC_BACKEND=null asked for it. */
static void no_graphics_card(void) {
  fprintf(stderr, "display: no graphics card the game can draw with%s%s%s; the game ends (docs/port/requirements.md)\n",
          s_cpuAdapter[0] != 0 ? " (only '" : "", s_cpuAdapter, s_cpuAdapter[0] != 0 ? "', which is the processor)" : "");
  const char* wanted = getenv("MKGP2PC_END_WINDOW");
  if (wanted != NULL && strcmp(wanted, "1") == 0) {
    char text[1200];
    snprintf(text, sizeof(text),
             "ゲームの画面を描けるグラフィックカードが見つからないため、始められません。\n\n%s%s%s"
             "・グラフィックカード (Intel、AMD、NVIDIA) のドライバーを、メーカーのページから入れ直してください。\n"
             "・リモートデスクトップや仮想マシンの中では動きません。\n"
             "・Direct3D 11 に対応していない古いカードでは動きません。\n\n"
             "詳しい記録は gfx.log にあります。",
             s_cpuAdapter[0] != 0 ? "見つかったのは、CPU で描く「" : "", s_cpuAdapter,
             s_cpuAdapter[0] != 0 ? "」だけでした。\n\n" : "");
    if (!SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "mkgp2-pc", text, s_window)) {
      fprintf(stderr, "display: the window could not be shown: %s\n", SDL_GetError());
    }
  }
  quit_with(1);
}
/* Windows without a driver for the card offers WARP, the processor, and
 * Direct3D 12 gives it out as a card: the game would start, several times
 * too slow, and say nothing. */
static void slow_graphics_card(void) {
  char name[200];
  if (getenv("MKGP2PC_ALLOW_CPU") != NULL || !mkgp2pc_gpu_is_cpu(name, sizeof(name))) {
    return;
  }
  fprintf(stderr, "display: '%s' is the processor, not a graphics card: the game will be slow (docs/port/requirements.md)\n", name);
  const char* wanted = getenv("MKGP2PC_END_WINDOW");
  if (wanted == NULL || strcmp(wanted, "1") != 0) {
    return;
  }
  char text[1200];
  snprintf(text, sizeof(text),
           "グラフィックカードが使えないため、CPU で画面を描きます (%s)。\n"
           "ゲームの速さがとても遅くなることがあります。対戦では、相手のゲームも遅くなることがあります。\n\n"
           "グラフィックカード (Intel、AMD、NVIDIA) のドライバーを、メーカーのページから入れ直してください。"
           "リモートデスクトップや仮想マシンの中でも、こうなることがあります。\n\nこのまま始めますか？",
           name);
  const SDL_MessageBoxButtonData buttons[] = {
      {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "やめる"},
      {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "このまま始める"},
  };
  SDL_MessageBoxData box;
  memset(&box, 0, sizeof(box));
  box.flags = SDL_MESSAGEBOX_WARNING;
  box.window = s_window;
  box.title = "mkgp2-pc";
  box.message = text;
  box.numbuttons = 2;
  box.buttons = buttons;
  int pressed = 1;
  if (!SDL_ShowMessageBox(&box, &pressed)) {
    fprintf(stderr, "display: the window could not be shown: %s\n", SDL_GetError());
  } else if (pressed != 1) {
    quit_with(0);
  }
}
static void modal_start(void);
int mkgp2pc_gfxtest(const char* dir, SDL_Window* window, int (*shot)(const char*), int (*shot_state)(void),
                    bool (*write)(const char*, const uint8_t*, uint32_t, uint32_t));
int mkgp2pc_share_copy(const char* folder); /* port/platform/debug/share_copy.c */
int __wrap_main(int argc, char** argv) {
  /* the settings program's 控えを作る: a copy of a dump folder without the
   * photos and names, and nothing else */
  if (argc >= 3 && strcmp(argv[1], "--share") == 0) {
    return mkgp2pc_share_copy(argv[2]);
  }
  mkgp2pc_diag_install();
  mkgp2pc_diag_extra = &crash_extra;
  AuroraConfig config;
  memset(&config, 0, sizeof(config));
  config.appName = "mkgp2-pc";
  config.logCallback = &log_callback;
  config.imGuiInitCallback = &mkgp2pc_ui_init;
  /* What GX_ANISO_4 means: four samples at most, as on the chip. Aurora's
   * own value, 16, draws the far road sharper than the console does
   * (docs/port/texture_check.md). */
  config.maxTextureAnisotropy = 4;
  /* Textures drawn with no high-resolution picture (docs/port/hires_textures.md
   * "Finding what is not replaced"): with MKGP2PC_HIRES_MISSES=1 Aurora logs
   * every texture key it found no picture for, once, and writes the texture
   * as DDS into <cache>/texture_dumps (port/tools/hires_misses.py sorts them). */
  config.allowTextureDumps = getenv("MKGP2PC_HIRES_MISSES") != NULL;
  /* The picture shown is the copy the game makes of its frame buffer at
   * the end of a frame (GXCopyDisp), as on the console, not the frame
   * buffer itself: the copy stays when no new frame is drawn, which is what
   * the port's menu stands on while the game is stopped. Without it the
   * menu has a black background. MKGP2PC_XFB=0 turns it off. */
  {
    const char* xfb = getenv("MKGP2PC_XFB");
    config.emulateXfb = xfb == NULL || strcmp(xfb, "0") != 0;
  }
  /* MKGP2PC_SCALE: the window's height in units of 480 lines (2 opens
   * 1280x960); fractions are taken (1.5 is 720 lines). MKGP2PC_ASPECT=16:9
   * (any W:H wider than 4:3) asks for a wide picture: the window gets that
   * shape and wide_frame() above does the rest. Width: height x W / H,
   * rounded down, then up to an even number (854, 1280, 1706, 1920). */
  const char* scaleText = getenv("MKGP2PC_SCALE");
  double scale = scaleText != NULL ? strtod(scaleText, NULL) : 1;
  if (!(scale >= 0.5 && scale <= 8)) {
    scale = 1;
  }
  int aspectW = 4, aspectH = 3;
  const char* aspectText = getenv("MKGP2PC_ASPECT");
  if (aspectText != NULL) {
    int w = 0, h = 0;
    if (sscanf(aspectText, "%d:%d", &w, &h) == 2 && w > 0 && h > 0 && w * 3 > h * 4 && w <= h * 4) {
      aspectW = w;
      aspectH = h;
      s_wide = true;
    } else if (strcmp(aspectText, "4:3") != 0) {
      fprintf(stderr, "MKGP2PC_ASPECT: '%s' is not a shape wider than 4:3 (W:H); using 4:3\n", aspectText);
    }
  }
  config.windowHeight = (uint32_t)(480 * scale + 0.5);
  config.windowWidth = (uint32_t)((uint64_t)config.windowHeight * aspectW / aspectH);
  config.windowWidth += config.windowWidth & 1;
  /* MKGP2PC_BACKEND picks the rendering backend instead of Aurora's own
   * order (Windows: d3d12 first). */
  const char* backend = getenv("MKGP2PC_BACKEND");
  if (backend != NULL) {
    if (strcmp(backend, "d3d12") == 0) config.desiredBackend = BACKEND_D3D12;
    else if (strcmp(backend, "d3d11") == 0) config.desiredBackend = BACKEND_D3D11;
    else if (strcmp(backend, "vulkan") == 0) config.desiredBackend = BACKEND_VULKAN;
    else if (strcmp(backend, "opengl") == 0) config.desiredBackend = BACKEND_OPENGL;
    /* nothing is drawn, every thread runs: for helgrind (docs/port/threads.md) */
    else if (strcmp(backend, "null") == 0) config.desiredBackend = BACKEND_NULL;
    else fprintf(stderr, "MKGP2PC_BACKEND: unknown backend '%s'\n", backend);
  }
  /* Vulkan or Direct3D done by the processor (llvmpipe, WARP) is refused
   * otherwise, and then nothing is drawn at all. For tests on machines
   * without a graphics card (port/tools/wine_gfx.sh). */
  config.allowCpuAdapter = getenv("MKGP2PC_ALLOW_CPU") != NULL;
  {
    /* MKGP2PC_VSYNC=1: present in step with the display (display_check) */
    const char* v = getenv("MKGP2PC_VSYNC");
    config.vsync = v != NULL && strcmp(v, "0") != 0;
  }
  const char* msaaText = getenv("MKGP2PC_MSAA");
  if (msaaText != NULL && msaaText[0] != 0 && strcmp(msaaText, "0") != 0 && strcmp(msaaText, "1") != 0) {
    /* WebGPU knows one and four samples only */
    if (strcmp(msaaText, "4") != 0) {
      fprintf(stderr, "MKGP2PC_MSAA: '%s' taken as 4 (the only count there is)\n", msaaText);
    }
    config.msaa = 4;
  }
  const char* ssaaText = getenv("MKGP2PC_SSAA");
  if (ssaaText != NULL && ssaaText[0] != 0) {
    double f = strtod(ssaaText, NULL);
    if (f >= 1 && f <= 4) {
      s_ssaa = f;
    } else {
      fprintf(stderr, "MKGP2PC_SSAA: '%s' is not a factor from 1 to 4; not used\n", ssaaText);
    }
  }
  /* (0, 0) would put the client area in the screen corner and the title
   * bar above the screen: nothing to drag the window by. Negative leaves
   * the place to the system. */
  config.windowPosX = -1;
  config.windowPosY = -1;
  /* a log that survives a crash (gfx.log was empty after one on Windows) */
  setvbuf(stdout, NULL, _IONBF, 0);
  setvbuf(stderr, NULL, _IONBF, 0);
  s_fast = getenv("MKGP2PC_FAST") != NULL; /* start at full speed, as after F10 */
  key_map_load();
  mkgp2pc_pad_init(s_actionNames, KEY_ACTIONS, &pad_action);
  const char* limit = getenv("MKGP2PC_FRAMES");
  if (limit != NULL) {
    s_frameLimit = strtol(limit, NULL, 10);
  }
  mkgp2pc_script_extra = &script_extra;
  mkgp2pc_disc_box_hook = disc_box;
  mkgp2pc_disc_quit_hook = quit_with;
  mkgp2pc_control_host(&s_controlHost);
  mkgp2pc_script_record = &rec_script;
  config.cachePath = cache_check(config.appName);
  mkgp2pc_user_dir = config.cachePath != NULL ? config.cachePath : SDL_GetPrefPath(NULL, config.appName);
  {
    const AuroraInfo got = aurora_initialize(argc, argv, &config);
    s_window = got.window;
    if (got.backend == BACKEND_NULL && config.desiredBackend != BACKEND_NULL) {
      no_graphics_card();
    }
    if (got.backend != BACKEND_NULL) {
      slow_graphics_card();
    }
  }
  modal_start();
  mkgp2pc_hires_init();
  mkgp2pc_pad_start();
#ifdef _WIN32
  /* Every change of the window's size on Windows (drag, maximize) ended in
   * webgpu_dawn.dll, in the surface reconfiguration that Aurora's present
   * step does after a resize (crash record 2026-11-12, docs/port/build.md).
   * Until that is understood the window keeps its size; MKGP2PC_SCALE sets
   * it, MKGP2PC_RESIZABLE=1 gives the frame back. */
  if (s_window != NULL && getenv("MKGP2PC_RESIZABLE") == NULL) {
    /* SDL only swaps the style bits (SetWindowLong); the window keeps its
     * outer size, and when Windows next works the frame out the thinner
     * fixed frame leaves a client area 10 pixels wider and higher than the
     * picture (1930x1090 around 1920x1080): a white band on all four sides
     * (screenshot 2026-11-12). Setting the size again makes SDL place the
     * window for the new frame, so the client area is the picture's size. */
    int w = 0, h = 0;
    SDL_GetWindowSize(s_window, &w, &h);
    SDL_SetWindowResizable(s_window, false);
    if (w > 0 && h > 0) {
      SDL_SetWindowSize(s_window, w, h);
    }
  }
#endif
  if (s_wide) {
    AuroraSetViewportPolicy(AURORA_VIEWPORT_STRETCH);
    fprintf(stderr, "wide picture: %d:%d, window %ux%u\n", aspectW, aspectH, config.windowWidth, config.windowHeight);
  }
  if (config.msaa > 1 || s_ssaa > 1) {
    fprintf(stderr, "anti-aliasing: MSAA %s, supersampling %g\n", config.msaa > 1 ? "4x" : "off", s_ssaa);
  }
  if (s_ssaa > 1) {
    /* each window pixel is the mean of the frame buffer pixels under it */
    aurora_set_resampler(SAMPLER_AREA);
  }
  if (getenv("MKGP2PC_FULLSCREEN") != NULL && strcmp(getenv("MKGP2PC_FULLSCREEN"), "0") != 0) {
    s_fullscreenWanted = 1; /* the settings program's 全画面 */
  }
  fullscreen_frame();
  ssaa_frame();
  s_inFrame = aurora_begin_frame();
  begin_frame_state();
  wide_frame();
  {
    const char* test = getenv("MKGP2PC_GFXTEST"); /* gfxtest.c: made-up scenes in place of the game */
    if (test != NULL && *test != 0) {
      s_pipelineMode = 1; /* every draw waits for its pipeline; MKGP2PC_FAST would leave frames out */
      s_fast = false;
      quit_with(mkgp2pc_gfxtest(test, s_window, &control_shot, &control_shot_state, &png_write));
    }
  }
  __real_main(argc, argv);
  /* The game's main returned (it does not while OSResetSystem restarts the
   * program). Returning from here would run the static destructors, and
   * Aurora's end in an access violation on Windows: its staging buffers'
   * map callbacks lock a mutex that was destroyed before them (crash record
   * 2026-11-12 after the test button, docs/port/census.md section 37). */
  fprintf(stderr, "main returned; leaving\n");
  quit_now();
  return 0;
}

void mkgp2pc_audio_frame(void); /* audio_musyx.c */
void mkgp2pc_audio_hold(bool hold);
void mkgp2pc_os_time_hold(int hold); /* os_min.c */
/* The game stands still (or goes on): its sound and its clock with it. */
static void stand_still(bool hold) {
  mkgp2pc_audio_hold(hold);
  mkgp2pc_os_time_hold(hold);
}

/* The game counts on 59.94 retraces a second: its logic advances once per
 * frame. The display's own rate may be anything (or the presentation may not
 * wait at all), so the pace is kept here. MKGP2PC_NOLIMIT=1 turns it off
 * (scripted runs). */
/* Leaving: the process ends at once, without the rendering library's
 * shutdown. On Windows every close of the window ended in an access
 * violation inside webgpu_dawn.dll during that shutdown (same place five
 * times on 2026-11-11, after "Buffer mapping Aborted" when a dump had been
 * made): Windows then showed the window as not responding and wrote a crash
 * record. Nothing of the game's needs the orderly path: the card file is
 * written when the game writes the card, the logs are unbuffered. */
#ifdef _WIN32
__declspec(dllimport) void* __stdcall GetCurrentProcess(void);
__declspec(dllimport) int __stdcall TerminateProcess(void* process, unsigned int code);
#else
#include <unistd.h>
#endif
void mkgp2pc_video_quit(void);
static void quit_with(int code) {
  mkgp2pc_baseboard_flush(); /* the backup memory file is up to date */
  fflush(NULL);
#ifdef _WIN32
  mkgp2pc_reset_leaving();
  TerminateProcess(GetCurrentProcess(), (unsigned)code);
#endif
  _exit(code);
}
static void quit_now(void) { quit_with(0); }

void mkgp2pc_video_quit(void) { quit_now(); }

static Uint64 s_limitWanted; /* how long the last frame_limit meant to sleep */
static bool s_limitOn;       /* the clock paced the last frame (normal speed) */
static void frame_limit(void) {
  static Uint64 next, lastStart;
  static int off = -1;
  const Uint64 period = 1001000000ull / 60;
  if (off < 0) {
    off = getenv("MKGP2PC_NOLIMIT") != NULL;
  }
  s_limitWanted = 0;
  if (mkgp2pc_control_speed >= 0) { /* the control port's "speed": as F10 */
    s_fast = mkgp2pc_control_speed == 0;
    mkgp2pc_control_speed = -1;
    fprintf(stderr, "frame limit %s at retrace %u (control port)\n", s_fast ? "off" : "on", (unsigned)s_retrace);
  }
  s_limitOn = !(off || s_fast || s_fastHeld || mkgp2pc_boot_fast);
  mkgp2pc_full_speed = !s_limitOn;
  if (!s_limitOn) {
    next = 0; /* the pace starts afresh when the limit comes back */
    return;
  }
  Uint64 now = SDL_GetTicksNS();
  Uint64 target = next;
  if (next == 0) {
    target = next = now;
  } else if (now >= next) {
    /* Late. Up to 4 periods are made up, so that the game keeps the
     * clock's time: a copy that fell behind in a linked game would hold
     * the others back (census.md 87: with 60 ms stops every 1.5 s, giving
     * them up slowed a linked race to 0.97 of real time). More than that
     * (a loading screen) is given up. The frames that make it up do not
     * start all at once, which the display would show as a jump: each
     * starts half a period after the one before, so the game runs at twice
     * the pace until it has caught up. */
    if (now - next > 4 * period) {
      /* a loading screen, a pause, the menu: given up, the pace starts
       * afresh from now */
      target = next = now;
    } else {
      target = lastStart + period / 2;
    }
  }
  if (now < target) {
    s_limitWanted = target - now;
    /* sleeps in steps of 1 ms and waits out the last part, so that the
     * frame does not start a timer tick late (SDL_DelayNS alone is late by
     * up to the timer's resolution, which differs from machine to machine) */
    SDL_DelayPrecise(target - now);
  }
  lastStart = SDL_GetTicksNS();
  next += period;
}

/*
 * Frame pacing and what the display makes of it (docs/port/census.md 85).
 *
 * The game's frames are paced above, by the clock, at 59.94 a second like
 * the cabinet's video signal. The window is presented without waiting for
 * the display (AuroraConfig.vsync is false: Aurora takes the "mailbox" mode,
 * else "immediate"): each refresh of the display shows the newest finished
 * frame. A display that refreshes 60.00 times a second therefore shows one
 * frame twice about every 16.7 s (1 / (60.00 - 59.94)), and while a frame
 * finishes close to a refresh, timing noise can make one frame show twice
 * and the next not at all. A display of 120 or 144 Hz shows each frame for
 * 2 or 3 refreshes. None of this is visible to the program; the line
 * "pace: display ..." in the log says which case the window is in.
 * MKGP2PC_VSYNC=1 presents in step with the display instead ("fifo": no
 * frame is left out, none is torn); the game keeps its own 59.94 pace.
 *
 * What the program does see is the start of each of its frames: pace_note
 * counts the frames whose start is more than 2 ms away from where the clock
 * would put it, at normal speed, and pace_report writes "pace:" lines with
 * the count and the largest deviation (at each race end and on the way back
 * to the title).
 */
typedef struct {
  unsigned frames, off, late;
  double longest, shortest, lateMax;
} Pace;
static Pace s_pace[2]; /* 0 a race after its first 120 frames, 1 the rest */
static void pace_note(int k, Uint64 interval, Uint64 slept) {
  const double period = 1001.0 / 60.0;
  Pace* p = &s_pace[k];
  double ms = (double)interval / 1e6;
  p->frames++;
  if (ms > period + 2.0 || ms < period - 2.0) {
    p->off++;
  }
  if (ms > p->longest) {
    p->longest = ms;
  }
  if (p->shortest == 0.0 || ms < p->shortest) {
    p->shortest = ms;
  }
  if (s_limitWanted != 0) {
    double late = ((double)slept - (double)s_limitWanted) / 1e6;
    if (late > 1.0) {
      p->late++;
    }
    if (late > p->lateMax) {
      p->lateMax = late;
    }
  }
}
void mkgp2pc_audio_report(const char* what); /* audio_musyx.c */
static void pace_report(int k, const char* what) {
  Pace* p = &s_pace[k];
  if (p->frames != 0) {
    fprintf(stderr,
            "pace: %s: %u frames at normal speed, %u started more than 2 ms off the 16.68 ms beat "
            "(longest %.1f ms, shortest %.1f ms); sleep more than 1 ms late %u times (most %.1f ms)\n",
            what, p->frames, p->off, p->longest, p->shortest, p->late, p->lateMax);
  }
  memset(p, 0, sizeof(*p));
  mkgp2pc_audio_report(what);
}
/* The display the window is on, looked at two seconds in and then every
 * five seconds; a line when its rate changes (another display, another
 * mode). */
static void display_check(void) {
  static float shown = -1.0f;
  if (s_window == NULL || s_retrace < 120 || s_retrace % 300 != 120) {
    return;
  }
  SDL_DisplayID id = SDL_GetDisplayForWindow(s_window);
  const SDL_DisplayMode* mode = id != 0 ? SDL_GetCurrentDisplayMode(id) : NULL;
  float hz = 0.0f;
  if (mode != NULL) {
    hz = mode->refresh_rate_numerator > 0 && mode->refresh_rate_denominator > 0
             ? (float)mode->refresh_rate_numerator / (float)mode->refresh_rate_denominator
             : mode->refresh_rate;
  }
  if (hz == shown) {
    return;
  }
  shown = hz;
  const double game = 60000.0 / 1001.0;
  const char* name = id != 0 ? SDL_GetDisplayName(id) : NULL;
  bool vsync = getenv("MKGP2PC_VSYNC") != NULL && strcmp(getenv("MKGP2PC_VSYNC"), "0") != 0;
  char what[160];
  if (hz <= 0.0f) {
    snprintf(what, sizeof(what), "rate unknown");
  } else if (hz < game - 0.3) {
    snprintf(what, sizeof(what), "slower than the game: about %.0f frames a second are never shown", game - hz);
  } else if (hz < game + 0.3) {
    double beat = fabs(hz - game) > 1e-4 ? 1.0 / fabs(hz - game) : 0.0;
    if (beat > 0.0) {
      snprintf(what, sizeof(what), "one frame %s about every %.1f s%s", hz > game ? "shows twice" : "is left out", beat,
               vsync ? "" : ", more while frames finish close to a refresh");
    } else {
      snprintf(what, sizeof(what), "in step with the game%s", vsync ? "" : ", frames finish close to a refresh at times");
    }
  } else {
    snprintf(what, sizeof(what), "each frame shows for %.0f or %.0f refreshes", floor(hz / game), ceil(hz / game));
  }
  fprintf(stderr, "pace: display %.3f Hz (%s), game %.3f Hz, %s: %s\n", hz, name != NULL ? name : "?", game,
          vsync ? "presented in step with the display (MKGP2PC_VSYNC)" : "presented without waiting for the display", what);
}

/* Full speed (F10/Tab): the game's frames come as fast as the machine makes
 * them, the window gets one of them about 60 times a second. A frame that is
 * not shown stays inside the rendering library's current frame and its
 * drawing is dropped (mkgp2pc_skip_draw, gx_shim.cpp). */
extern bool mkgp2pc_skip_draw;
/* MKGP2PC_FAST_SHOW_HZ: how many frames a second full speed shows (60 when
 * not set). Fewer let a slow renderer (a software one in a test machine)
 * spend its time on the game instead of on pictures nobody looks at; a test
 * pauses and steps one frame when it wants a picture. */
static Uint64 show_period(void) {
  static Uint64 period;
  if (period == 0) {
    const char* v = getenv("MKGP2PC_FAST_SHOW_HZ");
    double hz = v != NULL ? atof(v) : 0.0;
    period = hz > 0.01 && hz <= 1000.0 ? (Uint64)(1e9 / hz) : 1001000000ull / 60;
  }
  return period;
}
static bool show_next_frame(void) {
  static Uint64 shown;
  if (!(s_fast || s_fastHeld || mkgp2pc_boot_fast) || s_paused || s_dumpWanted || s_pictureWanted) {
    shown = 0;
    return true;
  }
  /* counted from the end of the last frame shown (the first call after it),
   * so that a renderer slower than the period still leaves frames out */
  static bool justShown;
  Uint64 now = SDL_GetTicksNS();
  if (justShown) {
    shown = now;
    justShown = false;
  }
  if (shown != 0 && now - shown < show_period()) {
    return false;
  }
  shown = now;
  justShown = true;
  return true;
}

RetraceCallback VISetPreRetraceCallback(RetraceCallback cb) {
  RetraceCallback old = s_pre;
  s_pre = cb;
  return old;
}
RetraceCallback VISetPostRetraceCallback(RetraceCallback cb) {
  RetraceCallback old = s_post;
  s_post = cb;
  return old;
}
extern volatile uint32_t mkgp2pc_os_retrace; /* os_min.c: MKGP2PC_FRAME_CLOCK */
uint32_t VIGetRetraceCount(void) { return s_retrace; }

/* The window's title says when the card or the records cannot be saved: the
 * game itself has nothing to say it with (docs/port/backup_memory.md). */
static void show_save_problem(void) {
  static const char* shown;
  static char* title;
  const char* problem = mkgp2pc_save_problem();
  if (problem == shown || s_window == NULL) {
    return;
  }
  if (title == NULL) {
    title = SDL_strdup(SDL_GetWindowTitle(s_window));
  }
  char text[256];
  snprintf(text, sizeof(text), "%s%s%s", title != NULL ? title : "mkgp2-pc", problem != NULL ? " - " : "",
           problem != NULL ? problem : "");
  SDL_SetWindowTitle(s_window, text);
  shown = problem;
}

void mkgp2pc_audio_event(const SDL_Event* e); /* audio_musyx.c */
static void pump_events_now(void) {
  show_save_problem();
  const AuroraEvent* event = aurora_update();
  while (event != NULL && event->type != AURORA_NONE) {
    if (event->type == AURORA_EXIT) {
      quit_now();
    }
    if (event->type == AURORA_SDL_EVENT &&
        (event->sdl.type == SDL_EVENT_KEY_DOWN || event->sdl.type == SDL_EVENT_KEY_UP)) {
      key_event(&event->sdl);
    }
    if (event->type == AURORA_SDL_EVENT) {
      mkgp2pc_audio_event(&event->sdl);
      mkgp2pc_pad_event(&event->sdl);
    }
    ++event;
  }
  mkgp2pc_pad_poll();
}

/*
 * Windows' own loops. While the player holds the window by its title bar or
 * its edge, or its system menu is open, Windows keeps the game's thread in a
 * loop of its own inside the event pump, as long as the mouse button is
 * held. The game stood still: after 3 s the other cabinets of a linked game
 * cut the link (the game's own limit, docs/port/cabinet_link.md), and a
 * game alone lost that time. SDL calls back every 10 ms from inside such a
 * loop (SDL_EVENT_WINDOW_EXPOSED with data1 1, "live resize"). The pump runs
 * on a fiber of its own: from inside Windows' loop the game's fiber goes on
 * with its frames, and its next pump goes back into Windows' loop. One
 * thread, as before, so the window and SDL see no other.
 *
 * The switch is made from a timer of the thread's own (modal_tick), which
 * Windows' loop calls with nothing of SDL's on the way: SDL's callback only
 * starts that timer. SDL holds the lock of its event watchers while it calls
 * one, and a switch from there would keep that lock for as long as the
 * window is held, against every other thread that sends SDL an event.
 *
 * No fiber (MKGP2PC_MODAL_FIBER=0, or Windows gives none): the pump runs on
 * the game's stack and the game stands while the window is held, as before
 * (docs/port/interruptions.md). MKGP2PC_MODAL_FIBER=fail asks for a fiber
 * Windows cannot give, to try that. Script commands `pumpcrash`,
 * `pumpoverflow` and `pumphang` do what `crash`, `overflow` and `hang` do,
 * on the pump's fiber, inside Windows' loop if the window is held.
 */
#ifdef _WIN32
__declspec(dllimport) void* __stdcall ConvertThreadToFiber(void* parameter);
__declspec(dllimport) void* __stdcall CreateFiber(size_t stack, void(__stdcall* start)(void*), void* parameter);
__declspec(dllimport) void __stdcall SwitchToFiber(void* fiber);
__declspec(dllimport) int __stdcall IsThreadAFiber(void);
__declspec(dllimport) unsigned long __stdcall GetLastError(void);
typedef void(__stdcall* ModalTimerProc)(void* window, unsigned message, uintptr_t id, unsigned long time);
__declspec(dllimport) uintptr_t __stdcall SetTimer(void* window, uintptr_t id, unsigned ms, ModalTimerProc proc);
__declspec(dllimport) int __stdcall KillTimer(void* window, uintptr_t id);
static void *s_gameFiber, *s_pumpFiber;
static bool s_onPump;       /* the pump's fiber runs (the game's waits in pump_events) */
static uintptr_t s_modalTimer; /* Windows' loop runs: its timer */
static int s_pumpTrouble;      /* `pumpcrash` 1, `pumpoverflow` 2, `pumphang` 3 */
static void pump_trouble(void) {
  const int what = s_pumpTrouble;
  s_pumpTrouble = 0;
  if (what == 0) {
    return;
  }
  fprintf(stderr, "script: %s on the pump's fiber%s\n", what == 1 ? "crash" : what == 2 ? "overflow" : "hang",
          s_modalTimer != 0 ? ", inside Windows' loop" : "");
  fflush(stderr);
  if (what == 1) {
    *(volatile int*)8 = 1;
  } else if (what == 2) {
    script_overflow(NULL);
  } else {
    for (;;) {
      SDL_Delay(1000);
    }
  }
}
static void pump_mark(bool in) {
  const int now = (int)(SDL_GetTicks() & 0x7fffffff);
  SDL_SetAtomicInt(&s_pumpSince, in ? (now != 0 ? now : 1) : 0);
}
static void __stdcall pump_fiber(void* arg) {
  (void)arg;
  for (;;) {
    pump_mark(true);
    pump_trouble();
    pump_events_now();
    mkgp2pc_diag_crash_check();
    if (s_modalTimer != 0) {
      KillTimer(NULL, s_modalTimer);
      s_modalTimer = 0;
    }
    pump_mark(false);
    s_onPump = false;
    SwitchToFiber(s_gameFiber);
  }
}
static void __stdcall modal_tick(void* window, unsigned message, uintptr_t id, unsigned long time) {
  (void)window, (void)message, (void)id, (void)time;
  mkgp2pc_diag_crash_check();
  if (s_onPump) {
    pump_trouble();
    pump_mark(false);
    s_onPump = false;
    SwitchToFiber(s_gameFiber); /* back here from the game's next pump */
    pump_mark(true);
  }
}
static bool SDLCALL modal_watch(void* userdata, SDL_Event* e) {
  static unsigned said;
  (void)userdata;
  if (e->type == SDL_EVENT_WINDOW_EXPOSED && e->window.data1 == 1 && s_onPump && s_modalTimer == 0) {
    s_modalTimer = SetTimer(NULL, 0, 10, modal_tick);
    if (said++ == 0) {
      fprintf(stderr, "window: held by Windows (moved, sized or its menu) at retrace %u; %s\n", (unsigned)s_retrace,
              s_modalTimer != 0 ? "the game goes on meanwhile" : "no timer, the game stands meanwhile");
    }
  }
  return true;
}
static void* current_fiber(void) { /* GetCurrentFiber of winnt.h */
  void* f;
#if defined(__i386__)
  __asm__ volatile("movl %%fs:0x10, %0" : "=r"(f));
#else
  __asm__ volatile("movq %%gs:0x20, %0" : "=r"(f));
#endif
  return f;
}
static void modal_start(void) {
  const char* e = getenv("MKGP2PC_MODAL_FIBER");
  if (e != NULL && e[0] == '0') {
    fprintf(stderr, "window: MKGP2PC_MODAL_FIBER=0: the game stands while the window is held\n");
    return;
  }
  /* something loaded into the game (an overlay) may have made the thread a
   * fiber already: then that one is the game's */
  s_gameFiber = IsThreadAFiber() ? current_fiber() : ConvertThreadToFiber(NULL);
  const size_t stack = e != NULL && strcmp(e, "fail") == 0 ? (size_t)0x7ff00000 : 0; /* 0: as the game's, 2 MB */
  s_pumpFiber = s_gameFiber != NULL ? CreateFiber(stack, pump_fiber, NULL) : NULL;
  if (s_pumpFiber == NULL || !SDL_AddEventWatch(modal_watch, NULL)) {
    fprintf(stderr, "window: no fiber for Windows' own loops (%lu); the game stands while the window is held\n",
            (unsigned long)GetLastError());
    s_pumpFiber = NULL;
  }
}
int mkgp2pc_pump_script(const char* cmd) {
  if (strcmp(cmd, "pumpcrash") == 0) {
    s_pumpTrouble = 1;
  } else if (strcmp(cmd, "pumpoverflow") == 0) {
    s_pumpTrouble = 2;
  } else if (strcmp(cmd, "pumphang") == 0) {
    s_pumpTrouble = 3;
  } else {
    return 0;
  }
  return 1;
}
static void pump_events(void) {
  mkgp2pc_diag_crash_check();
  if (s_pumpFiber == NULL) {
    pump_trouble();
    pump_events_now();
  } else {
    s_onPump = true;
    SwitchToFiber(s_pumpFiber);
  }
}
#else
static void modal_start(void) {}
int mkgp2pc_pump_script(const char* cmd) {
  (void)cmd;
  return 0;
}
static void pump_events(void) { pump_events_now(); }
#endif

/*
 * Frame-time log. A frame that takes longer than MKGP2PC_SPIKE_MS
 * milliseconds from one return of VIWaitForRetrace to the next (default 25,
 * one and a half frames; 0 turns the log off) gets one line in the log:
 *
 *   spike: retrace 5120 frame 212.4 ms: game 196.0 end 0.3 events 0.1
 *          sleep 0.0 (late 0.0) retrace 0.2 begin 15.8 | pipelines +3
 *          (12 waiting) disc 0.0 ms 0 KB lock 0.4 ms
 *
 *   game      the game's own frame: logic and its drawing calls. A draw whose
 *             pipeline is not compiled yet waits in here (begin_frame_state);
 *             "pipelines +N" says how many were compiled during the frame.
 *   end       handing the frame to the rendering thread
 *   events    window events, dump bookkeeping
 *   sleep     the frame limiter; "late" is how much longer than asked
 *   retrace   the retrace callbacks (inputs, media board, link, the game's)
 *   begin     waiting for the rendering thread to give a frame back: long
 *             when the GPU side is behind
 *   disc      reads from the disc image during the frame, on any thread
 *   textures  texture objects new to Aurora in the frame (it reads, converts
 *             and hands to the GPU those it has not made already)
 *   lock      time this thread waited for the "interrupts off" lock while
 *             the sound or another thread held it
 *   cpu       how much of "game" the processor worked on this thread. Much
 *             less than "game": the thread waited, or the system ran
 *             something else in its place; about the same: the frame itself
 *             was that much work (docs/port/long_frames.md)
 *   [loading] draws waited for their pipelines in this frame (the game had
 *             just read from the disc, begin_frame_state)
 * Scene loads are long frames too and are listed like any other. Frames in
 * which the game was paused or a dump was made are left out.
 */
uint64_t mkgp2pc_perf_lock_wait_ns(void);                   /* port/nogfx/os_thread.c */
extern uint64_t mkgp2pc_perf_dvd_ns, mkgp2pc_perf_dvd_bytes; /* port/nogfx/dvd_min.c */
void mkgp2pc_texture_counts(uint64_t out[3]);                  /* gx_shim.cpp */
unsigned long long mkgp2pc_thread_cycles(void); /* shot_win32.c */
double mkgp2pc_thread_times_ms(void);
/* Time this thread has run on a processor, in ms; less than 0: not known. */
double mkgp2pc_thread_cpu_ms(void) {
#ifdef _WIN32
  /* GetThreadTimes counts in steps of 15.6 ms; the cycles are the time stamp
     counter's, whose rate is measured against the clock since the first call */
  static unsigned long long tsc0;
  static Uint64 ns0;
  const unsigned long long cycles = mkgp2pc_thread_cycles();
  if (cycles == 0) {
    return mkgp2pc_thread_times_ms();
  }
  const unsigned long long tsc = __builtin_ia32_rdtsc();
  const Uint64 ns = SDL_GetTicksNS();
  if (tsc0 == 0) {
    tsc0 = tsc;
    ns0 = ns;
  }
  static double msPerCycle;
  if (ns - ns0 > 1000000000ull && msPerCycle == 0.0) {
    msPerCycle = (double)(ns - ns0) / 1e6 / (double)(tsc - tsc0);
  }
  return msPerCycle > 0.0 ? (double)cycles * msPerCycle : -1.0;
#else
  struct timespec ts;
  return clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) == 0 ? (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec / 1e6 : -1.0;
#endif
}

static double s_gameCpuMs = -1.0; /* of the last frame's "game" */
static void spike_log(const Uint64 t[7], bool skip) {
  static double limitMs = -1.0;
  static uint32_t pipelines, lines;
  static uint64_t dvdNs, dvdBytes, lockNs, texNew, texBytes;
  const AuroraStats* stats = aurora_get_stats();
  uint64_t lockNow = mkgp2pc_perf_lock_wait_ns();
  uint64_t tex[3];
  mkgp2pc_texture_counts(tex);
  if (limitMs < 0.0) {
    const char* text = getenv("MKGP2PC_SPIKE_MS");
    limitMs = text != NULL ? strtod(text, NULL) : 25.0;
  }
#define MS(a, b) ((double)((b) - (a)) / 1e6)
  if (!skip && limitMs > 0.0 && t[0] != 0 && MS(t[0], t[6]) > limitMs && lines < 20000) {
    double slept = MS(t[3], t[4]);
    double late = slept - (double)s_limitWanted / 1e6;
    lines++;
    fprintf(stderr,
            "spike: retrace %u frame %.1f ms: game %.1f end %.1f events %.1f sleep %.1f (late %.1f) retrace %.1f "
            "begin %.1f | pipelines +%u (%u waiting) textures +%u (%u KB) disc %.1f ms %u KB lock %.1f ms cpu %.1f ms%s%s\n",
            (unsigned)s_retrace, MS(t[0], t[6]), MS(t[0], t[1]), MS(t[1], t[2]), MS(t[2], t[3]), slept,
            late > 0.0 ? late : 0.0, MS(t[4], t[5]), MS(t[5], t[6]), (unsigned)(stats->createdPipelines - pipelines),
            (unsigned)stats->queuedPipelines, (unsigned)(tex[0] - texNew), (unsigned)((tex[1] - texBytes) >> 10),
            (double)(mkgp2pc_perf_dvd_ns - dvdNs) / 1e6,
            (unsigned)((mkgp2pc_perf_dvd_bytes - dvdBytes) >> 10), (double)(lockNow - lockNs) / 1e6, s_gameCpuMs,
            s_drawsWait ? " [loading]" : "", s_fast || s_fastHeld ? " [full speed]" : "");
  }
#undef MS
  pipelines = stats->createdPipelines;
  texNew = tex[0];
  texBytes = tex[1];
  dvdNs = mkgp2pc_perf_dvd_ns;
  dvdBytes = mkgp2pc_perf_dvd_bytes;
  lockNs = lockNow;
}

/*
 * Shaders before the game. Aurora queues every pipeline of its list
 * (pipeline_cache.db, merged at each start with initial_pipeline_cache.db
 * from the executable's folder) for its pipeline thread when it starts. The
 * game is held at its first retraces until the rows for the title and the
 * menus are made (first_frame_used 0, pipeline_cover.py --sets screens); the
 * others follow behind them, and list_wait holds the loading of a race until
 * all are there, so that no listed pipeline is compiled while a race runs. With the
 * compiled blobs in dawn_cache.db this is a second or less; without them (first
 * start on a machine, new driver) every pipeline is compiled, 60 to 90 ms
 * each on D3D12, on up to four threads (shader_threads.h, docs/port/start_time.md). The title bar counts down meanwhile.
 * MKGP2PC_WHOLE_LIST=1 waits for all of it here.
 * MKGP2PC_NO_SHADER_WAIT=1 lets the game start at once as before.
 */
int mkgp2pc_shader_thread_count(void);
unsigned mkgp2pc_shaders_left_out(void);
void mkgp2pc_list_held(int held);           /* Aurora's pipeline_cache.cpp, as changed in CMakeLists.txt */
unsigned mkgp2pc_list_first_left(void);
int mkgp2pc_linkflow_starting(void);        /* port/platform/triforce/linkflow.c */
int mkgp2pc_netlink_enabled(void);          /* port/platform/triforce/netlink.c */
void mkgp2pc_ui_held(int what, int race, unsigned done, unsigned total); /* port_ui.cpp */

/* Waits, between two frames of the game, for the list, or only for what the
 * title and the menus draw with. After half a second the picture shows how
 * far it is (the last one stays behind it), and the title bar too. */
static void list_hold(int race, int firstOnly) {
  const AuroraStats* stats = aurora_get_stats();
  const Uint64 start = SDL_GetTicksNS();
  Uint64 moved = start, shown = start;
  const unsigned total = firstOnly ? mkgp2pc_list_first_left() : stats->queuedPipelines;
  uint32_t last = stats->queuedPipelines;
  char* title = NULL;
  for (;;) {
    const unsigned left = firstOnly ? mkgp2pc_list_first_left() : stats->queuedPipelines;
    const uint32_t queued = stats->queuedPipelines;
    const Uint64 now = SDL_GetTicksNS();
    if (left == 0) {
      break;
    }
    if (queued != last) {
      last = queued;
      moved = now;
    } else if (now - moved > 20000000000ull) {
      fprintf(stderr, "shaders: no progress for 20 s with %u left; the game goes on without waiting\n", left);
      break;
    }
    if (now - start > 500000000ull && now - shown > 100000000ull) {
      shown = now;
      if (s_window != NULL) {
        char text[160];
        if (title == NULL) {
          title = SDL_strdup(SDL_GetWindowTitle(s_window));
        }
        snprintf(text, sizeof(text), "%s - preparing shaders, %u left", title != NULL ? title : "mkgp2-pc", left);
        SDL_SetWindowTitle(s_window, text);
      }
      if (!s_inFrame && aurora_begin_frame()) {
        mkgp2pc_ui_held(0, race, total > left ? total - left : 0, total);
        aurora_end_frame();
      }
    }
    pump_events();
    SDL_Delay(5);
  }
  if (s_window != NULL && title != NULL) {
    SDL_SetWindowTitle(s_window, title);
  }
  SDL_free(title);
}

static unsigned s_hiresLiveFrames; /* hires_wait: frames of the running race, its loading included */
static Uint64 s_listFrom; /* when the game began with a part of the list left, 0 once it is through */
static bool shader_wait_off(void) {
  static int off = -1;
  if (off < 0) {
    off = getenv("MKGP2PC_NO_SHADER_WAIT") != NULL;
    if (off) {
      mkgp2pc_list_held(0);
    }
  }
  return off != 0;
}
static void shader_wait(void) {
  const bool off = shader_wait_off();
  const AuroraStats* stats = aurora_get_stats();
  uint32_t first = stats->queuedPipelines;
  if (s_listFrom != 0 && mkgp2pc_list_first_left() == 0) {
    return; /* waited for at the retrace before */
  }
  if (off || first == 0) {
    static bool said;
    if (!off && !said) {
      /* Say so, or a log without a "shaders:" line cannot be told from a
         start where the wait never ran. */
      fprintf(stderr, "shaders: nothing to prepare at retrace %u (%u pipelines ready)\n",
              s_retrace, stats->createdPipelines);
    }
    said = true;
    return;
  }
  Uint64 start = SDL_GetTicksNS();
  list_hold(0, 1);
  const uint32_t left = stats->queuedPipelines;
  mkgp2pc_list_held(0);
  fprintf(stderr, "shaders: %u pipelines prepared before the game in %.1f s, %d threads; %u left to the title and the menus\n",
          (unsigned)(first - left) - mkgp2pc_shaders_left_out(), (double)(SDL_GetTicksNS() - start) / 1e9,
          mkgp2pc_shader_thread_count(), (unsigned)left);
  s_listFrom = left != 0 ? SDL_GetTicksNS() : 0;
}

/* Every frame, outside one. The rest of the list is made behind the title and
 * the menus; the race is where a missing pipeline shows (a stall, or a part
 * of the picture left out), so its loading does not end before the list is
 * through. A play of several cabinets cannot be held (see hires_wait), so
 * the whole list is waited for as soon as the network is chosen, before the
 * copy meets the others. */
static void list_wait(void) {
  const AuroraStats* stats = aurora_get_stats();
  const bool live = race_live();
  const uint32_t left = stats->queuedPipelines;
  if (s_inFrame || (left == 0 && s_listFrom == 0) || shader_wait_off()) {
    return;
  }
  static int whole = -1; /* MKGP2PC_WHOLE_LIST=1: all of it before the title, as before 2027-01-02 */
  if (whole < 0) {
    whole = getenv("MKGP2PC_WHOLE_LIST") != NULL;
  }
  const bool early = (whole && s_listFrom != 0) || mkgp2pc_linkflow_starting() || (mkgp2pc_netlink_enabled() && s_listFrom != 0);
  if (left != 0 && !mkgp2pc_nav_linked_play() && (live ? s_hiresLiveFrames <= 120 : early)) {
    const Uint64 start = SDL_GetTicksNS();
    stand_still(true);
    mkgp2pc_list_held(1);
    list_hold(live, 0);
    mkgp2pc_list_held(0);
    const double took = (double)(SDL_GetTicksNS() - start) / 1e9;
    if (took > 0.05) {
      fprintf(stderr, "shaders: %s held %.1f s at retrace %u for the last %u pipelines\n",
              live ? "race loading" : whole ? "the start" : "network play", took, (unsigned)s_retrace, (unsigned)left);
    }
  }
  if (stats->queuedPipelines == 0 && s_listFrom != 0) {
    fprintf(stderr, "shaders: the whole list ready at retrace %u, %.1f s after the game began; %u left out\n", (unsigned)s_retrace,
            (double)(SDL_GetTicksNS() - s_listFrom) / 1e9, mkgp2pc_shaders_left_out());
    s_listFrom = 0;
  }
}

/* The stall watch. The spike log says how long the game's own part of a
   frame took but not where; a stall there that is neither pipelines nor the
   disc leaves no trace. A second thread looks every 20 ms at when the game
   last left VIWaitForRetrace and, once that is longer ago than
   MKGP2PC_STALL_MS (150; 0 turns the watch off), writes every thread's stack
   to dumps/stall_<retrace>/stacks.txt, at most 20 times a run. Only the time
   between two calls of VIWaitForRetrace is watched, so pauses, dumps and
   the shader hold at the start do not count. */
void mkgp2pc_diag_prepare(void);
void mkgp2pc_diag_stall(const char* dir, const char* why);
/* s_stallBeat (declared above disc_box): ms tick the game got control at, 0: not watched */
static SDL_AtomicInt s_stallRetrace;
static int s_stallMs = -1;

static int SDLCALL stall_thread(void* arg) {
  int written = 0, reported = 0, asleep = 0, asleepPump = 0;
  bool hung = false;
  unsigned rounds = 0;
  (void)arg;
  mkgp2pc_diag_prepare();
  Uint64 last = SDL_GetTicks();
  while (true) {
    SDL_Delay(20);
    /* One reading of the clock for the whole round, compared with that of
     * the round before: wherever in the round the computer went to sleep,
     * the gap shows here before the game is called stuck. */
    const Uint64 look = SDL_GetTicks();
    const Uint64 slept = look - last;
    last = look;
    if (slept > 3000) {
      /* not the game's thread alone but the whole program stood still: the
       * computer slept, or something stopped it. No stall of the game's. */
      fprintf(stderr, "standstill: nothing of the program ran for %.1f s after retrace %d (the computer slept?)\n",
              (double)slept / 1000.0, SDL_GetAtomicInt(&s_stallRetrace));
      reported = asleep = SDL_GetAtomicInt(&s_stallBeat);
      asleepPump = SDL_GetAtomicInt(&s_pumpSince);
      continue;
    }
    if (rounds++ % 250 == 0) { /* every 5 s: the lowest point of the address space */
      unsigned long long left, largest;
      mkgp2pc_space(&left, &largest);
    }
    int beat = SDL_GetAtomicInt(&s_stallBeat), pump = SDL_GetAtomicInt(&s_pumpSince);
    int now = (int)(look & 0x7fffffff);
    /* or the event pump on its fiber (Windows) has not come back: there the
     * game's thread waits outside its frame, where the beat is 0 */
    const bool pumpStuck = pump != 0 && pump != asleepPump && now - pump >= 10000;
    if (!hung && ((beat != 0 && beat != asleep && now - beat >= 10000) || pumpStuck)) {
      const int since = pumpStuck ? now - pump : now - beat;
      /* Stuck for 10 s: no hitch but a game that hangs, and will be closed
       * from outside, leaving no crash folder. Once a run, a folder with what
       * a crash folder has for tracing it (docs/port/crash_trail.md): the
       * stacks, and the inputs, settings, backup memory and card at the
       * start, where the game was. The game's thread adds nothing to the
       * inputs while it stands. */
      const char* base = getenv("MKGP2PC_DUMP_DIR");
      char dir[512], why[128], where[400];
      if (base == NULL || *base == 0) {
        base = "dumps";
      }
      unsigned retrace = (unsigned)SDL_GetAtomicInt(&s_stallRetrace);
      SDL_CreateDirectory(base);
      snprintf(dir, sizeof(dir), "%s/hang_f%u", base, retrace);
      SDL_CreateDirectory(dir);
      snprintf(why, sizeof(why), "the game's thread has not reached the next retrace for %d s (after retrace %u)%s",
               since / 1000, retrace, pumpStuck ? ", in the event pump" : "");
      mkgp2pc_diag_stall(dir, why);
      dump_text(dir);
      mkgp2pc_where(where, sizeof(where), retrace);
      fprintf(stderr, "hang: after retrace %u the game is stuck for %d s, stacks, inputs and settings in %s; where: %s\n",
              retrace, since / 1000, dir, where);
      mkgp2pc_dump_verify(dir, "hang");
      fflush(stderr);
      hung = true;
      last = SDL_GetTicks(); /* writing takes a while */
    }
    if (written >= 20) {
      continue;
    }
    if (beat == 0 || beat == reported || now - beat < s_stallMs) {
      continue;
    }
    unsigned retrace = (unsigned)SDL_GetAtomicInt(&s_stallRetrace);
    const char* base = getenv("MKGP2PC_DUMP_DIR");
    char dir[512], why[128];
    if (base == NULL || *base == 0) {
      base = "dumps";
    }
    SDL_CreateDirectory(base);
    snprintf(dir, sizeof(dir), "%s/stall_f%u", base, retrace);
    SDL_CreateDirectory(dir);
    snprintf(why, sizeof(why), "the game's thread has not reached the next retrace for %d ms (after retrace %u)",
             now - beat, retrace);
    mkgp2pc_diag_stall(dir, why);
    char where[400];
    mkgp2pc_where(where, sizeof(where), retrace);
    fprintf(stderr, "stall: after retrace %u the game is stuck for %d ms, stacks in %s; where: %s\n", retrace, now - beat, dir,
            where);
    reported = beat;
    written++;
    last = SDL_GetTicks();
  }
  return 0;
}

static void stall_beat(bool gameRuns) {
  if (s_stallMs < 0) {
    const char* v = getenv("MKGP2PC_STALL_MS");
    s_stallMs = v != NULL ? atoi(v) : 150;
    if (s_stallMs > 0) {
      SDL_Thread* th = SDL_CreateThread(stall_thread, "stall watch", NULL);
      if (th != NULL) {
        SDL_DetachThread(th);
      } else {
        s_stallMs = 0;
      }
    }
  }
  if (s_stallMs > 0) {
    int now = (int)(SDL_GetTicks() & 0x7fffffff);
    SDL_SetAtomicInt(&s_stallRetrace, (int)s_retrace);
    SDL_SetAtomicInt(&s_stallBeat, gameRuns ? (now != 0 ? now : 1) : 0);
  }
}

/*
 * Race event count. Frame times say little where rendering is slow (the
 * cloud's software renderer), so this counts the things that make a frame
 * long on a real machine, wherever they happen while a race's objects exist
 * (g_frameHooks.begin set, from the course loading to the results):
 * pipelines compiled, texture data uploaded to the GPU (converted from the
 * game's formats first), new texture objects (Aurora reads each one's data
 * to find a texture made already), files converted
 * after loading (port/platform/data), reads from the disc, and blocks of
 * 64 KB and more taken from the game's heap. When the race ends one line
 * sums them up, split into the first two seconds (the race being set up)
 * and the rest:
 *
 *   race events: 9664 frames from retrace 2183 | start: pipelines +0
 *     upload 9120 KB textures +310 (9120 KB) files +40 disc 1599 reads
 *     3375 KB allocs 22 (1749 KB) | running: pipelines +1 upload 0 KB
 *     textures +0 (0 KB) files +0 disc 1171 reads 14330 KB allocs 5 (385 KB)
 *     in 1118 frames
 *
 * "in N frames": how many frames of the running race had any of these.
 * "hires +N (KB)" at the end: high-resolution pictures Aurora handed to the
 * GPU (MKGP2PC_HIRES; 0 when they all came before the race, as they should).
 * MKGP2PC_HITCH_LOG=1 also writes one "hitch:" line for every frame of a
 * race with any of them, with the file opened last, and the automatic
 * driver's items and drifts ("autodrive:" lines, control.c) to go with them
 * (census.md 123).
 */
extern struct {
  void* begin;
  void* end;
} g_frameHooks;
static bool race_live(void) { return g_frameHooks.begin != NULL; }
extern char mkgp2pc_perf_dvd_last[64];                                  /* port/nogfx/dvd_min.c */
extern uint64_t mkgp2pc_perf_dvd_reads;                                 /* port/nogfx/dvd_min.c */
extern uint64_t mkgp2pc_perf_big_allocs, mkgp2pc_perf_big_alloc_bytes; /* gx_shim.cpp */
void mkgp2pc_texture_counts(uint64_t out[3]);                           /* gx_shim.cpp */
void mkgp2pc_hires_frame(uint64_t out[3]);                              /* gx_shim.cpp */
static void hitch_log(void) {
  enum { PIPELINES, UPLOAD, TEXTURES, TEXTURE_BYTES, CONVERTED, READS, READ_BYTES, ALLOCS, ALLOC_BYTES, HIRES, HIRES_BYTES, N };
  enum { START_FRAMES = 120 };
  static int detail = -1;
  static bool racing;
  static unsigned frame, firstRetrace, eventFrames;
  static uint64_t last[N], start[N], running[N];
  uint64_t now[N], tex[3];
  if (detail < 0) {
    const char* e = getenv("MKGP2PC_HITCH_LOG");
    detail = e != NULL && *e != 0 && strcmp(e, "0") != 0;
  }
  mkgp2pc_texture_counts(tex);
  now[PIPELINES] = aurora_get_stats()->createdPipelines;
  /* texture data handed to the GPU in the frame the rendering thread
   * finished last. The value stays as it is until a later frame uploads
   * something (seen 400 to 700 frames unchanged), so only a change is
   * added: two frames in a row that upload exactly as much count once. */
  {
    static uint32_t seenUpload;
    uint32_t u = aurora_get_stats()->lastTextureUploadSize;
    now[UPLOAD] = last[UPLOAD] + (u != seenUpload ? u : 0);
    seenUpload = u;
  }
  now[TEXTURES] = tex[0];
  now[TEXTURE_BYTES] = tex[1];
  now[CONVERTED] = tex[2];
  now[READS] = mkgp2pc_perf_dvd_reads;
  now[READ_BYTES] = mkgp2pc_perf_dvd_bytes;
  now[ALLOCS] = mkgp2pc_perf_big_allocs;
  now[ALLOC_BYTES] = mkgp2pc_perf_big_alloc_bytes;
  {
    /* Aurora's count is of its last frame; a change is added, as above */
    static uint64_t seen[2];
    uint64_t h[3];
    mkgp2pc_hires_frame(h);
    now[HIRES] = last[HIRES] + (h[0] != seen[0] || h[1] != seen[1] ? h[0] : 0);
    now[HIRES_BYTES] = last[HIRES_BYTES] + (h[0] != seen[0] || h[1] != seen[1] ? h[1] : 0);
    seen[0] = h[0], seen[1] = h[1];
  }
  bool live = g_frameHooks.begin != NULL;
  if (live && !racing) {
    racing = true;
    frame = eventFrames = 0;
    firstRetrace = (unsigned)s_retrace;
    memset(start, 0, sizeof(start));
    memset(running, 0, sizeof(running));
  } else if (racing) {
    uint64_t d[N];
    bool any = false;
    for (int i = 0; i < N; i++) {
      d[i] = now[i] - last[i];
      (frame < START_FRAMES ? start : running)[i] += d[i];
    }
    any = d[PIPELINES] || d[UPLOAD] || d[TEXTURES] || d[CONVERTED] || d[READS] || d[ALLOCS] || d[HIRES];
    if (any && frame >= START_FRAMES) {
      eventFrames++;
    }
    if (any && detail) {
      fprintf(stderr,
              "hitch: race frame %u retrace %u | pipelines +%u upload %u KB textures +%u (%u KB) files +%u disc %u reads %u KB (%s) "
              "allocs %u (%u KB) hires +%u (%u KB)\n",
              frame, (unsigned)s_retrace, (unsigned)d[PIPELINES], (unsigned)(d[UPLOAD] >> 10), (unsigned)d[TEXTURES],
              (unsigned)(d[TEXTURE_BYTES] >> 10), (unsigned)d[CONVERTED], (unsigned)d[READS],
              (unsigned)(d[READ_BYTES] >> 10), mkgp2pc_perf_dvd_last, (unsigned)d[ALLOCS],
              (unsigned)(d[ALLOC_BYTES] >> 10), (unsigned)d[HIRES], (unsigned)(d[HIRES_BYTES] >> 10));
    }
    frame++;
    if (!live) {
      racing = false;
      char part[2][240];
      for (int k = 0; k < 2; k++) {
        const uint64_t* c = k == 0 ? start : running;
        snprintf(part[k], sizeof(part[k]),
                 "pipelines +%u upload %u KB textures +%u (%u KB) files +%u disc %u reads %u KB allocs %u (%u KB) hires +%u (%u KB)",
                 (unsigned)c[PIPELINES], (unsigned)(c[UPLOAD] >> 10), (unsigned)c[TEXTURES], (unsigned)(c[TEXTURE_BYTES] >> 10),
                 (unsigned)c[CONVERTED], (unsigned)c[READS], (unsigned)(c[READ_BYTES] >> 10), (unsigned)c[ALLOCS],
                 (unsigned)(c[ALLOC_BYTES] >> 10), (unsigned)c[HIRES], (unsigned)(c[HIRES_BYTES] >> 10));
      }
      fprintf(stderr, "race events: %u frames from retrace %u | start: %s | running: %s in %u frames\n", frame,
              firstRetrace, part[0], part[1], eventFrames);
    }
  }
  memcpy(last, now, sizeof(last));
}

/*
 * High-resolution textures before the race (gx_shim.cpp, "Loading a file's
 * textures when the file is opened"). In each frame the textures of the
 * files opened since are asked for (hires_ask, inside a frame, because a
 * texture made in Aurora is recorded into the frame). While the game is not
 * racing (not in a race, or in the first 120 frames of one, the course
 * loading) the game is then held, between two of its frames, until Aurora
 * has loaded them all and handed them to the GPU, so that none is first
 * handed over while the race runs. Meanwhile frames without anything new
 * are made, each showing the game's last picture again and taking up to
 * 12 MB of textures. The title bar counts down; 20 s without progress lets
 * the game go on. In a linked play there is no hold: the other copies
 * give up on one that sends nothing for 180 polls, which at full speed
 * (F10) is much less than 3 s. The textures still come over during the
 * loading frames, a frame's worth at a time (a linked race at real speed
 * handed over 0 KB while running, census.md 84).
 */
unsigned mkgp2pc_hires_ask(int racing, int demo); /* gx_shim.cpp */
unsigned mkgp2pc_hires_pending(void); /* gx_shim.cpp */
static unsigned s_hiresAsked;
unsigned mkgp2pc_race_files_ahead(int demo); /* gx_shim.cpp */
static void hires_ask(void) {
  static bool askedLater;
  bool live = g_frameHooks.begin != NULL;
  if (!live) {
    askedLater = false;
  }
  if (s_inFrame) {
    int flow = mkgp2pc_nav_current_flow();
    int demo = flow != MKGP2PC_FLOW_RACE && flow != MKGP2PC_FLOW_CHALLENGE; /* the attract loop's race */
    s_hiresAsked += mkgp2pc_hires_ask(live && s_hiresLiveFrames > 120, demo);
    if (live && !askedLater && s_hiresLiveFrames <= 120 && (!demo || s_hiresLiveFrames >= 60)) {
      /* the files the race opens late, the result screen's (the flow
       * becomes the race's some 20 frames into the loading; still the
       * attract loop's at frame 60: its demo race) */
      askedLater = true;
      s_hiresAsked += mkgp2pc_race_files_ahead(demo);
    }
  }
}
/* Textures of the files loaded since, made ahead of their first draw in the
 * frames of a loading scene: outside a race 3 ms a frame, in a race's first
 * 120 frames (the course loading, no karts drawn yet) 8 ms; later in the race
 * what is left is dropped (gx_shim.cpp, "Textures made while loading"). */
unsigned mkgp2pc_tex_ahead(double budgetMs); /* gx_shim.cpp */
void mkgp2pc_tex_ahead_drop(void);          /* gx_shim.cpp */
static void tex_ahead(void) {
  bool live = g_frameHooks.begin != NULL;
  if (!s_inFrame) {
    return;
  }
  if (live && s_hiresLiveFrames > 120) {
    mkgp2pc_tex_ahead_drop();
    return;
  }
  mkgp2pc_tex_ahead(live ? 8.0 : 3.0);
}
void mkgp2pc_hires_maker(int racing); /* gx_shim.cpp */
static void hires_wait(void) {
  bool live = g_frameHooks.begin != NULL;
  mkgp2pc_hires_maker(live);
  s_hiresLiveFrames = live ? s_hiresLiveFrames + 1 : 0;
  if (s_hiresAsked == 0 || s_inFrame) {
    return;
  }
  unsigned left = mkgp2pc_hires_pending();
  if ((live && s_hiresLiveFrames > 120) || left == 0 || mkgp2pc_netlink_enabled()) {
    /* in the race, linked: handed over as before, up to 12 MB a frame */
    fprintf(stderr, "hires: %u textures of the opened files asked for, %u left at retrace %u%s, not held\n", s_hiresAsked, left,
            (unsigned)s_retrace, live ? " (race loading)" : "");
    s_hiresAsked = 0;
    return;
  }
  Uint64 start = SDL_GetTicksNS(), moved = start, titled = 0;
  const unsigned total = left;
  unsigned last = left, frames = 0;
  char* title = NULL;
  stand_still(true);
  while (left != 0) {
    Uint64 now = SDL_GetTicksNS();
    if (left != last) {
      last = left;
      moved = now;
    } else if (now - moved > 20000000000ull) {
      fprintf(stderr, "hires: no progress for 20 s with %u left; the game goes on without waiting\n", left);
      break;
    }
    if (s_window != NULL && now - start > 300000000ull && now - titled > 200000000ull) {
      char text[160];
      if (title == NULL) {
        title = SDL_strdup(SDL_GetWindowTitle(s_window));
      }
      titled = now;
      snprintf(text, sizeof(text), "%s - loading textures, %u left", title != NULL ? title : "mkgp2-pc", left);
      SDL_SetWindowTitle(s_window, text);
    }
    if (aurora_begin_frame()) {
      if (now - start > 500000000ull) {
        mkgp2pc_ui_held(1, live, total > left ? total - left : 0, total);
      }
      aurora_end_frame(); /* hands over what Aurora's threads have loaded */
      frames++;
    } else {
      SDL_Delay(5);
    }
    pump_events();
    left = mkgp2pc_hires_pending();
  }
  if (s_window != NULL && title != NULL) {
    SDL_SetWindowTitle(s_window, title);
  }
  SDL_free(title);
  fprintf(stderr, "hires: %u textures of the opened files ready at retrace %u%s, held %.2f s (%u frames)\n",
          s_hiresAsked, (unsigned)s_retrace, live ? " (race loading)" : "", (double)(SDL_GetTicksNS() - start) / 1e9,
          frames);
  s_hiresAsked = 0;
}

/* The game stands still while it is paused (P, the control port) or the
 * port's menu is open without the game's own frames (MKGP2PC_MENU=plain):
 * the window, the menu and the control port are served here. The sound
 * and the clock stand still with the game (audio_musyx.c, os_min.c). */
static void hold_while_stopped(bool menuFrame) {
  stand_still(menuFrame || (s_paused && !s_step) || (mkgp2pc_menu_is_open() && !s_menuByGame && !s_menuLive));
  while ((s_paused && !s_step) || (mkgp2pc_menu_is_open() && !s_menuByGame && !s_menuLive)) {
    fullscreen_frame(); /* Alt+Enter while the game stands */
    if (mkgp2pc_menu_is_open() || s_fsReport.retrace >= 0) {
      /* The game's last picture stays (it is the copy the game made of its
       * frame buffer); each pass presents it again with the menu on top.
       * Paused without the menu, the same for the 90 frames after a switch
       * of full screen, so that the window of the new size is not left
       * empty. */
      if (!s_inFrame) {
        s_inFrame = aurora_begin_frame();
      }
      if (s_inFrame) {
        if (mkgp2pc_menu_is_open()) {
          mkgp2pc_menu_draw();
        }
        aurora_end_frame();
        s_inFrame = false;
      }
      fullscreen_report(0.0);
    }
    SDL_Delay(10);
    pump_events();
    dump_poll();
    mkgp2pc_control_tick(s_retrace + 1, 0);
  }
}

void mkgp2pc_ni_mode_frame(void); /* gekko_math.c */

void VIWaitForRetrace(void) {
  static Uint64 lastReturn;
  static double lastCpu = -1.0;
  Uint64 t[7];
  bool skip = s_paused || s_dumpWanted || s_shotWait != 0 || mkgp2pc_menu_is_open();
  bool menuFrame = s_menuFrame;
  s_menuFrame = false;
  if (mkgp2pc_menu_is_open() && s_menuByGame && !menuFrame && ++s_menuUnserved > 3) {
    /* the game is in a loop that does not come by its main loop's top */
    s_menuByGame = false;
  }
  if (!menuFrame) {
    static unsigned ticks;
    unsigned now = mkgp2pc_nav_flow_ticks();
    s_mainLoopRuns = now != ticks;
    ticks = now;
  }
  t[0] = lastReturn;
  t[1] = SDL_GetTicksNS();
  {
    const double cpu = mkgp2pc_thread_cpu_ms();
    s_gameCpuMs = lastCpu >= 0.0 && cpu >= 0.0 ? cpu - lastCpu : -1.0;
  }
  stall_beat(false);
  mkgp2pc_ni_mode_frame();
  const bool held = frame_held(menuFrame);
  if (s_inFrame && !mkgp2pc_skip_draw && !held) {
    /* A frame without a display copy (none seen so far) is taken here. */
    start_wanted_shot();
    dump_files();
    mkgp2pc_shadow_record_frame();
    mkgp2pc_gxlog_frame_end();
    mkgp2pc_debug_overlay_draw();
    if (s_menuLive && mkgp2pc_menu_is_open()) {
      mkgp2pc_menu_draw(); /* over the running game (MKGP2PC_LINK_NOSTOP) */
    }
    aurora_end_frame();
    mkgp2pc_gxlog_frame_next();
    s_inFrame = false;
  }
  static int s_flow = -1, s_scene = -1, s_linkError = 0;
  int flow = mkgp2pc_nav_current_flow();
  if ((flow != s_flow || mkgp2pc_nav_current_scene() != s_scene || mkgp2pc_nav_link_error_shown() != s_linkError) &&
      !s_inFrame) {
    /* the trail of screens in the log (docs/port/crash_trail.md) */
    char where[400];
    s_scene = mkgp2pc_nav_current_scene();
    s_linkError = mkgp2pc_nav_link_error_shown();
    mkgp2pc_where(where, sizeof(where), (unsigned)s_retrace);
    fprintf(stderr, "where: %s\n", where);
  }
  if (flow != s_flow && !s_inFrame) {
    if (flow == MKGP2PC_FLOW_MENU || s_flow == MKGP2PC_FLOW_RACE || s_flow == MKGP2PC_FLOW_CHALLENGE) {
      mkgp2pc_space_report();
      mkgp2pc_gpu_report();
    }
    s_flow = flow;
    if (flow == MKGP2PC_FLOW_MENU) { /* what grows from game to game, docs/port/soak.md */
      pace_report(1, "outside races");
      Mkgp2pcUsage u;
      mkgp2pc_usage(&u);
      fprintf(stderr, "usage: address space %llu MB taken, %llu MB free, %llu MB in one piece; private %llu MB; %d threads, %d handles\n",
              u.spaceUsed >> 20, u.spaceFree >> 20, u.spaceLargest >> 20, u.privateBytes >> 20, u.threads, u.handles);
    }
    if (flow != MKGP2PC_FLOW_RACE && flow != MKGP2PC_FLOW_CHALLENGE) {
      mkgp2pc_hires_flow_changed();
    }
  }
  hires_wait();
  list_wait();
  t[2] = SDL_GetTicksNS();
  pump_events();
  dump_poll();
  s_step = false;
  mkgp2pc_control_tick(s_retrace + 1, !menuFrame);
  skip |= s_paused;
  hold_while_stopped(menuFrame);
  stand_still(menuFrame);
  mkgp2pc_audio_frame();
  t[3] = SDL_GetTicksNS();
  frame_limit();
  t[4] = SDL_GetTicksNS();
  if (s_limitWanted != 0 && !menuFrame) {
    /* The window's events once more after the sleep: a key, button, wheel
     * or pedal change that came during it reaches the game in this frame
     * (keyboard_tick below), not one frame later. The cabinet's I/O board
     * likewise samples its inputs when the game asks, after the retrace. */
    pump_events();
    if ((s_paused && !s_step) || (mkgp2pc_menu_is_open() && !s_menuByGame && !s_menuLive)) {
      /* a pause that came in now stops the game before this frame, as one
       * from the first pass does, not one frame later */
      skip = true;
      hold_while_stopped(false);
      stand_still(false);
    }
  }
  if (menuFrame) {
    /* A frame of the stopped game: no retrace is counted and the inputs
     * are not read, so that a recording of the inputs does not see the time
     * spent in the menu. The game's retrace callbacks do run: its video
     * library hands its display buffers on in them, and without that it
     * stops copying frames to the display. */
    {
      int level = OSDisableInterrupts();
      if (s_pre) {
        s_pre(s_retrace);
      }
      if (s_post) {
        s_post(s_retrace);
      }
      OSRestoreInterrupts(level);
    }
    if (!s_inFrame) {
      s_inFrame = aurora_begin_frame();
      begin_frame_state();
      fullscreen_frame(); /* Alt+Enter works while the game stands (menu, pause) */
      wide_frame();
    }
    fullscreen_report(0.0);
    mkgp2pc_skip_draw = false;
    lastReturn = SDL_GetTicksNS();
    stall_beat(true);
    return;
  }
  int level = OSDisableInterrupts();
  s_retrace++;
  mkgp2pc_os_retrace = s_retrace;
  mkgp2pc_frame_trace(s_retrace);
  window_size_check();
  mkgp2pc_script_tick(s_retrace);
  mkgp2pc_mediaboard_tick();
  keyboard_tick();
  /* the strings of the frame just shown are done with; the game's debug
   * byte follows the switch before the next frame reads it */
  mkgp2pc_debug_overlay_clear();
  mkgp2pc_debug_frame();
  if (s_pre) {
    s_pre(s_retrace);
  }
  if (s_post) {
    s_post(s_retrace);
  }
  OSRestoreInterrupts(level);
  if (s_frameLimit >= 0 && (long)s_retrace >= s_frameLimit) {
    quit_now();
  }
  if (s_retrace <= 3) {
    shader_wait();
    skip = true;
  }
  t[5] = SDL_GetTicksNS();
  if (!s_inFrame) {
    s_inFrame = aurora_begin_frame();
    begin_frame_state();
    fullscreen_frame();
    ssaa_frame();
    wide_frame();
  }
  {
    static long lose = -2; /* MKGP2PC_LOSE_DEVICE=<retrace>, for tests */
    if (lose == -2) {
      const char* v = getenv("MKGP2PC_LOSE_DEVICE");
      lose = v != NULL ? strtol(v, NULL, 10) : -1;
    }
    if (lose >= 0 && (long)s_retrace == lose) {
      mkgp2pc_device_lose();
    }
  }
  hires_ask();
  tex_ahead();
  if (!held) {
    mkgp2pc_skip_draw = s_inFrame && !show_next_frame();
  }
  t[6] = lastReturn = SDL_GetTicksNS();
  lastCpu = mkgp2pc_thread_cpu_ms();
  {
    static unsigned raceFrames;
    bool live = g_frameHooks.begin != NULL;
    if (!live && raceFrames != 0) {
      pace_report(0, "race");
    }
    raceFrames = live ? raceFrames + 1 : 0;
    if (s_limitOn && !skip && t[0] != 0) {
      pace_note(live && raceFrames > 120 ? 0 : 1, t[6] - t[0], t[4] - t[3]);
    }
  }
  display_check();
  spike_log(t, skip);
  fullscreen_report(t[0] != 0 ? (double)(t[6] - t[0]) / 1e6 : 0.0);
  hitch_log();
  stall_beat(true);
  if (s_standWanted != 0) {
    fprintf(stderr, "script: standing still for %u ms at retrace %u\n", s_standWanted, (unsigned)s_retrace);
    SDL_Delay(s_standWanted);
    s_standWanted = 0;
  }
  if (s_hangWanted) {
    fprintf(stderr, "script: hang at retrace %u\n", (unsigned)s_retrace);
    fflush(stderr);
    for (volatile int spin = 1; spin;) {
    }
  }
}
