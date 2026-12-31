/* GX functions whose result the game uses for something other than drawing,
 * for the build without rendering. Everything else in GX is a generated stub
 * there; with Aurora linked, Aurora provides these. */
#include <stdint.h>

/* Bytes a texture of the given size and format takes: the image is stored
 * in tiles of 8x8, 8x4 or 4x4 texels, 32 bytes each (64 for the 32-bit
 * formats), and each mipmap level is rounded up to whole tiles. */
uint32_t GXGetTexBufferSize(uint16_t width, uint16_t height, uint32_t format,
                            uint8_t mipmap, uint8_t max_lod) {
  uint32_t shift_x, shift_y, tile_bytes = 32, size = 0, w = width, h = height;
  int level, levels = mipmap ? max_lod : 1;

  switch (format) {
  case 0x0: case 0x8: case 0xE: case 0x20: case 0x30: /* I4, C4, CMPR */
    shift_x = 3, shift_y = 3;
    break;
  case 0x1: case 0x2: case 0x9: case 0x11: case 0x27: case 0x28: case 0x29: case 0x2A:
  case 0x39: case 0x3A:                               /* I8, IA4, C8, Z8 */
    shift_x = 3, shift_y = 2;
    break;
  case 0x6: case 0x16:                                /* RGBA8, Z24X8 */
    shift_x = 2, shift_y = 2, tile_bytes = 64;
    break;
  default:                                            /* IA8, RGB565, RGB5A3, C14X2, Z16 */
    shift_x = 2, shift_y = 2;
    break;
  }
  for (level = 0; level < levels; level++) {
    uint32_t tiles_x = (w + (1u << shift_x) - 1) >> shift_x;
    uint32_t tiles_y = (h + (1u << shift_y) - 1) >> shift_y;
    size += tiles_x * tiles_y * tile_bytes;
    if (w == 1 && h == 1) break;
    w = w > 1 ? w >> 1 : 1;
    h = h > 1 ? h >> 1 : 1;
  }
  return size;
}

/* The projection and the viewport, for what the game places on the screen
 * itself (clCamera::ProjectPoint: name plates, markers, faces). As in the
 * SDK's GXTransform.c, whose GXProject has no fused multiply-add. */
static float s_proj[7], s_view[6];

void GXSetProjection(const float m[4][4], uint32_t type) {
  int side = type ? 3 : 2; /* orthographic: the offsets stand in the last column */
  s_proj[0] = type ? 1.0f : 0.0f;
  s_proj[1] = m[0][0], s_proj[2] = m[0][side];
  s_proj[3] = m[1][1], s_proj[4] = m[1][side];
  s_proj[5] = m[2][2], s_proj[6] = m[2][3];
}

void GXSetProjectionv(const float* p) {
  for (int i = 1; i < 7; i++) s_proj[i] = p[i];
  s_proj[0] = p[0] == 0.0f ? 0.0f : 1.0f;
}

void GXGetProjectionv(float* p) {
  for (int i = 0; i < 7; i++) p[i] = s_proj[i];
}

void GXSetViewportJitter(float left, float top, float wd, float ht, float nearz, float farz, uint32_t field) {
  s_view[0] = left, s_view[1] = field ? top : top - 0.5f;
  s_view[2] = wd, s_view[3] = ht, s_view[4] = nearz, s_view[5] = farz;
}

void GXSetViewport(float left, float top, float wd, float ht, float nearz, float farz) {
  GXSetViewportJitter(left, top, wd, ht, nearz, farz, 1);
}

void GXGetViewportv(float* v) {
  for (int i = 0; i < 6; i++) v[i] = s_view[i];
}

void GXProject(float x, float y, float z, const float m[3][4], const float* pm, const float* vp, float* sx, float* sy,
               float* sz) {
  float ex = m[0][3] + (m[0][2] * z + (m[0][0] * x + m[0][1] * y));
  float ey = m[1][3] + (m[1][2] * z + (m[1][0] * x + m[1][1] * y));
  float ez = m[2][3] + (m[2][2] * z + (m[2][0] * x + m[2][1] * y));
  float xc, yc, zc = pm[6] + ez * pm[5], wc = 1.0f;
  if (pm[0] == 0.0f) {
    xc = ex * pm[1] + ez * pm[2];
    yc = ey * pm[3] + ez * pm[4];
    wc = 1.0f / -ez;
  } else {
    xc = pm[2] + ex * pm[1];
    yc = pm[4] + ey * pm[3];
  }
  *sx = vp[2] / 2.0f + (vp[0] + wc * (xc * vp[2] / 2.0f));
  *sy = vp[3] / 2.0f + (vp[1] + wc * (-yc * vp[3] / 2.0f));
  *sz = vp[5] + wc * (zc * (vp[5] - vp[4]));
}
