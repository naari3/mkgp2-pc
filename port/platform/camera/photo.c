/*
 * The player's photo in the game's own memory.
 *
 * DrawNamCamImage (src/game/DrawNamCamImage.cpp) draws the framed part of
 * the camera picture and copies it out of the frame buffer into the photo,
 * 128x128 RGB565. On the console that copy lies in main memory, and in a
 * linked game the program sends those bytes to the other cabinets
 * (PCBComm_ResendDisplayContext). On a PC the copy stays a texture on the
 * graphics card: this cabinet shows it, the memory keeps what it held (one
 * byte repeated, clGameOver.cpp), and the others got that. So the same
 * picture is worked out here as well: the crop and the scaling of the quad,
 * with the two-way linear filter the texture is drawn with.
 */
#include <math.h>
#include <stdint.h>

/* one texel of a GX_TF_RGBA8 texture: blocks of 4x4 texels, first the
 * block's alpha and red, then its green and blue */
static void texel(const uint8_t* tex, int w, int h, int x, int y, float out[3]) {
  x = x < 0 ? 0 : x >= w ? w - 1 : x;
  y = y < 0 ? 0 : y >= h ? h - 1 : y;
  const uint8_t* p = tex + ((y / 4) * ((w + 3) / 4) + x / 4) * 64 + ((y & 3) * 4 + (x & 3)) * 2;
  out[0] = p[1];
  out[1] = p[32];
  out[2] = p[33];
}

void mkgp2pc_namcam_photo(void* dst, const void* src, int w, int h, int left, int top, int right, int bottom, int outW,
                          int outH) {
  uint8_t* out = dst;
  /* the quad's texture coordinates, as DrawNamCamImage computes them */
  const float s0 = (float)left / (float)(w - 1), s1 = (float)right / (float)(w - 1);
  const float t0 = (float)top / (float)(h - 1), t1 = (float)bottom / (float)(h - 1);
  for (int y = 0; y < outH; y++) {
    const float v = (t0 + (t1 - t0) * ((float)y + 0.5f) / (float)outH) * (float)h - 0.5f;
    const float fy = floorf(v);
    for (int x = 0; x < outW; x++) {
      const float u = (s0 + (s1 - s0) * ((float)x + 0.5f) / (float)outW) * (float)w - 0.5f;
      const float fx = floorf(u);
      float c[4][3];
      for (int k = 0; k < 4; k++) {
        texel(src, w, h, (int)fx + (k & 1), (int)fy + (k >> 1), c[k]);
      }
      int rgb[3];
      for (int i = 0; i < 3; i++) {
        const float upper = c[0][i] + (c[1][i] - c[0][i]) * (u - fx);
        const float lower = c[2][i] + (c[3][i] - c[2][i]) * (u - fx);
        rgb[i] = (int)(upper + (lower - upper) * (v - fy) + 0.5f);
      }
      /* GX_TF_RGB565: blocks of 4x4 texels, big-endian; the copy drops the low bits */
      const unsigned pixel = (unsigned)(rgb[0] >> 3) << 11 | (unsigned)(rgb[1] >> 2) << 5 | (unsigned)(rgb[2] >> 3);
      uint8_t* p = out + ((y / 4) * ((outW + 3) / 4) + x / 4) * 32 + ((y & 3) * 4 + (x & 3)) * 2;
      p[0] = (uint8_t)(pixel >> 8);
      p[1] = (uint8_t)pixel;
    }
  }
}
