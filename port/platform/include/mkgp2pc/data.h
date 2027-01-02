/* Byte-order conversion of disc data, done once when a file has been loaded. */
#ifndef MKGP2PC_DATA_H
#define MKGP2PC_DATA_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Called by the game right after it has a whole file in memory (inflated if
 * it was compressed) and before it looks inside. Converts the big-endian
 * fields the game reads through structs to host order, in place. Pixel and
 * vertex payloads that go to GX stay as they are: GX takes console formats.
 * kind: PORT_DATA_* of port/compat/include/game/types/port_hooks.h, by which
 * the game's load sites (port/patches) say what they read. */
void mkgp2pc_data_loaded(int kind, void* data, uint32_t size);

/* Textures of the HSD archives converted since the graphics layer last
 * looked (the TObjs' images with their palettes, the texture animations',
 * the images of TPL files),
 * for making them in Aurora while a scene loads instead of at their first
 * draw (port/gfx/gx_shim.cpp, "Textures made while loading"). Pointers are
 * where the data will be once the game has relocated the archive. */
typedef struct {
  const void* data;
  const void* lut; /* palette formats: the palette, else NULL */
  float minLod, maxLod;
  uint32_t format, lutFormat;
  uint16_t width, height, entries;
  uint8_t mipmap;
} Mkgp2pcTexRecord;
/* Set by the graphics layer when it wants them (the build without graphics
 * records nothing). */
extern int mkgp2pc_tex_records_on;
/* Adds one (the conversions of port/platform/data). */
void mkgp2pc_tex_note(const Mkgp2pcTexRecord* r, const void* base, uint32_t size);
/* Up to `max` records, oldest first; they leave the list. */
uint32_t mkgp2pc_tex_records_take(Mkgp2pcTexRecord* out, uint32_t max);
uint32_t mkgp2pc_tex_records_waiting(void);
void mkgp2pc_tex_records_clear(void);

static inline uint16_t mkgp2pc_be16(const void* p) {
  const uint8_t* b = (const uint8_t*)p;
  return (uint16_t)(b[0] << 8 | b[1]);
}
static inline uint32_t mkgp2pc_be32(const void* p) {
  const uint8_t* b = (const uint8_t*)p;
  return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
}

#ifdef __cplusplus
}
#endif

#endif
