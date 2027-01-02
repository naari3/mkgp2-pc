/*
 * GX calls whose objects the game and Aurora size differently.
 *
 * The game allocates the SDK's own GXTexObj (32 bytes) and GXTlutObj
 * (12 bytes), inside its structures and on its stacks. Aurora's are 64 and
 * 40 bytes on PC. The link sends the game's calls here (ld --wrap, see
 * GFX_WRAPPED in port/tools/link_census.py); the game's object only records
 * what it was initialised with, and Aurora's object is made when the
 * texture is loaded.
 *
 * Aurora tells textures apart by an id it assigns on GXInitTexObj, so its
 * objects are kept, keyed by what describes the texture. GXInvalidateTexAll
 * (the game calls it after changing texture memory) starts a new generation
 * of them.
 *
 * GXSetArray: the SDK call has no size, Aurora's needs one, and uploads that
 * much per draw. For model data the archive conversion knows where each
 * vertex buffer ends (mkgp2pc_array_extent). A buffer the game allocated
 * itself (clSea's waves and clRipple's morphs copy a model's vertices into
 * blocks of a few hundred bytes) ends with its heap block, whose allocator
 * header lies in front of it (heap_block_extent). Other buffers get 64 KB.
 *
 * GXSetChanAmbColor / GXSetChanMatColor: in the SDK, GX_COLORn replaces only
 * the red, green and blue of the channel's register and GX_ALPHAn only its
 * alpha (src/dolphin/gx/GXLight.c). Aurora writes all four components for
 * either id, so the game's "set the alpha" call (HSD_SetupChannel does one
 * per lit material) turned the material colour black. The wrappers keep the
 * register's value and always hand Aurora the whole colour.
 *
 * HSD_ShadowSetSize: before each frame the game draws its 512x512 shadow
 * image into a corner of the frame buffer and copies it out
 * (HSD_ShadowStartRender, GXCopyTex). The console's frame buffer is 528
 * lines high whatever the render mode says; Aurora's is as high as the
 * render mode's efbHeight, 480, so the image lost its last 32 lines, among
 * them the white border that texture clamping repeats over the ground
 * outside the image. The wrapper keeps the image inside 480x480. Everything
 * else (viewport, scissor, copy, texture matrix) follows the image's size.
 */
#include <algorithm>
#include <dolphin/gx.h>
#include <aurora/texture.hpp>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_process.h>
#include <SDL3/SDL_properties.h>

#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <atomic>
#include <fstream>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include <mkgp2pc/data.h>
#include <mkgp2pc/usage.h>
#include "hires_room.h"
#include "shader_threads.h"

extern "C" {
void __real_GXInitTexObj(GXTexObj*, const void*, u16, u16, GXTexFmt, GXTexWrapMode, GXTexWrapMode, GXBool);
void __real_GXInitTexObjCI(GXTexObj*, const void*, u16, u16, GXCITexFmt, GXTexWrapMode, GXTexWrapMode, GXBool, u32);
void __real_GXInitTexObjLOD(GXTexObj*, GXTexFilter, GXTexFilter, float, float, float, GXBool, GXBool, GXAnisotropy);
void __real_GXLoadTexObj(GXTexObj*, GXTexMapID);
void __real_GXInitTlutObj(GXTlutObj*, const void*, GXTlutFmt, u16);
void __real_GXLoadTlut(const GXTlutObj*, u32);
void __real_GXSetArray(GXAttr, const void*, u32, u8, bool);
void __real_GXInvalidateTexAll(void);
void __real_GXSetChanAmbColor(GXChannelID, GXColor);
void __real_GXSetChanMatColor(GXChannelID, GXColor);
uint32_t mkgp2pc_array_extent(const void* base);
void mkgp2pc_array_forget(const void* base, uint32_t size);
void* __real_OSAllocFromHeap(int heap, u32 size);
#ifdef __linux__
/* the sanitizer build's heap red zones (port/sanitize/heap_redzones.c) */
void* mkgp2pc_san_OSAllocFromHeap(int heap, u32 size) __attribute__((weak));
uint32_t mkgp2pc_san_block_size(const void* ptr) __attribute__((weak));
#endif
extern unsigned mkgp2pc_data_generation;
}

namespace {
struct GameTexObj {
  const void* data;
  uint16_t width, height;
  uint8_t format, wrapS, wrapT, flags;
  uint8_t minFilt, magFilt, aniso, pad;
  float minLod, maxLod, lodBias;
  uint32_t tlut;
};
static_assert(sizeof(GameTexObj) == 32, "the SDK's GXTexObj is 32 bytes");
enum : uint8_t { kMipmap = 1, kIndexed = 2, kLod = 4, kBiasClamp = 8, kEdgeLod = 16 };

struct GameTlutObj {
  const void* data;
  uint16_t format, entries;
  uint32_t pad;
};
static_assert(sizeof(GameTlutObj) == 12, "the SDK's GXTlutObj is 12 bytes");

/* The last four: how the texture is sampled (wrapping and filters, levels).
 * Aurora binds a texture anew only when the object's id or data version is
 * another one than the last draw's, so an image used twice in a row with
 * different settings needs two objects: with one, the second draw kept the
 * first's settings (found by gfxtest.c, 2026-12-31). */
using Key = std::tuple<const void*, uint16_t, uint16_t, uint8_t, uint8_t, uint32_t, uint32_t, float, float, float>;
/* epoch: the value of sTexEpoch when Aurora was last told that the data may
 * have changed (__wrap_GXInvalidateTexAll) */
struct CachedTex {
  GXTexObj real;
  unsigned epoch;
};
std::map<Key, CachedTex> sTextures;
unsigned sTexEpoch;
uint64_t sNewTextures, sNewTextureBytes;
} // namespace

extern "C" {
void __wrap_GXInitTexObj(GameTexObj* o, const void* data, u16 width, u16 height, u32 format, u32 wrapS, u32 wrapT,
                         u8 mipmap) {
  std::memset(o, 0, sizeof(*o));
  o->data = data;
  o->width = width;
  o->height = height;
  o->format = static_cast<uint8_t>(format);
  o->wrapS = static_cast<uint8_t>(wrapS);
  o->wrapT = static_cast<uint8_t>(wrapT);
  o->flags = mipmap ? kMipmap : 0;
}

void __wrap_GXInitTexObjCI(GameTexObj* o, const void* data, u16 width, u16 height, u32 format, u32 wrapS, u32 wrapT,
                           u8 mipmap, u32 tlut) {
  __wrap_GXInitTexObj(o, data, width, height, format, wrapS, wrapT, mipmap);
  o->flags |= kIndexed;
  o->tlut = tlut;
}

void __wrap_GXInitTexObjLOD(GameTexObj* o, u32 minFilt, u32 magFilt, float minLod, float maxLod, float lodBias,
                            u8 biasClamp, u8 edgeLod, u32 aniso) {
  o->flags |= kLod;
  o->flags = static_cast<uint8_t>((o->flags & ~(kBiasClamp | kEdgeLod)) | (biasClamp ? kBiasClamp : 0) |
                                  (edgeLod ? kEdgeLod : 0));
  o->minFilt = static_cast<uint8_t>(minFilt);
  o->magFilt = static_cast<uint8_t>(magFilt);
  o->aniso = static_cast<uint8_t>(aniso);
  o->minLod = minLod;
  o->maxLod = maxLod;
  o->lodBias = lodBias;
}

// Images the game copies out of the frame buffer (the kart shadow image,
// HSD_ShadowEndRender). The game samples the shadow with GX_NEAR when it is
// magnified, which shows every texel of the 480x480 image as a hard-edged
// block on the ground; the user compared with the cabinet (2026-11-12) and
// the port looked clearly more jagged. No hardware filter that would explain
// the cabinet's smoother look was found (copy filter is 0,0,21,22,21,0,0,
// progressive output), so this is a deliberate departure: such images are
// magnified with GX_LINEAR. MKGP2PC_SHADOW_NEAREST=1 gives the game's own
// setting back.
static std::set<const void*> sCopyTargets;
static int sSmoothCopies = -1;
static bool smooth_copies() {
  if (sSmoothCopies < 0) sSmoothCopies = getenv("MKGP2PC_SHADOW_NEAREST") == nullptr;
  return sSmoothCopies != 0;
}
extern "C" {
/* the menu's setting (port_settings.h); read at every load of the image, so it holds from the next frame */
int mkgp2pc_shadow_smooth(void) { return smooth_copies(); }
void mkgp2pc_shadow_smooth_set(int on) { sSmoothCopies = on != 0; }
}

bool mkgp2pc_board_texture;
extern const void* mkgp2pc_camera_texture;
extern uint32_t mkgp2pc_camera_texture_serial;
/* the image on texture map 0, for the wide picture's trace and rules */
static GameTexObj sWideTexCopy;
static const GameTexObj* sWideTex;
void __wrap_GXLoadTexObj(GameTexObj* o, u32 id) {
  if (id == 0) {
    sWideTexCopy = *o;
    sWideTex = &sWideTexCopy;
    mkgp2pc_board_texture = o->width == 64 && o->height == 64 && o->format == 5;
  }
  u32 magFilt = o->magFilt;
  if ((o->flags & kLod) != 0 && magFilt == GX_NEAR && smooth_copies() && sCopyTargets.count(o->data) != 0) {
    magFilt = GX_LINEAR;
  }
  const u32 sampling = o->wrapS | o->wrapT << 4 | o->minFilt << 8 | magFilt << 12 | o->aniso << 16 |
                       static_cast<u32>(o->flags & (kLod | kBiasClamp | kEdgeLod)) << 20;
  const Key key{o->data, o->width, o->height, o->format, static_cast<uint8_t>(o->flags & (kMipmap | kIndexed)), o->tlut,
                sampling, o->minLod, o->maxLod, o->lodBias};
  static unsigned generation;
  if (generation != mkgp2pc_data_generation) {
    /* A file was loaded, perhaps where other data was before
     * (port/platform/data). The game opens a file for every stream it
     * starts (the commentator's lines, the music), many times a race, so
     * the objects are kept and only their data looked at again; the list is
     * started afresh only once it has grown long (objects of earlier
     * scenes). */
    generation = mkgp2pc_data_generation;
    sTexEpoch++;
    if (sTextures.size() > 8192) {
      sTextures.clear();
    }
  }
  auto it = sTextures.find(key);
  if (it == sTextures.end()) {
    GXTexObj real;
    const bool mip = (o->flags & kMipmap) != 0;
    if (o->flags & kIndexed) {
      __real_GXInitTexObjCI(&real, o->data, o->width, o->height, static_cast<GXCITexFmt>(o->format),
                            static_cast<GXTexWrapMode>(o->wrapS), static_cast<GXTexWrapMode>(o->wrapT), mip, o->tlut);
    } else {
      __real_GXInitTexObj(&real, o->data, o->width, o->height, static_cast<GXTexFmt>(o->format),
                          static_cast<GXTexWrapMode>(o->wrapS), static_cast<GXTexWrapMode>(o->wrapT), mip);
    }
    it = sTextures.emplace(key, CachedTex{real, sTexEpoch}).first;
    sNewTextures++;
    sNewTextureBytes += GXGetTexBufferSize(o->width, o->height, o->format, mip, mip ? 11 : 0);
  }
  GXTexObj* real = &it->second.real;
  if (it->second.epoch != sTexEpoch) {
    /* Same object, new data version: Aurora reads the data again and finds
     * the texture it made if nothing changed. */
    it->second.epoch = sTexEpoch;
    GXInitTexObjData(real, o->data);
  }
  {
    /* The camera writes a new picture into the same memory
     * (port/platform/camera/camera.c). */
    static uint32_t cameraSerial;
    if (o->data == mkgp2pc_camera_texture && cameraSerial != mkgp2pc_camera_texture_serial) {
      cameraSerial = mkgp2pc_camera_texture_serial;
      for (auto& [k, cached] : sTextures) {
        if (std::get<0>(k) == o->data) GXInitTexObjData(&cached.real, o->data);
      }
    }
  }
  GXInitTexObjWrapMode(real, static_cast<GXTexWrapMode>(o->wrapS), static_cast<GXTexWrapMode>(o->wrapT));
  if (o->flags & kLod) {
    __real_GXInitTexObjLOD(real, static_cast<GXTexFilter>(o->minFilt), static_cast<GXTexFilter>(magFilt), o->minLod,
                           o->maxLod, o->lodBias, (o->flags & kBiasClamp) != 0, (o->flags & kEdgeLod) != 0,
                           static_cast<GXAnisotropy>(o->aniso));
  }
  __real_GXLoadTexObj(real, static_cast<GXTexMapID>(id));
}

void __wrap_GXInitTlutObj(GameTlutObj* o, const void* data, u32 format, u16 entries) {
  o->data = data;
  o->format = static_cast<uint16_t>(format);
  o->entries = entries;
  o->pad = 0;
}

void __wrap_GXLoadTlut(const GameTlutObj* o, u32 idx) {
  GXTlutObj real;
  __real_GXInitTlutObj(&real, o->data, static_cast<GXTlutFmt>(o->format), o->entries);
  __real_GXLoadTlut(&real, idx);
}

/* Blocks of 64 KB and more, for the race event count (video_aurora.c,
 * hitch_log). */
extern "C" uint64_t mkgp2pc_perf_big_allocs, mkgp2pc_perf_big_alloc_bytes;
uint64_t mkgp2pc_perf_big_allocs, mkgp2pc_perf_big_alloc_bytes;

/* Every block of the game's heap comes from here. What the archive
 * conversion recorded about those addresses belongs to an archive that has
 * been freed since. */
void* __wrap_OSAllocFromHeap(int heap, u32 size) {
#ifdef __linux__
  void* p = mkgp2pc_san_OSAllocFromHeap != nullptr ? mkgp2pc_san_OSAllocFromHeap(heap, size) : __real_OSAllocFromHeap(heap, size);
#else
  void* p = __real_OSAllocFromHeap(heap, size);
#endif
  if (p != nullptr) {
    mkgp2pc_array_forget(p, size);
    if (size >= (64u << 10)) {
      mkgp2pc_perf_big_allocs++;
      mkgp2pc_perf_big_alloc_bytes += size;
    }
  }
  return p;
}

/* The size of the heap block that starts at `base`, 0 when no block starts
 * there. The game's allocator (src/game/OSAlloc_Game.cpp) keeps a 32-byte
 * header in front of each block: the previous and next allocated block and
 * the size, header included, in steps of 32. The links are checked both
 * ways, so data that only looks like a header is not taken. */
struct HeapCell {
  HeapCell* prev;
  HeapCell* next;
  int32_t size;
};
static uint32_t heap_block_extent(const void* base, uintptr_t end) {
#ifdef __linux__
  if (mkgp2pc_san_block_size != nullptr) {
    return mkgp2pc_san_block_size(base); /* the red zones ask for more */
  }
#endif
  const auto in_memory = [end](const void* p) {
    const uintptr_t at = reinterpret_cast<uintptr_t>(p);
    return at >= 0x80000000u && at + sizeof(HeapCell) <= end && (at & 31) == 0;
  };
  const uintptr_t at = reinterpret_cast<uintptr_t>(base);
  if (at < 0x80000000u + 32 || !in_memory(reinterpret_cast<const void*>(at - 32))) {
    return 0;
  }
  const HeapCell* cell = reinterpret_cast<const HeapCell*>(at - 32);
  if (cell->size < 64 || (cell->size & 31) != 0 || at - 32 + static_cast<uint32_t>(cell->size) > end) {
    return 0;
  }
  if (cell->prev == nullptr && cell->next == nullptr) {
    return 0;
  }
  if (cell->prev != nullptr && (!in_memory(cell->prev) || cell->prev->next != cell)) {
    return 0;
  }
  if (cell->next != nullptr && (!in_memory(cell->next) || cell->next->prev != cell)) {
    return 0;
  }
  return static_cast<uint32_t>(cell->size) - 32;
}

/* the position array, for the wide picture's look into display lists */
static const u8* mkgp2pc_wide_pos_array;
static u32 mkgp2pc_wide_pos_stride;
void __wrap_GXSetArray(u32 attr, const void* base, u8 stride) {
  const uintptr_t end = 0x83000000u;
  uint32_t size = mkgp2pc_array_extent(base);
  if (size == 0) {
    size = heap_block_extent(base, end);
  }
  if (size == 0) {
    size = 0x10000;
    const uintptr_t at = reinterpret_cast<uintptr_t>(base);
    if (at < end && at + size > end) {
      size = static_cast<uint32_t>(end - at);
    }
  }
  if (attr == GX_VA_POS) {
    mkgp2pc_wide_pos_array = static_cast<const u8*>(base);
    mkgp2pc_wide_pos_stride = stride;
  }
  __real_GXSetArray(static_cast<GXAttr>(attr), base, size, stride, false);
}

namespace {
/* What the SDK's GXInit leaves in the registers: black ambient, white material. */
GXColor sAmb[2] = {{0, 0, 0, 0}, {0, 0, 0, 0}};
GXColor sMat[2] = {{255, 255, 255, 255}, {255, 255, 255, 255}};

void set_chan_color(GXColor* reg, u32 id, GXColor color, void (*real)(GXChannelID, GXColor)) {
  u32 chan;
  switch (id) {
  case GX_COLOR0:
  case GX_COLOR1:
    chan = id - GX_COLOR0;
    reg[chan].r = color.r;
    reg[chan].g = color.g;
    reg[chan].b = color.b;
    break;
  case GX_ALPHA0:
  case GX_ALPHA1:
    chan = id - GX_ALPHA0;
    reg[chan].a = color.a;
    break;
  case GX_COLOR0A0:
  case GX_COLOR1A1:
    chan = id - GX_COLOR0A0;
    reg[chan] = color;
    break;
  default:
    return;
  }
  real(chan == 0 ? GX_COLOR0A0 : GX_COLOR1A1, reg[chan]);
}
} // namespace

void __wrap_GXSetChanAmbColor(u32 id, GXColor color) { set_chan_color(sAmb, id, color, __real_GXSetChanAmbColor); }
void __wrap_GXSetChanMatColor(u32 id, GXColor color) { set_chan_color(sMat, id, color, __real_GXSetChanMatColor); }

/* The game changes texture memory in place and says so with this call.
 * The texture objects are kept; each one's data version goes up when it is
 * next loaded, so that Aurora looks at the data again. Making new objects
 * instead gave Aurora a new texture id for every texture of every frame
 * (the kart shadow pass calls this once a frame, HSD_ShadowEndRender), each
 * kept in its caches for ten seconds. */
void __wrap_GXInvalidateTexAll(void) {
  sTexEpoch++;
  __real_GXInvalidateTexAll();
}
}

/*
 * Item shadow record for dumps. The game draws one small textured board
 * (model eff_tip_aura_w: 64x64 RGB5A3 picture, a 32-byte display list of
 * one quad of +-2.5 units) under every item. Each such draw of the frame is
 * kept with the matrices in force, the board's place on the screen worked
 * out from them, and the constant alpha the game asked for, so that a dump
 * (state.txt) can be compared with its picture.
 */
extern "C" {
void __real_GXSetProjection(const void* mtx, u32 type);
void __real_GXLoadPosMtxImm(const void* mtx, u32 id);
void __real_GXCallDisplayList(const void* list, u32 nbytes);
void __real_GXSetTevKColor(u32 id, GXColor color);
}
namespace {
struct ShadowDraw {
  float mv[3][4];
  float box[4]; /* left, top, right, bottom in a 640x480 picture */
  float w;      /* clip-space w of the board's centre */
  uint8_t kAlpha[4];
};
float sProj[4][4];
u32 sProjType;
float sPosMtx[3][4];
GXColor sKColor[4];
ShadowDraw sShadowNow[16], sShadowLast[16];
int sShadowNowCount, sShadowLastCount;
} // namespace

void mkgp2pc_wide_projection(void); /* below: sends sProj, corrected for a wide picture */
bool wide_list_before(const void* list, u32 nbytes);
void wide_list_after(void);
void wide_census_projection(void* caller);
void wide_census_draw(int kind);
extern "C" void __wrap_GXSetProjection(const void* mtx, u32 type) {
  std::memcpy(sProj, mtx, sizeof(sProj));
  sProjType = type;
  wide_census_projection(__builtin_return_address(0));
  mkgp2pc_wide_projection();
}
void mkgp2pc_wide_posmtx(const void* mtx, u32 id);
extern "C" void __wrap_GXLoadPosMtxImm(const void* mtx, u32 id) {
  if (id == 0) {
    std::memcpy(sPosMtx, mtx, sizeof(sPosMtx));
  }
  mkgp2pc_wide_posmtx(mtx, id);
  __real_GXLoadPosMtxImm(mtx, id);
}
extern "C" void __wrap_GXSetTevKColor(u32 id, GXColor color) {
  if (id < 4) {
    sKColor[id] = color;
  }
  __real_GXSetTevKColor(id, color);
}
/*
 * The frame's draw commands, for dumps (docs/port/dumps.md,
 * port/tools/gx_fifo.py). Aurora's GX functions do not draw: they write the
 * console's command stream (BP / CP / XF register loads, vertex data, and
 * Aurora's own commands for what the console passed as addresses) into a
 * buffer that a worker thread works through. That buffer is copied here as
 * it grows, so that a dump can say what was sent for a frame, in order.
 *
 * The buffer is emptied inside some calls (GXDrawDone, the copies, the end
 * of the frame). Before each of those known here the new bytes are taken
 * and the buffer is emptied by hand (AuroraGXSync), so what such a call
 * writes itself starts at zero again; a note names the call. Anywhere else
 * a buffer that became shorter is recorded as "emptied unseen" (the bytes
 * since the last look are missing).
 *
 * File: "MKGX1\0\0\0", then records: u32 kind, u32 length, payload
 * (little-endian). Kind 0: stream bytes. 1: a note (text). 2: the vertex
 * description and formats in force at the frame's start (21 attribute
 * types, then 8 formats x 12 attributes x (count, type, shift)).
 * MKGP2PC_DUMP_GX=0 switches the copying off.
 */
namespace aurora::gx::fifo {
const uint8_t* get_buffer_data();
uint32_t get_buffer_size();
} // namespace aurora::gx::fifo
extern "C" {
typedef struct gzFile_s* gzFile; /* zlib without its header, as in diag.c */
gzFile gzopen(const char* path, const char* mode);
int gzwrite(gzFile file, const void* buf, unsigned len);
int gzclose(gzFile file);
}
namespace {
std::vector<uint8_t> sGxNow, sGxLast;
uint32_t sGxSeen;
bool sGxNeedState = true;
int sGxOn = -1;
bool gxlog_on() {
  if (sGxOn < 0) {
    const char* v = getenv("MKGP2PC_DUMP_GX");
    sGxOn = v == nullptr || strcmp(v, "0") != 0;
  }
  return sGxOn != 0;
}
void gxlog_record(u32 kind, const void* data, u32 size) {
  const u32 head[2] = {kind, size};
  const auto* h = reinterpret_cast<const uint8_t*>(head);
  sGxNow.insert(sGxNow.end(), h, h + 8);
  const auto* d = static_cast<const uint8_t*>(data);
  sGxNow.insert(sGxNow.end(), d, d + size);
}
void gxlog_state() {
  uint8_t st[21 + 8 * 12 * 3];
  for (int a = 0; a < 21; a++) {
    GXAttrType t = GX_NONE;
    GXGetVtxDesc(static_cast<GXAttr>(a), &t);
    st[a] = static_cast<uint8_t>(t);
  }
  uint8_t* o = st + 21;
  for (int f = 0; f < 8; f++) {
    for (int a = GX_VA_POS; a <= GX_VA_TEX7; a++) {
      GXCompCnt cnt = static_cast<GXCompCnt>(0);
      GXCompType type = static_cast<GXCompType>(0);
      u8 shift = 0;
      GXGetVtxAttrFmt(static_cast<GXVtxFmt>(f), static_cast<GXAttr>(a), &cnt, &type, &shift);
      *o++ = static_cast<uint8_t>(cnt);
      *o++ = static_cast<uint8_t>(type);
      *o++ = shift;
    }
  }
  gxlog_record(2, st, sizeof(st));
}
void gxlog_sample() {
  if (!gxlog_on()) {
    return;
  }
  if (sGxNeedState) {
    sGxNeedState = false;
    gxlog_state();
  }
  const uint32_t size = aurora::gx::fifo::get_buffer_size();
  if (size < sGxSeen) {
    static const char text[] = "emptied unseen: commands since the last look are missing";
    gxlog_record(1, text, sizeof(text) - 1);
    sGxSeen = 0;
  }
  if (size > sGxSeen) {
    gxlog_record(0, aurora::gx::fifo::get_buffer_data() + sGxSeen, size - sGxSeen);
    sGxSeen = size;
  }
}
/* around a call that empties the buffer itself */
void gxlog_before_emptying() {
  if (!gxlog_on()) {
    return;
  }
  gxlog_sample();
  AuroraGXSync();
  sGxSeen = 0;
}
void gxlog_after_emptying(const char* fmt, ...) {
  if (!gxlog_on()) {
    return;
  }
  const uint32_t size = aurora::gx::fifo::get_buffer_size();
  if (size != 0) {
    /* all of the call's own commands, or those after its emptying */
    gxlog_record(0, aurora::gx::fifo::get_buffer_data(), size);
  }
  sGxSeen = size;
  char text[160];
  va_list ap;
  va_start(ap, fmt);
  const int n = vsnprintf(text, sizeof(text), fmt, ap);
  va_end(ap);
  gxlog_record(1, text, static_cast<u32>(n < 0 ? 0 : n >= static_cast<int>(sizeof(text)) ? sizeof(text) - 1 : n));
}
void gxlog_file(const char* dir, const char* name, const std::vector<uint8_t>& bytes) {
  char path[700];
  snprintf(path, sizeof(path), "%s/%s", dir, name);
  gzFile z = gzopen(path, "wb1");
  if (z == nullptr) {
    return;
  }
  gzwrite(z, "MKGX1\0\0\0", 8);
  for (size_t at = 0; at < bytes.size();) {
    const size_t n = bytes.size() - at < (1u << 24) ? bytes.size() - at : (1u << 24);
    gzwrite(z, bytes.data() + at, static_cast<unsigned>(n));
    at += n;
  }
  gzclose(z);
}
} // namespace
/* video_aurora.c: before the frame is handed over (retrace: for the note) */
extern "C" void mkgp2pc_gxlog_frame_end(void) { gxlog_sample(); }
/* ... and after: the frame's record becomes "the frame before" */
extern "C" void mkgp2pc_gxlog_frame_next(void) {
  if (!gxlog_on()) {
    return;
  }
  sGxLast.swap(sGxNow);
  sGxNow.clear();
  sGxSeen = 0;
  sGxNeedState = true;
}
/* gx_fifo.bin.gz: the frame so far (at F9: the whole frame, the dump is made
 * at its end). withLast (a crash): gx_fifo_prev.bin.gz, the frame before. */
extern "C" void mkgp2pc_gxlog_write(const char* dir, int withLast) {
  if (!gxlog_on()) {
    return;
  }
  gxlog_sample();
  gxlog_file(dir, "gx_fifo.bin.gz", sGxNow);
  if (withLast) {
    gxlog_file(dir, "gx_fifo_prev.bin.gz", sGxLast);
  }
}
extern "C" void __real_GXDrawDone(void);
extern "C" void __wrap_GXDrawDone(void) {
  gxlog_before_emptying();
  __real_GXDrawDone();
  gxlog_after_emptying("GXDrawDone");
}

extern "C" bool mkgp2pc_skip_draw;
extern "C" void __wrap_GXCallDisplayList(const void* list, u32 nbytes) {
  if (mkgp2pc_skip_draw) {
    return;
  }
  wide_census_draw(5);
  if (mkgp2pc_board_texture && nbytes == 32 && sShadowNowCount < 16) {
    ShadowDraw& d = sShadowNow[sShadowNowCount++];
    std::memcpy(d.mv, sPosMtx, sizeof(d.mv));
    d.box[0] = d.box[1] = 1e9f;
    d.box[2] = d.box[3] = -1e9f;
    for (int i = 0; i < 5; i++) {
      const float x = i == 4 ? 0.f : ((i & 1) ? 2.5f : -2.5f), y = i == 4 ? 0.f : ((i & 2) ? 2.5f : -2.5f);
      float v[4] = {0, 0, 0, 1}, c[4];
      for (int r = 0; r < 3; r++) {
        v[r] = sPosMtx[r][0] * x + sPosMtx[r][1] * y + sPosMtx[r][3];
      }
      for (int r = 0; r < 4; r++) {
        c[r] = sProj[r][0] * v[0] + sProj[r][1] * v[1] + sProj[r][2] * v[2] + sProj[r][3] * v[3];
      }
      if (i == 4) {
        d.w = c[3];
        break;
      }
      if (c[3] > 0.f) {
        const float sx = (c[0] / c[3] * 0.5f + 0.5f) * 640.f, sy = (0.5f - c[1] / c[3] * 0.5f) * 480.f;
        d.box[0] = sx < d.box[0] ? sx : d.box[0];
        d.box[1] = sy < d.box[1] ? sy : d.box[1];
        d.box[2] = sx > d.box[2] ? sx : d.box[2];
        d.box[3] = sy > d.box[3] ? sy : d.box[3];
      }
    }
    for (int i = 0; i < 4; i++) {
      d.kAlpha[i] = sKColor[i].a;
    }
  }
  const bool wide = wide_list_before(list, nbytes);
  __real_GXCallDisplayList(list, nbytes);
  if (wide) {
    wide_list_after();
  }
  gxlog_sample();
}
/* video_aurora.c: at the end of each frame, and when a dump is written. */
extern "C" void mkgp2pc_shadow_record_frame(void) {
  if (sShadowNowCount > 0) {
    std::memcpy(sShadowLast, sShadowNow, sizeof(sShadowLast));
    sShadowLastCount = sShadowNowCount;
  }
  sShadowNowCount = 0;
}
extern "C" void mkgp2pc_shadow_record_write(FILE* f) {
  /* the frame being finished if it drew any (a dump made while running),
   * else the last one that was drawn (a dump made while paused) */
  const ShadowDraw* list = sShadowNowCount > 0 ? sShadowNow : sShadowLast;
  const int count = sShadowNowCount > 0 ? sShadowNowCount : sShadowLastCount;
  std::fprintf(f, "item shadow boards drawn: %d\n", count);
  for (int i = 0; i < count; i++) {
    const ShadowDraw& d = list[i];
    std::fprintf(f, " board %d: screen x %.0f..%.0f y %.0f..%.0f, w %.1f, scale %.2f, constant alpha K0..K3 %u %u %u %u\n", i,
                 d.box[0], d.box[2], d.box[1], d.box[3], d.w,
                 std::sqrt(d.mv[0][0] * d.mv[0][0] + d.mv[1][0] * d.mv[1][0] + d.mv[2][0] * d.mv[2][0]), d.kAlpha[0],
                 d.kAlpha[1], d.kAlpha[2], d.kAlpha[3]);
  }
}

extern "C" void __real_HSD_ShadowSetSize(void* shadow, u16 width, u16 height);
extern "C" void __wrap_HSD_ShadowSetSize(void* shadow, u16 width, u16 height) {
  const u16 limit = 480;
  __real_HSD_ShadowSetSize(shadow, width > limit ? limit : width, height > limit ? limit : height);
}

// ---- Full speed (F10/Tab): frames that are not shown ----
// The game runs as fast as the machine can while the window is still given
// about 60 pictures a second. On the frames in between everything that
// draws is dropped here, before it reaches the rendering library: vertex
// data, display lists and copies of the frame buffer. State (matrices,
// textures, TEV) still goes through, so the next shown frame starts from
// what the game last set. Presenting every frame at full speed ended inside
// webgpu_dawn.dll on Windows within seconds (2026-11-11).
bool mkgp2pc_skip_draw = false;
// A wide picture (MKGP2PC_ASPECT, see "Wide picture" below) follows the
// vertex stream: every value goes through mkgp2pc_wide_value, which keeps
// the 2D primitives back (answer true: the value is not to be sent on).
extern "C" bool mkgp2pc_wide_on, mkgp2pc_wide_capture;
extern "C" bool mkgp2pc_wide_value(unsigned size, u32 bits);
static inline u32 wide_bits(f32 v) { u32 b; std::memcpy(&b, &v, 4); return b; }
static inline u32 wide_bits(u32 v) { return v; }
static inline u32 wide_bits(s32 v) { return static_cast<u32>(v); }
static inline u32 wide_bits(u16 v) { return v; }
static inline u32 wide_bits(s16 v) { return static_cast<u16>(v); }
static inline u32 wide_bits(u8 v) { return v; }
static inline u32 wide_bits(s8 v) { return static_cast<u8>(v); }
template <class T> static inline void send_vertex(void (*real)(T), T v) {
  if (mkgp2pc_wide_on && mkgp2pc_wide_value(sizeof(T), wide_bits(v))) {
    return;
  }
  if (!mkgp2pc_skip_draw) {
    real(v);
  }
}
/* Several values belong to a vertex: kept back or not is settled before the
 * first (the last one may complete the primitive). */
template <class T, class... More> static inline void send_vertex(void (*real)(T, More...), T v, More... more) {
  if (mkgp2pc_wide_on) {
    const bool kept = mkgp2pc_wide_capture;
    mkgp2pc_wide_value(sizeof(T), wide_bits(v));
    (mkgp2pc_wide_value(sizeof(More), wide_bits(more)), ...);
    if (kept) {
      return;
    }
  }
  if (!mkgp2pc_skip_draw) {
    real(v, more...);
  }
}
#define VERTEX_CALL(name, params, ...) \
  void __real_##name params; \
  void __wrap_##name params { send_vertex(__real_##name, __VA_ARGS__); }
extern "C" {
VERTEX_CALL(GXPosition3f32, (f32 x, f32 y, f32 z), x, y, z)
VERTEX_CALL(GXPosition3u16, (u16 x, u16 y, u16 z), x, y, z)
VERTEX_CALL(GXPosition3s16, (s16 x, s16 y, s16 z), x, y, z)
VERTEX_CALL(GXPosition3u8, (u8 x, u8 y, u8 z), x, y, z)
VERTEX_CALL(GXPosition3s8, (s8 x, s8 y, s8 z), x, y, z)
VERTEX_CALL(GXPosition2f32, (f32 x, f32 y), x, y)
VERTEX_CALL(GXPosition2u16, (u16 x, u16 y), x, y)
VERTEX_CALL(GXPosition2s16, (s16 x, s16 y), x, y)
VERTEX_CALL(GXPosition2u8, (u8 x, u8 y), x, y)
VERTEX_CALL(GXPosition2s8, (s8 x, s8 y), x, y)
VERTEX_CALL(GXPosition1x16, (u16 index), index)
VERTEX_CALL(GXPosition1x8, (u8 index), index)
VERTEX_CALL(GXNormal3f32, (f32 x, f32 y, f32 z), x, y, z)
VERTEX_CALL(GXNormal3s16, (s16 x, s16 y, s16 z), x, y, z)
VERTEX_CALL(GXNormal3s8, (s8 x, s8 y, s8 z), x, y, z)
VERTEX_CALL(GXNormal1x16, (u16 index), index)
VERTEX_CALL(GXNormal1x8, (u8 index), index)
VERTEX_CALL(GXColor4u8, (u8 r, u8 g, u8 b, u8 a), r, g, b, a)
VERTEX_CALL(GXColor3u8, (u8 r, u8 g, u8 b), r, g, b)
VERTEX_CALL(GXColor1u32, (u32 clr), clr)
VERTEX_CALL(GXColor1u16, (u16 clr), clr)
VERTEX_CALL(GXColor1x16, (u16 index), index)
VERTEX_CALL(GXColor1x8, (u8 index), index)
VERTEX_CALL(GXTexCoord2f32, (f32 s, f32 t), s, t)
VERTEX_CALL(GXTexCoord2u16, (u16 s, u16 t), s, t)
VERTEX_CALL(GXTexCoord2s16, (s16 s, s16 t), s, t)
VERTEX_CALL(GXTexCoord2u8, (u8 s, u8 t), s, t)
VERTEX_CALL(GXTexCoord2s8, (s8 s, s8 t), s, t)
VERTEX_CALL(GXTexCoord1f32, (f32 s), s)
VERTEX_CALL(GXTexCoord1u16, (u16 s), s)
VERTEX_CALL(GXTexCoord1s16, (s16 s), s)
VERTEX_CALL(GXTexCoord1u8, (u8 s), s)
VERTEX_CALL(GXTexCoord1s8, (s8 s), s)
VERTEX_CALL(GXTexCoord1x16, (u16 index), index)
VERTEX_CALL(GXTexCoord1x8, (u8 index), index)
void __real_GXEnd(void);
bool mkgp2pc_wide_begin(GXPrimitive type, GXVtxFmt vtxfmt, u16 nverts);
void __wrap_GXEnd(void) {
  if (mkgp2pc_wide_on && mkgp2pc_wide_capture) {
    return;
  }
  if (!mkgp2pc_skip_draw) {
    __real_GXEnd();
    gxlog_sample();
  }
}
void __real_GXBegin(GXPrimitive type, GXVtxFmt vtxfmt, u16 nverts);
void __wrap_GXBegin(GXPrimitive type, GXVtxFmt vtxfmt, u16 nverts) {
  if (!mkgp2pc_skip_draw && !mkgp2pc_wide_begin(type, vtxfmt, nverts)) {
    __real_GXBegin(type, vtxfmt, nverts);
  }
}
/*
 * Texture copies at a frame buffer size that is not a whole multiple of
 * 640x480 (docs/port/widescreen.md, "Texture copies").
 *
 * The rendering library maps a copy's source rectangle, given in 640x480
 * units, outwards to whole pixels of the frame buffer. Where an edge falls
 * on less than half a pixel, the copy takes one row or column more than the
 * game's draws could have reached: a pixel is drawn only when its centre is
 * inside. That pixel holds whatever the frame buffer had there before. The
 * kart shadow image (480x480 at the left of the frame buffer, census.md)
 * then has an edge column of the previous scene, mostly black, and every
 * road texel the image's texture coordinates put beyond its edge repeats
 * that column: black road behind and beside the camera (seen on Yoshi Park
 * at 854x480, 16:9 at scale 1; 1280x720 and 1920x1080 are whole multiples).
 * The game's rectangle is narrowed by one unit at such an edge, so that the
 * copy ends on a pixel the game drew; the copy keeps its size, so its
 * picture is stretched by one or two pixels. Whole multiples (and so the
 * 4:3 picture at whole scales) are not changed.
 */
static float sCopyScaleX, sCopyScaleY;
extern "C" int mkgp2pc_close_gaps; /* wide_sprite.c: a line in the title logo */
extern "C" void mkgp2pc_copy_target(unsigned width, unsigned height) {
  mkgp2pc_close_gaps = height > 480; /* at scale 1 nothing shows */
  sCopyScaleX = static_cast<float>(width) / 640.0f;
  sCopyScaleY = static_cast<float>(height) / 480.0f;
}
static void copy_edges(u16& lo, u16& len, float scale) {
  if (scale <= 0.0f || len < 3) {
    return;
  }
  const float a = static_cast<float>(lo) * scale;
  if (a - std::floor(a) > 0.5f) { /* the first pixel's centre is outside */
    lo++;
    len--;
  }
  const float b = static_cast<float>(lo + len) * scale;
  const float fb = b - std::floor(b);
  if (fb > 0.0f && fb <= 0.5f) { /* the last pixel's centre is outside */
    len--;
  }
}
void __real_GXSetTexCopySrc(u16 left, u16 top, u16 wd, u16 ht);
void __wrap_GXSetTexCopySrc(u16 left, u16 top, u16 wd, u16 ht) {
  copy_edges(left, wd, sCopyScaleX);
  copy_edges(top, ht, sCopyScaleY);
  __real_GXSetTexCopySrc(left, top, wd, ht);
}
static bool s_showHold;
void __real_GXCopyTex(void* dest, GXBool clear);
void __wrap_GXCopyTex(void* dest, GXBool clear) {
  if (!mkgp2pc_skip_draw) {
    sCopyTargets.insert(dest);
    static int show = -1;
    if (show < 0) show = getenv("MKGP2PC_SHOW_COPY") != nullptr;
    if (show) { /* MKGP2PC_SHOW_COPY=1, debugging: the copied image stays on screen instead of the scene */
      gxlog_before_emptying();
      __real_GXCopyTex(dest, GX_FALSE);
      gxlog_after_emptying("GXCopyTex dest %p (shown instead of the scene)", dest);
      mkgp2pc_skip_draw = true;
      s_showHold = true;
      return;
    }
    gxlog_before_emptying();
    __real_GXCopyTex(dest, clear);
    gxlog_after_emptying("GXCopyTex dest %p clear %d", dest, (int)clear);
  }
}
/*
 * GXPeekZ: the depth of one point of the finished picture. The game uses it
 * for the sun's lens flare (clLensFlare, ZProbe_SampleAll): hidden when
 * something nearer than the sky is drawn there. The points of a frame are
 * collected and asked for together right before the frame is copied out;
 * the answer comes from the graphics card some frames later
 * (dawn_peek_z.cpp), so the game gets the newest one that has arrived for
 * the same variable. Until 2026-12-31 this was a stub: the depth stayed 0
 * and the flare was never drawn.
 */
bool mkgp2pc_peek_z_capture(const float (*points)[2], uint32_t count, uint64_t frame);
uint64_t mkgp2pc_peek_z_result(uint32_t* z, uint32_t max, uint32_t* count);
extern bool mkgp2pc_skip_draw;
namespace {
constexpr uint32_t PeekMax = 8;      /* points a frame; the game has 4 at most */
constexpr uint64_t PeekHistory = 16; /* frames an answer may be old */
struct PeekFrame {
  uint64_t frame = 0;
  uint32_t count = 0;
  const u32* key[PeekMax] = {};
  float at[PeekMax][2] = {};
};
PeekFrame sPeeks[PeekHistory]; /* what each of the last frames asked for */
PeekFrame sPeekNow;
uint64_t sPeekFrame;
} // namespace
void GXPeekZ(u16 x, u16 y, u32* z) {
  uint32_t values[PeekMax], count = 0;
  const uint64_t frame = mkgp2pc_peek_z_result(values, PeekMax, &count);
  const PeekFrame& asked = sPeeks[frame % PeekHistory];
  if (frame != 0 && asked.frame == frame && sPeekFrame - frame < PeekHistory) {
    for (uint32_t i = 0; i < count && i < asked.count; i++) {
      if (asked.key[i] == z) {
        *z = values[i];
      }
    }
  }
  if (sPeekNow.count < PeekMax) {
    sPeekNow.key[sPeekNow.count] = z;
    sPeekNow.at[sPeekNow.count][0] = (x + 0.5f) / 640.0f;
    sPeekNow.at[sPeekNow.count][1] = (y + 0.5f) / 480.0f;
    sPeekNow.count++;
  }
}
static void peek_z_flush(void) {
  if (sPeekNow.count == 0) {
    return;
  }
  static int on = -1; /* MKGP2PC_PEEK_Z=0: no depth, as before (for comparisons) */
  if (on < 0) {
    const char* e = getenv("MKGP2PC_PEEK_Z");
    on = e == nullptr || std::strcmp(e, "0") != 0;
  }
  if (on && mkgp2pc_peek_z_capture(sPeekNow.at, sPeekNow.count, sPeekFrame + 1)) {
    sPeekNow.frame = ++sPeekFrame;
    sPeeks[sPeekFrame % PeekHistory] = sPeekNow;
  }
  sPeekNow.count = 0;
}
void __real_GXCopyDisp(void* dest, GXBool clear);
void mkgp2pc_video_before_copy_disp(void); /* video_aurora.c: a dump's picture */
bool mkgp2pc_display_copied = false; /* video_aurora.c, frame_held */
void __wrap_GXCopyDisp(void* dest, GXBool clear) {
  mkgp2pc_display_copied = true;
  if (s_showHold) {
    s_showHold = false;
    mkgp2pc_skip_draw = false;
  }
  if (mkgp2pc_skip_draw) {
    sPeekNow.count = 0;
  } else {
    gxlog_before_emptying();
    peek_z_flush();
    mkgp2pc_video_before_copy_disp();
    gxlog_before_emptying();
    __real_GXCopyDisp(dest, clear);
    gxlog_after_emptying("GXCopyDisp dest %p clear %d", dest, (int)clear);
  }
}
}

extern "C" {
VERTEX_CALL(GXCmd1u8, (u8 x), x)
VERTEX_CALL(GXCmd1u16, (u16 x), x)
VERTEX_CALL(GXCmd1u32, (u32 x), x)
void __real_GXCmd1u64(const u64 x);
void __wrap_GXCmd1u64(const u64 x) {
  if (mkgp2pc_wide_on) {
    const bool kept = mkgp2pc_wide_capture;
    mkgp2pc_wide_value(4, (u32)(x >> 32));
    mkgp2pc_wide_value(4, (u32)x);
    if (kept) {
      return;
    }
  }
  if (!mkgp2pc_skip_draw) {
    __real_GXCmd1u64(x);
  }
}
VERTEX_CALL(GXParam1u8, (u8 x), x)
VERTEX_CALL(GXParam1u16, (u16 x), x)
VERTEX_CALL(GXParam1u32, (u32 x), x)
VERTEX_CALL(GXParam1s8, (s8 x), x)
VERTEX_CALL(GXParam1s16, (s16 x), x)
VERTEX_CALL(GXParam1s32, (s32 x), x)
VERTEX_CALL(GXParam1f32, (f32 x), x)
VERTEX_CALL(GXParam3f32, (f32 x, f32 y, f32 z), x, y, z)
VERTEX_CALL(GXParam4f32, (f32 x, f32 y, f32 z, f32 w), x, y, z, w)
}

/*
 * Wide picture (MKGP2PC_ASPECT=16:9, docs/port/widescreen.md).
 *
 * The window and the frame buffer are wider than 4:3 and the rendering
 * library spreads the game's 640x480 over all of it (viewport policy
 * "stretch", video_aurora.c). mkgp2pc_wide_k is how much too wide that
 * makes everything: (width / height) / (4 / 3), 1 when the feature is off.
 *
 * Every projection the game sets while its viewport is the whole screen is
 * narrowed by that factor about the centre. The 4:3 picture then sits
 * undistorted in the middle, and because nothing clips at its edges, the 3D
 * scene simply continues into the side areas: same vertical field of view,
 * more to the left and right. Draws into part of the frame buffer (the kart
 * shadow image, pictures rendered for textures) are not touched.
 *
 * What the game still does for 4:3 and what is done about it:
 *  - Its culling frustum (Build__13CameraFrustumFffff, built from the camera's aspect) would
 *    drop objects inside the side areas: the aspect it is given is widened.
 *  - 2D primitives (orthographic projection, vertices written one by one)
 *    are kept until their last vertex has come. A quad (or triangle, or
 *    whole strip) that reaches from the left edge of the 4:3 picture to the
 *    right edge is drawn stretched over the whole width: backgrounds,
 *    fades, the saved frame of a transition. The edge tiles of a tiled
 *    background are repeated outwards. Everything else keeps its shape in
 *    the middle and is clipped to the 4:3 picture (the scissor moves with
 *    it), so parts that the arcade screen hid beyond its edges stay hidden.
 *    Except what is moving across the left or right edge: that is moved
 *    outwards so that it leaves or enters at the real edge of the screen
 *    (mkgp2pc_wide_end).
 *  - Whole-screen images cut into several quads (rows) and models drawn as
 *    display lists under the 2D projection (the dash effect) are stretched
 *    like single full-width quads. The full list of rules and of the code
 *    that draws in screen space: docs/port/widescreen.md, "Census".
 *  - MKGP2PC_TRACE_WIDE=1 prints how each kept primitive was classified,
 *    =late what a rule got right one frame too late, =gap narrow gaps between sprites.
 *  - GXGetProjectionv gives back what the game set, not the narrowed
 *    matrix: the game saves and restores projections with it, and
 *    ProjectPoint__8clCameraFPfPfPfPffff computes 640x480 positions with it, which then land
 *    where the 2D layer draws them.
 */
extern "C" {
float mkgp2pc_wide_k = 1.0f;
extern float mkgp2pc_view_wide; /* the same for the game's sources (wide_sprite.c) */
unsigned mkgp2pc_wide_retrace;
bool mkgp2pc_wide_on, mkgp2pc_wide_capture;
void __real_GXSetViewport(f32 left, f32 top, f32 wd, f32 ht, f32 nearz, f32 farz);
void __real_GXSetViewportJitter(f32 left, f32 top, f32 wd, f32 ht, f32 nearz, f32 farz, u32 field);
void __real_GXSetCurrentMtx(u32 id);
void __real_GXSetScissor(u32 left, u32 top, u32 wd, u32 ht);
void __real_Build__13CameraFrustumFffff(float* frustum, float fovy, float aspect, float zfar, float znear);
}
namespace {
bool sFullView = true;
bool sProjSet;
float sMtx[10][3][4];
u32 sCurMtx;
struct WideValue {
  u8 size;
  u32 bits;
};
std::vector<WideValue> sWide;
u32 sWideBytes, sWideWant;
GXPrimitive sWideType;
GXVtxFmt sWideFmt;
u16 sWideVerts;
int sWidePosOff; /* byte offset of the position in a vertex */
int sWidePosN;   /* 2 or 3 floats */

bool wide_on() { return mkgp2pc_wide_k > 1.001f; }

u32 sScis[4] = {0, 0, 640, 480};

/* The game's scissor is in 640x480 units like everything else. For the 2D
 * layer it is moved with the narrowed picture, so that a clipping window
 * stays on its text and nothing drawn outside the 4:3 picture (parts the
 * arcade screen never showed) appears in the side areas. The 3D scene and
 * the stretched whole-screen draws keep the scissor as the game gave it. */
void apply_scissor(bool narrow, bool open = false) {
  if (open && sScis[0] == 0 && sScis[0] + sScis[2] >= 640) {
    narrow = false;
  }
  if (!narrow) {
    __real_GXSetScissor(sScis[0], sScis[1], sScis[2], sScis[3]);
    return;
  }
  const float s = 1.0f / mkgp2pc_wide_k;
  const float l = std::floor(320.0f + (static_cast<float>(sScis[0]) - 320.0f) * s);
  const float r = std::ceil(320.0f + (static_cast<float>(sScis[0] + sScis[2]) - 320.0f) * s);
  __real_GXSetScissor(static_cast<u32>(l), sScis[1], static_cast<u32>(r - l), sScis[3]);
}

/* shift: added to x after the game's projection (in units of the 4:3
 * picture, 2 is its width), before the narrowing. */
void send_projection(bool narrow, float shift = 0.0f, bool clip = true) {
  float m[4][4];
  std::memcpy(m, sProj, sizeof(m));
  if (narrow) {
    const float s = 1.0f / mkgp2pc_wide_k;
    m[0][3] += shift;
    for (int c = 0; c < 4; c++) {
      m[0][c] *= s;
    }
  }
  __real_GXSetProjection(m, sProjType);
  if (wide_on()) {
    apply_scissor(narrow && sProjType != GX_PERSPECTIVE, !clip);
  }
}

void view_changed(f32 left, f32 top, f32 wd, f32 ht) {
  const bool full = left <= 0.5f && top <= 0.5f && wd >= 639.5f && ht >= 479.5f;
  if (full != sFullView) {
    sFullView = full;
    if (sProjSet && wide_on()) {
      send_projection(full);
    }
  }
}

void wide_replay(size_t first, size_t last, u16 nverts) {
  __real_GXBegin(sWideType, sWideFmt, nverts);
  for (size_t i = first; i < last; i++) {
    const WideValue& v = sWide[i];
    if (v.size == 1) {
      __real_GXParam1u8(static_cast<u8>(v.bits));
    } else if (v.size == 2) {
      __real_GXParam1u16(static_cast<u16>(v.bits));
    } else {
      __real_GXParam1u32(v.bits);
    }
  }
  __real_GXEnd();
}
} // namespace

void mkgp2pc_wide_projection(void) {
  sProjSet = true;
  send_projection(wide_on() && sFullView);
}
void mkgp2pc_wide_posmtx(const void* mtx, u32 id) {
  if (id % 3 == 0 && id / 3 < 10) {
    std::memcpy(sMtx[id / 3], mtx, sizeof(sMtx[0]));
  }
}

extern "C" {
void __wrap_GXSetViewport(f32 left, f32 top, f32 wd, f32 ht, f32 nearz, f32 farz) {
  view_changed(left, top, wd, ht);
  __real_GXSetViewport(left, top, wd, ht, nearz, farz);
}
void __wrap_GXSetViewportJitter(f32 left, f32 top, f32 wd, f32 ht, f32 nearz, f32 farz, u32 field) {
  view_changed(left, top, wd, ht);
  __real_GXSetViewportJitter(left, top, wd, ht, nearz, farz, field);
}
void __wrap_GXSetScissor(u32 left, u32 top, u32 wd, u32 ht) {
  sScis[0] = left;
  sScis[1] = top;
  sScis[2] = wd;
  sScis[3] = ht;
  apply_scissor(wide_on() && sFullView && sProjSet && sProjType != GX_PERSPECTIVE);
}
void __wrap_GXGetScissor(u32* left, u32* top, u32* wd, u32* ht) {
  *left = sScis[0];
  *top = sScis[1];
  *wd = sScis[2];
  *ht = sScis[3];
}
void __wrap_GXSetCurrentMtx(u32 id) {
  sCurMtx = id / 3 < 10 ? id / 3 : 0;
  __real_GXSetCurrentMtx(id);
}
/* The game's own values, in the layout of the SDK (type, then six
 * numbers). */
void __wrap_GXGetProjectionv(f32* p) {
  const bool ortho = sProjType != GX_PERSPECTIVE;
  p[0] = ortho ? 1.0f : 0.0f;
  p[1] = sProj[0][0];
  p[2] = ortho ? sProj[0][3] : sProj[0][2];
  p[3] = sProj[1][1];
  p[4] = ortho ? sProj[1][3] : sProj[1][2];
  p[5] = sProj[2][2];
  p[6] = sProj[2][3];
}
void __wrap_GXSetProjectionv(const f32* p) {
  const bool ortho = p[0] != 0.0f;
  std::memset(sProj, 0, sizeof(sProj));
  sProj[0][0] = p[1];
  sProj[0][ortho ? 3 : 2] = p[2];
  sProj[1][1] = p[3];
  sProj[1][ortho ? 3 : 2] = p[4];
  sProj[2][2] = p[5];
  sProj[2][3] = p[6];
  if (ortho) {
    sProj[3][3] = 1.0f;
  } else {
    sProj[3][2] = -1.0f;
  }
  sProjType = ortho ? GX_ORTHOGRAPHIC : GX_PERSPECTIVE;
  wide_census_projection(__builtin_return_address(0));
  mkgp2pc_wide_projection();
}
void __wrap_Build__13CameraFrustumFffff(float* frustum, float fovy, float aspect, float zfar, float znear) {
  /* MKGP2PC_WIDE_CULL=x widens the frustum x times more (investigation:
   * does something missing at the sides come back). */
  static float extra = 0.0f;
  if (extra == 0.0f) {
    const char* e = getenv("MKGP2PC_WIDE_CULL");
    extra = e != nullptr && atof(e) > 0 ? static_cast<float>(atof(e)) : 1.0f;
  }
  __real_Build__13CameraFrustumFffff(frustum, fovy, aspect * mkgp2pc_wide_k * (mkgp2pc_wide_on ? extra : 1.0f), zfar, znear);
}

}
/*
 * MKGP2PC_WIDE_CENSUS=1: which code sets the projections of a session, and
 * what is drawn under each (docs/port/widescreen.md, "Census"). A line when
 * a projection is first seen and the whole table every 1000 retraces:
 *   census: <caller> ortho|persp <m00> <m11> full|part: frames N first A
 *   last B kept K stretched S moved M tiles T passed P lists L
 * <caller> is the offset of the call in the executable (addr2line -f -e).
 * kept, stretched, moved, tiles: 2D primitives by how mkgp2pc_wide_end
 * treated them; passed: primitives it did not look at; lists: display
 * lists.
 */
#if defined(__linux__)
#include <dlfcn.h>
#endif
namespace {
struct CensusKey {
  uintptr_t caller;
  u32 type;
  int m00, m11;
  bool full;
  bool operator<(const CensusKey& o) const {
    return std::tie(caller, type, m00, m11, full) < std::tie(o.caller, o.type, o.m00, o.m11, o.full);
  }
};
struct CensusRow {
  unsigned frames, first, last, n[6];
};
std::map<CensusKey, CensusRow> sCensus;
uintptr_t sCensusCaller;
bool census_on() {
  static int v = -1;
  if (v < 0) v = getenv("MKGP2PC_WIDE_CENSUS") != nullptr;
  return v != 0;
}
void census_print(const CensusKey& k, const CensusRow& r) {
  fprintf(stderr, "census: %lx %s %.4f %.4f %s: frames %u first %u last %u kept %u stretched %u moved %u tiles %u passed %u lists %u\n",
          static_cast<unsigned long>(k.caller), k.type == GX_PERSPECTIVE ? "persp" : "ortho", k.m00 / 10000.0, k.m11 / 10000.0,
          k.full ? "full" : "part", r.frames, r.first, r.last, r.n[0], r.n[1], r.n[2], r.n[3], r.n[4], r.n[5]);
}
} // namespace
void wide_census_projection(void* caller) {
  if (!census_on()) {
    return;
  }
  uintptr_t a = reinterpret_cast<uintptr_t>(caller);
#if defined(__linux__)
  Dl_info info;
  if (dladdr(caller, &info) != 0) {
    a -= reinterpret_cast<uintptr_t>(info.dli_fbase);
  }
#endif
  sCensusCaller = a;
}
void wide_census_draw(int kind) {
  if (!census_on()) {
    return;
  }
  const CensusKey k{sCensusCaller, sProjType, static_cast<int>(std::lround(sProj[0][0] * 10000)),
                    static_cast<int>(std::lround(sProj[1][1] * 10000)), sFullView};
  auto it = sCensus.find(k);
  if (it == sCensus.end()) {
    it = sCensus.insert({k, CensusRow{}}).first;
    it->second.first = mkgp2pc_wide_retrace;
    it->second.last = ~0u;
    fprintf(stderr, "census: new at retrace %u: ", mkgp2pc_wide_retrace);
    census_print(k, it->second);
  }
  CensusRow& r = it->second;
  if (r.last != mkgp2pc_wide_retrace) {
    r.last = mkgp2pc_wide_retrace;
    r.frames++;
  }
  r.n[kind]++;
}
static void wide_census_frame() {
  static unsigned next = 1000;
  if (census_on() && mkgp2pc_wide_retrace >= next) {
    next = mkgp2pc_wide_retrace + 1000;
    fprintf(stderr, "census: table at retrace %u\n", mkgp2pc_wide_retrace);
    for (const auto& e : sCensus) {
      census_print(e.first, e.second);
    }
  }
}
/*
 * Where the race HUD sits in a wide picture (MKGP2PC_WIDE_HUD=edge, or the
 * settings page of the port menu through mkgp2pc_wide_hud_set): in its 4:3
 * place (the default) or moved out to the left and right edges of the
 * screen. The HUD is what the game draws inside DrawMasked__10HudManagerFUi (the HUD
 * manager's draw, all layers) and DrawHud__10ItemSelectFv (the
 * item box); both are wrapped and counted in sHudDepth. Other 2D of a race
 * (marks that follow karts, effects) is drawn elsewhere and stays put.
 * Inside, a primitive is moved by where its centre is: fully out when it
 * is in the outer part of the picture, not at all in the middle (count-
 * down, messages), a ramp in between so that something crossing the
 * screen does not jump.
 */
extern "C" {
void __real_DrawMasked__10HudManagerFUi(void* hud, u32 layers);
void __real_DrawHud__10ItemSelectFv(void* select);
}
namespace {
int sHudDepth;
int sHudEdge = -1;
float hud_shift(float lo, float hi) {
  const float c = 0.5f * (lo + hi);
  const float a = std::fabs(c);
  const float in = 100.0f / 640.0f, out = 220.0f / 640.0f; /* 2 = 640 pixels: 50 and 110 pixels from the centre */
  float t = (a - in) / (out - in);
  t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
  return (c < 0.0f ? -t : t) * (mkgp2pc_wide_k - 1.0f);
}
} // namespace
extern "C" {
int mkgp2pc_wide_hud_get(void) {
  if (sHudEdge < 0) {
    const char* e = getenv("MKGP2PC_WIDE_HUD");
    sHudEdge = e != nullptr && strcmp(e, "edge") == 0;
  }
  return sHudEdge;
}
void mkgp2pc_wide_hud_set(int edge) { sHudEdge = edge != 0; }
void __wrap_DrawMasked__10HudManagerFUi(void* hud, u32 layers) {
  sHudDepth++;
  __real_DrawMasked__10HudManagerFUi(hud, layers);
  sHudDepth--;
}
void __wrap_DrawHud__10ItemSelectFv(void* select) {
  sHudDepth++;
  __real_DrawHud__10ItemSelectFv(select);
  sHudDepth--;
}
static bool hud_edge() { return sHudDepth > 0 && mkgp2pc_wide_hud_get() != 0; }
void mkgp2pc_wide_end(void);
static u32 wide_vertex_size(GXVtxFmt fmt);
static bool wide_start(GXPrimitive type, GXVtxFmt vtxfmt, u16 nverts);
/* The game also starts primitives by writing the command itself (0x80 and
 * up, then the vertex count) instead of calling GXBegin, and sends register
 * loads the same way. To tell a draw command from data, the commands of the
 * stream are followed: sRawStage says what the next value is, sRawLeft how
 * many bytes of the current command are still to come. A value that does
 * not fit ends the following until the next frame (sRawStage = kRawLost);
 * primitives started with GXBegin are still handled then. */
enum { kRawCommand, kRawData, kRawXfHead, kRawCountKept, kRawCount, kRawLost };
static int sRawStage = kRawCommand;
static u32 sRawLeft;
static u8 sRawDraw;
static bool wide_trace();
bool mkgp2pc_wide_value(unsigned size, u32 bits) {
  if (mkgp2pc_skip_draw) {
    return false; /* a frame that is not shown: the caller drops the value */
  }
  if (sRawStage != kRawLost && wide_trace()) {
    static int was = kRawCommand;
    if (was != kRawLost && sRawStage == kRawLost) fprintf(stderr, "wide: command stream lost\n");
    was = sRawStage;
  }
  if (mkgp2pc_wide_capture) {
    sWide.push_back({static_cast<u8>(size), bits});
    sWideBytes += size;
    /* The game does not always call GXEnd (it is empty in the SDK): the
     * primitive is complete when its last vertex is. */
    if (sWideBytes >= sWideWant) {
      mkgp2pc_wide_end();
    }
    return true;
  }
  switch (sRawStage) {
  case kRawData:
    if (size > sRawLeft) {
      sRawStage = kRawLost;
    } else if ((sRawLeft -= size) == 0) {
      sRawStage = kRawCommand;
    }
    return false;
  case kRawXfHead:
    if (size != 4) {
      sRawStage = kRawLost;
    } else {
      sRawLeft = 4 * (((bits >> 16) & 0xF) + 1);
      sRawStage = kRawData;
    }
    return false;
  case kRawCountKept:
  case kRawCount: {
    const bool kept = sRawStage == kRawCountKept;
    const GXPrimitive type = static_cast<GXPrimitive>(sRawDraw & 0xF8);
    const GXVtxFmt fmt = static_cast<GXVtxFmt>(sRawDraw & 7);
    sRawStage = kRawCommand;
    if (size != 2) {
      sRawStage = kRawLost;
    } else if (kept && bits != 0 && wide_start(type, fmt, static_cast<u16>(bits))) {
      return true;
    } else if (bits != 0) {
      sRawLeft = wide_vertex_size(fmt) * bits;
      sRawStage = sRawLeft != 0 ? kRawData : kRawCommand;
    }
    if (kept) { /* the command was held back: send it after all */
      __real_GXParam1u8(sRawDraw);
    }
    return false;
  }
  case kRawCommand:
    if (size != 1) {
      sRawStage = kRawLost;
      return false;
    }
    if (bits >= 0x80 && bits < 0xC0) {
      if (wide_trace()) fprintf(stderr, "wide: draw command %x written directly (full view %d, projection %u)\n", bits, sFullView, sProjType);
      sRawDraw = static_cast<u8>(bits);
      const bool keep = sFullView && sProjType != GX_PERSPECTIVE;
      sRawStage = keep ? kRawCountKept : kRawCount;
      return keep;
    }
    sRawLeft = 0;
    if (bits == 0x10) {
      sRawStage = kRawXfHead;
    } else if (bits == 0x08) {
      sRawLeft = 5;
    } else if (bits == 0x61 || bits == 0x20 || bits == 0x28 || bits == 0x30 || bits == 0x38) {
      sRawLeft = 4;
    } else if (bits == 0x40) {
      sRawLeft = 8;
    } else if (bits != 0x00 && bits != 0x48) {
      if (wide_trace()) fprintf(stderr, "wide: command stream lost at %x\n", bits);
      sRawStage = kRawLost;
    }
    if (sRawLeft != 0) {
      sRawStage = kRawData;
    }
    return false;
  default:
    return false;
  }
}
/* Called at the start of every frame (video_aurora.c). */
void wide_tiles_frame(void);
void mkgp2pc_wide_frame(float k) {
  wide_tiles_frame();
  wide_census_frame();
  mkgp2pc_wide_k = k;
  mkgp2pc_view_wide = k;
  mkgp2pc_wide_on = k > 1.001f;
  if (!mkgp2pc_wide_capture) {
    sRawStage = kRawCommand;
    sRawLeft = 0;
  }
}

/* Bytes of one vertex in the stream, from the vertex description. */
static u32 wide_vertex_size(GXVtxFmt fmt) {
  static const u8 compSize[] = {1, 1, 2, 2, 4};
  static const u8 colorSize[] = {2, 3, 4, 2, 3, 4};
  u32 size = 0;
  for (int a = GX_VA_PNMTXIDX; a <= GX_VA_TEX7; a++) {
    GXAttrType t;
    GXGetVtxDesc(static_cast<GXAttr>(a), &t);
    if (t == GX_NONE) {
      continue;
    }
    if (a < GX_VA_POS || t == GX_INDEX8) {
      size += 1;
      continue;
    }
    if (t == GX_INDEX16) {
      size += 2;
      continue;
    }
    GXCompCnt cnt;
    GXCompType comp;
    u8 shift;
    GXGetVtxAttrFmt(fmt, static_cast<GXAttr>(a), &cnt, &comp, &shift);
    const u32 c = static_cast<u32>(comp);
    if (a == GX_VA_CLR0 || a == GX_VA_CLR1) {
      size += c < 6 ? colorSize[c] : 4;
    } else {
      const u32 n = a == GX_VA_POS ? (cnt == GX_POS_XY ? 2 : 3) : a == GX_VA_NRM ? (cnt == GX_NRM_XYZ ? 3 : 9) : (cnt == GX_TEX_S ? 1 : 2);
      size += n * (c < 5 ? compSize[c] : 4);
    }
  }
  return size;
}

static bool wide_trace() {
  static int v = -1;
  if (v < 0) {
    const char* e = getenv("MKGP2PC_TRACE_WIDE");
    v = e != nullptr && strcmp(e, "late") != 0 && strcmp(e, "gap") != 0; /* wide_way, wide_gaps */
  }
  return v != 0;
}
#if defined(__linux__)
#include <execinfo.h>
#endif
/*
 * Sprites (src/game/SpriteHandle.cpp, patched to say which one it is about to
 * draw): the pool index and the resource id, which names the picture a
 * sprite shows and is the same in every run. It belongs to the next
 * primitive begun only.
 */
extern "C" {
extern int mkgp2pc_wide_sprite, mkgp2pc_wide_sprite_res; /* port/platform/runtime/wide_sprite.c */
}
static int sWideRes = -1; /* resource id of the sprite the primitive being kept is, or -1 */
/*
 * Menu screens in a wide picture, with the same setting as the race HUD
 * (mkgp2pc_wide_hud_get): the parts that belong to the screen's corners go
 * out to the real edges, the middle keeps its place. Sprites have no names
 * or groups, so the corner parts are told by resource id, from what the
 * screens were seen to draw (docs/port/widescreen.md):
 *   title bar (6262 its right end, 6263 its body in 10 pixel slices): left,
 *     and with it any sprite that lies mostly on the bar (the title text,
 *     a cup's logo);
 *   countdown timer (6177..6229) and CREDIT(S) (7520..7526) while they
 *     are in the right part of the picture: right.
 */
struct WideBox {
  float lo = 1e9f, hi = -1e9f, ylo = 1e9f, yhi = -1e9f;
};
static WideBox sBarNow, sBarWas;
static float wide_on_bar(const WideBox& b, float lo, float hi, float ylo, float yhi) {
  const float w = (hi < b.hi ? hi : b.hi) - (lo > b.lo ? lo : b.lo);
  const float h = (yhi < b.yhi ? yhi : b.yhi) - (ylo > b.ylo ? ylo : b.ylo);
  const float area = (hi - lo) * (yhi - ylo);
  return w > 0.0f && h > 0.0f && area > 0.0f ? w * h / area : 0.0f;
}
/* A part of a menu's title bar: the bar itself (whose extent is taken
 * here, for this frame and the next), or something lying with half its
 * area or more on it (the title text, a cup's logo). */
static bool title_bar_part(int res, float lo, float hi, float ylo, float yhi) {
  if (res < 0 || sHudDepth > 0) {
    return false;
  }
  if (res == 6262 || res == 6263) {
    sBarNow.lo = lo < sBarNow.lo ? lo : sBarNow.lo;
    sBarNow.hi = hi > sBarNow.hi ? hi : sBarNow.hi;
    sBarNow.ylo = ylo < sBarNow.ylo ? ylo : sBarNow.ylo;
    sBarNow.yhi = yhi > sBarNow.yhi ? yhi : sBarNow.yhi;
    return true;
  }
  return wide_on_bar(sBarNow, lo, hi, ylo, yhi) >= 0.5f || wide_on_bar(sBarWas, lo, hi, ylo, yhi) >= 0.5f;
}
static float menu_shift(int res, float lo, float hi, float ylo, float yhi, bool bar) {
  if (res < 0 || sHudDepth > 0 || mkgp2pc_wide_hud_get() == 0) {
    return 0.0f;
  }
  const float out = mkgp2pc_wide_k - 1.0f;
  if (bar) {
    return -out;
  }
  if (((res >= 6177 && res <= 6229) || (res >= 7520 && res <= 7526)) && lo + hi > 0.5f) {
    return out;
  }
  return 0.0f;
}
/* MKGP2PC_WIDE_STACK=<retrace>: the call stack of every 2D primitive begun
 * in that frame (addresses for nm -n), to find which code draws what. */
static void wide_stack(u16 nverts) {
#if defined(__linux__)
  static long at = -2;
  if (at == -2) {
    const char* e = getenv("MKGP2PC_WIDE_STACK");
    at = e != nullptr ? atol(e) : -1;
  }
  if (at >= 0 && static_cast<long>(mkgp2pc_wide_retrace) == at) {
    void* frames[12];
    const int n = backtrace(frames, 12);
    fprintf(stderr, "wide: stack n %d:", nverts);
    for (int i = 2; i < n; i++) {
      fprintf(stderr, " %lx", static_cast<unsigned long>(reinterpret_cast<uintptr_t>(frames[i])));
    }
    fprintf(stderr, "\n");
  }
#else
  (void)nverts;
#endif
}
bool mkgp2pc_wide_begin(GXPrimitive type, GXVtxFmt vtxfmt, u16 nverts) {
  sWideRes = mkgp2pc_wide_sprite >= 0 ? mkgp2pc_wide_sprite_res : -1;
  mkgp2pc_wide_sprite = -1;
  if (!wide_on()) {
    return false;
  }
  wide_stack(nverts);
  if (mkgp2pc_wide_capture) {
    mkgp2pc_wide_end(); /* an unfinished primitive: sent as it is */
  }
  if (!sFullView || sProjType == GX_PERSPECTIVE || nverts == 0 || nverts == GX_AUTO || !wide_start(type, vtxfmt, nverts)) {
    /* not kept: its vertices pass through as data */
    wide_census_draw(4);
    sRawLeft = nverts == GX_AUTO ? 0 : wide_vertex_size(vtxfmt) * nverts;
    sRawStage = nverts == GX_AUTO ? kRawLost : sRawLeft != 0 ? kRawData : kRawCommand;
    return false;
  }
  return true;
}
static bool wide_start(GXPrimitive type, GXVtxFmt vtxfmt, u16 nverts) {
  /* where the position is in a vertex: after the matrix indices */
  int off = 0;
  for (int a = GX_VA_PNMTXIDX; a < GX_VA_POS; a++) {
    GXAttrType t;
    GXGetVtxDesc(static_cast<GXAttr>(a), &t);
    off += t != GX_NONE;
  }
  GXAttrType posType;
  GXGetVtxDesc(GX_VA_POS, &posType);
  GXCompCnt cnt;
  GXCompType comp;
  u8 shift;
  GXGetVtxAttrFmt(vtxfmt, GX_VA_POS, &cnt, &comp, &shift);
  if (posType != GX_DIRECT || comp != GX_F32) {
    if (wide_trace()) {
      fprintf(stderr, "wide: begin %x n %d not kept (position type %d comp %d)\n", type, nverts, posType, comp);
    }
    return false;
  }
  sWideWant = wide_vertex_size(vtxfmt) * nverts;
  sWidePosOff = off;
  sWidePosN = cnt == GX_POS_XY ? 2 : 3;
  sWideType = type;
  sWideFmt = vtxfmt;
  sWideVerts = nverts;
  sWide.clear();
  sWideBytes = 0;
  mkgp2pc_wide_capture = true;
  return true;
}

/*
 * Backgrounds laid out of tiles (the star pattern behind the menus is a
 * grid of 64x64 quads, one GXBegin each). No single quad spans the picture,
 * so nothing is stretched; instead the tiles of the outermost columns are
 * drawn again further out until the side areas are covered. A tile is a
 * quad that touches the left or right edge of the 4:3 picture exactly and
 * has a neighbour of the same size and height next to it, drawn right
 * before or after it. Whether a quad has such a neighbour is only known
 * after the frame, so the tiles found in one frame are the ones repeated in
 * the next.
 */
struct WideQuad {
  float lo, hi, ylo, yhi;
  int res = -1;      /* the sprite's picture, -1: not a sprite */
  bool row = false;  /* drawn stretched, as a piece of a row */
};
static std::vector<WideQuad> sQuads;
static std::set<std::tuple<int, int, int, int>> sTiles;
static std::set<std::tuple<int, int, int, int>> sRows;
/* Picture, left and right edge (in 1/500) of the pieces of every row and of the
 * edge tiles of every grid so far. Where the left piece is drawn first and
 * nothing tells it in that frame, it is given here (MKGP2PC_TRACE_WIDE=late finds them). */
static std::set<std::tuple<int, int, int>> sRowPieces = {
    {5909, -500, 300}, /* the band of the cup, round and course select */
    {6357, -500, 300}, /* the band of the camera screen */
    {2621, -500, -300}, /* the title page */
    {5222, -500, -300}, /* a page of the attract loop */
    {7838, -500, 200}, /* the light curtain of the time attack course screen */
};
static std::set<std::tuple<int, int, int>> sTilePieces = {
    {7701, -500, -400}, /* the coin tally and the card notice */
    {7791, -500, -300}, /* the camera screen */
    {6061, -500, -400}, /* the dimmed band behind the item panels before a race */
};
static std::set<std::tuple<int, int, int, int>> sTilesSeen; /* edge tiles of any frame so far */
static std::tuple<int, int, int, int> tile_key(const WideQuad& q) {
  return {static_cast<int>(std::lround(q.lo * 500)), static_cast<int>(std::lround(q.hi * 500)),
          static_cast<int>(std::lround(q.ylo * 500)), static_cast<int>(std::lround(q.yhi * 500))};
}
static std::tuple<int, int, int> row_piece(const WideQuad& q) {
  return {q.res, static_cast<int>(std::lround(q.lo * 500)), static_cast<int>(std::lround(q.hi * 500))};
}
typedef std::tuple<int, int, int, int> WideStillKey;
static std::map<WideStillKey, int> sStillWas, sStillNow;
enum { kStillFrames = 6 };
/* MKGP2PC_TRACE_WIDE=late prints what was drawn in one way in one frame and
 * in another in the next, at the same place: something the rules found out
 * one frame too late, seen as a flicker. 0 in its place, 1 stretched, 3 a tile. */
static std::map<std::tuple<int, int, int, int, int>, int> sWayWas, sWayNow;
static void wide_way(const WideQuad& q, int way) {
  static int late = -1;
  if (late < 0) {
    const char* e = getenv("MKGP2PC_TRACE_WIDE");
    late = e != nullptr && std::strcmp(e, "late") == 0;
  }
  if (!late) {
    return;
  }
  const auto key = std::tuple_cat(std::make_tuple(q.res), tile_key(q));
  const auto was = sWayWas.find(key);
  if (was != sWayWas.end() && was->second != way) {
    fprintf(stderr, "wide: late: res %d x %.3f..%.3f y %.3f..%.3f way %d, then %d, retrace %u\n", q.res, q.lo, q.hi, q.ylo, q.yhi,
            was->second, way, mkgp2pc_wide_retrace);
  }
  sWayNow[key] = way;
}
/* MKGP2PC_TRACE_WIDE=gap prints, once each, two sprites side by side with less
 * than one pixel of the game's 640x480 between them. Such a gap falls between
 * two pixels there and is a line in a larger picture. */
static void wide_gaps() {
  static int gap = -1;
  if (gap < 0) {
    const char* e = getenv("MKGP2PC_TRACE_WIDE");
    gap = e != nullptr && std::strcmp(e, "gap") == 0;
  }
  if (!gap) {
    return;
  }
  static std::set<std::pair<int, int>> seen;
  for (const WideQuad& a : sQuads) {
    for (const WideQuad& b : sQuads) {
      const bool level = std::fabs(a.ylo - b.ylo) < 0.02f && std::fabs(a.yhi - b.yhi) < 0.02f;
      const bool above = std::fabs(a.lo - b.lo) < 0.02f && std::fabs(a.hi - b.hi) < 0.02f;
      const float dx = (b.lo - a.hi) * 320.0f, dy = (b.ylo - a.yhi) * 240.0f;
      const float d = level ? dx : above ? dy : 0.0f;
      if (a.res >= 0 && b.res >= 0 && d > 0.02f && d < 1.0f && seen.insert({a.res, b.res}).second) {
        fprintf(stderr, "wide: gap: res %d and %d, %s %.3f pixels, x %.3f..%.3f y %.3f..%.3f, retrace %u\n", a.res, b.res,
                level ? "across" : "up", d, a.lo, a.hi, a.ylo, a.yhi, mkgp2pc_wide_retrace);
      }
    }
  }
}
void wide_tiles_frame(void) {
  wide_gaps();
  sWayWas.swap(sWayNow);
  sWayNow.clear();
  sBarWas = sBarNow;
  sBarNow = WideBox();
  if (!sStillNow.empty() || !sQuads.empty()) { /* a frame that drew something */
    sStillWas.swap(sStillNow);
    sStillNow.clear();
  }
  sTiles.clear();
  /* Rows: consecutive quads of the same height that continue each other
   * from the left edge of the 4:3 picture to the right one. A whole-screen
   * image is drawn like that when it is cut into textures (640 = 512 +
   * 128). Its quads are stretched together like a single full-width one.
   * Rows of three or more equal quads are tile grids and left to the tile
   * rule below. */
  sRows.clear();
  for (size_t i = 0; i < sQuads.size();) {
    size_t j = i + 1;
    float lo = sQuads[i].lo, hi = sQuads[i].hi;
    bool equal = true;
    while (j < sQuads.size()) {
      const WideQuad& a = sQuads[j - 1];
      const WideQuad& n = sQuads[j];
      const bool level = std::fabs(n.ylo - a.ylo) < 0.004f && std::fabs(n.yhi - a.yhi) < 0.004f;
      if (!level || !(std::fabs(n.lo - a.hi) < 0.004f || std::fabs(n.hi - a.lo) < 0.004f)) {
        break;
      }
      equal = equal && std::fabs((n.hi - n.lo) - (a.hi - a.lo)) < 0.004f;
      lo = n.lo < lo ? n.lo : lo;
      hi = n.hi > hi ? n.hi : hi;
      j++;
    }
    const bool grid = equal && j - i >= 3 && sQuads[i].hi - sQuads[i].lo <= 0.5f;
    if (j - i >= 2 && !grid && lo <= -0.98f && hi >= 0.98f) {
      for (size_t q = i; q < j; q++) {
        sRows.insert(tile_key(sQuads[q]));
        if (sQuads[q].res >= 0 && sRowPieces.size() < 512) {
          sRowPieces.insert(row_piece(sQuads[q]));
        }
      }
    }
    i = j;
  }
  /* The neighbour may have been drawn anywhere in the frame: the dimmed
   * band behind the item panels before a race (res 6061, ten tiles) draws
   * its tiles out of order, the rightmost one after the fourth. */
  std::multimap<std::tuple<int, int>, size_t> byRow;
  for (size_t i = 0; i < sQuads.size(); i++) {
    byRow.emplace(std::tuple<int, int>{static_cast<int>(std::lround(sQuads[i].ylo * 250)), static_cast<int>(std::lround(sQuads[i].yhi * 250))}, i);
  }
  for (size_t i = 0; i < sQuads.size(); i++) {
    const WideQuad& q = sQuads[i];
    const float w = q.hi - q.lo;
    const bool left = std::fabs(q.lo + 1.0f) < 0.004f, right = std::fabs(q.hi - 1.0f) < 0.004f;
    if (!(left || right) || w > 0.5f || w < 0.02f || sRows.count(tile_key(q)) != 0) {
      continue; /* the last piece of a row is stretched with it, not repeated (the
                 * light curtain of the time attack course screen, res 7838/7839:
                 * as a tile its copies doubled the curtain at the right) */
    }
    const auto row = byRow.equal_range(std::tuple<int, int>{static_cast<int>(std::lround(q.ylo * 250)), static_cast<int>(std::lround(q.yhi * 250))});
    for (auto it = row.first; it != row.second; ++it) {
      const WideQuad& n = sQuads[it->second];
      const bool same = std::fabs((n.hi - n.lo) - w) < 0.004f && std::fabs(n.ylo - q.ylo) < 0.004f && std::fabs(n.yhi - q.yhi) < 0.004f;
      if (it->second != i && same && ((left && std::fabs(n.lo - q.hi) < 0.004f) || (right && std::fabs(n.hi - q.lo) < 0.004f))) {
        sTiles.insert(tile_key(q));
        if (q.res >= 0 && sTilePieces.size() < 512) {
          sTilePieces.insert(row_piece(q));
        }
        if (sTilesSeen.size() < 512) {
          sTilesSeen.insert(tile_key(q));
        }
        break;
      }
    }
  }
  sQuads.clear();
}

/* The rule above knows a grid only one frame after it was first drawn, so
 * the first frame of a screen with a tiled background had black side areas
 * (seen stepping frame by frame into the "card cannot be used" notice and
 * the coin tally, 2026-12-30). Within the frame, an edge quad is taken for
 * a tile at once when what is already drawn shows it: a neighbour of the
 * same size next to it (the grid is drawn row by row, so the right end of
 * each row comes after its neighbour), or the same column one row up or
 * down that has such a neighbour itself (the left end of every row after
 * the first). A grid drawn column by column from the left (the coin
 * tally: ten columns of 64x480) shows its left end only afterwards; the
 * places of edge tiles of earlier frames are kept for that (sTilesSeen):
 * the menus use the same few grids again and again. */
static bool wide_neighbour(const WideQuad& q, bool leftward) {
  const float w = q.hi - q.lo;
  for (const WideQuad& n : sQuads) {
    if (std::fabs((n.hi - n.lo) - w) < 0.004f && std::fabs(n.ylo - q.ylo) < 0.004f && std::fabs(n.yhi - q.yhi) < 0.004f &&
        std::fabs(leftward ? n.hi - q.lo : n.lo - q.hi) < 0.004f) {
      return true;
    }
  }
  return false;
}
static bool wide_tile_now(const WideQuad& q) {
  const float w = q.hi - q.lo, h = q.yhi - q.ylo;
  const bool left = std::fabs(q.lo + 1.0f) < 0.004f, right = std::fabs(q.hi - 1.0f) < 0.004f;
  if (!(left || right) || w > 0.5f || w < 0.02f || sRows.count(tile_key(q)) != 0) {
    return false;
  }
  if (sTilesSeen.count(tile_key(q)) != 0 || (q.res >= 0 && sTilePieces.count(row_piece(q)) != 0) || wide_neighbour(q, right)) {
    return true;
  }
  for (const WideQuad& n : sQuads) {
    const bool column = std::fabs(n.lo - q.lo) < 0.004f && std::fabs(n.hi - q.hi) < 0.004f && std::fabs((n.yhi - n.ylo) - h) < 0.004f;
    if (column && (std::fabs(n.yhi - q.ylo) < 0.004f || std::fabs(n.ylo - q.yhi) < 0.004f) && wide_neighbour(n, right)) {
      return true;
    }
  }
  return false;
}

/* Rows are known one frame late too, and by their place: the first frame of
 * a picture cut into 512 + 128 stood at the 4:3 place with one side black
 * (the screen before a race), and a band that grows or slides to its place
 * was at a new place in every frame, so it opened at the 4:3 width and then
 * jumped to the full one (cup and round select, seen 2027-01-01). A quad is
 * taken for a piece of a row at once when it is the left 512 pixels of a
 * course picture (RES_BG_* of GameIds.h: 512 and 128 by turns), when its picture was a piece of a row before with
 * the same left and right edges, at whatever height, or when it continues
 * such a piece of this frame. Picture 2655 is the curtain behind the title
 * logo, which opens from the left edge to the full width. */
enum { RES_BG_FIRST = 2666, RES_BG_LAST = 2773 };
static bool wide_row_now(const WideQuad& q) {
  if (sRows.count(tile_key(q)) != 0) {
    return true;
  }
  if (q.res >= RES_BG_FIRST && q.res <= RES_BG_LAST && (q.res & 1) == 0 && std::fabs(q.lo + 1.0f) < 0.004f && std::fabs(q.hi - 0.6f) < 0.004f) {
    return true;
  }
  if (q.res == 2655 || (q.res >= 0 && sRowPieces.count(row_piece(q)) != 0)) {
    return true;
  }
  if (!sQuads.empty()) {
    const WideQuad& n = sQuads.back();
    return n.row && std::fabs(n.ylo - q.ylo) < 0.004f && std::fabs(n.yhi - q.yhi) < 0.004f && std::fabs(n.hi - q.lo) < 0.004f;
  }
  return false;
}

/* An image's identity that is the same in every run: a hash of its size,
 * format and first texels. */
static u32 wide_tex_id() {
  if (sWideTex == nullptr || sWideTex->data == nullptr) {
    return 0;
  }
  u32 h = 2166136261u ^ (sWideTex->width << 16) ^ sWideTex->height ^ (static_cast<u32>(sWideTex->format) << 28);
  const u8* p = static_cast<const u8*>(sWideTex->data);
  const u32 texels = static_cast<u32>(sWideTex->width) * sWideTex->height;
  const u32 n = texels / 2 < 512 ? texels / 2 : 512; /* at least 4 bits a texel in every format */
  for (u32 i = 0; i < n; i++) {
    h = (h ^ p[i]) * 16777619u;
  }
  return h;
}
void mkgp2pc_wide_end(void) {
  mkgp2pc_wide_capture = false;
  if (sWideBytes != sWideWant) {
    wide_replay(0, sWide.size(), sWideVerts);
    return;
  }
  const u32 vsize = sWideBytes / sWideVerts;
  const u16 per = sWideType == GX_QUADS ? 4 : sWideType == GX_TRIANGLES ? 3 : sWideVerts;
  bool ok = sWideBytes % sWideVerts == 0 && vsize >= static_cast<u32>(sWidePosOff + 4 * sWidePosN) &&
            sWideVerts % per == 0;
  /* first value of each vertex, and of its position */
  std::vector<u32> start(sWideVerts + 1u, 0), pos(sWideVerts, 0);
  if (ok) {
    u32 byte = 0, v = 0;
    for (u32 i = 0; i < sWide.size() && ok; i++) {
      const u32 in = byte - v * vsize;
      if (in == 0) {
        start[v] = i;
      }
      if (in == static_cast<u32>(sWidePosOff)) {
        pos[v] = i;
        for (int c = 0; c < sWidePosN; c++) {
          ok = ok && i + c < sWide.size() && sWide[i + c].size == 4;
        }
      }
      byte += sWide[i].size;
      if (byte > (v + 1) * vsize) {
        ok = false; /* a value across two vertices */
      } else if (byte == (v + 1) * vsize) {
        v++;
      }
    }
    start[sWideVerts] = static_cast<u32>(sWide.size());
  }
  if (!ok) {
    wide_replay(0, sWide.size(), sWideVerts);
    return;
  }
  const float (*mv)[4] = sMtx[sCurMtx];
  const int groups = sWideVerts / per;
  /* 0: keeps its place, 1: stretched over the whole width, 2: moved outwards */
  std::vector<u8> kind(groups + 1u, 0);
  float outLo = 1e9f, outHi = -1e9f, outYlo = 1e9f, outYhi = -1e9f;
  for (int g = 0; g < groups; g++) {
    float lo = 1e9f, hi = -1e9f, ylo = 1e9f, yhi = -1e9f;
    bool row = false;
    for (int v = g * per; v < (g + 1) * per; v++) {
      float p[3] = {0, 0, 0};
      for (int c = 0; c < sWidePosN; c++) {
        std::memcpy(&p[c], &sWide[pos[v] + c].bits, 4);
      }
      const float ex = mv[0][0] * p[0] + mv[0][1] * p[1] + mv[0][2] * p[2] + mv[0][3];
      const float ey = mv[1][0] * p[0] + mv[1][1] * p[1] + mv[1][2] * p[2] + mv[1][3];
      const float x = sProj[0][0] * ex + sProj[0][1] * ey + sProj[0][3];
      const float y = sProj[1][0] * ex + sProj[1][1] * ey + sProj[1][3];
      lo = x < lo ? x : lo;
      hi = x > hi ? x : hi;
      ylo = y < ylo ? y : ylo;
      yhi = y > yhi ? y : yhi;
    }
    if (per == 4 && groups == 1 && sQuads.size() < 4096) {
      WideQuad q{lo, hi, ylo, yhi, sWideRes};
      q.row = row = wide_row_now(q);
      const bool tile = !row && (sTiles.count(tile_key(q)) != 0 || wide_tile_now(q));
      sQuads.push_back(q);
      if ((sWideRes == 2653 || sWideRes == 2654) && hi - lo < 0.3f) {
        /* the checkerboard behind the title logo: ten columns, every other one
         * half a square lower. The two at each end again further out. */
        const float w = hi - lo;
        wide_replay(start[0], start[per], per);
        for (float dir = -1.0f; dir < 2.0f; dir += 2.0f) {
          if ((dir < 0 ? 1.0f + lo : 1.0f - hi) > 1.5f * w) {
            continue;
          }
          for (int n = 1; n < 16 && 1.0f + (2 * n - 2) * w < mkgp2pc_wide_k; n++) {
            send_projection(true, dir * 2 * n * w, false);
            wide_replay(start[0], start[per], per);
          }
        }
        send_projection(true);
        return;
      }
      wide_way(q, tile ? 3 : row || hi - lo >= 1.96f ? 1 : 0);
      if (tile) {
        /* an edge tile of a background grid: draw it, then its copies */
        wide_census_draw(3);
        wide_replay(start[0], start[per], per);
        const float w = hi - lo, dir = lo < 0 ? -1.0f : 1.0f;
        for (int n = 1; n < 32 && 1.0f + (n - 1) * w < mkgp2pc_wide_k; n++) {
          send_projection(true, dir * n * w, false);
          wide_replay(start[0], start[per], per);
        }
        send_projection(true);
        return;
      }
    }
    /* As wide as the picture: stretched, wherever it is, so that a band
     * or a curtain that slides away keeps covering up to the real edge. */
    kind[g] = hi - lo >= 1.96f || row;
    if (kind[g] == 0) {
      outLo = lo < outLo ? lo : outLo;
      outHi = hi > outHi ? hi : outHi;
      outYlo = ylo < outYlo ? ylo : outYlo;
      outYhi = yhi > outYhi ? yhi : outYhi;
    }
    if (wide_trace()) {
      fprintf(stderr, "wide: %x n %d group %d x %.3f..%.3f mtx %u%s y %.3f..%.3f tex %ux%u %08x\n", sWideType, sWideVerts, g, lo, hi, sCurMtx,
              kind[g] ? " FULL" : "", ylo, yhi, sWideTex != nullptr ? sWideTex->width : 0, sWideTex != nullptr ? sWideTex->height : 0,
              wide_tex_id());
      if (g == 0 && sWideRes >= 0) {
        fprintf(stderr, "wide: sprite 0 res %d\n", sWideRes);
      }
    }
  }
  /* Quads sent together of which one is as wide as the picture belong to one
   * whole-screen image: the frame a boost lays over the screen (the last
   * picture, pulled outwards, in four quads round a hole in the middle,
   * clScreenEffect.cpp ScreenTableQuad). Its left and right quads stood at
   * the 4:3 edges between the stretched upper and lower ones. */
  if (std::find(kind.begin(), kind.end(), 1) != kind.end()) {
    std::fill(kind.begin(), kind.begin() + groups, 1);
    outLo = 1e9f, outHi = -1e9f, outYlo = 1e9f, outYhi = -1e9f;
  }
  /* Something narrower that reaches beyond the left or right edge of the
   * 4:3 picture is on its way out of (or into) the screen, or parked
   * outside. It is moved outwards by the share of it that is beyond the
   * edge, times the width of a side area: unchanged while it is inside,
   * just outside the real edge when it is just outside the 4:3 one. The
   * primitive moves as a whole.
   * Only while it moves, though. Parts of the screen layout that rest
   * across the edge (the left end of a title bar, made of several pieces)
   * would come apart, so a primitive that has been in the same place for
   * kStillFrames frames keeps its place and is clipped at the 4:3 edge. */
  float shift = 0.0f;
  /* The drivers of the attract loop (Mario, Peach, Pac-Man ..., 512x480 each)
   * slide in from a side and stand at the edge of the picture over the
   * race: out to the real edge, all the way. */
  const bool driver = sWideRes >= 2656 && sWideRes <= 2663;
  /* The title bar flies in and out turned, beyond the left edge, in
   * slices of 10 pixels that each would be moved by their own share: at
   * 4:3 placement (wide_hud center) it is clipped at the 4:3 edge instead,
   * all of it, as on the arcade screen. */
  const bool bar = outHi > outLo && title_bar_part(sWideRes, outLo, outHi, outYlo, outYhi);
  const float menu = outHi > outLo ? menu_shift(sWideRes, outLo, outHi, outYlo, outYhi, bar) : 0.0f;
  if (menu != 0.0f) {
    shift = menu;
  } else if (driver) {
    shift = outLo + outHi > 0.0f ? mkgp2pc_wide_k - 1.0f : 1.0f - mkgp2pc_wide_k;
  } else if (hud_edge()) {
    if (outHi >= outLo) {
      shift = hud_shift(outLo, outHi);
    }
  } else if (!bar && outHi > outLo && (outHi > 1.0f || outLo < -1.0f)) {
    const float w = outHi - outLo;
    float over = (outHi > 1.0f ? outHi - 1.0f : 0.0f) - (outLo < -1.0f ? -1.0f - outLo : 0.0f);
    over = over > w ? w : over < -w ? -w : over;
    shift = (mkgp2pc_wide_k - 1.0f) * over / w;
    const WideStillKey key{static_cast<int>(std::lround(outLo * 4000)), static_cast<int>(std::lround(outHi * 4000)),
                           static_cast<int>(std::lround(outYlo * 4000)), static_cast<int>(std::lround(outYhi * 4000))};
    const auto was = sStillWas.find(key);
    const int frames = was != sStillWas.end() ? was->second + 1 : 1;
    int& now = sStillNow[key];
    now = frames > now ? frames : now;
    /* parked wholly outside it stays out: its border showed as a line at the
     * 4:3 edge (the second page of the course select) */
    if (frames > kStillFrames && outLo < 0.996f && outHi > -0.996f) {
      shift = 0.0f;
    }
    if (wide_trace()) {
      fprintf(stderr, "wide: moved by %.3f (x %.3f..%.3f) retrace %u\n", shift, outLo, outHi, mkgp2pc_wide_retrace);
    }
  }
  /* Mario of the title page rests with his fist beyond the left edge: in his
   * place, and not cut off there. */
  const bool open = sWideRes == 2623;
  if (open && shift < 0.0f) {
    shift = 0.0f;
  }
  if (shift != 0.0f || open) {
    for (int g = 0; g < groups; g++) {
      kind[g] = kind[g] == 0 ? 2 : kind[g];
    }
  }
  int runFirst = 0;
  for (int g = 1; g <= groups; g++) {
    if (g < groups && kind[g] == kind[runFirst]) {
      continue;
    }
    const u8 k = kind[runFirst];
    wide_census_draw(k);
    if (k == 1) {
      send_projection(false);
    } else if (k == 2) {
      send_projection(true, shift, false);
    }
    wide_replay(start[runFirst * per], start[g * per], static_cast<u16>((g - runFirst) * per));
    if (k != 0) {
      send_projection(true);
    }
    runFirst = g;
  }
}
}

/*
 * Display lists under the 2D projection: models the game draws into its
 * overlay (screen effects made as models rather than sprites). The list is
 * read for the positions it draws, as far as it only holds draw commands,
 * and treated as one primitive: as wide as the 4:3 picture, stretched.
 */
static bool wide_list_extent(const u8* p, u32 n, float& lo, float& hi) {
  GXAttrType posType, mtxType;
  GXGetVtxDesc(GX_VA_POS, &posType);
  GXGetVtxDesc(GX_VA_PNMTXIDX, &mtxType);
  int off = 0;
  for (int a = GX_VA_PNMTXIDX; a < GX_VA_POS; a++) {
    GXAttrType t;
    GXGetVtxDesc(static_cast<GXAttr>(a), &t);
    off += t != GX_NONE;
  }
  if (posType == GX_NONE || (posType != GX_DIRECT && mkgp2pc_wide_pos_array == nullptr)) {
    return false;
  }
  lo = 1e9f;
  hi = -1e9f;
  u32 i = 0;
  while (i < n) {
    const u8 op = p[i];
    if (op == 0) {
      i++;
      continue;
    }
    if (op < 0x80 || op >= 0xC0 || i + 3 > n) {
      return false;
    }
    const GXVtxFmt fmt = static_cast<GXVtxFmt>(op & 7);
    const u32 count = (p[i + 1] << 8) | p[i + 2];
    const u32 vsize = wide_vertex_size(fmt);
    i += 3;
    if (vsize == 0 || i + count * vsize > n) {
      return false;
    }
    GXCompCnt cnt;
    GXCompType comp;
    u8 shift;
    GXGetVtxAttrFmt(fmt, GX_VA_POS, &cnt, &comp, &shift);
    const int ncomp = cnt == GX_POS_XY ? 2 : 3;
    for (u32 v = 0; v < count; v++, i += vsize) {
      const u8* at = p + i + off;
      if (posType == GX_INDEX8) {
        at = mkgp2pc_wide_pos_array + at[0] * mkgp2pc_wide_pos_stride;
      } else if (posType == GX_INDEX16) {
        at = mkgp2pc_wide_pos_array + ((at[0] << 8) | at[1]) * mkgp2pc_wide_pos_stride;
      }
      float c[3] = {0, 0, 0};
      for (int k = 0; k < ncomp; k++) {
        if (comp == GX_F32) {
          const u32 bits = (at[0] << 24) | (at[1] << 16) | (at[2] << 8) | at[3];
          std::memcpy(&c[k], &bits, 4);
          at += 4;
        } else if (comp == GX_S16 || comp == GX_U16) {
          const u16 raw = static_cast<u16>((at[0] << 8) | at[1]);
          c[k] = (comp == GX_S16 ? static_cast<float>(static_cast<s16>(raw)) : static_cast<float>(raw)) / static_cast<float>(1 << shift);
          at += 2;
        } else {
          c[k] = (comp == GX_S8 ? static_cast<float>(static_cast<s8>(at[0])) : static_cast<float>(at[0])) / static_cast<float>(1 << shift);
          at += 1;
        }
      }
      u32 m = sCurMtx;
      if (mtxType != GX_NONE) {
        m = p[i] / 3;
        if (m >= 10) {
          return false;
        }
      }
      const float (*mv)[4] = sMtx[m];
      const float ex = mv[0][0] * c[0] + mv[0][1] * c[1] + mv[0][2] * c[2] + mv[0][3];
      const float ey = mv[1][0] * c[0] + mv[1][1] * c[1] + mv[1][2] * c[2] + mv[1][3];
      const float x = sProj[0][0] * ex + sProj[0][1] * ey + sProj[0][3];
      lo = x < lo ? x : lo;
      hi = x > hi ? x : hi;
    }
  }
  return hi >= lo;
}
bool wide_list_before(const void* list, u32 nbytes) {
  if (!wide_on() || !sFullView || sProjType == GX_PERSPECTIVE) {
    return false;
  }
  float lo, hi;
  const bool ok = wide_list_extent(static_cast<const u8*>(list), nbytes, lo, hi);
  if (wide_trace()) {
    if (ok) {
      fprintf(stderr, "wide: list %u bytes x %.3f..%.3f retrace %u\n", nbytes, lo, hi, mkgp2pc_wide_retrace);
    } else {
      fprintf(stderr, "wide: list %u bytes not read, retrace %u\n", nbytes, mkgp2pc_wide_retrace);
    }
  }
  if (ok && hi - lo < 1.96f && hud_edge()) {
    const float shift = hud_shift(lo, hi);
    if (shift == 0.0f) {
      return false;
    }
    send_projection(true, shift, false);
    return true;
  }
  if (!ok || hi - lo < 1.96f) {
    return false;
  }
  send_projection(false);
  return true;
}
void wide_list_after(void) { send_projection(true); }

/*
 * High-resolution 2D textures (docs/port/hires_textures.md).
 *
 * Aurora can stand in an image file for a texture the game loads, found by
 * the texture's size, format and a hash of its texels (the file naming of
 * Dolphin's custom textures). The files are made on the user's machine from
 * their own disc image (port/hires) and are never part of this repository.
 * Off unless MKGP2PC_HIRES=1; MKGP2PC_HIRES_DIR names the folder ("hires"
 * under the launch folder otherwise). The key action "hires" (F8) switches
 * while the game runs, for comparing.
 */
/*
 * Loading a file's textures when the file is opened. Aurora loads the
 * image of a replaced texture on its own threads and hands it to the GPU in
 * the frame after (at most 12 MB a frame), but only once the texture is
 * first drawn, which for a course is in the race: frames of 20 to 700 ms
 * in the cloud, several times a race (census.md 76). mkgp2-hires writes
 * sources.txt into the folder, which textures each disc file holds; when
 * the game opens such a file (dvd_min.c tells), all its textures are asked
 * for at once, and while the game is not racing yet (not in a race, or in
 * its first two seconds, which is the course loading) the game is held
 * until they are all on the GPU (video_aurora.c, hires_wait). A folder
 * without sources.txt (made before it existed) works as before until the
 * game has had it made in the background (hires_make_sources).
 */
struct GXTexObj_;
namespace aurora::gfx {
struct TextureRef;
namespace texture_replacement { /* Aurora lib/gfx/texture_replacement.hpp */
struct ReplacementResult {
  std::shared_ptr<TextureRef> handle;
  uint64_t id = 0;
};
std::optional<ReplacementResult> find_source_replacement(const GXTexObj_& obj,
                                                         const aurora::texture::TextureSourceKey& sourceKey) noexcept;
unsigned mkgp2pc_hires_retry() noexcept; /* added by port/gfx/CMakeLists.txt */
void mkgp2pc_hires_held(uint64_t out[3]) noexcept;
} // namespace texture_replacement
} // namespace aurora::gfx
namespace aurora::gx { /* Aurora lib/gx/texture.hpp */
struct TextureStats {
  uint64_t uploadBytes = 0, hashedBytes = 0, objectHits = 0, contentHits = 0, replacementHits = 0, misses = 0;
  uint64_t evictions = 0, contentCacheBytes = 0, contentCacheEntries = 0, copyCacheBytes = 0, copyCacheEntries = 0;
  uint64_t copyCacheHits = 0, copyCacheMisses = 0, copyCacheEvictions = 0, currentCopyBytes = 0, pendingLoads = 0;
  uint64_t publishes = 0, publishBytes = 0;
};
const TextureStats& texture_stats() noexcept;
} // namespace aurora::gx
extern "C" void (*mkgp2pc_dvd_open_hook)(const char* name); /* port/nogfx/dvd_min.c */

namespace {
std::map<std::string, std::vector<aurora::texture::TextureSourceKey>> sHiresSources; /* lower-case file name */
std::mutex sOpenedLock;
std::vector<std::string> sOpened; /* files opened since the last frame */
uint64_t sHiresAsked;             /* textures asked for ahead */

void hires_file_opened(const char* name) {
  std::string n(name);
  for (char& c : n) {
    c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
  }
  std::lock_guard<std::mutex> g(sOpenedLock);
  sOpened.push_back(std::move(n));
}
/* always: the files a race opens late are noted with the textures off too */
const bool sOpenHookSet = (mkgp2pc_dvd_open_hook = hires_file_opened, true);

/* Reads sources.txt. False when it is missing or not current (its first line
 * names the version; a folder made before PR 209 has none). Version 1 holds
 * the same lines and is used until the folder is brought up to date (2: the
 * characters with the outlines and open gaps of 2027-01-02). */
const char SOURCES_HEADER[] = "# mkgp2-hires sources ";
bool hires_read_sources(const char* dir) {
  std::error_code ec;
  const std::filesystem::path path = std::filesystem::u8path(dir) / "sources.txt";
  FILE* f = std::filesystem::exists(path, ec) ? fopen(path.string().c_str(), "rb") : nullptr;
  char line[256];
  if (f != nullptr && (fgets(line, sizeof(line), f) == nullptr || strncmp(line, SOURCES_HEADER, strlen(SOURCES_HEADER)) != 0)) {
    fclose(f);
    f = nullptr;
  }
  const bool current = f != nullptr && atoi(line + strlen(SOURCES_HEADER)) >= 2;
  sHiresSources.clear();
  if (f == nullptr) {
    fprintf(stderr, "hires: no sources.txt in '%s'; textures load when first drawn until it is made\n", dir);
    return false;
  }
  size_t n = 0;
  while (fgets(line, sizeof(line), f) != nullptr) {
    char file[128], stem[128];
    if (line[0] == '#' || sscanf(line, "%127s %127s", file, stem) != 2) {
      continue;
    }
    const auto key = aurora::texture::parse_replacement_filename(std::string(stem) + ".png");
    if (key.has_value()) {
      sHiresSources[file].push_back(*key);
      n++;
    }
  }
  fclose(f);
  fprintf(stderr, "hires: %u textures of %u files are loaded when their file is opened\n", static_cast<unsigned>(n),
          static_cast<unsigned>(sHiresSources.size()));
  return current;
}

bool sHiresOn;
const char* hires_dir() {
  const char* dir = getenv("MKGP2PC_HIRES_DIR");
  return dir != nullptr && *dir != 0 ? dir : "hires";
}

/* A folder without a current sources.txt: mkgp2-hires next to the game
 * (the settings program hands it out) is started in the background with
 * --index-only, which writes sources.txt and repairs what an older one got
 * wrong in the pictures (docs/port/hires_textures.md; what it replaces is
 * kept beside the folder). The game does not wait for it. --follow: it works
 * with one thread at the lowest priority, stands still from "pause" to "go"
 * on its input (a race, from its loading to its end) and stops when the input
 * ends, which is when the game does, however that came about; the next start
 * goes on. What it says comes here. Nothing changes when the program or the
 * disc image is missing. */
SDL_Process* sMaker; /* while it runs */
std::atomic<bool> sMakerRuns; /* the same, for the loader threads */
bool sMakerPaused;
std::string sMakerSaid;
int sMakerFailed; /* the pictures could not be kept or written */
void hires_make_sources(const char* dir) {
  const char* iso = getenv("MKGP2_ISO");
  const char* base = SDL_GetBasePath();
  if (sMaker != nullptr || iso == nullptr || *iso == 0 || base == nullptr) {
    return;
  }
#ifdef _WIN32
  const std::string exe = std::string(base) + "mkgp2-hires.exe";
#else
  const std::string exe = std::string(base) + "mkgp2-hires";
#endif
  std::error_code ec;
  if (!std::filesystem::exists(std::filesystem::u8path(exe), ec)) {
    fprintf(stderr, "hires: no %s to make sources.txt with\n", exe.c_str());
    return;
  }
  const char* args[] = {exe.c_str(), "--iso", iso, "--out", dir, "--index-only", "--follow", nullptr};
  SDL_PropertiesID props = SDL_CreateProperties();
  SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, (void*)args);
  SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true); /* no console window */
  SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP);
  SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
  sMaker = SDL_CreateProcessWithProperties(props);
  SDL_DestroyProperties(props);
  if (sMaker == nullptr) {
    fprintf(stderr, "hires: could not start %s: %s\n", exe.c_str(), SDL_GetError());
    return;
  }
  sMakerRuns = true;
  sMakerPaused = false;
  sMakerFailed = 0;
  sMakerSaid.clear();
  fprintf(stderr, "hires: bringing the folder up to date with %s in the background\n", exe.c_str());
}
void hires_maker_said(const std::string& line) {
  const bool failed = line.compare(0, 6, "error ") == 0;
  if (failed || line.compare(0, 5, "note ") == 0) {
    fprintf(stderr, "hires: %s: %s\n", failed ? "the folder was not brought up to date" : "folder", line.c_str() + (failed ? 6 : 5));
  }
  if (failed) {
    sMakerFailed = 1;
  }
  if (sHiresOn && sHiresSources.empty() && line.size() > 8 && line.compare(line.size() - 8, 8, " sources") == 0) {
    hires_read_sources(hires_dir());
  }
}

/*
 * Room for a picture (hires_room.h). A 32-bit process that finds no hole
 * for what it asks ends, so a picture is only loaded while enough of the
 * address space stays free for everything else; without that the game's own
 * texture is shown. The picture is counted twice: decoded, and as the
 * texture, which the driver may keep in the process as well. The limits lie
 * below those of mkgp2pc_hires_flow_changed, so the normal way is that the
 * pictures of earlier courses are given up between races and nothing is
 * refused.
 */
constexpr uint64_t HIRES_KEEP_FREE = 600ull << 20;
constexpr uint64_t HIRES_KEEP_PIECE = 160ull << 20;
constexpr uint64_t HIRES_QUEUE = 96ull << 20; /* decoded and waiting for the GPU */
std::atomic<uint64_t> sHiresWaiting;
std::atomic<unsigned> sHiresRefused;

/* the size of the decoded picture with its levels, from the PNG's header */
uint64_t hires_picture_bytes(const std::filesystem::path& png) {
  unsigned char h[24];
  std::ifstream in(png, std::ios::binary);
  if (!in.read(reinterpret_cast<char*>(h), sizeof(h)) || memcmp(h + 1, "PNG", 3) != 0) {
    return 16ull << 20;
  }
  const auto be = [&](int at) {
    return static_cast<uint64_t>(h[at]) << 24 | static_cast<uint64_t>(h[at + 1]) << 16 |
           static_cast<uint64_t>(h[at + 2]) << 8 | h[at + 3];
  };
  return std::min<uint64_t>(be(16) * be(20) * 16 / 3, 1ull << 30) + 1;
}
} // namespace

uint64_t mkgp2pc_hires_admit(const std::filesystem::path& png) noexcept {
  const uint64_t bytes = hires_picture_bytes(png);
  const uint64_t waiting = sHiresWaiting.fetch_add(bytes);
  unsigned long long left, largest;
  mkgp2pc_space(&left, &largest);
  if (left >= HIRES_KEEP_FREE + 2 * (waiting + bytes) && largest >= HIRES_KEEP_PIECE + bytes) {
    return bytes;
  }
  sHiresWaiting -= bytes;
  if (sHiresRefused++ == 0) {
    fprintf(stderr, "hires: %llu MB of address space left, %llu in one piece: textures without room stay as the game has them\n",
            left >> 20, largest >> 20);
  }
  return 0;
}
/* Pictures that could not be read, each counted once however often it is
 * tried (a new registration of the folder tries them again). Named in the
 * log, counted in the menu's note (mkgp2pc_hires_unread) and in the line of
 * mkgp2pc_space_report, which the settings program reads after the game. */
std::mutex sUnreadLock;
std::set<std::string> sUnread;
void mkgp2pc_hires_unreadable(const std::filesystem::path& png) noexcept {
  try {
    const std::string name = png.filename().string();
    size_t n;
    {
      std::lock_guard<std::mutex> g(sUnreadLock);
      if (!sUnread.insert(name).second) {
        return;
      }
      n = sUnread.size();
    }
    std::error_code ec;
    const bool gone = !std::filesystem::exists(png, ec);
    fprintf(stderr, "hires: %s could not be read (%s): the game's own texture stays; make the folder again in the "
            "settings program (表示, 作成...)%s\n",
            png.string().c_str(), gone ? "the file is gone" : "broken or cut off", n == 1 ? "" : " (more of them)");
  } catch (...) {
  }
}
/* Windows refuses to open a file in the moment another one takes its place. */
bool mkgp2pc_hires_again(int tries) noexcept {
  if (!sMakerRuns || tries >= 5) {
    return false;
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  return true;
}
bool mkgp2pc_hires_queue_free() noexcept { return sHiresWaiting < HIRES_QUEUE; }
void mkgp2pc_hires_release(uint64_t room) noexcept {
  if (room == UINT64_MAX) {
    sHiresWaiting = 0;
  } else {
    sHiresWaiting -= room;
  }
}

namespace {
aurora::texture::ReplacementGroup sHiresGroup;
void hires_set(bool on) {
  if (on == sHiresOn) {
    return;
  }
  sHiresOn = on;
  if (on) {
    std::error_code ec;
    if (!std::filesystem::is_directory(hires_dir(), ec)) {
      fprintf(stderr, "hires: no folder '%s' (make it with mkgp2-hires, docs/port/hires_textures.md)\n", hires_dir());
      sHiresOn = false;
      return;
    }
    {
      std::lock_guard<std::mutex> g(sUnreadLock);
      sUnread.clear();
    }
    sHiresGroup = aurora::texture::load_replacement_directory(hires_dir());
    fprintf(stderr, "hires: on, %u textures from '%s'\n", static_cast<unsigned>(sHiresGroup.registrations.size()),
            hires_dir());
    if (!hires_read_sources(hires_dir())) {
      hires_make_sources(hires_dir());
    }
    mkgp2pc_dvd_open_hook = hires_file_opened;
  } else {
    aurora::gfx::texture_replacement::mkgp2pc_hires_retry(); /* forgets them */
    aurora::texture::unregister_replacements(sHiresGroup);
    sHiresGroup.registrations.clear();
    sHiresSources.clear();
    fprintf(stderr, "hires: off\n");
  }
}
} // namespace

extern "C" {
/* Every retrace (video_aurora.c): hears what mkgp2-hires in the background
 * says, and holds it while a race runs. Nothing is read in a race. */
void mkgp2pc_hires_maker(int racing) {
  if (sMaker == nullptr) {
    return;
  }
  if (sMakerPaused != (racing != 0)) {
    sMakerPaused = racing != 0;
    SDL_IOStream* in = SDL_GetProcessInput(sMaker);
    const char* word = racing ? "pause\n" : "go\n";
    SDL_WriteIO(in, word, strlen(word));
    SDL_FlushIO(in);
  }
  if (racing) {
    return;
  }
  SDL_IOStream* out = SDL_GetProcessOutput(sMaker);
  char part[512];
  const size_t n = SDL_ReadIO(out, part, sizeof(part));
  sMakerSaid.append(part, n);
  for (size_t end; (end = sMakerSaid.find('\n')) != std::string::npos;) {
    hires_maker_said(sMakerSaid.substr(0, end));
    sMakerSaid.erase(0, end + 1);
  }
  if (n == 0 && SDL_GetIOStatus(out) != SDL_IO_STATUS_NOT_READY) { /* it has ended */
    SDL_DestroyProcess(sMaker);
    sMaker = nullptr;
    sMakerRuns = false;
  }
}
/* for the menu's note: 1 when the folder could not be brought up to date */
int mkgp2pc_hires_maker_failed(void) { return sMakerFailed; }

/* after aurora_initialize */
void mkgp2pc_hires_init(void) {
  mkgp2pc_space_take();
  const char* e = getenv("MKGP2PC_HIRES");
  hires_set(e != nullptr && *e != 0 && strcmp(e, "0") != 0);
}
void mkgp2pc_hires_toggle(void) { hires_set(!sHiresOn); }
/* Every picture shown once stays loaded (Aurora gives up the oldest only
 * above 4 GB, more than a 32-bit process has): the course textures at four
 * times the size are 6 GB together. Called when a race is over and at every
 * other change but the way into a race, whose textures are asked for already
 * (video_aurora.c), this gives all of them up if the address space is getting
 * short; what comes next is loaded anew. */
void mkgp2pc_hires_flow_changed(void) {
  constexpr unsigned long long kMb = 1024 * 1024;
  if (!sHiresOn) {
    return;
  }
  Mkgp2pcUsage u;
  mkgp2pc_usage(&u);
  const bool low = u.spaceFree < 1200 * kMb || u.spaceLargest < 400 * kMb;
  if (!low) {
    aurora::gfx::texture_replacement::mkgp2pc_hires_retry(); /* there is room again */
    return;
  }
  uint64_t held[3];
  aurora::gfx::texture_replacement::mkgp2pc_hires_held(held);
  if (held[1] < 100 * kMb) {
    return; /* it would not help: something else has the space */
  }
  fprintf(stderr, "hires: %llu MB of address space left, %llu in one piece: the textures loaded so far are given up\n",
          u.spaceFree / kMb, u.spaceLargest / kMb);
  aurora::gfx::texture_replacement::mkgp2pc_hires_retry(); /* forgets them */
  aurora::texture::unregister_replacements(sHiresGroup);
  sHiresGroup = aurora::texture::load_replacement_directory(hires_dir());
}
unsigned mkgp2pc_hires_unread(void);
/* One line after each race and at each title: how close it came. */
void mkgp2pc_space_report(void) {
  unsigned long long left, largest, least, piece;
  uint64_t held[3];
  mkgp2pc_space(&left, &largest);
  mkgp2pc_space_lowest(&least, &piece);
  aurora::gfx::texture_replacement::mkgp2pc_hires_held(held);
  fprintf(stderr,
          "space: %llu MB left, never below %llu MB since the start (largest piece %llu, never below %llu); hires: %llu "
          "pictures, %llu MB, %u not loaded for lack of room\n",
          left >> 20, least >> 20, largest >> 20, piece >> 20, static_cast<unsigned long long>(held[0]),
          static_cast<unsigned long long>(held[1]) >> 20, sHiresRefused.load());
  if (const unsigned unread = mkgp2pc_hires_unread(); unread > 0) {
    fprintf(stderr, "hires: %u pictures could not be read (broken, cut off or gone); the game's own textures stand in "
            "for them\n", unread);
  }
}
unsigned mkgp2pc_hires_unread(void) {
  std::lock_guard<std::mutex> g(sUnreadLock);
  return static_cast<unsigned>(sUnread.size());
}
/* the menu's setting (port_settings.h) */
int mkgp2pc_hires_on(void) { return sHiresOn; }
void mkgp2pc_hires_set(int on) { hires_set(on != 0); }

/*
 * Files the race opens late.
 *
 * The result screen opens its place pictures when it appears, in the
 * running race (sp_res_no_s.tpl, and tpl2_sp_res_no_1.tpl, _1_a, _1_2,
 * _1_2_a for the first place, the same with 2 to 6 for the others). Their
 * textures were made, and their high-resolution pictures handed to the GPU,
 * in the frames after (0.5 MB and 4 MB in a Grand Prix race, census.md 126).
 * Which place is known only at the goal, so at every race's loading all of
 * them are taken ahead: each file is read from the disc
 * (mkgp2pc_dvd_read_file, which is not the game's open) and converted, so
 * that its textures are made with the loading's (mkgp2pc_tex_ahead), and
 * its pictures are asked for and held for as the course's. The game's own
 * read later finds both made.
 *
 * Which files: every disc file (.tpl or .dat) whose name, with each run of
 * digits taken as one, is that of a file opened while an earlier race ran
 * (past its loading), or of the place pictures above, which are known
 * without a race (and the attract loop's demo cuts, AT_demo_cut2.dat and
 * the like). Files opened so are written down in the user folder
 * (opened_in_races.txt, `race <file>` or `demo <file>` for the attract
 * loop's race, whose demo cuts come the same way), so that a later start
 * knows them too. At most 96 files and 16 MB are read at one loading.
 */
extern "C" const char* mkgp2pc_user_dir;                                             /* video_aurora.c */
extern "C" int mkgp2pc_dvd_file(uint32_t i, const char** name, uint32_t* size);     /* port/nogfx/dvd_min.c */
extern "C" int32_t mkgp2pc_dvd_read_file(uint32_t i, void* buf, uint32_t size);      /* port/nogfx/dvd_min.c */
extern "C" void mkgp2pc_hsd_archive_file(void* file, uint32_t size);
extern "C" void (*mkgp2pc_tex_forget_hook)(uintptr_t lo, uintptr_t hi);          /* port/platform/data/hsd_archive.c */                 /* port/platform/data/hsd_archive.c */
extern "C" int uncompress(unsigned char* dest, unsigned long* destLen, const unsigned char* source,
                          unsigned long sourceLen); /* zlib without its header (diag.c) */
namespace {
std::set<std::string> sLater; /* "race name" or "demo name", lower case */
bool sLaterRead;
const char* const kLaterKnown[] = {"race sp_res_no_1.tpl",      "race sp_res_no_s.tpl",       "race tpl2_sp_res_no_1.tpl",
                                   "race tpl2_sp_res_no_1_a.tpl", "race tpl2_sp_res_no_1_2.tpl", "race tpl2_sp_res_no_1_2_a.tpl",
                                   "demo at_demo_cut2.dat"};
std::vector<std::pair<void*, uint32_t>> sLaterFiles; /* read at the last loading, kept until the next */
std::string later_path() {
  return std::string(mkgp2pc_user_dir != nullptr ? mkgp2pc_user_dir : "") + "opened_in_races.txt";
}
std::string lower(std::string n) {
  for (char& c : n) {
    c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
  }
  return n;
}
std::string family(const std::string& name) { /* digits taken as one */
  std::string f;
  for (size_t i = 0; i < name.size(); i++) {
    if (isdigit(static_cast<unsigned char>(name[i]))) {
      if (f.empty() || f.back() != '#') {
        f += '#';
      }
    } else {
      f += name[i];
    }
  }
  return f;
}
bool carries_textures(const std::string& name) {
  return name.size() > 4 && (name.compare(name.size() - 4, 4, ".tpl") == 0 || name.compare(name.size() - 4, 4, ".dat") == 0);
}
void later_read() {
  if (sLaterRead) {
    return;
  }
  sLaterRead = true;
  std::ifstream in(std::filesystem::u8path(later_path()));
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    if (!line.empty() && line[0] != '#') {
      sLater.insert(line);
    }
  }
}
void later_add(const std::string& line) {
  later_read();
  if (!sLater.insert(line).second) {
    return;
  }
  const std::string path = later_path();
  const bool fresh = !std::filesystem::exists(std::filesystem::u8path(path));
  std::ofstream out(std::filesystem::u8path(path), std::ios::app);
  if (fresh) {
    out << "# mkgp2-pc: files opened while a race (or the attract loop's race, demo) runs; files of the same names "
           "are taken ahead at each one's loading\n";
  }
  out << line << "\n";
}
} // namespace

/* At a race's loading (video_aurora.c). Returns the high-resolution pictures asked for. */
unsigned mkgp2pc_race_files_ahead(int demo) {
  later_read();
  for (const auto& f : sLaterFiles) {
    mkgp2pc_array_forget(f.first, f.second); /* its textures and vertex buffers recorded */
    free(f.first);
  }
  sLaterFiles.clear();
  const std::string kind = demo ? "demo " : "race ";
  std::set<std::string> families;
  std::set<std::string> lines(sLater);
  lines.insert(std::begin(kLaterKnown), std::end(kLaterKnown));
  for (const std::string& line : lines) {
    if (line.compare(0, kind.size(), kind) == 0) {
      families.insert(family(line.substr(kind.size())));
    }
  }
  if (families.empty()) {
    return 0;
  }
  alignas(8) static const unsigned char noObject[64] = {};
  unsigned files = 0, asked = 0;
  const unsigned recordsBefore = mkgp2pc_tex_records_waiting();
  uint64_t bytes = 0;
  const char* name;
  uint32_t size;
  for (int i = mkgp2pc_dvd_file(1, &name, &size); i != 0 && files < 96; i = mkgp2pc_dvd_file(static_cast<uint32_t>(i) + 1, &name, &size)) {
    const std::string n = lower(name);
    if (!carries_textures(n) || families.count(family(n)) == 0) {
      continue;
    }
    files++;
    if (sHiresOn) {
      if (const auto it = sHiresSources.find(n); it != sHiresSources.end()) {
        for (const auto& key : it->second) {
          (void)aurora::gfx::texture_replacement::find_source_replacement(*reinterpret_cast<const GXTexObj_*>(noObject), key);
          asked++;
        }
      }
    }
    if (n.compare(n.size() - 4, 4, ".dat") == 0 && size > 0x20 && bytes + size <= (16u << 20)) {
      void* data = malloc(size);
      if (data != nullptr && mkgp2pc_dvd_read_file(static_cast<uint32_t>(i), data, size) == static_cast<int32_t>(size)) {
        mkgp2pc_hsd_archive_file(data, size); /* converted, its textures recorded */
        sLaterFiles.emplace_back(data, size);
        bytes += size;
      } else {
        free(data);
      }
    }
    if (n.compare(n.size() - 4, 4, ".tpl") == 0 && size > 8 && bytes + size <= (16u << 20)) {
      std::vector<uint8_t> file(size);
      if (mkgp2pc_dvd_read_file(static_cast<uint32_t>(i), file.data(), size) != static_cast<int32_t>(size)) {
        continue;
      }
      /* The disc's TPL files are zlib streams after an 8-byte header that
       * begins with the size unpacked, little-endian (the game's
       * ZlibInflate_BufferToBuffer). */
      uint32_t unpacked = size;
      void* data = nullptr;
      if (file[8] == 0x78) {
        unpacked = static_cast<uint32_t>(file[0] | file[1] << 8 | file[2] << 16 | file[3] << 24);
        unsigned long got = unpacked;
        data = unpacked <= (4u << 20) ? malloc(unpacked) : nullptr;
        if (data != nullptr && (uncompress(static_cast<unsigned char*>(data), &got, file.data() + 8, size - 8) != 0 || got != unpacked)) {
          free(data);
          data = nullptr;
        }
      } else {
        data = malloc(size);
        if (data != nullptr) {
          std::memcpy(data, file.data(), size);
        }
      }
      if (data != nullptr) {
        mkgp2pc_data_loaded(1 /* PORT_DATA_TPL */, data, unpacked); /* converted, its textures recorded */
        sLaterFiles.emplace_back(data, unpacked);
        bytes += unpacked;
      }
    }
  }
  fprintf(stderr, "race files: %u files the race opens late taken ahead (%llu KB of textures read, %u textures, %u hires pictures asked for)\n",
          files, (unsigned long long)(bytes >> 10), mkgp2pc_tex_records_waiting() - recordsBefore, asked);
  sHiresAsked += asked;
  return asked;
}

/* In a frame (video_aurora.c): asks Aurora for the textures of the files
 * opened since the last call. Returns how many it asked for. */
unsigned mkgp2pc_hires_ask(int racing, int demo) {
  std::vector<std::string> opened;
  {
    std::lock_guard<std::mutex> g(sOpenedLock);
    opened.swap(sOpened);
  }
  unsigned asked = 0;
  if (racing) { /* files the race opens late: taken ahead at the next one's loading */
    std::string late;
    for (const std::string& name : opened) {
      if (carries_textures(name) && late.find(" " + name + " ") == std::string::npos) {
        late += " " + name + " ";
        later_add((demo ? "demo " : "race ") + name);
      }
    }
    if (!late.empty()) {
      fprintf(stderr, "race files: opened in the race:%s\n", late.c_str());
    }
  }
  if (!sHiresOn) {
    return 0;
  }
  alignas(8) static const unsigned char noObject[64] = {}; /* only read for a texture without a file */
  for (const std::string& name : opened) {
    const auto it = sHiresSources.find(name);
    if (it == sHiresSources.end()) {
      continue;
    }
    for (const auto& key : it->second) {
      (void)aurora::gfx::texture_replacement::find_source_replacement(*reinterpret_cast<const GXTexObj_*>(noObject),
                                                                      key);
      asked++;
    }
  }
  sHiresAsked += asked;
  return asked;
}

/* How many textures Aurora's threads are still loading or have not handed
 * to the GPU yet (as of the end of the last frame). */
unsigned mkgp2pc_hires_pending(void) { return static_cast<unsigned>(aurora::gx::texture_stats().pendingLoads); }
/* High-resolution pictures handed to the GPU in the frame Aurora finished
 * last, their bytes, and how many are still being read (hitch_log). */
void mkgp2pc_hires_frame(uint64_t out[3]) {
  const auto& st = aurora::gx::texture_stats();
  out[0] = st.publishes;
  out[1] = st.publishBytes;
  out[2] = st.pendingLoads;
}
}

/* Texture objects made for Aurora, for the race event count (video_aurora.c,
 * hitch_log). Aurora reads the data of each new one to find a texture made
 * already, and converts and uploads it when there is none. */
extern "C" void mkgp2pc_texture_counts(uint64_t out[3]) {
  out[0] = sNewTextures;
  out[1] = sNewTextureBytes;
  out[2] = mkgp2pc_data_generation; /* files converted after loading (port/platform/data) */
}

/*
 * Textures made while loading.
 *
 * Aurora makes a texture when it is first drawn with: it reads the data,
 * converts it and hands it to the GPU, in the frame of that draw. In a race
 * that was 120 to 240 textures of the course, the karts and the items, a few
 * at a time over the first laps (census.md section 123). The HSD archives
 * are converted when they are loaded (port/platform/data/hsd_archive.c),
 * and that walk records every texture it meets with its palette. In the
 * frames of a loading scene (not in a race, or in the first 120 frames of
 * one) those textures are made here, up to a time budget per frame, as the
 * first draw would make them, but kept only by their content (Aurora,
 * mkgp2pc_make_ahead, added by port/gfx/CMakeLists.txt): the draw finds the
 * same data there and hands nothing more to the GPU. Later in a race the
 * list is dropped. The frame is drained first (Aurora's thread makes
 * textures when it draws, and must not be at it at the same time).
 * MKGP2PC_TEX_AHEAD=0 turns it off.
 */
namespace aurora::gx::texture {
uint64_t mkgp2pc_make_ahead(const GXTexObj* texObj, const GXTlutObj* tlutObj) noexcept;
}
namespace aurora::gx::fifo {
void drain();
}

namespace {
std::vector<Mkgp2pcTexRecord> sAhead; /* taken from the list, not made yet */
std::mutex sAheadLock;                /* sAhead: the game's frees may come from another thread */
std::set<std::tuple<const void*, const void*, uint32_t, uint32_t>> sAheadSeen; /* made since the list was empty */
uint64_t sAheadMade, sAheadBytes, sAheadNs, sAheadFrames;
/* Memory given back (mkgp2pc_array_forget): the records taken from it go too. */
void ahead_forget(uintptr_t lo, uintptr_t hi) {
  std::lock_guard<std::mutex> hold(sAheadLock);
  sAhead.erase(std::remove_if(sAhead.begin(), sAhead.end(),
                              [&](const Mkgp2pcTexRecord& r) {
                                const uintptr_t a = reinterpret_cast<uintptr_t>(r.data), l = reinterpret_cast<uintptr_t>(r.lut);
                                return (a >= lo && a < hi) || (l != 0 && l >= lo && l < hi);
                              }),
               sAhead.end());
}
int sAheadOn = [] {
  mkgp2pc_tex_forget_hook = ahead_forget;
  const char* v = getenv("MKGP2PC_TEX_AHEAD");
  const int on = v == nullptr || std::strcmp(v, "0") != 0;
  mkgp2pc_tex_records_on = on; /* before the first archive is converted */
  return on;
}();
}

/* Makes waiting textures for up to `budgetMs`. Returns how many are waiting still. */
extern "C" unsigned mkgp2pc_tex_ahead(double budgetMs) {
  if (!sAheadOn) {
    return 0;
  }
  if (sAhead.empty() && mkgp2pc_tex_records_waiting() == 0) {
    return 0;
  }
  const auto start = std::chrono::steady_clock::now();
  const auto until = start + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                 std::chrono::duration<double, std::milli>(budgetMs));
  bool drained = false;
  do {
    Mkgp2pcTexRecord r;
    {
      std::lock_guard<std::mutex> hold(sAheadLock);
      if (sAhead.empty()) {
        Mkgp2pcTexRecord got[32];
        const uint32_t n = mkgp2pc_tex_records_take(got, 32);
        if (n == 0) {
          break;
        }
        sAhead.assign(got, got + n);
        std::reverse(sAhead.begin(), sAhead.end()); /* made from the back */
      }
      r = sAhead.back();
      sAhead.pop_back();
    }
    if (!sAheadSeen.emplace(r.data, r.lut, static_cast<uint32_t>(r.width) << 16 | r.height,
                            r.format | static_cast<uint32_t>(r.mipmap) << 8 | static_cast<uint32_t>(r.maxLod * 16.f) << 16)
             .second) {
      continue;
    }
    if (!drained) {
      aurora::gx::fifo::drain();
      drained = true;
    }
    GXTexObj obj;
    GXTlutObj tlut;
    const bool palette = r.lut != nullptr;
    if (palette) {
      __real_GXInitTexObjCI(&obj, r.data, r.width, r.height, static_cast<GXCITexFmt>(r.format), GX_CLAMP, GX_CLAMP,
                            r.mipmap, GX_TLUT0);
      __real_GXInitTlutObj(&tlut, r.lut, static_cast<GXTlutFmt>(r.lutFormat), r.entries);
    } else {
      __real_GXInitTexObj(&obj, r.data, r.width, r.height, static_cast<GXTexFmt>(r.format), GX_CLAMP, GX_CLAMP,
                          r.mipmap);
    }
    __real_GXInitTexObjLOD(&obj, GX_LINEAR, GX_LINEAR, r.minLod, r.maxLod, 0.f, GX_FALSE, GX_FALSE, GX_ANISO_1);
    const uint64_t bytes = aurora::gx::texture::mkgp2pc_make_ahead(&obj, palette ? &tlut : nullptr);
    if (bytes != 0) {
      sAheadMade++;
      sAheadBytes += bytes;
    }
  } while (std::chrono::steady_clock::now() < until);
  sAheadNs += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count();
  sAheadFrames++;
  const unsigned left = static_cast<unsigned>(sAhead.size()) + mkgp2pc_tex_records_waiting();
  if (left == 0) {
    sAheadSeen.clear();
  }
  return left;
}

/* In a race: the textures not made yet are made when drawn, as before. The
 * log tells once a race what was made before it. */
extern "C" void mkgp2pc_tex_ahead_drop(void) {
  const unsigned left = static_cast<unsigned>(sAhead.size()) + mkgp2pc_tex_records_waiting();
  if (sAheadFrames != 0) {
    fprintf(stderr, "textures: %llu made ahead since the last race (%llu KB, %.1f ms in %llu frames), %u left to their draw\n",
            (unsigned long long)sAheadMade, (unsigned long long)(sAheadBytes >> 10), sAheadNs / 1e6,
            (unsigned long long)sAheadFrames, left);
    sAheadMade = sAheadBytes = sAheadNs = sAheadFrames = 0;
  }
  if (left != 0) {
    std::lock_guard<std::mutex> hold(sAheadLock);
    sAhead.clear();
    mkgp2pc_tex_records_clear();
  }
  sAheadSeen.clear();
}

extern "C" int mkgp2pc_shader_thread_count(void) { return mkgp2pc_shader_threads(); }

/* Half of what is free at the start stays for the course, the enlarged
 * textures (HIRES_KEEP_FREE) and the race. MKGP2PC_SHADER_ROOM=<MB> asks for
 * another limit. */
bool mkgp2pc_shader_room() noexcept {
  static const unsigned long long keep = [] {
    const char* text = getenv("MKGP2PC_SHADER_ROOM");
    return (text != nullptr ? strtoull(text, nullptr, 10) : 1200ull) << 20;
  }();
  static std::atomic<unsigned> asked;
  static std::atomic<bool> full;
  if (asked++ % 16 == 0 && !full) {
    unsigned long long left, largest;
    mkgp2pc_space(&left, &largest);
    full = left < keep;
  }
  return !full;
}
static std::atomic<unsigned> sShadersLeft;
extern "C" unsigned mkgp2pc_shaders_left_out(void) { return sShadersLeft; }
void mkgp2pc_shaders_left(unsigned left) noexcept {
  sShadersLeft += left;
  if (left != 0) {
    fprintf(stderr, "shaders: %u of the list not prepared, the address space is short; each is made when it is first drawn with\n", left);
  }
}
