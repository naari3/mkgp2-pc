/* Byte-order conversion of an HSD archive (.dat), in place, before the game
 * relocates it.
 *
 * The relocation table names every pointer field of the data block, so those
 * are swapped first. The other fields are typed by walking the object graph
 * from the public symbols ("scene_data" and the "*_joint" names; the game's
 * 1,917 archives have no other kind) with the sysdolphin descriptor layouts
 * (the headers under libs/melee/src/sysdolphin/baselib in the game tree; same library).
 * Blocks are shared, so each is converted once.
 *
 * A Python prototype of this walk was checked against every archive on the
 * disc: the pointer fields it expects are exactly the relocation entries,
 * apart from blocks nothing points at (docs/port/census.md section 15).
 *
 * Left big-endian on purpose, for the GX layer and the code that feeds it:
 * vertex buffers, display lists, texture images and palettes, shape index
 * lists. Animation track data (HSD_FObjDesc.ad) is a byte stream.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mkgp2pc/data.h>

#ifdef _WIN32
#include <windows.h>
typedef CRITICAL_SECTION Lock;
#define lock_init(l) InitializeCriticalSection(l)
#define lock(l) EnterCriticalSection(l)
#define unlock(l) LeaveCriticalSection(l)
#else
#include <pthread.h>
typedef pthread_mutex_t Lock;
#define lock_init(l) pthread_mutex_init(l, NULL)
#define lock(l) pthread_mutex_lock(l)
#define unlock(l) pthread_mutex_unlock(l)
#endif

/* The game's Archive (src/game/DVDLoad.cpp). */
typedef struct {
  uint32_t file_size, data_size, nb_reloc, nb_public, nb_extern, pad[3];
  uint8_t* data;
  uint32_t* reloc_info;
  uint32_t* public_info;
  uint32_t* extern_info;
  char* symbols;
} Archive;

typedef struct {
  uint8_t* d;
  uint32_t size;
  uint8_t* map; /* per byte: 1 = block converted, 2 = pointer field */
  unsigned problems;
  uint32_t* arrays; /* offsets of the vertex buffers met on the walk */
  uint32_t nb_arrays, cap_arrays;
} Ctx;

/*
 * Extents of vertex buffers. The console's GXSetArray takes no size, and a
 * host GX has to know how much to hand to the GPU. A vertex buffer ends no
 * later than the next thing some pointer of the archive refers to, so the
 * walk notes each buffer and the conversion derives its extent from the
 * relocation targets. Kept sorted by address; loading an archive drops the
 * entries of whatever was at those addresses before.
 */
typedef struct {
  uintptr_t base;
  uint32_t size;
} Extent;
static Extent* s_extents;
static uint32_t s_nb_extents, s_cap_extents;

static uint32_t extent_find(uintptr_t at) { /* first entry with base >= at */
  uint32_t lo = 0, hi = s_nb_extents;
  while (lo < hi) {
    uint32_t mid = (lo + hi) / 2;
    if (s_extents[mid].base < at) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return lo;
}

uint32_t mkgp2pc_array_extent(const void* base) {
  uint32_t i = extent_find((uintptr_t)base);
  if (i < s_nb_extents && s_extents[i].base == (uintptr_t)base) {
    return s_extents[i].size;
  }
  /* a pointer into a known buffer (shape animation blends do that) */
  if (i > 0 && (uintptr_t)base - s_extents[i - 1].base < s_extents[i - 1].size) {
    return s_extents[i - 1].size - (uint32_t)((uintptr_t)base - s_extents[i - 1].base);
  }
  return 0;
}

static void extent_drop(uintptr_t lo, uintptr_t hi) {
  uint32_t a = extent_find(lo), b = extent_find(hi);
  memmove(s_extents + a, s_extents + b, (s_nb_extents - b) * sizeof(Extent));
  s_nb_extents -= b - a;
}

/* The memory from `base` on is something else now (the game's heap handed
 * it out again): the buffers recorded there are gone. Without this a buffer
 * the game allocates itself, where an archive used to be, was given the
 * extent of that archive's vertex buffer (docs/port/census.md section 39). */
static void tex_forget(uintptr_t lo, uintptr_t hi);
void mkgp2pc_array_forget(const void* base, uint32_t size) {
  uintptr_t lo = (uintptr_t)base, hi = lo + size;
  uint32_t i;
  if (size != 0) {
    tex_forget(lo, hi);
  }
  if (s_nb_extents == 0 || size == 0) {
    return;
  }
  i = extent_find(lo);
  if (i > 0 && lo - s_extents[i - 1].base < s_extents[i - 1].size) {
    s_extents[i - 1].size = (uint32_t)(lo - s_extents[i - 1].base); /* began before, reached in */
  }
  if (i < s_nb_extents && s_extents[i].base < hi) {
    extent_drop(lo, hi);
  }
}

static void extent_add(uintptr_t base, uint32_t size) {
  uint32_t i = extent_find(base);
  if (i < s_nb_extents && s_extents[i].base == base) {
    s_extents[i].size = size;
    return;
  }
  if (s_nb_extents == s_cap_extents) {
    uint32_t cap = s_cap_extents ? s_cap_extents * 2 : 1024;
    Extent* e = (Extent*)realloc(s_extents, cap * sizeof(Extent));
    if (e == NULL) {
      return;
    }
    s_extents = e;
    s_cap_extents = cap;
  }
  memmove(s_extents + i + 1, s_extents + i, (s_nb_extents - i) * sizeof(Extent));
  s_extents[i].base = base;
  s_extents[i].size = size;
  s_nb_extents++;
}

static int cmp_u32(const void* a, const void* b) {
  uint32_t x = *(const uint32_t*)a, y = *(const uint32_t*)b;
  return x < y ? -1 : x > y;
}

#define NONE 0xFFFFFFFFu

static uint32_t bswap32(uint32_t v) {
  return v >> 24 | (v >> 8 & 0xFF00) | (v << 8 & 0xFF0000) | v << 24;
}
static void s32(Ctx* c, uint32_t o) {
  uint32_t v;
  memcpy(&v, c->d + o, 4);
  v = bswap32(v);
  memcpy(c->d + o, &v, 4);
}
static void s32n(Ctx* c, uint32_t o, uint32_t n) {
  while (n--) {
    s32(c, o);
    o += 4;
  }
}
static void s16(Ctx* c, uint32_t o) {
  uint8_t t = c->d[o];
  c->d[o] = c->d[o + 1];
  c->d[o + 1] = t;
}
/* fields before they are converted */
static uint32_t be32(Ctx* c, uint32_t o) { return mkgp2pc_be32(c->d + o); }
static uint16_t be16(Ctx* c, uint32_t o) { return mkgp2pc_be16(c->d + o); }

/* A pointer field (already in host order): the offset it holds, or NONE. */
static uint32_t ptr(Ctx* c, uint32_t o) {
  uint32_t v;
  if (o + 4 > c->size || !(c->map[o] & 2)) {
    return NONE;
  }
  memcpy(&v, c->d + o, 4);
  return v;
}
/* First visit of a block of `size` bytes? */
static int enter(Ctx* c, uint32_t o, uint32_t size) {
  if (o == NONE) {
    return 0;
  }
  if (o > c->size || size > c->size - o) {
    c->problems++;
    return 0;
  }
  if (c->map[o] & 1) {
    return 0;
  }
  c->map[o] |= 1;
  return 1;
}

static void joint(Ctx* c, uint32_t o);
static void aobj(Ctx* c, uint32_t o);

static void floats(Ctx* c, uint32_t o, uint32_t n) {
  if (enter(c, o, n * 4)) {
    s32n(c, o, n);
  }
}

static void robj(Ctx* c, uint32_t o) {
  while (enter(c, o, 12)) {
    uint32_t next = ptr(c, o);
    uint32_t type = be32(c, o + 4) & 0x70000000;
    s32(c, o + 4);
    if (type == 0x20000000) { /* limit: a float */
      s32(c, o + 8);
    } else if (type == 0x40000000) { /* IK hint: bone length, rotation */
      floats(c, ptr(c, o + 8), 2);
    } else if (type != 0x10000000) { /* expression / bytecode: not in this game's data */
      c->problems++;
    }
    o = next;
  }
}

/* Lists are entered element by element: a shape set may point into the
 * middle of the vertex description list its PObj already went through. */
static void vtxdesc(Ctx* c, uint32_t o) {
  while (enter(c, o, 0x18)) {
    uint32_t attr = be32(c, o);
    s32n(c, o, 4);
    s16(c, o + 0x12);
    if (attr == 0xFF) { /* GX_VA_NULL */
      return;
    }
    if (c->map[o + 0x14] & 2) {
      uint32_t v = *(uint32_t*)(c->d + o + 0x14); /* already host order */
      if (c->nb_arrays == c->cap_arrays) {
        uint32_t cap = c->cap_arrays ? c->cap_arrays * 2 : 256;
        uint32_t* n = (uint32_t*)realloc(c->arrays, cap * sizeof(uint32_t));
        if (n != NULL) {
          c->arrays = n;
          c->cap_arrays = cap;
        }
      }
      if (c->nb_arrays < c->cap_arrays) {
        c->arrays[c->nb_arrays++] = v;
      }
    }
    o += 0x18;
  }
}

static void envelope(Ctx* c, uint32_t o) {
  while (enter(c, o, 8)) {
    s32(c, o + 4); /* weight */
    if (ptr(c, o) == NONE) {
      return;
    }
    o += 8;
  }
}

static void pobj(Ctx* c, uint32_t o) {
  while (enter(c, o, 0x18)) {
    uint32_t next = ptr(c, o + 4);
    uint32_t type = be16(c, o + 12) & 0x3000;
    uint32_t u = ptr(c, o + 20);
    vtxdesc(c, ptr(c, o + 8));
    s16(c, o + 12);
    s16(c, o + 14);
    if (type == 0x1000 && enter(c, u, 0x1C)) { /* shape set */
      s16(c, u);
      s16(c, u + 2);
      s32(c, u + 4);
      s32(c, u + 0x10);
      vtxdesc(c, ptr(c, u + 8));
      vtxdesc(c, ptr(c, u + 20));
    } else if (type == 0x2000 && enter(c, u, 4)) { /* envelope list */
      uint32_t e;
      for (; (e = ptr(c, u)) != NONE; u += 4) {
        envelope(c, e);
      }
    }
    o = next;
  }
}

/*
 * Textures met on the walk (mkgp2pc_tex_records_take). The list is short
 * lived: the graphics layer takes it in the frames after the load, and
 * memory the heap hands out again drops what was recorded there
 * (mkgp2pc_array_forget). At most 8192 are kept; older ones go first.
 */
enum { TEX_RECORDS_MAX = 8192 };
int mkgp2pc_tex_records_on;
static Mkgp2pcTexRecord s_tex[TEX_RECORDS_MAX];
static uint32_t s_texHead, s_texCount;
static uintptr_t s_texLo = UINTPTR_MAX, s_texHi; /* where the recorded data lies */
static Lock s_texLock;
static int s_texLockMade;
static void tex_lock(void) {
  if (!s_texLockMade) { /* the first archive is converted before any other thread asks */
    lock_init(&s_texLock);
    s_texLockMade = 1;
  }
  lock(&s_texLock);
}

static int palette_format(uint32_t f) { return f == 8 || f == 9 || f == 10; }

/* The image at `img` (converted already) with the palette at `lut` (or NONE). */
static void tex_record(Ctx* c, uint32_t img, uint32_t lut) {
  Mkgp2pcTexRecord r;
  uint32_t data, mip;
  if (!mkgp2pc_tex_records_on || img == NONE || img + 0x18 > c->size || (data = ptr(c, img)) == NONE || data >= c->size) {
    return;
  }
  memset(&r, 0, sizeof(r));
  r.data = c->d + data;
  memcpy(&r.width, c->d + img + 4, 2);
  memcpy(&r.height, c->d + img + 6, 2);
  memcpy(&r.format, c->d + img + 8, 4);
  memcpy(&mip, c->d + img + 12, 4);
  memcpy(&r.minLod, c->d + img + 16, 4);
  memcpy(&r.maxLod, c->d + img + 20, 4);
  r.mipmap = mip != 0;
  if (r.width == 0 || r.height == 0 || r.width > 1024 || r.height > 1024 || r.format > 14) {
    return;
  }
  if (palette_format(r.format)) {
    uint32_t lutData;
    if (lut == NONE || lut + 0x10 > c->size || (lutData = ptr(c, lut)) == NONE || lutData >= c->size) {
      return;
    }
    r.lut = c->d + lutData;
    memcpy(&r.lutFormat, c->d + lut + 4, 4);
    memcpy(&r.entries, c->d + lut + 12, 2);
    if (r.entries == 0) {
      return;
    }
  }
  mkgp2pc_tex_note(&r, c->d, c->size);
}

/* A texture of the file at [base, base + size) (also TPL files, data_loaded.c). */
void mkgp2pc_tex_note(const Mkgp2pcTexRecord* r, const void* base, uint32_t size) {
  if (!mkgp2pc_tex_records_on) {
    return;
  }
  tex_lock();
  if ((uintptr_t)base < s_texLo) {
    s_texLo = (uintptr_t)base;
  }
  if ((uintptr_t)base + size > s_texHi) {
    s_texHi = (uintptr_t)base + size;
  }
  s_tex[(s_texHead + s_texCount) % TEX_RECORDS_MAX] = *r;
  if (s_texCount < TEX_RECORDS_MAX) {
    s_texCount++;
  } else {
    s_texHead = (s_texHead + 1) % TEX_RECORDS_MAX;
  }
  unlock(&s_texLock);
}

uint32_t mkgp2pc_tex_records_take(Mkgp2pcTexRecord* out, uint32_t max) {
  uint32_t n = 0;
  if (!s_texLockMade) {
    return 0;
  }
  tex_lock();
  while (n < max && s_texCount != 0) {
    out[n++] = s_tex[s_texHead];
    s_texHead = (s_texHead + 1) % TEX_RECORDS_MAX;
    s_texCount--;
  }
  if (s_texCount == 0) {
    s_texLo = UINTPTR_MAX;
    s_texHi = 0;
  }
  unlock(&s_texLock);
  return n;
}

uint32_t mkgp2pc_tex_records_waiting(void) { return s_texCount; }

void mkgp2pc_tex_records_clear(void) {
  if (!s_texLockMade) {
    return;
  }
  tex_lock();
  s_texHead = s_texCount = 0;
  s_texLo = UINTPTR_MAX;
  s_texHi = 0;
  unlock(&s_texLock);
}

/* Set by the graphics layer: the records it has taken already (port/platform
 * does not call into port/gfx). */
void (*mkgp2pc_tex_forget_hook)(uintptr_t lo, uintptr_t hi);

/* Records whose data lies in [lo, hi) are dropped: that memory is something else now. */
static void tex_forget(uintptr_t lo, uintptr_t hi) {
  uint32_t i, kept = 0;
  if (mkgp2pc_tex_forget_hook != NULL) {
    mkgp2pc_tex_forget_hook(lo, hi);
  }
  if (!s_texLockMade || s_texCount == 0 || hi <= s_texLo || lo >= s_texHi) {
    return;
  }
  tex_lock();
  for (i = 0; i < s_texCount; i++) {
    const Mkgp2pcTexRecord* r = &s_tex[(s_texHead + i) % TEX_RECORDS_MAX];
    uintptr_t a = (uintptr_t)r->data, l = (uintptr_t)r->lut;
    if ((a >= lo && a < hi) || (l != 0 && l >= lo && l < hi)) {
      continue;
    }
    s_tex[(s_texHead + kept) % TEX_RECORDS_MAX] = *r;
    kept++;
  }
  s_texCount = kept;
  unlock(&s_texLock);
}

static void image(Ctx* c, uint32_t o) {
  if (enter(c, o, 0x18)) {
    s16(c, o + 4);
    s16(c, o + 6);
    s32n(c, o + 8, 4);
  }
}
static void tlut(Ctx* c, uint32_t o) {
  if (enter(c, o, 0x10)) {
    s32n(c, o + 4, 2);
    s16(c, o + 12);
  }
}

static void tobj(Ctx* c, uint32_t o) {
  while (enter(c, o, 0x5C)) {
    uint32_t next = ptr(c, o + 4);
    uint32_t t;
    s32n(c, o + 8, 13); /* id, src, rotate, scale, translate, wrap_s, wrap_t */
    s32n(c, o + 0x40, 3); /* flags, blending, mag filter */
    image(c, ptr(c, o + 0x4C));
    tlut(c, ptr(c, o + 0x50));
    tex_record(c, ptr(c, o + 0x4C), ptr(c, o + 0x50));
    if (enter(c, t = ptr(c, o + 0x54), 0x10)) { /* LOD */
      s32n(c, t, 2);
      s32(c, t + 12);
    }
    if (enter(c, t = ptr(c, o + 0x58), 0x20)) { /* TEV */
      s32(c, t + 0x1C);
    }
    o = next;
  }
}

static void dobj(Ctx* c, uint32_t o) {
  while (enter(c, o, 0x10)) {
    uint32_t next = ptr(c, o + 4);
    uint32_t m = ptr(c, o + 8);
    if (enter(c, m, 0x18)) {
      uint32_t mat = ptr(c, m + 12);
      s32(c, m + 4); /* render mode */
      tobj(c, ptr(c, m + 8));
      if (enter(c, mat, 0x14)) {
        s32n(c, mat + 12, 2); /* alpha, shininess */
      }
    }
    pobj(c, ptr(c, o + 12));
    o = next;
  }
}

static void spline(Ctx* c, uint32_t o) {
  if (enter(c, o, 0x18)) {
    uint32_t type = c->d[o];
    uint32_t n = be16(c, o + 2);
    s16(c, o + 2);
    s32(c, o + 4);
    s32(c, o + 12);
    floats(c, ptr(c, o + 8), (n + (type != 0 ? 2 : 0)) * 3);
    floats(c, ptr(c, o + 0x10), n);
    if (n > 0) {
      floats(c, ptr(c, o + 0x14), (n - 1) * 5);
    }
  }
}

static void joint(Ctx* c, uint32_t o) {
  while (enter(c, o, 0x40)) {
    uint32_t flags = be32(c, o + 4);
    uint32_t next = ptr(c, o + 12);
    uint32_t u = ptr(c, o + 16);
    s32(c, o + 4);
    s32n(c, o + 0x14, 9); /* rotation, scale, position */
    joint(c, ptr(c, o + 8));
    if (flags & (1u << 14)) {
      spline(c, u);
    } else if (flags & (1u << 5)) {
      c->problems++; /* particle joint: not in this game's data */
    } else {
      dobj(c, u);
    }
    floats(c, ptr(c, o + 0x38), 12); /* inverse bind matrix */
    robj(c, ptr(c, o + 0x3C));
    o = next;
  }
}

static void aobj(Ctx* c, uint32_t o) {
  if (enter(c, o, 0x10)) {
    uint32_t f = ptr(c, o + 8);
    s32n(c, o, 2); /* flags, end frame */
    while (enter(c, f, 0x14)) {
      uint32_t next = ptr(c, f);
      s32n(c, f + 4, 2); /* length, start frame */
      f = next;
    }
    joint(c, ptr(c, o + 12)); /* the object animated along a path, if any */
  }
}

static void robjanim(Ctx* c, uint32_t o) {
  while (enter(c, o, 8)) {
    uint32_t next = ptr(c, o);
    aobj(c, ptr(c, o + 4));
    o = next;
  }
}

static void animjoint(Ctx* c, uint32_t o) {
  while (enter(c, o, 0x14)) {
    uint32_t next = ptr(c, o + 4);
    s32(c, o + 0x10);
    animjoint(c, ptr(c, o));
    aobj(c, ptr(c, o + 8));
    robjanim(c, ptr(c, o + 12));
    o = next;
  }
}

static void texanim(Ctx* c, uint32_t o) {
  while (enter(c, o, 0x18)) {
    uint32_t next = ptr(c, o);
    uint32_t ni = be16(c, o + 0x14), nt = be16(c, o + 0x16);
    uint32_t t, i;
    s32(c, o + 4);
    s16(c, o + 0x14);
    s16(c, o + 0x16);
    aobj(c, ptr(c, o + 8));
    if (enter(c, t = ptr(c, o + 12), ni * 4)) {
      for (i = 0; i < ni; i++) {
        image(c, ptr(c, t + i * 4));
      }
    }
    if (enter(c, t = ptr(c, o + 16), nt * 4)) {
      for (i = 0; i < nt; i++) {
        tlut(c, ptr(c, t + i * 4));
      }
    }
    /* the animation's frames: image i with palette i (the first one past the last) */
    for (i = 0; i < ni && ptr(c, o + 12) != NONE; i++) {
      uint32_t lt = ptr(c, o + 16), li = i < nt ? i : 0;
      tex_record(c, ptr(c, ptr(c, o + 12) + i * 4), lt != NONE && nt != 0 ? ptr(c, lt + li * 4) : NONE);
    }
    o = next;
  }
}

static void matanimjoint(Ctx* c, uint32_t o) {
  while (enter(c, o, 12)) {
    uint32_t next = ptr(c, o + 4);
    uint32_t m = ptr(c, o + 8);
    matanimjoint(c, ptr(c, o));
    while (enter(c, m, 16)) {
      uint32_t mnext = ptr(c, m);
      aobj(c, ptr(c, m + 4));
      texanim(c, ptr(c, m + 8));
      if (ptr(c, m + 12) != NONE) {
        c->problems++; /* render animation: not in this game's data */
      }
      m = mnext;
    }
    o = next;
  }
}

static void shapeanimjoint(Ctx* c, uint32_t o) {
  while (enter(c, o, 12)) {
    uint32_t next = ptr(c, o + 4);
    uint32_t s = ptr(c, o + 8);
    shapeanimjoint(c, ptr(c, o));
    while (enter(c, s, 8)) {
      uint32_t snext = ptr(c, s);
      uint32_t a = ptr(c, s + 4);
      while (enter(c, a, 8)) {
        uint32_t anext = ptr(c, a);
        aobj(c, ptr(c, a + 4));
        a = anext;
      }
      s = snext;
    }
    o = next;
  }
}

static void wobj(Ctx* c, uint32_t o) {
  if (enter(c, o, 0x14)) {
    s32n(c, o + 4, 3);
    robj(c, ptr(c, o + 0x10));
  }
}
static void wobjanim(Ctx* c, uint32_t o) {
  if (enter(c, o, 8)) {
    aobj(c, ptr(c, o));
    robjanim(c, ptr(c, o + 4));
  }
}

static void camera(Ctx* c, uint32_t o) {
  if (enter(c, o, 0x38)) {
    int i;
    if (be16(c, o + 6) != 1) {
      c->problems++; /* only perspective cameras are in this game's data */
    }
    for (i = 4; i < 0x18; i += 2) { /* flags, projection, viewport, scissor */
      s16(c, (uint32_t)(o + i));
    }
    s32(c, o + 0x20); /* roll */
    s32n(c, o + 0x28, 4); /* near, far, field of view, aspect */
    wobj(c, ptr(c, o + 0x18));
    wobj(c, ptr(c, o + 0x1C));
    floats(c, ptr(c, o + 0x24), 3); /* up vector */
  }
}

static void light(Ctx* c, uint32_t o) {
  while (enter(c, o, 0x1C)) {
    uint32_t next = ptr(c, o + 4);
    uint32_t type = be16(c, o + 8) & 3; /* ambient, infinite, point, spot */
    uint32_t attn = be16(c, o + 10) & 1;
    s16(c, o + 8);
    s16(c, o + 10);
    wobj(c, ptr(c, o + 0x10));
    wobj(c, ptr(c, o + 0x14));
    /* The word at +0x18, as LObjLoad reads it: HSD_LightPointDesc,
     * HSD_LightSpotDesc, or HSD_LightAttn when a point or spot light carries
     * its own coefficients. Nothing reads it for the other two types. */
    floats(c, ptr(c, o + 0x18), type < 2 ? 1 : attn ? 6 : type == 2 ? 3 : 5);
    o = next;
  }
}

static void scene(Ctx* c, uint32_t o) {
  uint32_t list, e, t;
  if (!enter(c, o, 16)) {
    return;
  }
  if (enter(c, list = ptr(c, o), 4)) { /* model sets */
    for (; (e = ptr(c, list)) != NONE; list += 4) {
      if (enter(c, e, 16)) {
        joint(c, ptr(c, e));
        if (enter(c, t = ptr(c, e + 4), 4)) {
          for (; ptr(c, t) != NONE; t += 4) {
            animjoint(c, ptr(c, t));
          }
        }
        if (enter(c, t = ptr(c, e + 8), 4)) {
          for (; ptr(c, t) != NONE; t += 4) {
            matanimjoint(c, ptr(c, t));
          }
        }
        if (enter(c, t = ptr(c, e + 12), 4)) {
          for (; ptr(c, t) != NONE; t += 4) {
            shapeanimjoint(c, ptr(c, t));
          }
        }
      }
    }
  }
  if (enter(c, e = ptr(c, o + 4), 8)) { /* camera and its animations */
    camera(c, ptr(c, e));
    if (enter(c, t = ptr(c, e + 4), 4)) {
      uint32_t a;
      for (; (a = ptr(c, t)) != NONE; t += 4) {
        if (enter(c, a, 12)) {
          aobj(c, ptr(c, a));
          wobjanim(c, ptr(c, a + 4));
          wobjanim(c, ptr(c, a + 8));
        }
      }
    }
  }
  if (enter(c, list = ptr(c, o + 8), 4)) { /* lights and their animations */
    for (; (e = ptr(c, list)) != NONE; list += 4) {
      if (enter(c, e, 8)) {
        light(c, ptr(c, e));
        if (enter(c, t = ptr(c, e + 4), 4)) {
          uint32_t a;
          for (; (a = ptr(c, t)) != NONE; t += 4) {
            while (enter(c, a, 16)) {
              uint32_t anext = ptr(c, a);
              aobj(c, ptr(c, a + 4));
              wobjanim(c, ptr(c, a + 8));
              wobjanim(c, ptr(c, a + 12));
              a = anext;
            }
          }
        }
      }
    }
  }
  if (enter(c, e = ptr(c, o + 12), 8)) { /* fog and its animations (two archives have one) */
    uint32_t f = ptr(c, e);
    if (enter(c, f, 0x14)) {
      s32(c, f);
      s32n(c, f + 8, 2); /* start, end */
      if (enter(c, t = ptr(c, f + 4), 0x48)) { /* fog adjust */
        s32(c, t);
        s16(c, t + 4);
        s16(c, t + 6);
        s32n(c, t + 8, 16);
      }
    }
    if (enter(c, t = ptr(c, e + 4), 4)) {
      uint32_t a;
      for (; (a = ptr(c, t)) != NONE; t += 4) {
        if (enter(c, a, 4)) {
          aobj(c, ptr(c, a));
        }
      }
    }
  }
}

void mkgp2pc_hsd_archive_header(void* header) {
  Ctx c = {(uint8_t*)header, 0x20, NULL, 0, NULL, 0, 0};
  s32n(&c, 0, 5);
}

void mkgp2pc_hsd_archive(void* archive);
/* A whole .dat file as on the disc (the graphics layer reads some ahead for
 * their textures, port/gfx/gx_shim.cpp "Files the race opens late"). */
void mkgp2pc_hsd_archive_file(void* file, uint32_t size) {
  uint8_t* f = (uint8_t*)file;
  Archive a;
  uint64_t end;
  if (size < 0x20) {
    return;
  }
  memset(&a, 0, sizeof(a));
  mkgp2pc_hsd_archive_header(f);
  memcpy(&a, f, 20);
  end = 0x20ull + a.data_size + (uint64_t)a.nb_reloc * 4 + (uint64_t)a.nb_public * 8 + (uint64_t)a.nb_extern * 8;
  if (a.file_size > size || end > a.file_size) {
    return;
  }
  a.data = f + 0x20;
  a.reloc_info = (uint32_t*)(a.data + a.data_size);
  a.public_info = a.reloc_info + a.nb_reloc;
  a.extern_info = a.public_info + a.nb_public * 2;
  a.symbols = (char*)(a.extern_info + a.nb_extern * 2);
  mkgp2pc_hsd_archive(&a);
}

void mkgp2pc_hsd_archive(void* archive) {
  Archive* a = (Archive*)archive;
  Ctx c = {a->data, a->data_size, NULL, 0, NULL, 0, 0};
  uint32_t i;
  size_t len;
  if (a->data == NULL) {
    return;
  }
  c.map = (uint8_t*)calloc(a->data_size + 1, 1);
  if (c.map == NULL) {
    return;
  }
  for (i = 0; i < a->nb_reloc; i++) {
    uint32_t o = a->reloc_info[i] = bswap32(a->reloc_info[i]);
    if (o + 4 <= c.size && !(c.map[o] & 2)) {
      c.map[o] |= 2;
      s32(&c, o);
    }
  }
  for (i = 0; i < a->nb_public * 2; i++) {
    a->public_info[i] = bswap32(a->public_info[i]);
  }
  for (i = 0; i < a->nb_extern * 2; i++) {
    a->extern_info[i] = bswap32(a->extern_info[i]);
  }
  for (i = 0; i < a->nb_public; i++) {
    const char* name = a->symbols + a->public_info[i * 2 + 1];
    if (strcmp(name, "scene_data") == 0) {
      scene(&c, a->public_info[i * 2]);
    }
  }
  for (i = 0; i < a->nb_public; i++) {
    const char* name = a->symbols + a->public_info[i * 2 + 1];
    len = strlen(name);
    if (len >= 6 && strcmp(name + len - 6, "_joint") == 0) {
      joint(&c, a->public_info[i * 2]);
    } else if (strcmp(name, "scene_data") != 0) {
      c.problems++;
    }
  }
  if (c.problems) {
    fprintf(stderr, "mkgp2pc: HSD archive: %u things this converter does not know\n", c.problems);
  }
  extent_drop((uintptr_t)a->data, (uintptr_t)a->data + a->data_size);
  if (c.nb_arrays != 0) {
    uint32_t* targets = (uint32_t*)malloc((a->nb_reloc + 1) * sizeof(uint32_t));
    if (targets != NULL) {
      uint32_t n = 0;
      for (i = 0; i < a->nb_reloc; i++) {
        uint32_t o = a->reloc_info[i];
        if (o + 4 <= c.size) {
          targets[n++] = *(uint32_t*)(c.d + o);
        }
      }
      qsort(targets, n, sizeof(uint32_t), cmp_u32);
      for (i = 0; i < c.nb_arrays; i++) {
        uint32_t base = c.arrays[i], end = c.size, lo = 0, hi = n;
        while (lo < hi) { /* first target above the base */
          uint32_t mid = (lo + hi) / 2;
          if (targets[mid] <= base) {
            lo = mid + 1;
          } else {
            hi = mid;
          }
        }
        if (lo < n && targets[lo] < end) {
          end = targets[lo];
        }
        if (base < end) {
          extent_add((uintptr_t)a->data + base, end - base);
        }
      }
      free(targets);
    }
  }
  free(c.arrays);
  free(c.map);
}
