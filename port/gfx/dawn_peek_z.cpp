/*
 * The depth of single points of the picture, for GXPeekZ (gx_shim.cpp).
 *
 * The console's program reads the frame buffer's depth directly. On a PC
 * the picture is drawn later, by the graphics card, so the points of a
 * frame are copied into a small buffer after the frame's last draw and
 * arrive a few frames later.
 *
 * Aurora has a function for this (AuroraReadbackCapturePeeks), but not with
 * MSAA, which the launcher offers. Its other public interface is used here
 * instead (aurora/gfx.hpp): a depth snapshot, which Aurora also makes from
 * a multisampled frame buffer (sample 0), and an own task on the frame's
 * command encoder that copies the wanted texels.
 *
 * Compiled by CMake on both systems, like dawn_mingw.cpp: it needs Dawn's
 * headers (link_census.py leaves dawn_*.cpp out of the glue it compiles).
 */
#include <aurora/gfx.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>

namespace {
constexpr uint32_t MaxPoints = 8;
constexpr uint32_t RowBytes = 256; /* WebGPU: a multiple of 256 per copied row */
constexpr uint32_t Slots = 6;      /* captures on their way at the same time */

struct Slot {
  std::atomic<bool> busy{false};
  wgpu::Buffer buffer;
  wgpu::Texture depth;
  uint32_t count = 0;
  uint32_t x[MaxPoints] = {}, y[MaxPoints] = {};
  uint64_t frame = 0;
};
Slot s_slots[Slots];
aurora::gfx::EncoderTaskId s_task = aurora::gfx::InvalidEncoderTask;

std::mutex s_mutex; /* the newest result, written by whichever thread Dawn calls back on */
uint64_t s_resultFrame;
uint32_t s_resultCount;
uint32_t s_result[MaxPoints];

/* the console's 24-bit value: 0 near, 0xFFFFFF far */
uint32_t z24(float depth) {
  if (aurora::gfx::uses_reversed_z()) {
    depth = 1.0f - depth;
  }
  depth = std::clamp(depth, 0.0f, 1.0f);
  return std::min(static_cast<uint32_t>(static_cast<double>(depth) * 16777215.0 + 0.5), 0xFFFFFFu);
}

void encode(const aurora::gfx::EncoderTaskContext& ctx, const wgpu::CommandEncoder& cmd, const void* payload, size_t,
            void*) {
  uint32_t index;
  std::memcpy(&index, payload, sizeof(index));
  Slot& slot = s_slots[index];
  if (!slot.buffer) {
    const wgpu::BufferDescriptor desc{
        .label = "GXPeekZ",
        .usage = wgpu::BufferUsage::CopyDst | wgpu::BufferUsage::MapRead,
        .size = MaxPoints * RowBytes,
    };
    slot.buffer = ctx.device.CreateBuffer(&desc);
  }
  for (uint32_t i = 0; i < slot.count; i++) {
    const wgpu::TexelCopyTextureInfo source{
        .texture = slot.depth,
        .origin = {slot.x[i], slot.y[i], 0},
    };
    const wgpu::TexelCopyBufferInfo destination{
        .layout = {.offset = i * RowBytes, .bytesPerRow = RowBytes, .rowsPerImage = 1},
        .buffer = slot.buffer,
    };
    const wgpu::Extent3D size{1, 1, 1};
    cmd.CopyTextureToBuffer(&source, &destination, &size);
  }
}

void submitted(const aurora::gfx::EncoderTaskCompletionContext&, const void* payload, size_t, void*) {
  uint32_t index;
  std::memcpy(&index, payload, sizeof(index));
  Slot& slot = s_slots[index];
  slot.depth = {};
  slot.buffer.MapAsync(wgpu::MapMode::Read, 0, MaxPoints * RowBytes, wgpu::CallbackMode::AllowSpontaneous,
                       [index](wgpu::MapAsyncStatus status, wgpu::StringView) {
                         Slot& done = s_slots[index];
                         if (status == wgpu::MapAsyncStatus::Success) {
                           const auto* data =
                               static_cast<const uint8_t*>(done.buffer.GetConstMappedRange(0, MaxPoints * RowBytes));
                           if (data != nullptr) {
                             std::lock_guard lock{s_mutex};
                             if (done.frame > s_resultFrame) {
                               s_resultFrame = done.frame;
                               s_resultCount = done.count;
                               for (uint32_t i = 0; i < done.count; i++) {
                                 float depth;
                                 std::memcpy(&depth, data + i * RowBytes, sizeof(depth));
                                 s_result[i] = z24(depth);
                               }
                             }
                           }
                           done.buffer.Unmap();
                         }
                         done.busy.store(false, std::memory_order_release);
                       });
}
} // namespace

/* Asks for the depth of `count` points (x and y in 0..1 from the top left)
 * of the picture as drawn so far. `frame` counts up from 1 and comes back
 * with the result. False: not possible here or now. */
extern "C" bool mkgp2pc_peek_z_capture(const float (*points)[2], uint32_t count, uint64_t frame) {
  if (count == 0 || aurora::gfx::is_offscreen()) {
    return false;
  }
  if (s_task == aurora::gfx::InvalidEncoderTask) {
    s_task = aurora::gfx::register_encoder_task_type({.label = "GXPeekZ", .callback = encode, .afterSubmit = submitted});
    if (s_task == aurora::gfx::InvalidEncoderTask) {
      return false;
    }
  }
  const auto free = std::find_if(std::begin(s_slots), std::end(s_slots),
                                 [](const Slot& s) { return !s.busy.load(std::memory_order_acquire); });
  if (free == std::end(s_slots)) {
    return false;
  }
  aurora::gfx::ResolvedTargets targets;
  if (!aurora::gfx::resolve_pass({.color = false, .depth = true}, targets) || !targets.depthTexture) {
    return false;
  }
  free->count = std::min(count, MaxPoints);
  for (uint32_t i = 0; i < free->count; i++) {
    free->x[i] = std::min(static_cast<uint32_t>(std::max(points[i][0], 0.0f) * targets.width), targets.width - 1);
    free->y[i] = std::min(static_cast<uint32_t>(std::max(points[i][1], 0.0f) * targets.height), targets.height - 1);
  }
  free->depth = targets.depthTexture;
  free->frame = frame;
  free->busy.store(true, std::memory_order_release);
  const uint32_t index = static_cast<uint32_t>(free - std::begin(s_slots));
  if (!aurora::gfx::push_encoder_task(s_task, &index, sizeof(index))) {
    free->depth = {};
    free->busy.store(false, std::memory_order_release);
    return false;
  }
  return true;
}

/* The newest result: the frame it belongs to (0: none yet), and the depths
 * in the order they were asked for. */
extern "C" uint64_t mkgp2pc_peek_z_result(uint32_t* z, uint32_t max, uint32_t* count) {
  std::lock_guard lock{s_mutex};
  *count = std::min(s_resultCount, max);
  std::copy_n(s_result, *count, z);
  return s_resultFrame;
}
