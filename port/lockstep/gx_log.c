/* The port's side of gx_calls.h: the GX functions of the lockstep build,
 * which has no renderer, note their arguments while a call is compared. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "gx_calls.h"

int lockstep_logging(void); /* lockstep.c */
GxLog mkgp2pc_gx_port;

static const char* const s_args[] = {
#define X(name, args) args,
    GX_CALLS(X, X)
#undef X
};

enum {
#define X(name, args) k_##name,
  GX_CALLS(X, X)
#undef X
};
static void words(GxLog* l, uint32_t at, int size, int count) {
  for (int i = 0; i < count; i++) {
    uint32_t v = 0;
    if (at) memcpy(&v, (void*)(uintptr_t)(at + i * size), size);
    gx_put(l, v);
  }
}

/*
 * MKGP2PC_GX_RECORD=FILE, without the comparison: every MKGP2PC_GX_EVERYth
 * frame (300) goes to FILE.<process> for port/tools/gx_check.py: 'GXFR', the frame's
 * number, the words that follow, then the entries. First the last call for
 * each register or slot before that frame, in their order, so that the
 * frame can be played without what came before.
 */
static FILE* s_file;
static int s_every = 300, s_frame;
static GxLog s_kept;
typedef struct Last { uint32_t key, key2, seq; uint32_t* w; int n; } Last;
static Last* s_last[4096]; /* open addressing */
static uint32_t s_seq;
static int record_on(void) {
  static int on = -1;
  if (on < 0) {
    const char *file = getenv("MKGP2PC_GX_RECORD"), *every = getenv("MKGP2PC_GX_EVERY");
    if (file) { /* a play may start the game several times */
      char name[600];
      snprintf(name, sizeof name, "%s.%d", file, (int)getpid());
      s_file = fopen(name, "wb");
    }
    if (every) s_every = atoi(every);
    on = s_file != NULL;
  }
  return on;
}
static int by_seq(const void* a, const void* b) {
  const Last *x = *(Last* const*)a, *y = *(Last* const*)b;
  return x->seq < y->seq ? -1 : x->seq > y->seq;
}
/* An image with a palette shorter than 256 colours must not use more: the
 * console would show what its texture memory held before, Aurora something else. */
static void palette_check(int k, const uint32_t* w) {
  static uint32_t colours[64], loaded[4], told[64]; /* (at the next draw: the palette may come after the image) */
  if (k == k_GXLoadTlut) colours[w[3] & 63] = w[2] & 0xFFFF;
  if (k == k_GXLoadTexObj && w[2] == 9) memcpy(loaded, w, sizeof loaded);
  if (k != k_GXBegin && k != k_GXCallDisplayList || !loaded[0]) return;
  uint32_t at = loaded[0], n = colours[loaded[3] >> 24 & 63], most = 0;
  uint32_t size = ((loaded[1] & 0xFFFF) + 7 & ~7u) * ((loaded[1] >> 16) + 3 & ~3u);
  loaded[0] = 0;
  if (n >= 256 || n == 0) return;
  for (int i = 0; i < 64; i++) {
    if (told[i] == at) return;
    if (!told[i]) { told[i] = at; break; }
  }
  for (uint32_t i = 0; i < size; i++) if (((uint8_t*)(uintptr_t)at)[i] > most) most = ((uint8_t*)(uintptr_t)at)[i];
  fprintf(stderr, "gx record: image %08x with %u colours uses %u%s\n", at, n, most + 1, most >= n ? " (TOO MANY)" : "");
}
static void record(int k, const char* args, const GxLog* e) {
  if (k >= k_sndFXStartEx) return;
  if (s_frame % s_every == 0) for (int i = 0; i < e->n; i++) gx_put(&s_kept, e->w[i]);
  palette_check(k, e->w + 1);
  /* the slot: the word after what a pointer pointed to, else the first (and
   * the second of GXSetVtxAttrFmt) */
  int at = 1;
  if (args[0] == 't' || args[0] == 'm') at = 1 + atoi(args + 1);
  else if (args[0] == 'N') at = 10;
  else if (args[0] == 'M') at = e->n - 2;
  uint32_t key = (uint32_t)k << 16 | (at < e->n && args[0] == 'i' || at > 1 && at < e->n ? e->w[at] & 0xFFFF : 0);
  uint32_t key2 = args[0] == 'i' && args[1] == 'i' && strcmp(args, "iiiib") == 0 ? e->w[2] : 0;
  if (k >= k_GXInitTexObj && k <= k_GXInitLightSpot || k == k_GXBegin || k == k_GXCallDisplayList || k == k_GXCopyTex || k == k_GXCopyDisp) {
    /* no state */
  } else if (args[0] != 0 && !(k >= k_GXParam1u8 && k < k_GXParam1u8 + 4)) {
    unsigned h = (key * 2654435761u ^ key2 * 40503u) >> 20;
    while (s_last[h] && (s_last[h]->key != key || s_last[h]->key2 != key2)) h = (h + 1) & 4095;
    if (!s_last[h]) s_last[h] = calloc(1, sizeof(Last)), s_last[h]->key = key, s_last[h]->key2 = key2;
    Last* l = s_last[h];
    if (l->n != e->n) l->w = realloc(l->w, e->n * 4), l->n = e->n;
    memcpy(l->w, e->w, e->n * 4), l->seq = s_seq++;
  } else if (args[0] == 0) {
    unsigned h = key * 2654435761u >> 20;
    while (s_last[h] && s_last[h]->key != key) h = (h + 1) & 4095;
    if (!s_last[h]) s_last[h] = calloc(1, sizeof(Last)), s_last[h]->key = key, s_last[h]->w = malloc(4), s_last[h]->n = 1;
    s_last[h]->w[0] = e->w[0], s_last[h]->seq = s_seq++;
  }
  if (k != k_GXCopyDisp) return;
  if (s_frame % s_every == 0) {
    uint32_t head[3] = {0x47584652, (uint32_t)s_frame, (uint32_t)s_kept.n};
    fwrite(head, 4, 3, s_file), fwrite(s_kept.w, 4, s_kept.n, s_file), fflush(s_file);
  }
  if (++s_frame % s_every == 0) {
    static Last* all[4096];
    int n = 0;
    s_kept.n = 0;
    for (int i = 0; i < 4096; i++) if (s_last[i]) all[n++] = s_last[i];
    qsort(all, n, sizeof *all, by_seq);
    for (int i = 0; i < n; i++) for (int j = 0; j < all[i]->n; j++) gx_put(&s_kept, all[i]->w[j]);
    gx_put(&s_kept, 0xFFFFu << 16); /* the frame begins */
  }
}

__attribute__((used, force_align_arg_pointer)) void mkgp2pc_gx_note(int k, const uint32_t* a) {
  static GxLog scratch;
  int compared = lockstep_logging(), kept = !compared && record_on();
  if (!compared && !kept) return;
  GxLog* l = compared ? &mkgp2pc_gx_port : &scratch;
  if (kept) l->n = 0;
  int head = l->n;
  gx_put(l, 0);
  for (const char* s = s_args[k]; *s;) {
    char type = *s++;
    uint32_t v = *a++;
    int n = strtol(s, (char**)&s, 10);
    switch (type) {
    case 'h': gx_put(l, (uint16_t)v); break;
    case 'b': gx_put(l, (uint8_t)v); break;
    case 'm': case 't': words(l, v, 4, n); break;
    case 'k': words(l, v, 2, n); break;
    case 'B': words(l, v, 1, n); break;
    case 'N': for (int i = 0; i < 3; i++) words(l, v + 16 * i, 4, 3); break;
    case 'M': words(l, v, 4, a[1] == 1 ? 8 : 12); break;
    case 'C': for (int i = 0; i < 4; i++) gx_put(l, v >> (8 * i) & 0xFF); break;
    case 'S': gx_put(l, (uint16_t)v), gx_put(l, v >> 16), v = *a++, gx_put(l, (uint16_t)v), gx_put(l, v >> 16); break;
    case 'V': case 'W':
      for (const uint32_t* p = (const uint32_t*)(uintptr_t)v; p[0] != 0xFF && l->n < head + 200; p += type == 'V' ? 2 : 4) {
        gx_put(l, p[0]), gx_put(l, p[1]);
        if (type == 'W') gx_put(l, p[2]), gx_put(l, (uint8_t)p[3]);
      }
      break;
    default: gx_put(l, v);
    }
  }
  l->w[head] = (uint32_t)k << 16 | (l->n - head - 1);
  if (kept) record(k, s_args[k], l);
}

/* Objects of the game that the renderer's library would fill. Only the two
 * sides read them, so what each call was given is enough. */
typedef struct { uint32_t w[8]; } TexObj;
typedef struct { uint32_t w[3]; } TlutObj;
typedef struct { float attn[6], pos[3], dir[3]; uint32_t color, rest[3]; } LightObj;
void mkgp2pc_own_GXInitTexObj(TexObj* o, uint32_t data, uint16_t w, uint16_t h, uint32_t fmt, uint32_t s, uint32_t t, uint8_t mip) {
  *o = (TexObj){{data, w | (uint32_t)h << 16, fmt, s | t << 8 | (uint32_t)mip << 16}};
}
void mkgp2pc_own_GXInitTexObjCI(TexObj* o, uint32_t data, uint16_t w, uint16_t h, uint32_t fmt, uint32_t s, uint32_t t, uint8_t mip, uint32_t tlut) {
  mkgp2pc_own_GXInitTexObj(o, data, w, h, fmt, s, t, mip);
  o->w[3] |= tlut << 24;
}
void mkgp2pc_own_GXInitTexObjLOD(TexObj* o, uint32_t min, uint32_t mag, float lo, float hi, float bias, uint8_t clamp, uint8_t edge, uint32_t aniso) {
  o->w[4] = min | mag << 4 | (uint32_t)(clamp != 0) << 8 | (uint32_t)(edge != 0) << 9 | aniso << 12;
  memcpy(&o->w[5], &lo, 4), memcpy(&o->w[6], &hi, 4), memcpy(&o->w[7], &bias, 4);
}
void mkgp2pc_own_GXInitTlutObj(TlutObj* o, uint32_t data, uint32_t fmt, uint16_t n) { *o = (TlutObj){{data, fmt, n}}; }
void mkgp2pc_own_GXInitLightAttn(LightObj* o, float a, float b, float c, float d, float e, float f) {
  float v[6] = {a, b, c, d, e, f};
  memcpy(o->attn, v, sizeof v);
}
void mkgp2pc_own_GXInitLightSpot(LightObj* o, float cutoff, uint32_t fn) { o->attn[0] = cutoff, o->attn[1] = fn, o->attn[2] = -1; }
void mkgp2pc_own_GXInitLightDistAttn(LightObj* o, float dist, float bright, uint32_t fn) { o->attn[3] = dist, o->attn[4] = bright, o->attn[5] = fn; }
void mkgp2pc_own_GXInitLightPos(LightObj* o, float x, float y, float z) { o->pos[0] = x, o->pos[1] = y, o->pos[2] = z; }
void mkgp2pc_own_GXInitLightDir(LightObj* o, float x, float y, float z) { o->dir[0] = x, o->dir[1] = y, o->dir[2] = z; }
void mkgp2pc_own_GXInitLightColor(LightObj* o, uint32_t color) { o->color = color, memset(o->rest, 0, sizeof o->rest); }

/* NAME: note the call, then go on to the port's own function, if any
 * (port/nogfx/gx_min.c and video_min.c, which link_census.py builds with these names) */
#define NOTE(name) \
  ".globl " #name "\n.type " #name ", @function\n" #name ":\n  lea 4(%esp), %eax\n  push %eax\n  push $gx_number\n" \
  "  call mkgp2pc_gx_note\n  add $8, %esp\n  .set gx_number, gx_number + 1\n"
#define X(name, args) NOTE(name) "  xor %eax, %eax\n  ret\n"
#define G(name, args) NOTE(name) "  jmp mkgp2pc_own_" #name "\n"
__asm__(".text\n.set gx_number, 0\n" GX_CALLS(X, G));
