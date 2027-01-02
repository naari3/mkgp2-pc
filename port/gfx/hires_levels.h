// The smaller levels of high-resolution pictures (docs/port/texture_check.md
// "High-resolution pictures"). Included by changed copies of Aurora's files
// (port/gfx/CMakeLists.txt).
//
// A picture r times the original's size has the original's own size at level
// log2(r). About one in three of the game's textures with mip levels has
// smaller levels that are not just the first one reduced (a pattern that fades
// out with the distance, a road that gets lighter). The makers of
// high-resolution pictures only enlarge the first, so the game's own levels
// are put back here: always, since how far a level is from a reduced one is
// no measure of whether it shows (the road of Pac-Man's courses, a third
// lighter at level 1, passed Aurora's test for painted levels as not painted).
#pragma once
#include <algorithm>
#include <bit>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <utility>
#include <xxhash.h>

// On a loading thread: levels down to 1x1, each the average of four, for a
// picture that already has levels smaller than the original's first.
inline aurora::gfx::ConvertedTexture mkgp2pc_every_level(aurora::gfx::ConvertedTexture t, uint32_t originalWidth) {
  const uint32_t all = std::bit_width(std::max(t.width, t.height));
  if (t.format != wgpu::TextureFormat::RGBA8Unorm || t.mips >= all || t.width >> (t.mips - 1) >= originalWidth) return t;
  size_t at = t.data.size();
  uint32_t w = std::max(t.width >> (t.mips - 1), 1u), h = std::max(t.height >> (t.mips - 1), 1u);
  at -= static_cast<size_t>(w) * h * 4;
  for (; t.mips < all; t.mips++) {
    const uint32_t nw = std::max(w / 2, 1u), nh = std::max(h / 2, 1u);
    const size_t to = t.data.size();
    t.data.append_zeroes(static_cast<size_t>(nw) * nh * 4);
    const uint8_t* from = t.data.data() + at;
    uint8_t* out = t.data.data() + to;
    for (uint32_t y = 0; y < nh; y++) {
      const uint32_t y0 = std::min(y * 2, h - 1), y1 = std::min(y0 + 1, h - 1);
      for (uint32_t x = 0; x < nw; x++) {
        const uint32_t x0 = std::min(x * 2, w - 1), x1 = std::min(x0 + 1, w - 1);
        for (uint32_t c = 0; c < 4; c++) {
          *out++ = static_cast<uint8_t>((from[(y0 * w + x0) * 4 + c] + from[(y0 * w + x1) * 4 + c] +
                                         from[(y1 * w + x0) * 4 + c] + from[(y1 * w + x1) * 4 + c] + 2) / 4);
        }
      }
    }
    at = to;
    w = nw;
    h = nh;
  }
  return t;
}

// When a picture is first used for an original with levels: the original's
// smaller levels take the place of the picture's. Five of the game's textures
// have the same first level, so the same picture, and other smaller ones (the
// puddles of the jungle courses, in each file fading otherwise); the
// picture then gets those of the one drawn last.
inline void mkgp2pc_take_levels(const GXTexObj_& original, const aurora::gfx::TextureHandle& picture, size_t bytes) {
  struct Taken {
    std::weak_ptr<aurora::gfx::TextureRef> picture;
    uint64_t levels = 0;
  };
  static std::unordered_map<const void*, Taken> looked;
  const uint32_t w = original.width(), h = original.height(), levels = original.mip_count();
  if (!picture || !picture->isReplacement || levels < 2 || picture->format != wgpu::TextureFormat::RGBA8Unorm) return;
  const size_t first = GXGetTexBufferSize(w, h, original.format(), GX_FALSE, 0);
  const uint64_t hash = first < bytes ? XXH3_64bits(static_cast<const uint8_t*>(original.data) + first, bytes - first) : 0;
  auto& seen = looked[picture.get()];
  if (seen.levels == hash && seen.picture.lock() == picture) return;
  seen = {picture, hash};
  const uint32_t larger = std::bit_width(picture->size.width / w) - 1;
  if (picture->size.width <= w || picture->size.width != w << larger || picture->size.height != h << larger) return;
  const auto own = aurora::gfx::convert_texture(original.format(), w, h, levels, {static_cast<const uint8_t*>(original.data), bytes});
  if (own.format != wgpu::TextureFormat::RGBA8Unorm) return;
  picture->hasArbitraryMips = own.hasArbitraryMips;
  const uint8_t* from = own.data.data();
  for (uint32_t k = 0; k < levels; k++) {
    const uint32_t lw = std::max(w >> k, 1u), lh = std::max(h >> k, 1u);
    if (k != 0 && k + larger < picture->mipCount) {
      aurora::gfx::queue_texture_upload_data(from, lw * 4, lh, {.texture = picture->texture, .mipLevel = k + larger},
                                             {.width = lw, .height = lh, .depthOrArrayLayers = 1});
    }
    from += static_cast<size_t>(lw) * lh * 4;
  }
}
