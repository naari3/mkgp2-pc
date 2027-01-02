/*
 * MKGP2PC_GFXTEST=<folder>: draws made-up scenes through the game's way to
 * the graphics card instead of starting the game, writes a picture of each
 * into the folder, and leaves. No disc image and nothing of the game's: the
 * textures are worked out below. port/tools/gfxtest.py runs it and compares
 * the pictures; docs/port/gfxtest.md.
 *
 * Where the console's formula gives the colour of a cell, it is written to
 * expect.txt ("picture x y r g b tolerance", in 640x480 units), so that the
 * reference pictures are not the only judge.
 */
#include <SDL3/SDL.h>
#include <aurora/aurora.h>
#include <aurora/gfx.h>
#include <dolphin/gx.h>
#include <dolphin/vi.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mkgp2pc/usage.h>

/* The game's calls go through gx_shim.cpp; on Windows this file's own would
 * go to Aurora directly (link_census.py, "wrapped"). */
void __wrap_GXInitTexObj(void* o, const void* data, u16 w, u16 h, u32 format, u32 s, u32 t, u8 mipmap);
void __wrap_GXInitTexObjCI(void* o, const void* data, u16 w, u16 h, u32 format, u32 s, u32 t, u8 mipmap, u32 tlut);
void __wrap_GXInitTexObjLOD(void* o, u32 minF, u32 magF, float minLod, float maxLod, float bias, u8 biasClamp, u8 edge, u32 aniso);
void __wrap_GXLoadTexObj(void* o, u32 id);
void __wrap_GXInitTlutObj(void* o, const void* data, u32 format, u16 entries);
void __wrap_GXLoadTlut(const void* o, u32 idx);
void __wrap_GXSetArray(u32 attr, const void* base, u8 stride);
void __wrap_GXInvalidateTexAll(void);
void __wrap_GXSetChanAmbColor(u32 id, GXColor color);
void __wrap_GXSetChanMatColor(u32 id, GXColor color);
void __wrap_GXSetProjection(const void* mtx, u32 type);
void __wrap_GXLoadPosMtxImm(const void* mtx, u32 id);
void __wrap_GXCallDisplayList(const void* list, u32 nbytes);
void __wrap_GXSetTevKColor(u32 id, GXColor color);
void __wrap_GXSetTexCopySrc(u16 left, u16 top, u16 wd, u16 ht);
void __wrap_GXCopyTex(void* dest, GXBool clear);
void __wrap_GXCopyDisp(void* dest, GXBool clear);
void GXPeekZ(u16 x, u16 y, u32* z);
bool mkgp2pc_window_shot(SDL_Window* window, uint8_t** rgba, uint32_t* width, uint32_t* height);

typedef struct {
  union { u8 bytes[128]; void* align; };
} Tex; /* the game's object is 32 bytes, Aurora's larger */

static FILE* s_expect;
static const char* s_picture;
static uint8_t s_xfb[32];

static void expect(float x, float y, int r, int g, int b, int tolerance) {
  if (s_expect != NULL) {
    fprintf(s_expect, "%s %g %g %d %d %d %d\n", s_picture, x, y, r, g, b, tolerance);
  }
}
static GXColor rgba(int r, int g, int b, int a) { return (GXColor){(u8)r, (u8)g, (u8)b, (u8)a}; }
static int clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

/* ---- state every scene starts from ---- */
static void ortho(void) { /* 640x480, y down, depth 0 (near) .. 1000 (far) */
  float p[4][4] = {{2.0f / 640, 0, 0, -1}, {0, -2.0f / 480, 0, 1}, {0, 0, -1.0f / 1000, -1}, {0, 0, 0, 1}};
  float m[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
  __wrap_GXSetProjection(p, GX_ORTHOGRAPHIC);
  __wrap_GXLoadPosMtxImm(m, GX_PNMTX0);
  GXSetCurrentMtx(GX_PNMTX0);
}
static void perspective(float n, float f) { /* 60 degrees high */
  float c = 1.7320508f;
  float p[4][4] = {{c * 0.75f, 0, 0, 0}, {0, c, 0, 0}, {0, 0, -n / (f - n), -(f * n) / (f - n)}, {0, 0, -1, 0}};
  __wrap_GXSetProjection(p, GX_PERSPECTIVE);
}
static void vertex_colour(void) { /* position and colour, colour goes through */
  GXClearVtxDesc();
  GXSetVtxDesc(GX_VA_POS, GX_DIRECT);
  GXSetVtxDesc(GX_VA_CLR0, GX_DIRECT);
  GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
  GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);
  GXSetNumChans(1);
  GXSetChanCtrl(GX_COLOR0A0, GX_FALSE, GX_SRC_REG, GX_SRC_VTX, 0, GX_DF_NONE, GX_AF_NONE);
  GXSetNumTexGens(0);
  GXSetNumTevStages(1);
  GXSetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD_NULL, GX_TEXMAP_NULL, GX_COLOR0A0);
  GXSetTevOp(GX_TEVSTAGE0, GX_PASSCLR);
}
static void vertex_textured(void) { /* position, colour and one texture coordinate */
  vertex_colour();
  GXSetVtxDesc(GX_VA_TEX0, GX_DIRECT);
  GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_TEX0, GX_TEX_ST, GX_F32, 0);
  GXSetNumTexGens(1);
  GXSetTexCoordGen2(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY, GX_FALSE, GX_PTIDENTITY);
  GXSetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLOR0A0);
  GXSetTevOp(GX_TEVSTAGE0, GX_REPLACE);
}
static void state(void) {
  static const GXTevColorChan swap[4][4] = {
      {GX_CH_RED, GX_CH_GREEN, GX_CH_BLUE, GX_CH_ALPHA}, {GX_CH_RED, GX_CH_RED, GX_CH_RED, GX_CH_ALPHA},
      {GX_CH_GREEN, GX_CH_GREEN, GX_CH_GREEN, GX_CH_ALPHA}, {GX_CH_BLUE, GX_CH_BLUE, GX_CH_BLUE, GX_CH_ALPHA}};
  GXSetViewport(0, 0, 640, 480, 0, 1);
  GXSetScissor(0, 0, 640, 480);
  GXSetPixelFmt(GX_PF_RGB8_Z24, GX_ZC_LINEAR);
  GXSetCullMode(GX_CULL_NONE);
  GXSetClipMode(GX_CLIP_ENABLE);
  GXSetColorUpdate(GX_TRUE);
  GXSetAlphaUpdate(GX_TRUE);
  GXSetZMode(GX_TRUE, GX_LEQUAL, GX_TRUE);
  GXSetZCompLoc(GX_TRUE);
  GXSetBlendMode(GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, GX_LO_CLEAR);
  GXSetAlphaCompare(GX_ALWAYS, 0, GX_AOP_AND, GX_ALWAYS, 0);
  GXSetFog(GX_FOG_NONE, 0, 1, 0.1f, 1, rgba(0, 0, 0, 0));
  for (int i = 0; i < 4; i++) {
    GXSetTevSwapModeTable((GXTevSwapSel)i, swap[i][0], swap[i][1], swap[i][2], swap[i][3]);
  }
  for (int i = 0; i < 4; i++) {
    GXSetTevSwapMode((GXTevStageID)i, GX_TEV_SWAP0, GX_TEV_SWAP0);
  }
  ortho();
  vertex_colour();
}

/* ---- shapes ---- */
static void quad4(float x, float y, float w, float h, float depth, const GXColor c[4]) {
  GXBegin(GX_QUADS, GX_VTXFMT0, 4);
  GXPosition3f32(x, y, -depth);
  GXColor4u8(c[0].r, c[0].g, c[0].b, c[0].a);
  GXPosition3f32(x + w, y, -depth);
  GXColor4u8(c[1].r, c[1].g, c[1].b, c[1].a);
  GXPosition3f32(x + w, y + h, -depth);
  GXColor4u8(c[2].r, c[2].g, c[2].b, c[2].a);
  GXPosition3f32(x, y + h, -depth);
  GXColor4u8(c[3].r, c[3].g, c[3].b, c[3].a);
  GXEnd();
}
static void quad(float x, float y, float w, float h, float depth, GXColor c) {
  const GXColor all[4] = {c, c, c, c};
  quad4(x, y, w, h, depth, all);
}
static void quad_st(float x, float y, float w, float h, float depth, float s0, float t0, float s1, float t1, GXColor c) {
  const float px[4] = {x, x + w, x + w, x}, py[4] = {y, y, y + h, y + h};
  const float s[4] = {s0, s1, s1, s0}, t[4] = {t0, t0, t1, t1};
  GXBegin(GX_QUADS, GX_VTXFMT0, 4);
  for (int i = 0; i < 4; i++) {
    GXPosition3f32(px[i], py[i], -depth);
    GXColor4u8(c.r, c.g, c.b, c.a);
    GXTexCoord2f32(s[i], t[i]);
  }
  GXEnd();
}
/* cell i of a grid of 8 by 8: 76x56 with a border of 2 */
static float cell_x(int i) { return (float)(i % 8 * 80 + 2); }
static float cell_y(int i) { return (float)(i / 8 * 60 + 2); }
enum { CELL_W = 76, CELL_H = 56 };
static void cell_expect(int i, int r, int g, int b, int tolerance) {
  expect(cell_x(i) + CELL_W / 2, cell_y(i) + CELL_H / 2, r, g, b, tolerance);
}

/* ---- made-up pictures ---- */
enum { TS = 32 }; /* textures are TS x TS */
static GXColor art(int x, int y, int size) { /* smooth in red and green, checks in blue, a hole in alpha */
  int r = x * 255 / (size - 1), g = y * 255 / (size - 1);
  int dx = 2 * x + 1 - size, dy = 2 * y + 1 - size;
  return rgba(r, g, ((x * 8 / size) ^ (y * 8 / size)) & 1 ? 224 : 32, dx * dx + dy * dy < size * size / 4 ? 64 : 255);
}
static int grey(GXColor c) { return (c.r * 77 + c.g * 150 + c.b * 29) >> 8; }
static uint16_t to565(GXColor c) { return (uint16_t)((c.r >> 3) << 11 | (c.g >> 2) << 5 | c.b >> 3); }
static uint16_t to5a3(GXColor c) {
  return c.a >= 224 ? (uint16_t)(0x8000 | (c.r >> 3) << 10 | (c.g >> 3) << 5 | c.b >> 3)
                    : (uint16_t)((c.a >> 5) << 12 | (c.r >> 4) << 8 | (c.g >> 4) << 4 | c.b >> 4);
}
static int up(int v, int bits) { return bits == 3 ? v << 5 | v << 2 | v >> 1 : bits == 4 ? v * 17 : bits == 5 ? v << 3 | v >> 2 : v << 2 | v >> 4; }
static GXColor from565(uint16_t v) { return rgba(up(v >> 11, 5), up(v >> 5 & 63, 6), up(v & 31, 5), 255); }
static GXColor from5a3(uint16_t v) {
  return v & 0x8000 ? rgba(up(v >> 10 & 31, 5), up(v >> 5 & 31, 5), up(v & 31, 5), 255)
                    : rgba(up(v >> 8 & 15, 4), up(v >> 4 & 15, 4), up(v & 15, 4), up(v >> 12 & 7, 3));
}
/* one level in the console's order of blocks; returns the bytes written */
static int encode(uint8_t* out, u32 format, int size, GXColor (*pixel)(int, int, int)) {
  const int bw = format == GX_TF_I4 || format == GX_TF_CMPR || format == GX_TF_I8 || format == GX_TF_IA4 ? 8 : 4;
  const int bh = format == GX_TF_I4 || format == GX_TF_CMPR ? 8 : 4;
  uint8_t* p = out;
  for (int by = 0; by < size; by += bh) {
    for (int bx = 0; bx < size; bx += bw) {
      if (format == GX_TF_CMPR) {
        for (int sub = 0; sub < 4; sub++) { /* four 4x4 blocks: two ends and 2 bits a texel */
          const int sx = bx + (sub & 1) * 4, sy = by + (sub >> 1) * 4;
          uint16_t a = to565(pixel(sx < size ? sx : size - 1, sy < size ? sy : size - 1, size)), b = to565(rgba(250, 120, 40, 255));
          const bool holes = (sub & 1) != 0; /* a <= b: three colours and a transparent one */
          if ((a > b) == holes) {
            uint16_t t = a;
            a = b;
            b = t;
          }
          *p++ = (uint8_t)(a >> 8), *p++ = (uint8_t)a, *p++ = (uint8_t)(b >> 8), *p++ = (uint8_t)b;
          *p++ = 0x1B, *p++ = 0xB1, *p++ = 0x4E, *p++ = 0xE4;
        }
        continue;
      }
      const int half = format == GX_TF_RGBA8 ? 2 : 1;
      for (int part = 0; part < half; part++) {
        for (int y = by; y < by + bh; y++) {
          for (int x = bx; x < bx + bw; x++) {
            GXColor c = pixel(x < size ? x : size - 1, y < size ? y : size - 1, size);
            uint16_t v;
            switch (format) {
            case GX_TF_I4:
              if (x & 1) *p++ |= (uint8_t)(grey(c) >> 4);
              else *p = (uint8_t)(grey(c) & 0xF0);
              break;
            case GX_TF_I8: *p++ = (uint8_t)grey(c); break;
            case GX_TF_IA4: *p++ = (uint8_t)((c.a & 0xF0) | grey(c) >> 4); break;
            case GX_TF_IA8: *p++ = c.a, *p++ = (uint8_t)grey(c); break;
            case GX_TF_RGB565: v = to565(c), *p++ = (uint8_t)(v >> 8), *p++ = (uint8_t)v; break;
            case GX_TF_RGB5A3: v = to5a3(c), *p++ = (uint8_t)(v >> 8), *p++ = (uint8_t)v; break;
            default: /* RGBA8: alpha and red of the 16 texels, then green and blue */
              *p++ = part ? c.g : c.a, *p++ = part ? c.b : c.r;
            }
          }
        }
      }
    }
  }
  return (int)(p - out);
}
static GXColor decoded(u32 format, GXColor c) {
  int g = grey(c);
  switch (format) {
  case GX_TF_I4: g = up(g >> 4, 4); return rgba(g, g, g, g);
  case GX_TF_I8: return rgba(g, g, g, g);
  case GX_TF_IA4: g = up(g >> 4, 4); return rgba(g, g, g, up(c.a >> 4, 4));
  case GX_TF_IA8: return rgba(g, g, g, c.a);
  case GX_TF_RGB565: return from565(to565(c));
  case GX_TF_RGB5A3: return from5a3(to5a3(c));
  default: return c;
  }
}
static const u32 s_formats[8] = {GX_TF_I4, GX_TF_I8, GX_TF_IA4, GX_TF_IA8, GX_TF_RGB565, GX_TF_RGB5A3, GX_TF_RGBA8, GX_TF_CMPR};
static _Alignas(32) uint8_t s_tex[8][TS * TS * 4 * 2];  /* with mip levels, each level another shade */
static _Alignas(32) uint8_t s_ci8[TS * TS], s_ci4[TS * TS / 2];
static _Alignas(32) uint8_t s_tlut[3][256 * 2], s_tlut4[3][16 * 2];
static int s_level;
static GXColor art_level(int x, int y, int size) {
  GXColor c = art(x, y, size);
  if (s_level == 1) c.r = 255;
  if (s_level == 2) c.g = 255;
  if (s_level == 3) c.b = 255;
  return c;
}
static uint16_t tlut_entry(int format, GXColor c) {
  return format == GX_TL_IA8 ? (uint16_t)(c.a << 8 | grey(c)) : format == GX_TL_RGB565 ? to565(c) : to5a3(c);
}
static void make_textures(void) {
  for (int f = 0; f < 8; f++) {
    uint8_t* p = s_tex[f];
    for (s_level = 0; s_level < 4; s_level++) {
      p += encode(p, s_formats[f], TS >> s_level, art_level);
    }
  }
  for (int y = 0; y < TS; y++) { /* index: column and row, 8x4 and 8x8 blocks */
    for (int x = 0; x < TS; x++) {
      const int i8 = (y / 4 * (TS / 8) + x / 8) * 32 + (y & 3) * 8 + (x & 7);
      const int i4 = (y / 8 * (TS / 8) + x / 8) * 32 + (y & 7) * 4 + (x & 7) / 2;
      s_ci8[i8] = (uint8_t)(y / 2 * 16 + x / 2);
      s_ci4[i4] |= (uint8_t)((y / 8 * 4 + x / 8) << (x & 1 ? 0 : 4));
    }
  }
  for (int f = 0; f < 3; f++) {
    for (int i = 0; i < 256; i++) {
      const uint16_t v = tlut_entry(f, art(i & 15, i >> 4, 16));
      s_tlut[f][i * 2] = (uint8_t)(v >> 8), s_tlut[f][i * 2 + 1] = (uint8_t)v;
    }
    for (int i = 0; i < 16; i++) {
      const uint16_t v = tlut_entry(f, rgba(i * 17, 255 - i * 17, i & 1 ? 255 : 60, 255));
      s_tlut4[f][i * 2] = (uint8_t)(v >> 8), s_tlut4[f][i * 2 + 1] = (uint8_t)v;
    }
  }
}
static void load(int f, u32 wrap, bool mip, u32 minF, u32 magF, float maxLod, float bias, u32 aniso) {
  Tex t;
  __wrap_GXInitTexObj(&t, s_tex[f], TS, TS, s_formats[f], wrap, wrap, mip);
  __wrap_GXInitTexObjLOD(&t, minF, magF, 0, maxLod, bias, GX_FALSE, mip, aniso);
  __wrap_GXLoadTexObj(&t, GX_TEXMAP0);
}

/* ---- scenes ---- */

/* The TEV formula with 48 choices of inputs, 8 compare operations and 8 of
 * two stages, the first without clamping. */
static const GXColor s_c0 = {200, 40, 90, 160}, s_c1 = {60, 220, 130, 90}, s_c2 = {255, 100, 0, 255}, s_ras = {128, 64, 192, 200},
                     s_k = {30, 250, 170, 120};
static int tev_in(int arg, int ch) {
#define CH(c) (ch == 0 ? (c).r : ch == 1 ? (c).g : (c).b)
  switch (arg) {
  case GX_CC_C0: return CH(s_c0);
  case GX_CC_A0: return s_c0.a;
  case GX_CC_C1: return CH(s_c1);
  case GX_CC_A1: return s_c1.a;
  case GX_CC_C2: return CH(s_c2);
  case GX_CC_A2: return s_c2.a;
  case GX_CC_RASC: return CH(s_ras);
  case GX_CC_RASA: return s_ras.a;
  case GX_CC_ONE: return 255;
  case GX_CC_HALF: return 128;
  case GX_CC_KONST: return CH(s_k);
  default: return 0;
  }
#undef CH
}
static int tev_formula(int a, int b, int c, int d, bool sub, int bias, float scale) {
  const double mix = (a * (255 - c) + b * c) / 255.0;
  return (int)floor((d + (sub ? -mix : mix) + bias) * scale + 0.5);
}
static void scene_tev(void) {
  static const u8 args[12] = {GX_CC_C0, GX_CC_A0, GX_CC_C1, GX_CC_A1, GX_CC_C2, GX_CC_A2,
                              GX_CC_RASC, GX_CC_RASA, GX_CC_ONE, GX_CC_HALF, GX_CC_KONST, GX_CC_ZERO};
  static const float scales[4] = {1, 2, 4, 0.5f};
  static const int biases[3] = {0, 128, -128};
  uint32_t seed = 12345;
  GXSetTevColor(GX_TEVREG0, s_c0);
  GXSetTevColor(GX_TEVREG1, s_c1);
  GXSetTevColor(GX_TEVREG2, s_c2);
  __wrap_GXSetTevKColor(GX_KCOLOR1, s_k);
  GXSetTevKColorSel(GX_TEVSTAGE0, GX_TEV_KCSEL_K1);
  GXSetTevAlphaIn(GX_TEVSTAGE0, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO, GX_CA_RASA);
  for (int i = 0; i < 48; i++) {
    int in[4], v[3];
    for (int k = 0; k < 4; k++) {
      seed = seed * 1103515245 + 12345;
      in[k] = args[(seed >> 16) % 12];
    }
    const bool sub = i % 5 == 4;
    const int bias = i % 3, scale = i % 7 < 4 ? 0 : i % 7 - 3;
    GXSetTevColorIn(GX_TEVSTAGE0, in[0], in[1], in[2], in[3]);
    GXSetTevColorOp(GX_TEVSTAGE0, sub ? GX_TEV_SUB : GX_TEV_ADD, bias, scale, GX_TRUE, GX_TEVPREV);
    for (int ch = 0; ch < 3; ch++) {
      v[ch] = clamp8(tev_formula(tev_in(in[0], ch), tev_in(in[1], ch), tev_in(in[2], ch), tev_in(in[3], ch), sub, biases[bias], scales[scale]));
    }
    quad(cell_x(i), cell_y(i), CELL_W, CELL_H, 500, s_ras);
    cell_expect(i, v[0], v[1], v[2], scale == 2 ? 5 : 3);
  }
  /* comparisons: (a ? b) ? c : 0, plus d */
  for (int i = 0; i < 8; i++) {
    const int op = GX_TEV_COMP_R8_GT + i, a = i & 2 ? GX_CC_C1 : GX_CC_C0, b = i & 2 ? GX_CC_C0 : GX_CC_C1;
    GXSetTevColorIn(GX_TEVSTAGE0, a, b, GX_CC_RASC, GX_CC_KONST);
    GXSetTevColorOp(GX_TEVSTAGE0, op, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE, GX_TEVPREV);
    quad(cell_x(48 + i), cell_y(48 + i), CELL_W, CELL_H, 500, s_ras);
  }
  /* past 0..255 in the first stage, taken back in the second */
  GXSetNumTevStages(2);
  GXSetTevOrder(GX_TEVSTAGE1, GX_TEXCOORD_NULL, GX_TEXMAP_NULL, GX_COLOR0A0);
  GXSetTevKColorSel(GX_TEVSTAGE1, GX_TEV_KCSEL_K1);
  GXSetTevAlphaIn(GX_TEVSTAGE1, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO, GX_CA_RASA);
  for (int i = 0; i < 8; i++) {
    const int a = i & 1 ? GX_CC_C0 : GX_CC_C1, d = i & 2 ? GX_CC_C2 : GX_CC_RASC, b = i & 4 ? GX_CC_KONST : GX_CC_C1;
    int v[3];
    GXSetTevColorIn(GX_TEVSTAGE0, a, GX_CC_ZERO, GX_CC_ZERO, d);
    GXSetTevColorOp(GX_TEVSTAGE0, i & 4 ? GX_TEV_SUB : GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_FALSE, GX_TEVPREV);
    GXSetTevColorIn(GX_TEVSTAGE1, b, GX_CC_ZERO, GX_CC_ZERO, GX_CC_CPREV);
    GXSetTevColorOp(GX_TEVSTAGE1, i & 4 ? GX_TEV_ADD : GX_TEV_SUB, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE, GX_TEVPREV);
    for (int ch = 0; ch < 3; ch++) {
      const int first = tev_in(d, ch) + (i & 4 ? -1 : 1) * tev_in(a, ch);
      v[ch] = clamp8(first + (i & 4 ? 1 : -1) * tev_in(b, ch));
    }
    quad(cell_x(56 + i), cell_y(56 + i), CELL_W, CELL_H, 500, s_ras);
    cell_expect(56 + i, v[0], v[1], v[2], 3);
  }
}

/* 36 pairs of factors, subtraction, no colour writes; then, on a gradient,
 * the sprites' usual blend with alpha 0 to 255. */
static void scene_blend(void) {
  static const char src[6] = {GX_BL_ZERO, GX_BL_ONE, GX_BL_DSTCLR, GX_BL_INVDSTCLR, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA};
  static const char dst[6] = {GX_BL_ZERO, GX_BL_ONE, GX_BL_SRCCLR, GX_BL_INVSRCCLR, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA};
  const GXColor under = rgba(100, 150, 200, 255), over = rgba(180, 60, 120, 77);
  const int u[3] = {100, 150, 200}, o[3] = {180, 60, 120};
  quad(0, 0, 640, 480, 900, under);
  for (int i = 0; i < 38; i++) {
    int v[3];
    if (i < 36) {
      GXSetBlendMode(GX_BM_BLEND, src[i / 6], dst[i % 6], GX_LO_CLEAR);
    } else {
      GXSetBlendMode(i == 36 ? GX_BM_SUBTRACT : GX_BM_NONE, GX_BL_ONE, GX_BL_ONE, GX_LO_CLEAR);
      GXSetColorUpdate(i == 36);
    }
    for (int ch = 0; ch < 3; ch++) {
      const double s = o[ch] / 255.0, d = u[ch] / 255.0, a = 77 / 255.0;
      const double fs[6] = {0, 1, d, 1 - d, a, 1 - a}, fd[6] = {0, 1, s, 1 - s, a, 1 - a};
      v[ch] = i < 36 ? clamp8((int)floor((s * fs[i / 6] + d * fd[i % 6]) * 255 + 0.5)) : i == 36 ? clamp8(u[ch] - o[ch]) : u[ch];
    }
    quad(cell_x(i), cell_y(i), CELL_W, CELL_H, 500, over);
    cell_expect(i, v[0], v[1], v[2], 2);
  }
  GXSetColorUpdate(GX_TRUE);
  GXSetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, GX_LO_CLEAR);
  const GXColor ramp[4] = {{255, 255, 0, 0}, {255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 0}};
  quad4(8, 306, 624, 80, 400, ramp);
  GXSetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_ONE, GX_LO_CLEAR);
  quad4(8, 392, 624, 80, 400, ramp);
}

static bool compare(int func, int a, int b) {
  switch (func) {
  case GX_NEVER: return false;
  case GX_LESS: return a < b;
  case GX_EQUAL: return a == b;
  case GX_LEQUAL: return a <= b;
  case GX_GREATER: return a > b;
  case GX_NEQUAL: return a != b;
  case GX_GEQUAL: return a >= b;
  default: return true;
  }
}
/* The eight alpha tests at one below, at and one above the limit, the four
 * ways to join two tests, and one test over a slope of alpha. */
static void scene_alpha(void) {
  quad(0, 0, 640, 480, 900, rgba(40, 40, 60, 255));
  for (int i = 0; i < 40; i++) {
    const int func = i % 8, row = i / 8;
    bool pass;
    int alpha;
    if (row < 3) {
      alpha = 127 + row;
      GXSetAlphaCompare(func, 128, GX_AOP_AND, GX_ALWAYS, 0);
      pass = compare(func, alpha, 128);
    } else { /* > 100 joined with < 200 */
      static const u8 alphas[4] = {50, 150, 250, 100};
      const int op = func % 4, k = (row - 3) * 2 + func / 4;
      alpha = alphas[k];
      const bool one = alpha > 100, two = alpha < 200;
      GXSetAlphaCompare(GX_GREATER, 100, op, GX_LESS, 200);
      pass = op == GX_AOP_AND ? one && two : op == GX_AOP_OR ? one || two : op == GX_AOP_XOR ? one != two : one == two;
    }
    quad(cell_x(i), cell_y(i), CELL_W, CELL_H, 500, rgba(240, 200, 20, alpha));
    cell_expect(i, pass ? 240 : 40, pass ? 200 : 40, pass ? 20 : 60, 1);
  }
  const GXColor slope[4] = {{255, 0, 0, 0}, {0, 255, 0, 255}, {0, 0, 255, 255}, {255, 255, 255, 0}};
  GXSetAlphaCompare(GX_GREATER, 100, GX_AOP_AND, GX_LESS, 200);
  quad4(8, 310, 624, 160, 400, slope);
}

/* The eight depth tests in front of, at and behind what is there, without
 * writing depth, and slabs that cut through each other. */
static void scene_depth(void) {
  quad(0, 0, 640, 480, 500, rgba(40, 40, 60, 255));
  for (int i = 0; i < 24; i++) {
    static const float depth[3] = {400, 500, 600};
    const int func = i % 8, row = i / 8;
    const bool pass = compare(func, row, 1);
    GXSetZMode(GX_TRUE, func, GX_TRUE);
    quad(cell_x(i), cell_y(i), CELL_W, CELL_H, depth[row], rgba(20, 220, 120, 255));
    cell_expect(i, pass ? 20 : 40, pass ? 220 : 40, pass ? 120 : 60, 1);
  }
  for (int i = 24; i < 32; i++) { /* the first of two writes depth or not */
    const bool write = i & 1, test = (i & 2) != 0;
    GXSetZMode(GX_TRUE, GX_LEQUAL, write);
    quad(cell_x(i), cell_y(i), CELL_W, CELL_H, 100, rgba(200, 30, 30, 255));
    GXSetZMode(test, GX_LEQUAL, GX_TRUE);
    quad(cell_x(i), cell_y(i), CELL_W, CELL_H, 300, rgba(30, 30, 200, 255));
    cell_expect(i, write && test ? 200 : 30, 30, write && test ? 30 : 200, 1);
  }
  GXSetZMode(GX_TRUE, GX_LEQUAL, GX_TRUE);
  for (int i = 0; i < 6; i++) {
    const float x = 20 + 100.0f * i;
    GXBegin(GX_QUADS, GX_VTXFMT0, 8);
    for (int k = 0; k < 8; k++) {
      static const float px[4] = {0, 90, 90, 0}, py[4] = {250, 250, 470, 470};
      const int c = k & 3;
      const bool right = c == 1 || c == 2;
      GXPosition3f32(x + px[c], py[c], k < 4 ? (right ? -100.0f : -480.0f) : (c >= 2 ? -90.0f - 40 * i : -470.0f));
      GXColor4u8(k < 4 ? 230 : 30, 120, k < 4 ? 30 : 230, 255);
    }
    GXEnd();
  }
}

/* A floor and posts running into the distance, once for each kind of fog
 * the chip has (the game uses the first). */
static void scene_fog(void) {
  static const u8 kinds[6] = {GX_FOG_PERSP_LIN, GX_FOG_PERSP_EXP, GX_FOG_PERSP_EXP2, GX_FOG_PERSP_REVEXP, GX_FOG_PERSP_REVEXP2, GX_FOG_NONE};
  for (int i = 0; i < 6; i++) {
    const float left = (float)(i % 3 * 213 + 4), top = (float)(i / 3 * 240 + 4);
    GXSetViewport(left, top, 205, 232, 0, 1);
    GXSetScissor((u32)left, (u32)top, 205, 232);
    perspective(1, 1000);
    GXSetFog(kinds[i], 20, 400, 1, 1000, rgba(120, 160, 220, 0));
    const GXColor floor[4] = {{90, 200, 60, 255}, {200, 90, 60, 255}, {40, 40, 90, 255}, {40, 90, 40, 255}};
    GXBegin(GX_QUADS, GX_VTXFMT0, 4);
    static const float fx[4] = {-400, 400, 60, -60}, fz[4] = {-900, -900, -5, -5};
    for (int k = 0; k < 4; k++) {
      GXPosition3f32(fx[k], -10, fz[k]);
      GXColor4u8(floor[k].r, floor[k].g, floor[k].b, 255);
    }
    GXEnd();
    for (int k = 0; k < 8; k++) {
      const float z = 20.0f + 48 * k, w = z * 0.05f, x = (k - 3.5f) * z * 0.11f;
      GXBegin(GX_QUADS, GX_VTXFMT0, 4);
      for (int c = 0; c < 4; c++) {
        GXPosition3f32(x + (c == 1 || c == 2 ? w : -w), c < 2 ? z * 0.5f : 0, -z);
        GXColor4u8(250, 240, 30, 255);
      }
      GXEnd();
      if (i == 0) { /* linear: what is left of the colour falls evenly with the distance */
        const float f = (z - 20) / 380, sx = left + 102.5f * (1 + x / z * 1.7320508f * 0.75f), sy = top + 116 * (1 - 0.25f * 1.7320508f);
        expect(sx, sy, (int)(250 + (120 - 250) * f + 0.5f), (int)(240 + (160 - 240) * f + 0.5f), (int)(30 + (220 - 30) * f + 0.5f), 3);
      }
    }
  }
}

/* The fog of the DK courses: near plane 0.1, far plane 32000, end at 3000 and
 * at 10000. There 1 - depth is a few millionths, and the 30 that the SDK adds
 * to the constant B shows: on the console the fog at 10000 is 72 %, not full
 * (docs/port/tev_check.md). Expected is the chip's calculation in whole
 * numbers: amount = A * 2^24 / (B - (depth >> shift)). */
static void scene_fogfar(void) {
  const double near = 0.1, far = 32000;
  const int B = (int)(8388638.0f * (0.5f * (float)(far / (far - near))));
  perspective((float)near, (float)far);
  for (int row = 0; row < 2; row++) {
    const double end = row ? 10000 : 3000, A = far * near / ((far - near) * end) / 4;
    GXSetFog(GX_FOG_PERSP_LIN, 0, (float)end, (float)near, (float)far, rgba(192, 192, 192, 0));
    for (int k = 0; k < 8; k++) {
      static const float dist[8] = {100, 300, 1000, 2000, 3000, 5000, 10000, 20000};
      const float d = dist[k], u = d * 0.5773503f / 240, x = (float)(k * 80 + 40), y = (float)(row * 240 + 120); /* u: one pixel */
      GXBegin(GX_QUADS, GX_VTXFMT0, 4);
      for (int c = 0; c < 4; c++) {
        GXPosition3f32((x - 320 + (c == 1 || c == 2 ? 30 : -30)) * u, (240 - y + (c < 2 ? 90 : -90)) * u, -d);
        GXColor4u8(20, 60, 230, 255);
      }
      GXEnd();
      const int depth = (int)(16777215.0 * (far / (far - near) - far * near / ((far - near) * d)));
      double amount = A * 16777216.0 / (B - (depth >> 2));
      amount = amount > 1 ? 1 : amount;
      expect(x, y, (int)(20 + 172 * amount + 0.5), (int)(60 + 132 * amount + 0.5), (int)(230 - 38 * amount + 0.5), 3);
    }
  }
}

/* Every texture format magnified: nearest, linear; then with a palette. */
static void scene_textures(void) {
  vertex_textured();
  GXSetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, GX_LO_CLEAR);
  for (int f = 0; f < 8; f++) {
    const float x = (float)(f % 4 * 160 + 4), y = (float)(f / 4 * 80 + 4);
    for (int linear = 0; linear < 2; linear++) {
      load(f, GX_CLAMP, false, linear ? GX_LINEAR : GX_NEAR, linear ? GX_LINEAR : GX_NEAR, 0, 0, GX_ANISO_1);
      /* (moved by a tenth of a texel: no pixel's centre falls between two) */
      const float d = 0.1f / TS;
      quad_st(x + linear * 78, y, 72, 72, 500, d, d, 1 + d, 1 + d, rgba(255, 255, 255, 255));
      if (!linear && s_formats[f] != GX_TF_CMPR) {
        for (int k = 0; k < 4; k++) {
          const int tx = k & 1 ? 25 : 1, ty = k & 2 ? 30 : 6; /* (on the clear colour, 0, where alpha is below 1) */
          const GXColor c = decoded(s_formats[f], art(tx, ty, TS));
          expect(x + (tx + 0.5f) * 72 / TS, y + (ty + 0.5f) * 72 / TS, c.r * c.a / 255, c.g * c.a / 255, c.b * c.a / 255, 3);
        }
      }
    }
  }
  for (int i = 0; i < 6; i++) {
    const int format = i % 3;
    const float x = (float)(i * 106 + 4);
    Tex pal, t;
    __wrap_GXInitTlutObj(&pal, i < 3 ? s_tlut[format] : s_tlut4[format], (u32)format, i < 3 ? 256 : 16);
    __wrap_GXLoadTlut(&pal, i < 3 ? GX_TLUT0 : GX_TLUT1);
    __wrap_GXInitTexObjCI(&t, i < 3 ? s_ci8 : s_ci4, TS, TS, i < 3 ? GX_TF_C8 : GX_TF_C4, GX_CLAMP, GX_CLAMP, GX_FALSE, i < 3 ? GX_TLUT0 : GX_TLUT1);
    __wrap_GXInitTexObjLOD(&t, GX_NEAR, GX_NEAR, 0, 0, 0, GX_FALSE, GX_FALSE, GX_ANISO_1);
    __wrap_GXLoadTexObj(&t, GX_TEXMAP0);
    quad_st(x, 168, 96, 96, 500, 0, 0, 1, 1, rgba(255, 255, 255, 255));
    const GXColor c = i < 3 ? art(12, 2, 16) : rgba(3 * 17, 255 - 3 * 17, 255, 255); /* texel (25, 5) */
    const GXColor d = format == GX_TL_IA8 ? decoded(GX_TF_IA8, c) : format == GX_TL_RGB565 ? from565(to565(c)) : from5a3(to5a3(c));
    expect(x + 25.5f * 3, 168 + 5.5f * 3, d.r, d.g, d.b, 2);
  }
  /* wrapping: clamp, repeat, mirror */
  for (int i = 0; i < 3; i++) {
    load(6, (u32)i, false, GX_LINEAR, GX_LINEAR, 0, 0, GX_ANISO_1);
    const float x = (float)(4 + i * 212);
    quad_st(x, 276, 204, 92, 500, -1, -0.5f, 2, 1.5f, rgba(255, 255, 255, 255));
    /* s = -0.95, the picture's top left corner when repeated, its top right when turned round */
    const GXColor c = decoded(GX_TF_RGBA8, art(i == 0 ? 0 : i == 1 ? 1 : TS - 2, 1, TS));
    expect(x + (1.5f / TS) * 68, 276 + (0.5f + 1.5f / TS) * 46, c.r * c.a / 255, c.g * c.a / 255, c.b * c.a / 255, 12);
  }
  /* the colour of the vertex over the texture, and two swap tables */
  load(6, GX_CLAMP, false, GX_LINEAR, GX_LINEAR, 0, 0, GX_ANISO_1);
  for (int i = 0; i < 6; i++) {
    static const u8 ops[6] = {GX_MODULATE, GX_DECAL, GX_BLEND, GX_REPLACE, GX_REPLACE, GX_REPLACE};
    GXSetTevOp(GX_TEVSTAGE0, ops[i]);
    GXSetTevSwapMode(GX_TEVSTAGE0, GX_TEV_SWAP0, i > 3 ? GX_TEV_SWAP1 + i - 4 : GX_TEV_SWAP0);
    quad_st((float)(4 + i * 106), 376, 98, 98, 500, 0, 0, 1, 1, rgba(255, 140, 60, 220));
  }
  GXSetTevSwapMode(GX_TEVSTAGE0, GX_TEV_SWAP0, GX_TEV_SWAP0);
}

/* Smaller levels: which one is taken at each size and shift, and on a floor
 * that runs away. */
static void scene_mips(void) {
  vertex_textured();
  for (int i = 0; i < 40; i++) {
    static const float shift[5] = {-4, -1, 0, 1, 3.97f};
    const float size = (float)(8 << (i % 4)) * (i % 8 < 4 ? 1.0f : 1.4f);
    load(i / 8 == 2 ? 7 : 6, GX_REPEAT, true, i & 4 ? GX_LIN_MIP_LIN : GX_LIN_MIP_NEAR, GX_LINEAR, 3, shift[i / 8], GX_ANISO_1);
    quad_st(cell_x(i), cell_y(i), 76, 50, 500, 0, 0, 76 / size, 50 / size, rgba(255, 255, 255, 255));
  }
  for (int i = 0; i < 2; i++) {
    GXSetViewport((float)(i * 320 + 4), 304, 312, 172, 0, 1);
    perspective(1, 1000);
    load(6, GX_REPEAT, true, GX_LIN_MIP_LIN, GX_LINEAR, 3, 0, i ? GX_ANISO_4 : GX_ANISO_1);
    static const float fx[4] = {-60, 60, 60, -60}, fz[4] = {-90, -90, -6, -6}, s[4] = {0, 12, 12, 0}, t[4] = {0, 0, 8.4f, 8.4f};
    GXBegin(GX_QUADS, GX_VTXFMT0, 4);
    for (int k = 0; k < 4; k++) {
      GXPosition3f32(fx[k], -6, fz[k]);
      GXColor4u8(255, 255, 255, 255);
      GXTexCoord2f32(s[k], t[k]);
    }
    GXEnd();
  }
}

/* Parts of the picture copied into textures, with and without clearing, and
 * drawn again: the kart shadow, the still picture, the photo. */
static _Alignas(32) uint8_t s_copies[6][320 * 240 * 4];
static void scene_copies(void) {
  static const struct { u32 copy, texture; u16 w, h; } kinds[5] = {{GX_TF_RGB565, GX_TF_RGB565, 160, 120},
                                                                  {GX_TF_RGBA8, GX_TF_RGBA8, 160, 120},
                                                                  {GX_TF_I8, GX_TF_I8, 160, 120},
                                                                  {GX_CTF_R4, GX_TF_I4, 160, 120},
                                                                  {GX_TF_RGB565, GX_TF_RGB565, 80, 60}};
  const GXColor ramp[4] = {{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {255, 255, 255, 255}};
  for (int i = 0; i < 5; i++) {
    quad4(0, 0, 160, 120, 500, ramp);
    quad(40, 30, 80, 60, 400, rgba(200, 100 + 20 * i, 50, 255));
    GXSetCopyClear(rgba(0, 60, 0, 0), 0xFFFFFF);
    __wrap_GXSetTexCopySrc(0, 0, 160, 120);
    GXSetTexCopyDst(kinds[i].w, kinds[i].h, kinds[i].copy, kinds[i].w == 80);
    __wrap_GXCopyTex(s_copies[i], i == 4);
    GXPixModeSync();
  }
  __wrap_GXInvalidateTexAll();
  expect(20, 100, 0, 60, 0, 1); /* the last copy cleared: colour and depth */
  vertex_textured();
  for (int i = 0; i < 5; i++) {
    const float x = (float)(170 + i % 2 * 230), y = (float)(4 + i / 2 * 158);
    Tex t;
    __wrap_GXInitTexObj(&t, s_copies[i], kinds[i].w, kinds[i].h, kinds[i].texture, GX_CLAMP, GX_CLAMP, GX_FALSE);
    __wrap_GXInitTexObjLOD(&t, GX_LINEAR, GX_LINEAR, 0, 0, 0, GX_FALSE, GX_FALSE, GX_ANISO_1);
    __wrap_GXLoadTexObj(&t, GX_TEXMAP0);
    quad_st(x, y, 220, 150, 600, 0, 0, 1, 1, rgba(255, 255, 255, 255));
    const int g = 100 + 20 * i;
    if (i == 0 || i == 1 || i == 4) expect(x + 110, y + 75, 200, g, 50, 6);
    if (i == 3) expect(x + 110, y + 75, 204, 204, 204, 2); /* red, 4 bits */
  }
  vertex_colour();
  quad4(4, 130, 156, 340, 999, ramp); /* passes only where the clear left the far depth */
}

/* One and two lights on a bent sheet, spot and distance falling off, the
 * shine of the second channel. */
static void scene_lights(void) {
  float normal[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
  GXClearVtxDesc();
  GXSetVtxDesc(GX_VA_POS, GX_DIRECT);
  GXSetVtxDesc(GX_VA_NRM, GX_DIRECT);
  GXSetVtxDesc(GX_VA_CLR0, GX_DIRECT);
  GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_NRM, GX_NRM_XYZ, GX_F32, 0);
  GXLoadNrmMtxImm(normal, GX_PNMTX0);
  for (int i = 0; i < 8; i++) {
    const float x0 = (float)(i % 4 * 160 + 6), y0 = (float)(i / 4 * 240 + 6);
    GXLightObj a, b;
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    GXInitLightPos(&a, x0 + 40, y0 + 60, -100);
    GXInitLightDir(&a, 0.3f, 0.3f, -0.906f);
    GXInitLightColor(&a, rgba(255, 220, 180, 255));
    GXInitLightAttn(&a, 1, 0, 0, 1, 0, 0);
    if (i & 1) GXInitLightDistAttn(&a, 120, 0.5f, GX_DA_MEDIUM);
    if (i & 2) GXInitLightSpot(&a, 35, GX_SP_COS2);
    GXLoadLightObjImm(&a, GX_LIGHT0);
    GXInitLightPos(&b, x0 + 140, y0 + 220, -60);
    GXInitLightColor(&b, rgba(40, 80, 255, 255));
    GXInitLightAttn(&b, 1, 0, 0, 1, 0, 0);
    GXLoadLightObjImm(&b, GX_LIGHT1);
    __wrap_GXSetChanAmbColor(GX_COLOR0A0, rgba(30, 30, 40, 255));
    __wrap_GXSetChanMatColor(GX_COLOR0A0, rgba(220, 220, 220, 255));
    GXSetChanCtrl(GX_COLOR0, GX_TRUE, GX_SRC_REG, i >= 6 ? GX_SRC_VTX : GX_SRC_REG, i >= 4 ? GX_LIGHT0 | GX_LIGHT1 : GX_LIGHT0,
                  GX_DF_CLAMP, i & 3 ? GX_AF_SPOT : GX_AF_NONE);
    GXSetChanCtrl(GX_ALPHA0, GX_FALSE, GX_SRC_REG, GX_SRC_REG, 0, GX_DF_NONE, GX_AF_NONE);
    if (i == 5) { /* shine: a light's halfway vector to a power, added */
      GXLightObj s;
      memset(&s, 0, sizeof(s));
      GXInitSpecularDir(&s, 0.3f, 0.3f, -0.906f);
      GXInitLightAttn(&s, 0, 0, 1, 8, 0, -7);
      GXInitLightColor(&s, rgba(255, 255, 255, 255));
      GXLoadLightObjImm(&s, GX_LIGHT2);
      GXSetNumChans(2);
      __wrap_GXSetChanAmbColor(GX_COLOR1A1, rgba(0, 0, 0, 0));
      __wrap_GXSetChanMatColor(GX_COLOR1A1, rgba(255, 255, 255, 255));
      GXSetChanCtrl(GX_COLOR1A1, GX_TRUE, GX_SRC_REG, GX_SRC_REG, GX_LIGHT2, GX_DF_NONE, GX_AF_SPEC);
      GXSetNumTevStages(2);
      GXSetTevOrder(GX_TEVSTAGE1, GX_TEXCOORD_NULL, GX_TEXMAP_NULL, GX_COLOR1A1);
      GXSetTevColorIn(GX_TEVSTAGE1, GX_CC_RASC, GX_CC_ZERO, GX_CC_ZERO, GX_CC_CPREV);
      GXSetTevColorOp(GX_TEVSTAGE1, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE, GX_TEVPREV);
      GXSetTevAlphaIn(GX_TEVSTAGE1, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO, GX_CA_APREV);
      GXSetTevAlphaOp(GX_TEVSTAGE1, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE, GX_TEVPREV);
    } else {
      GXSetNumChans(1);
      GXSetNumTevStages(1);
    }
    enum { N = 12 };
    for (int r = 0; r < N; r++) {
      GXBegin(GX_TRIANGLESTRIP, GX_VTXFMT0, (N + 1) * 2);
      for (int c = 0; c <= N; c++) {
        for (int k = 0; k < 2; k++) {
          const float u = (float)c / N, v = (float)(r + k) / N;
          const float nx = (u - 0.5f) * 1.2f, ny = (v - 0.5f) * 1.2f, nz = sqrtf(1 - nx * nx - ny * ny);
          GXPosition3f32(x0 + u * 148, y0 + v * 228, -300);
          GXNormal3f32(nx, ny, nz);
          GXColor4u8((u8)(u * 255), (u8)(v * 255), 128, 255);
        }
      }
      GXEnd();
    }
  }
}

/* Vertices the ways the game sends them: by index from arrays, whole and
 * half words with a shift, a display list, strips and fans, back faces left
 * out, coordinates from normals and positions through matrices. */
static struct { float pos[5][3]; u8 colour[5][4]; s16 st[5][2]; uint8_t room[0x10000]; } s_arrays;
static void put16(u8** p, int v) { *(*p)++ = (u8)(v >> 8), *(*p)++ = (u8)v; }
static void scene_vertices(void) {
  static _Alignas(32) u8 list[64];
  static bool ready;
  if (!ready) { /* (the port's arrays hold big-endian values, like the disc's) */
    static const float at[5][2] = {{0, 0}, {90, 10}, {120, 100}, {50, 130}, {-10, 90}};
    ready = true;
    for (int i = 0; i < 5; i++) {
      const float v[3] = {at[i][0], at[i][1], -400};
      for (int k = 0; k < 3; k++) {
        uint32_t u;
        memcpy(&u, &v[k], 4);
        u = __builtin_bswap32(u);
        memcpy(&s_arrays.pos[i][k], &u, 4);
      }
      const u8 c[4] = {(u8)(50 * i), (u8)(255 - 40 * i), (u8)(i & 1 ? 255 : 80), 255};
      memcpy(s_arrays.colour[i], c, 4);
      s_arrays.st[i][0] = (s16)__builtin_bswap16((u16)(s16)(at[i][0] / 120 * 1024));
      s_arrays.st[i][1] = (s16)__builtin_bswap16((u16)(s16)(at[i][1] / 130 * 1024));
    }
    u8* p = list;
    *p++ = GX_TRIANGLEFAN | GX_VTXFMT1;
    put16(&p, 5);
    for (int i = 0; i < 5; i++) {
      put16(&p, i), *p++ = (u8)i, put16(&p, i);
    }
    memset(p, 0, (size_t)(list + sizeof(list) - p));
    make_textures();
  }
  GXClearVtxDesc();
  GXSetVtxDesc(GX_VA_POS, GX_INDEX16);
  GXSetVtxDesc(GX_VA_CLR0, GX_INDEX8);
  GXSetVtxDesc(GX_VA_TEX0, GX_INDEX16);
  GXSetVtxAttrFmt(GX_VTXFMT1, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
  GXSetVtxAttrFmt(GX_VTXFMT1, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);
  GXSetVtxAttrFmt(GX_VTXFMT1, GX_VA_TEX0, GX_TEX_ST, GX_S16, 10);
  __wrap_GXSetArray(GX_VA_POS, s_arrays.pos, 12);
  __wrap_GXSetArray(GX_VA_CLR0, s_arrays.colour, 4);
  __wrap_GXSetArray(GX_VA_TEX0, s_arrays.st, 4);
  GXSetNumTexGens(1);
  GXSetTexCoordGen2(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY, GX_FALSE, GX_PTIDENTITY);
  for (int i = 0; i < 4; i++) { /* the same list at four places */
    float m[3][4] = {{1, 0, 0, 20.0f + 155 * i}, {0, 1, 0, 10}, {0, 0, 1, 0}};
    const float a = 0.2f * i;
    m[0][0] = cosf(a), m[0][1] = -sinf(a) * 0.6f, m[1][0] = sinf(a) * 0.6f, m[1][1] = cosf(a);
    __wrap_GXLoadPosMtxImm(m, GX_PNMTX0);
    load(6, GX_CLAMP, false, GX_LINEAR, GX_LINEAR, 0, 0, GX_ANISO_1);
    GXSetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLOR0A0);
    GXSetTevOp(GX_TEVSTAGE0, i & 1 ? GX_MODULATE : GX_PASSCLR);
    __wrap_GXCallDisplayList(list, 32);
  }
  ortho();
  /* coordinates in half words with a shift and in bytes, colour in 565 */
  vertex_colour();
  GXSetVtxAttrFmt(GX_VTXFMT2, GX_VA_POS, GX_POS_XYZ, GX_S16, 4);
  GXSetVtxAttrFmt(GX_VTXFMT2, GX_VA_CLR0, GX_CLR_RGB, GX_RGB565, 0);
  GXBegin(GX_TRIANGLESTRIP, GX_VTXFMT2, 10);
  for (int i = 0; i < 10; i++) {
    GXPosition3s16((s16)((20 + i * 30) * 16 + 8), (s16)((i & 1 ? 230 : 160) * 16), -400 * 16);
    GXColor1u16(to565(rgba(i * 25, 255 - i * 25, 128, 255)));
  }
  GXEnd();
  /* faces turned either way with each kind of culling */
  static const u8 cull[4] = {GX_CULL_NONE, GX_CULL_FRONT, GX_CULL_BACK, GX_CULL_ALL};
  for (int i = 0; i < 3; i++) {
    GXSetCullMode(cull[i]);
    const float x = 340.0f + 100 * i;
    GXBegin(GX_TRIANGLES, GX_VTXFMT0, 6);
    static const float tri[6][2] = {{0, 160}, {40, 160}, {20, 230}, {50, 230}, {90, 230}, {70, 160}};
    static const u8 flip[6] = {0, 1, 2, 3, 4, 5};
    for (int k = 0; k < 6; k++) {
      const float* q = tri[flip[k]];
      GXPosition3f32(x + q[0], q[1], -400);
      GXColor4u8(k < 3 ? 255 : 40, 200, k < 3 ? 40 : 255, 255);
    }
    GXEnd();
  }
  GXSetCullMode(GX_CULL_NONE);
  /* texture coordinates from the normal (reflections) and from the position
   * (the shadow on the ground), through a second matrix too */
  GXClearVtxDesc();
  GXSetVtxDesc(GX_VA_POS, GX_DIRECT);
  GXSetVtxDesc(GX_VA_NRM, GX_DIRECT);
  GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_NRM, GX_NRM_XYZ, GX_S8, 6);
  GXSetNumChans(0);
  GXSetNumTexGens(1);
  GXSetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLOR_NULL);
  GXSetTevOp(GX_TEVSTAGE0, GX_REPLACE);
  float env[3][4] = {{0.5f, 0, 0, 0.5f}, {0, -0.5f, 0, 0.5f}, {0, 0, 0, 1}};
  float shadow[3][4] = {{1 / 200.0f, 0, 0, -1.1f}, {0, 1 / 200.0f, 0, -1.3f}, {0, 0.002f, 0, 0.4f}};
  float post[3][4] = {{2, 0, 0, 0}, {0, 2, 0, 0}, {0, 0, 1, 0}};
  GXLoadTexMtxImm(env, GX_TEXMTX0, GX_MTX2x4);
  GXLoadTexMtxImm(shadow, GX_TEXMTX1, GX_MTX3x4);
  GXLoadTexMtxImm(post, GX_PTTEXMTX0, GX_MTX3x4);
  load(6, GX_REPEAT, false, GX_LINEAR, GX_LINEAR, 0, 0, GX_ANISO_1);
  for (int i = 0; i < 3; i++) {
    if (i == 0) GXSetTexCoordGen2(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_NRM, GX_TEXMTX0, GX_FALSE, GX_PTIDENTITY);
    if (i == 1) GXSetTexCoordGen2(GX_TEXCOORD0, GX_TG_MTX3x4, GX_TG_POS, GX_TEXMTX1, GX_FALSE, GX_PTIDENTITY);
    if (i == 2) GXSetTexCoordGen2(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_NRM, GX_TEXMTX0, GX_TRUE, GX_PTTEXMTX0);
    GXBegin(GX_QUADS, GX_VTXFMT0, 4);
    for (int k = 0; k < 4; k++) {
      const bool r = k == 1 || k == 2, d = k >= 2;
      GXPosition3f32(10.0f + 210 * i + (r ? 200 : 0), 250.0f + (d ? 220 : 0), -400);
      GXNormal3s8((s8)(r ? 50 : -50), (s8)(d ? 50 : -50), 30);
    }
    GXEnd();
  }
}

/* The lens flare's way: the depth at four points is read back, and a mark is
 * drawn for each where nothing is in front. */
static const u16 s_peekAt[4][2] = {{80, 120}, {240, 120}, {400, 120}, {560, 120}};
static const float s_peekDepth[4] = {100, 500.5f, 999, 1000};
static u32 s_peeked[4];
static int s_peekFrames, s_peekArrived;
static void scene_flare(void) {
  const GXColor sky[4] = {{40, 90, 200, 255}, {40, 90, 200, 255}, {200, 220, 255, 255}, {200, 220, 255, 255}};
  GXSetZMode(GX_TRUE, GX_LEQUAL, GX_FALSE);
  quad4(0, 0, 640, 480, 1000, sky);
  GXSetZMode(GX_TRUE, GX_LEQUAL, GX_TRUE);
  for (int i = 0; i < 3; i++) {
    quad(s_peekAt[i][0] - 60.0f, 60, 120, 120, s_peekDepth[i], rgba(60, 60 + 60 * i, 60, 255));
  }
  if (s_peekFrames == 0) {
    memset(s_peeked, 0xAA, sizeof(s_peeked));
  }
  s_peekFrames++;
  for (int i = 0; i < 4; i++) {
    GXPeekZ(s_peekAt[i][0], s_peekAt[i][1], &s_peeked[i]);
  }
  if (s_peekArrived == 0 && s_peeked[3] != 0xAAAAAAAA) {
    s_peekArrived = s_peekFrames;
  }
  GXSetZMode(GX_FALSE, GX_ALWAYS, GX_FALSE);
  GXSetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_ONE, GX_LO_CLEAR);
  for (int i = 0; i < 4; i++) {
    if (s_peeked[i] == 0xFFFFFF) {
      for (int k = 1; k < 5; k++) {
        quad(s_peekAt[i][0] - 10.0f * k, 340 - 10.0f * k, 20.0f * k, 20.0f * k, 1, rgba(255, 200, 80, 60));
      }
    }
  }
}

/* Slanted edges: what anti-aliasing and other sizes change. */
static void scene_edges(void) {
  quad(0, 0, 640, 480, 900, rgba(20, 30, 50, 255));
  for (int i = 0; i < 36; i++) {
    const float a = (float)i * 0.17453293f, b = a + 0.0872f;
    GXBegin(GX_TRIANGLES, GX_VTXFMT0, 3);
    GXPosition3f32(320, 240, -500);
    GXColor4u8(255, 255, 255, 255);
    GXPosition3f32(320 + 230 * cosf(a), 240 + 230 * sinf(a), -500);
    GXColor4u8((u8)(i * 7), 255, 40, 255);
    GXPosition3f32(320 + 230 * cosf(b), 240 + 230 * sinf(b), -500);
    GXColor4u8(255, 60, (u8)(i * 7), 255);
    GXEnd();
  }
  vertex_textured();
  GXSetAlphaCompare(GX_GREATER, 128, GX_AOP_AND, GX_ALWAYS, 0);
  load(5, GX_CLAMP, false, GX_LINEAR, GX_LINEAR, 0, 0, GX_ANISO_1);
  quad_st(10, 10, 140, 140, 400, 0, 0, 1, 1, rgba(255, 255, 255, 255));
  quad_st(490, 330, 140, 140, 400, 0, 0, 1, 1, rgba(255, 255, 255, 255));
}

static const struct { const char* name; void (*draw)(void); } s_scenes[] = {
    {"tev", scene_tev},           {"blend", scene_blend},   {"alpha", scene_alpha},   {"depth", scene_depth},
    {"fog", scene_fog},           {"textures", scene_textures}, {"mips", scene_mips},  {"copies", scene_copies},
    {"lights", scene_lights},     {"vertices", scene_vertices}, {"flare", scene_flare},
    {"fogfar", scene_fogfar},     {"edges", scene_edges}, /* edges last, copies and flare in their places: see SCENES - 1 */
};
enum { SCENES = sizeof(s_scenes) / sizeof(s_scenes[0]) };

static void frame(int scene) {
  state();
  s_scenes[scene].draw();
  GXSetCopyClear(rgba(0, 0, 0, 0), 0xFFFFFF);
  GXSetColorUpdate(GX_TRUE);
  GXSetAlphaUpdate(GX_TRUE);
  GXSetZMode(GX_TRUE, GX_LEQUAL, GX_TRUE);
  GXSetDispCopySrc(0, 0, 640, 480);
  GXSetDispCopyDst(640, 480);
  __wrap_GXCopyDisp(s_xfb, GX_TRUE);
  VIWaitForRetrace();
}

static bool depths(const char* name) {
  bool ok = true;
  for (int i = 0; i < 4; i++) { /* 24 bits: 0 near, 0xFFFFFF far */
    const int want = (int)(s_peekDepth[i] / 1000 * 16777215.0 + 0.5), off = (int)s_peeked[i] - want;
    const bool good = off > -4 && off < 4;
    printf("gfxtest: %s: depth at (%u, %u) 0x%06X, expected 0x%06X%s\n", name, s_peekAt[i][0], s_peekAt[i][1],
           (unsigned)s_peeked[i], (unsigned)want, good ? "" : " WRONG");
    ok = ok && good;
  }
  printf("gfxtest: %s: depth arrived in frame %d\n", name, s_peekArrived);
  return ok;
}

/* the scene for some frames, then its picture: the frame buffer's, and on
 * Windows the window's (what was presented) */
static bool take(int scene, const char* dir, const char* name, int (*shot)(const char*), int (*shot_state)(void),
                 bool (*write)(const char*, const uint8_t*, uint32_t, uint32_t), SDL_Window* window) {
  char path[600];
  FILE* expects = s_expect;
  bool ok = true;
  s_picture = name;
  s_expect = NULL;
  for (int i = 0; i < 6; i++) {
    frame(scene);
  }
  if (s_scenes[scene].draw == scene_flare) { /* asked for anew, so that a size's own answer is waited for */
    s_peekFrames = s_peekArrived = 0;
    for (int i = 0; i < 300 && s_peekArrived == 0; i++) {
      frame(scene);
    }
    ok = depths(name);
    for (int i = 0; i < 3; i++) {
      frame(scene);
    }
  }
  s_expect = expects;
  snprintf(path, sizeof(path), "%s/%s.png", dir, name);
  if (!shot(path)) {
    return false;
  }
  frame(scene);
  s_expect = NULL;
  int left = 300;
  while (shot_state() == 0 && left-- > 0) {
    frame(scene);
  }
  s_expect = expects;
  SDL_Delay(150); /* the window's picture: until the last frame is on the screen */
  bool taken = shot_state() == 1; /* (not with MSAA: Aurora cannot read that frame buffer) */
  uint8_t* pixels = NULL;
  uint32_t w = 0, h = 0;
  if (mkgp2pc_window_shot(window, &pixels, &w, &h)) {
    snprintf(path, sizeof(path), "%s/window_%s.png", dir, name);
    taken = write(path, pixels, w, h) || taken;
    free(pixels);
  } else if (!taken) { /* gfxtest.py takes it from the screen and removes the file */
    snprintf(path, sizeof(path), "%s/%s.hold", dir, name);
    FILE* f = fopen(path, "w");
    if (f != NULL) {
      fclose(f);
    }
    s_expect = NULL;
    const Uint64 until = SDL_GetTicks() + 10000;
    while (SDL_GetPathInfo(path, NULL) && SDL_GetTicks() < until) {
      frame(scene);
    }
    s_expect = expects;
    taken = !SDL_GetPathInfo(path, NULL);
  }
  printf("gfxtest: %s %s\n", name, taken ? "drawn" : "NOT WRITTEN");
  return ok && taken;
}

void mkgp2pc_device_lose(void); /* dawn_lose.cpp */
void mkgp2pc_gpu_fill(int n);   /* dawn_memory.cpp */

/* What Windows and its user do to a window while the game runs. Frames go on
 * during each; the pictures after all of them have to be the usual ones. */
static void some_frames(SDL_Window* window, const char* what, bool done) {
  const Uint64 start = SDL_GetTicks();
  for (int i = 0; i < 30; i++) {
    frame(SCENES - 1);
  }
  int x = 0, y = 0, w = 0, h = 0;
  SDL_GetWindowPosition(window, &x, &y);
  SDL_GetWindowSizeInPixels(window, &w, &h);
  const SDL_DisplayID id = SDL_GetDisplayForWindow(window);
  const SDL_DisplayMode* mode = id != 0 ? SDL_GetCurrentDisplayMode(id) : NULL;
  printf("gfxtest: window %s%s: 30 frames in %u ms, %dx%d at %d,%d%s%s, display %dx%d %.0f Hz\n", what, done ? "" : " (not possible here)",
         (unsigned)(SDL_GetTicks() - start), w, h, x, y, SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED ? ", minimized" : "",
         SDL_GetWindowFlags(window) & SDL_WINDOW_OCCLUDED ? ", covered" : "", mode != NULL ? mode->w : 0, mode != NULL ? mode->h : 0,
         mode != NULL ? mode->refresh_rate : 0.0f);
}
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
/* The first mode of another size than the present one; back: the usual one. */
static bool other_mode(bool back) {
  typedef LONG(WINAPI * Change)(DEVMODEA*, DWORD);
  typedef BOOL(WINAPI * Enum)(LPCSTR, DWORD, DEVMODEA*);
  HMODULE user = GetModuleHandleA("user32.dll");
  const Change change = (Change)(void*)GetProcAddress(user, "ChangeDisplaySettingsA");
  const Enum list = (Enum)(void*)GetProcAddress(user, "EnumDisplaySettingsA");
  if (change == NULL || list == NULL) {
    return false;
  }
  if (back) {
    return change(NULL, 0) == DISP_CHANGE_SUCCESSFUL;
  }
  DEVMODEA now = {.dmSize = sizeof(now)}, m = {.dmSize = sizeof(m)};
  list(NULL, ENUM_CURRENT_SETTINGS, &now);
  for (DWORD i = 0; list(NULL, i, &m); i++) {
    if ((m.dmPelsWidth != now.dmPelsWidth || m.dmPelsHeight != now.dmPelsHeight) && m.dmPelsWidth >= 800 &&
        m.dmBitsPerPel == now.dmBitsPerPel && change(&m, CDS_FULLSCREEN) == DISP_CHANGE_SUCCESSFUL) {
      return true;
    }
  }
  return false;
}
/* Windows keeps the thread in a loop of its own while the player holds the
 * window by its title bar or has its system menu open; the game goes on
 * meanwhile (video_aurora.c, modal_start). The loop is started as the
 * keyboard starts it (no mouse needed), ended after 1.5 s by Esc; the frames
 * must not stand in between. Where the system runs no such loop in the
 * program (Wine, whose window manager moves the window), nothing to see. */
typedef struct {
  HWND wnd;
  DWORD game;
  WPARAM cmd;
  LPARAM lp;
  volatile LONG done, frames;
  DWORD flags;
} Held;
#define HELD_FLAGS (GUI_INMOVESIZE | GUI_INMENUMODE | GUI_SYSTEMMENUMODE | GUI_POPUPMENUMODE)
static DWORD held_flags(DWORD game) {
  GUITHREADINFO g;
  memset(&g, 0, sizeof(g));
  g.cbSize = sizeof(g);
  return GetGUIThreadInfo(game, &g) ? g.flags & HELD_FLAGS : 0;
}
static DWORD WINAPI held_helper(LPVOID arg) {
  Held* h = (Held*)arg;
  if (h->cmd != 0) {
    PostMessageA(h->wnd, WM_SYSCOMMAND, h->cmd, h->lp);
  } else { /* the button goes down on the title bar and stays down, the mouse moving a little */
    RECT r;
    POINT p = {0, 0};
    GetWindowRect(h->wnd, &r);
    ClientToScreen(h->wnd, &p);
    SetForegroundWindow(h->wnd);
    SetCursorPos((r.left + r.right) / 2, (r.top + p.y) / 2);
    Sleep(100);
    INPUT in;
    memset(&in, 0, sizeof(in));
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    SendInput(1, &in, sizeof(in));
  }
  for (int i = 0; i < 15; i++) { /* what the loop was, once it runs */
    Sleep(100);
    if (h->cmd == 0) {
      INPUT in;
      memset(&in, 0, sizeof(in));
      in.type = INPUT_MOUSE;
      in.mi.dx = (i & 1) != 0 ? 2 : -2;
      in.mi.dwFlags = MOUSEEVENTF_MOVE;
      SendInput(1, &in, sizeof(in));
    }
    h->flags |= held_flags(h->game);
  }
  if (h->cmd == 0) {
    INPUT in;
    memset(&in, 0, sizeof(in));
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = MOUSEEVENTF_LEFTUP;
    SendInput(1, &in, sizeof(in));
  }
  /* Esc ends it; the ways the loop may not listen to that follow */
  for (int i = 0; i < 100; i++) {
    const LONG before = InterlockedCompareExchange(&h->frames, 0, 0);
    if (i % 4 == 0) {
      PostMessageA(h->wnd, WM_KEYDOWN, VK_ESCAPE, 0x00010001);
      PostMessageA(h->wnd, WM_KEYUP, VK_ESCAPE, (LPARAM)0xC0010001u);
    } else if (i % 4 == 1) {
      PostMessageA(h->wnd, WM_CANCELMODE, 0, 0);
    } else if (i % 4 == 2) {
      INPUT in[2];
      memset(in, 0, sizeof(in));
      in[0].type = in[1].type = INPUT_KEYBOARD;
      in[0].ki.wVk = in[1].ki.wVk = VK_ESCAPE;
      in[1].ki.dwFlags = KEYEVENTF_KEYUP;
      SendInput(2, in, sizeof(INPUT));
    } else {
      PostMessageA(h->wnd, WM_LBUTTONUP, 0, 0);
    }
    Sleep(150);
    if (held_flags(h->game) == 0 && InterlockedCompareExchange(&h->frames, 0, 0) > before + 1) {
      break; /* over, and the frames go on */
    }
  }
  InterlockedExchange(&h->done, 1);
  return 0;
}
static bool held(SDL_Window* window, const char* what, WPARAM cmd, LPARAM lp) {
  Held h;
  memset(&h, 0, sizeof(h));
  h.wnd = (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
  h.game = GetCurrentThreadId();
  h.cmd = cmd;
  h.lp = lp;
  HANDLE th = h.wnd != NULL ? CreateThread(NULL, 0, &held_helper, &h, 0, NULL) : NULL;
  if (th == NULL) {
    printf("gfxtest: window held (%s): not possible here\n", what);
    return true;
  }
  const Uint64 start = SDL_GetTicks();
  Uint64 last = start, gap = 0;
  unsigned frames = 0;
  while (InterlockedCompareExchange(&h.done, 0, 0) == 0 && SDL_GetTicks() - start < 20000) {
    frame(SCENES - 1);
    const Uint64 now = SDL_GetTicks();
    gap = now - last > gap ? now - last : gap;
    last = now;
    frames++;
    InterlockedIncrement(&h.frames);
  }
  WaitForSingleObject(th, 10000);
  CloseHandle(th);
  for (int i = 0; i < 5; i++) {
    frame(SCENES - 1); /* the rest of the loop's end */
  }
  const bool loop = h.flags != 0, ok = !loop || gap < 700;
  printf("gfxtest: window held (%s): %s, %u frames in %u ms, the longest %u ms%s\n", what,
         loop ? "Windows' loop ran" : "no loop of Windows' here", frames, (unsigned)(SDL_GetTicks() - start),
         (unsigned)gap, ok ? "" : ": the game stood WRONG");
  return ok;
}
#endif
static bool window_changes(SDL_Window* window) {
  bool ok = true;
  int x = 0, y = 0;
  SDL_GetWindowPosition(window, &x, &y);
  some_frames(window, "as it was", true);
  bool done = SDL_MinimizeWindow(window) && SDL_SyncWindow(window);
  some_frames(window, "minimized", done);
  done = SDL_RestoreWindow(window) && SDL_SyncWindow(window);
  some_frames(window, "restored", done);
  done = SDL_HideWindow(window) && SDL_SyncWindow(window);
  /* (frames of a hidden window wait for it: aurora_update) */
  done = SDL_ShowWindow(window) && SDL_SyncWindow(window) && done;
  some_frames(window, "hidden and shown", done);
  done = SDL_SetWindowPosition(window, -500, -300) && SDL_SyncWindow(window);
  some_frames(window, "half off the screen", done);
#ifdef _WIN32
  done = other_mode(false);
  some_frames(window, "on a display of another size", done);
  done = other_mode(true);
  some_frames(window, "on the first display again", done);
#endif
  done = SDL_SetWindowPosition(window, x, y) && SDL_SyncWindow(window);
  some_frames(window, "back in place", done);
#ifdef _WIN32
  ok = held(window, "by the mouse on its title bar", 0, 0) && ok;
  ok = held(window, "moved by the keyboard", SC_MOVE, 0) && ok;
  ok = held(window, "its menu", SC_MOUSEMENU, 0) && ok;
#endif
  return ok;
}

/* MKGP2PC_GFXTEST_PACE=<frames>: a light scene at the game's own speed. Its
 * frames have to come 59.94 times a second by the system's clock, and the
 * console's clock (OSGetTime) has to go with it. */
int64_t OSGetTime(void);
static int by_size(const void* a, const void* b) {
  const double x = *(const double*)a, y = *(const double*)b;
  return x < y ? -1 : x > y;
}
double mkgp2pc_thread_cpu_ms(void); /* video_aurora.c */
/* The cpu column of the spike log: what it counts while this thread works
 * for 200 ms and while it sleeps as long. */
static bool pace_cpu(void) {
  const double a = mkgp2pc_thread_cpu_ms();
  for (const Uint64 start = SDL_GetTicksNS(); SDL_GetTicksNS() - start < 200000000;) {
  }
  const double b = mkgp2pc_thread_cpu_ms();
  SDL_Delay(200);
  const double c = mkgp2pc_thread_cpu_ms();
  const bool ok = a >= 0 && b - a > 60 && b - a < 220 && c - b < 40;
  printf("gfxtest: pace: cpu of 200 ms of work %.1f ms, of 200 ms asleep %.1f ms%s\n", b - a, c - b, ok ? "" : " WRONG");
  return ok;
}
static bool pace(int frames) {
  const double period = 1001.0 / 60.0;
  double* ms = malloc((size_t)frames * sizeof(double));
  for (int i = 0; i < 90; i++) { /* until the first pictures' pipelines are made */
    frame(SCENES - 1);
  }
  const int64_t console = OSGetTime();
  const Uint64 start = SDL_GetTicksNS();
  Uint64 last = start;
  for (int i = 0; i < frames; i++) {
    frame(SCENES - 1);
    const Uint64 now = SDL_GetTicksNS();
    ms[i] = (double)(now - last) / 1e6;
    last = now;
  }
  const double ticks = (double)(OSGetTime() - console) / 40500.0, whole = (double)(last - start) / 1e6;
  int off = 0;
  for (int i = 0; i < frames; i++) {
    off += ms[i] > period + 2 || ms[i] < period - 2;
  }
  qsort(ms, (size_t)frames, sizeof(double), by_size);
  /* how fine the clocks are, and how late the shortest sleep comes back */
  int64_t step = 0;
  for (int64_t a = OSGetTime(), b; step == 0;) {
    b = OSGetTime();
    step = b - a;
  }
  double nap = 0;
  for (int i = 0; i < 50; i++) {
    const Uint64 a = SDL_GetTicksNS();
    SDL_DelayNS(1000000);
    nap += (double)(SDL_GetTicksNS() - a) / 1e6 / 50;
  }
  const double rate = frames * 1000.0 / whole;
  /* (a machine shared with others may stop the program for a moment: the
   * rate has to hold, single frames may come late) */
  const bool behind = getenv("MKGP2PC_GFXTEST_BEHIND") != NULL; /* the shader list is being made meanwhile */
  const bool ok = behind ? rate > 59.94 * 0.9 && ms[frames - 1] < 250 : rate > 59.94 * 0.995 && rate < 59.94 * 1.005 && ticks > whole * 0.999 && ticks < whole * 1.001 && off * 10 < frames &&
                  step < 40500 / 10 && nap < 5;
  printf("gfxtest: pace: %d frames, %.3f a second, half of them within %.2f to %.2f ms, longest %.1f, %d more than 2 ms off; "
         "console clock %+.4f %%, its step %.2f us; a sleep of 1 ms takes %.2f ms%s\n",
         frames, rate, ms[frames / 4], ms[frames * 3 / 4], ms[frames - 1], off, (ticks / whole - 1) * 100, (double)step / 40.5, nap,
         ok ? "" : " WRONG");
  free(ms);
  return ok;
}

int mkgp2pc_gfxtest(const char* dir, SDL_Window* window, int (*shot)(const char*), int (*shot_state)(void),
                    bool (*write)(const char*, const uint8_t*, uint32_t, uint32_t)) {
  char path[600];
  bool ok = true;
  SDL_CreateDirectory(dir);
  snprintf(path, sizeof(path), "%s/expect.txt", dir);
  s_expect = fopen(path, "w");
  make_textures();
  static _Alignas(32) uint8_t fifo[0x40000];
  GXInit(fifo, sizeof(fifo)); /* the game's HSD_InitComponent */
  VIWaitForRetrace();
  VIWaitForRetrace();
  VIWaitForRetrace(); /* the listed pipelines are made here (video_aurora.c, shader_wait) */
  printf("gfxtest: %u pipelines made from the list\n", (unsigned)aurora_get_stats()->createdPipelines);
  Mkgp2pcUsage u;
  mkgp2pc_usage(&u);
  printf("gfxtest: address space %llu MB taken, private %llu MB\n", u.spaceUsed >> 20, u.privateBytes >> 20);
  const char* only = getenv("MKGP2PC_GFXTEST_ONLY");
  for (int i = 0; i < SCENES; i++) {
    if (only == NULL || strstr(only, s_scenes[i].name) != NULL) {
      ok = take(i, dir, s_scenes[i].name, shot, shot_state, write, window) && ok;
    }
  }
  const char* paced = getenv("MKGP2PC_GFXTEST_PACE");
  if (paced != NULL) {
    ok = pace(atoi(paced)) && ok;
    ok = pace_cpu() && ok;
  }
  /* MKGP2PC_GFXTEST_SIZES=800x600,...: the window changes its size and the
   * same scenes go on */
  const char* sizes = getenv("MKGP2PC_GFXTEST_SIZES");
  while (sizes != NULL && *sizes != 0) {
    int w = 0, h = 0, used = 0;
    if (sscanf(sizes, "%dx%d%n", &w, &h, &used) != 2) {
      break;
    }
    sizes += used + (sizes[used] == ',');
    SDL_SetWindowSize(window, w, h);
    for (int i = 0; i < 20; i++) {
      frame(SCENES - 1);
    }
    AuroraWindowSize now = aurora_get_window_size();
    printf("gfxtest: window asked for %dx%d, is %ux%u, frame buffer %ux%u\n", w, h, now.native_fb_width, now.native_fb_height,
           now.fb_width, now.fb_height);
    static const int again[3] = {SCENES - 1, 7, 10}; /* edges, copies, flare */
    for (int i = 0; i < 3; i++) {
      char* name = malloc(64); /* (kept: s_picture) */
      snprintf(name, 64, "%s_%dx%d", s_scenes[again[i]].name, w, h);
      ok = take(again[i], dir, name, shot, shot_state, write, window) && ok;
    }
  }
  if (getenv("MKGP2PC_GFXTEST_WINDOW") != NULL) {
    ok = window_changes(window) && ok;
    static const int again[3] = {SCENES - 1, 7, 10}; /* edges, copies, flare: as if nothing had been */
    for (int i = 0; i < 3; i++) {
      char* name = malloc(64); /* (kept: s_picture) */
      snprintf(name, 64, "%s_640x480", s_scenes[again[i]].name);
      ok = take(again[i], dir, name, shot, shot_state, write, window) && ok;
    }
  }
  if (getenv("MKGP2PC_GFXTEST_GPU_FULL") != NULL) { /* no memory left on the card: the same */
    for (int i = 1; i <= 1000; i++) {
      frame(SCENES - 1);
      mkgp2pc_gpu_fill(i);
    }
    printf("gfxtest: 250 GB of textures and still running WRONG\n");
    ok = false;
  }
  if (getenv("MKGP2PC_GFXTEST_LOSE") != NULL) { /* the device goes: the program has to end and say why */
    for (int i = 0; i < 30; i++) {
      frame(SCENES - 1);
    }
    mkgp2pc_device_lose();
    const Uint64 until = SDL_GetTicks() + 20000;
    while (SDL_GetTicks() < until) {
      frame(SCENES - 1);
      SDL_Delay(5);
    }
    printf("gfxtest: 20 s without a device and still running WRONG\n");
    ok = false;
  }
  if (s_expect != NULL) {
    fclose(s_expect);
  }
  printf("gfxtest: %s\n", ok ? "done" : "FAILED");
  return ok ? 0 : 1;
}
