# mkgp2-gfx: the game with Aurora as its GX and VI (32-bit Linux, and 32-bit
# Windows cross-built with MinGW-w64).
#
# The game's objects do not come from CMake. port/tools/link_census.py --gfx
# compiles them (MWCC conventions applied in LLVM IR) and writes the link
# inputs to build/pc-gfx/gfx_link.rsp; this project adds Aurora and the glue
# in this directory and links. See docs/port/build.md.
cmake_minimum_required(VERSION 3.25)
project(mkgp2-gfx LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

get_filename_component(MKGP2_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
if (MINGW)
  set(_mkgp2_out pc-gfx-win)
else ()
  set(_mkgp2_out pc-gfx)
endif ()
set(MKGP2_LINK_RSP "${MKGP2_ROOT}/build/${_mkgp2_out}/gfx_link.rsp" CACHE FILEPATH "link inputs from link_census.py --gfx")
# The file is written after Aurora's libraries of this tree are built
# (link_census.py reads their symbol lists), so it may be missing when this
# is configured; only the link of mkgp2-gfx needs it.
if (NOT EXISTS "${MKGP2_LINK_RSP}")
  message(STATUS "${MKGP2_LINK_RSP} is not there yet. Build aurora_core aurora_gx aurora_vi, run: python3 port/tools/link_census.py <dirs> --gfx --link, then build mkgp2-gfx")
endif ()

# The game has its own DVD, CARD and THP layers.
set(AURORA_ENABLE_DVD OFF CACHE BOOL "")
set(AURORA_ENABLE_CARD OFF CACHE BOOL "")
set(AURORA_ENABLE_THP OFF CACHE BOOL "")
set(AURORA_ENABLE_TESTS OFF CACHE BOOL "")
add_subdirectory(../extern/aurora aurora EXCLUDE_FROM_ALL)

# With MSAA Aurora makes every listed pipeline twice at the start: for the
# frame buffer and, with one sample, for off-screen buffers
# (GXCreateFrameBuffer), which neither the game nor the port uses. In a
# 32-bit process the second 1,267 cost up to a gigabyte of address space with
# the software driver, and on every system the time to compile them
# (docs/port/antialiasing.md). One of them would still be made when first
# drawn with. The submodule stays as it is: a copy without the second list is
# compiled in its place.
function (mkgp2_aurora_changed target source) # a path under lib/, then pairs: text, its replacement
  get_target_property(_dir ${target} SOURCE_DIR)
  get_filename_component(_part "${source}" DIRECTORY)
  set(_from "${_dir}/lib/${source}")
  set(_to "${CMAKE_CURRENT_BINARY_DIR}/aurora_changed/${source}")
  file(READ "${_from}" _text)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_from}")
  math(EXPR _last "${ARGC} - 1")
  foreach (_i RANGE 2 ${_last} 2)
    math(EXPR _j "${_i} + 1")
    set(_old "${ARGV${_i}}")
    set(_new "${ARGV${_j}}")
    string(FIND "${_text}" "${_old}" _at)
    if (_at EQUAL -1)
      message(FATAL_ERROR "${_from} has changed: look at mkgp2_aurora_changed in port/gfx/CMakeLists.txt (${_old})")
    endif ()
    string(REPLACE "${_old}" "${_new}" _text "${_text}")
  endforeach ()
  string(REPLACE "#include \"../../" "#include \"${_dir}/lib/" _text "${_text}") # two folders down
  string(REPLACE "#include \"../" "#include \"${_dir}/lib/" _text "${_text}")
  file(CONFIGURE OUTPUT "${_to}" CONTENT "${_text}" @ONLY)
  get_target_property(_sources ${target} SOURCES)
  string(REPLACE "." "\\." _pattern "${source}")
  list(FILTER _sources EXCLUDE REGEX "(^|/)lib/${_pattern}$")
  set_target_properties(${target} PROPERTIES SOURCES "${_sources}")
  target_sources(${target} PRIVATE "${_to}")
  # for this file only: lib/gfx and lib/gx hold files of the same name
  set_source_files_properties("${_to}" TARGET_DIRECTORY ${target} PROPERTIES
    INCLUDE_DIRECTORIES "${_dir}/lib/${_part};${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
endfunction ()
# The list is compiled on several threads before the game starts
# (docs/port/start_time.md). Aurora has one thread for it, and a first start
# compiles every listed shader. The added threads (shader_threads.h) take from
# the list only: what the game meets while it runs goes to Aurora's own thread
# as before, so a race has no more work beside it than it had.
mkgp2_aurora_changed(aurora_gx gfx/pipeline_cache.cpp
  [=[if (offscreen.key != scene.key) {]=] [=[if (false) {]=]
  [=[#include "pipeline_cache.hpp"
]=] [=[#include "pipeline_cache.hpp"
#include "shader_threads.h"
]=]
  [=[static std::thread g_pipelineThread;
]=] [=[static std::thread g_pipelineThread;
static std::vector<std::thread> g_listThreads;
static std::condition_variable g_listCv;
static bool g_listHeld = true;           /* the game stands still: every thread may take from the list */
static int g_listWorkers;                /* added threads that still run */
static std::vector<PipelineRef> g_listFirst; /* what the title and the menus draw with */
]=]
  [=[  if (notifyWorker) {
    g_pipelineQueueCv.notify_one();
]=] [=[  if (notifyWorker) {
    g_pipelineQueueCv.notify_one();
    g_listCv.notify_all();
]=]
  [=[static void pipeline_worker() {
]=] [=[/* No room in the 32-bit address space for the rest of the list: what is left
   of it is made when it is first drawn with. */
static void mkgp2_leave_rest_of_list() {
  {
    std::lock_guard lock{g_pipelineMutex};
    if (g_backgroundPipelineQueue.empty()) {
      return;
    }
  }
  if (mkgp2pc_shader_room()) {
    return;
  }
  uint32_t left = 0;
  {
    std::lock_guard lock{g_pipelineMutex};
    for (const auto& pending : g_backgroundPipelineQueue) {
      g_pendingPipelines.erase(pending.hash);
      --queuedPipelines;
      ++left;
    }
    g_backgroundPipelineQueue.clear();
  }
  mkgp2pc_shaders_left(left);
}

static void pipeline_worker() {
]=]
  [=[    PendingPipeline pending;
    {
      std::unique_lock lock{g_pipelineMutex};
      if (g_hasPipelineThread) {
]=] [=[    mkgp2_leave_rest_of_list();
    PendingPipeline pending;
    {
      std::unique_lock lock{g_pipelineMutex};
      if (g_hasPipelineThread) {
]=]
  [=[        if (!hasMore) {
          g_pipelineQueueCv.wait(]=] [=[        { /* another thread may have taken the last one; while the game runs
             this thread is kept free for what the game waits for */
          g_pipelineQueueCv.wait(]=]
  [=[            return !g_pipelineQueue.empty() || !g_backgroundPipelineQueue.empty() || g_pipelineThreadEnd;
]=] [=[            return !g_pipelineQueue.empty() || g_pipelineThreadEnd ||
                   (!g_backgroundPipelineQueue.empty() && (g_listHeld || g_listWorkers == 0));
]=]
  [=[template <typename PipelineConfig>
static size_t load_pipeline_cache_entries(]=] [=[static void list_worker(int number) {
  const bool whileRunning = number < mkgp2pc_shader_threads_running();
  static const bool low = std::getenv("MKGP2PC_SHADER_LOW") == nullptr || std::atoi(std::getenv("MKGP2PC_SHADER_LOW")) != 0;
  for (;;) {
    mkgp2_leave_rest_of_list();
    PendingPipeline pending;
    bool behind;
    {
      std::unique_lock lock{g_pipelineMutex};
      const bool more = g_listCv.wait_for(lock, std::chrono::seconds(5), [=] {
        return (!g_backgroundPipelineQueue.empty() && (g_listHeld || whileRunning)) || g_pipelineThreadEnd;
      });
      if (!more && !g_backgroundPipelineQueue.empty()) {
        continue;
      }
      if (!more || g_pipelineThreadEnd) {
        g_listWorkers--;
        return; /* the list is through: give the thread's memory back */
      }
      pending = std::move(g_backgroundPipelineQueue.front());
      g_backgroundPipelineQueue.pop_front();
      behind = low && !g_listHeld;
    }
    /* beside the running game it gives way to it, but not while it holds
       the lock the game's thread may wait for */
    if (behind) {
      SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
    }
    auto result = pending.create();
    if (behind) {
      SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_NORMAL);
    }
    const auto pipelineCount = result.pipeline_count();
    {
      std::lock_guard lock{g_pipelineMutex};
      g_pipelines.try_emplace(pending.hash, std::move(result));
      g_pendingPipelines.erase(pending.hash);
    }
    notify_pipeline_ready(true, pipelineCount);
  }
}

template <typename PipelineConfig>
static size_t load_pipeline_cache_entries(]=]
  [=[    g_pipelineThread = std::thread(pipeline_worker);
]=] [=[    g_pipelineThread = std::thread(pipeline_worker);
    g_listWorkers = mkgp2pc_shader_threads() - 1;
    for (int i = 0; i < mkgp2pc_shader_threads() - 1; i++) {
      g_listThreads.emplace_back(list_worker, i);
    }
]=]
  [=[          resolve_pipeline(pipeline.type, config, scene, PipelinePriority::Background);
]=] [=[          const auto made = resolve_pipeline(pipeline.type, config, scene, PipelinePriority::Background);
          if (pipeline.firstFrameUsed == 0) {
            std::lock_guard lock{g_pipelineMutex};
            g_listFirst.push_back(made);
          }
]=]
  [=[void shutdown_pipeline_cache() {
]=] [=[/* The game stands still (1) or runs (0) from now on. */
extern "C" void mkgp2pc_list_held(int held) {
  {
    std::lock_guard lock{g_pipelineMutex};
    g_listHeld = held != 0;
  }
  g_listCv.notify_all();
  g_pipelineQueueCv.notify_all();
}

/* So many of the rows for the title and the menus (first_frame_used 0) are
   not made yet. */
extern "C" unsigned mkgp2pc_list_first_left(void) {
  std::lock_guard lock{g_pipelineMutex};
  std::erase_if(g_listFirst, [](PipelineRef ref) { return !g_pendingPipelines.contains(ref); });
  return static_cast<unsigned>(g_listFirst.size());
}

void shutdown_pipeline_cache() {
]=]
  [=[    g_pipelineThread.join();
]=] [=[    { std::lock_guard lock{g_pipelineMutex}; }
    g_listCv.notify_all();
    for (auto& thread : g_listThreads) {
      thread.join();
    }
    g_listThreads.clear();
    g_pipelineThread.join();
]=])

# Fog in the distance (docs/port/tev_check.md). The SDK's GXSetFog writes the
# constant B as B * 8388638, 30 more than 2^23; the chip takes the register as
# it is, so fog in the distance is a little thinner than start and end say.
# Aurora divides by the same 8388638 and draws the fog the
# arguments ask for.
mkgp2_aurora_changed(aurora_gx gx/regs.cpp [=[8388638.0f]=] [=[8388608.0f]=])

# A game left running for weeks (docs/port/uptime.md). Aurora gives every
# palette that is loaded a new number and ends the program when the 2^32 are
# used up; the game loads palettes anew for each sprite it draws. The numbers
# start again at 1 instead: whatever Aurora kept under an old number was given
# up long before (texture::ObjectCacheIdleFrames).
mkgp2_aurora_changed(aurora_gx dolphin/gx/GXTexture.cpp
  [=[    FATAL("tlutObj ID overflow");
]=] [=[    sNextTlutObjId = 1;
]=])

# High-resolution pictures only while the address space has room for them
# (docs/port/hires_textures.md "When the address space gets short"): Aurora's
# threads ask hires_room.h before they load a picture and stop while many
# loaded ones wait for the GPU; a picture without room counts as failed (the
# game's own texture is shown) until mkgp2pc_hires_retry.
mkgp2_aurora_changed(aurora_gx gfx/texture_replacement.cpp
  [=[#include "texture_convert.hpp"
]=] [=[#include "texture_convert.hpp"
#include "hires_levels.h"
#include "hires_room.h"
]=]
  [=[  bool thumbnailStored = false;
};]=] [=[  bool thumbnailStored = false;
  uint64_t room = 0;    /* asked for before loading (hires_room.h) */
  bool refused = false; /* there was no room */
};]=]
  [=[uint32_t s_workerCountOverride = 0;
]=] [=[uint32_t s_workerCountOverride = 0;
std::vector<uint64_t> s_refusedIds; /* s_registryMutex */
]=]
  [=[(!s_workersPaused && (]=] [=[(!s_workersPaused && mkgp2pc_hires_queue_free() && (]=]
  [=[    bool thumbnailStored = false;
]=] [=[    bool thumbnailStored = false;
    uint64_t room = 0;
    bool refused = false;
]=]
  [=[      texture = load_file_replacement(job.entry);
]=] [=[      room = mkgp2pc_hires_admit(job.entry.path);
      refused = room == 0;
      if (!refused) {
        texture = load_file_replacement(job.entry);
        for (int tries = 0; !texture.has_value() && mkgp2pc_hires_again(tries); tries++) {
          texture = load_file_replacement(job.entry);
        }
        if (const auto* key = std::get_if<TextureSourceKey>(&job.entry.key); key != nullptr && texture.has_value()) {
          texture = mkgp2pc_every_level(std::move(*texture), key->width);
        }
      }
]=]
  [=[            .thumbnailStored = thumbnailStored,
]=] [=[            .thumbnailStored = thumbnailStored,
            .room = room,
            .refused = refused,
]=]
  [=[    s_workerCompletions.clear();
]=] [=[    s_workerCompletions.clear();
    mkgp2pc_hires_release(UINT64_MAX);
]=]
  [=[        s_failedIds.insert(completion.entry.id);
]=] [=[        s_failedIds.insert(completion.entry.id);
        if (completion.refused) {
          s_refusedIds.push_back(completion.entry.id);
        } else {
          mkgp2pc_hires_unreadable(completion.entry.path);
        }
]=]
  [=[    if (!replacement.has_value()) {
      s_failedIds.insert(entry.id);
]=] [=[    if (!replacement.has_value()) {
      s_failedIds.insert(entry.id);
      mkgp2pc_hires_unreadable(entry.path);
]=]
  [=[finish_full_load(completion.entry.id);
]=] [=[finish_full_load(completion.entry.id);
    mkgp2pc_hires_release(completion.room);
    s_jobCv.notify_all();
]=]
  [=[namespace testing {
]=] [=[/* Pictures refused for lack of room may be loaded again. */
unsigned mkgp2pc_hires_retry() noexcept {
  std::vector<uint64_t> ids;
  {
    std::lock_guard lock{s_registryMutex};
    ids.swap(s_refusedIds);
    for (const uint64_t id : ids) {
      s_failedIds.erase(id);
    }
  }
  for (const uint64_t id : ids) {
    gx::texture::invalidate_replacement(id);
  }
  if (!ids.empty()) {
    gx::texture::invalidate_bindings();
  }
  return static_cast<unsigned>(ids.size());
}
/* Pictures held, their bytes, and how many are refused at the moment. */
void mkgp2pc_hires_held(uint64_t out[3]) noexcept {
  std::lock_guard lock{s_registryMutex};
  out[0] = s_cacheByKey.size();
  out[1] = s_replacementCacheBytes;
  out[2] = s_refusedIds.size();
}

namespace testing {
]=])

# How textures are read (docs/port/texture_check.md).
# - Textures whose smaller levels were painted by hand lost anisotropic
#   filtering; the chip knows no such difference.
# - A high-resolution picture was read down to its last level, and as if its
#   levels were all reduced from the first. The game's own limits hold for it
#   too, counted from the level that has the original's size, and painted
#   levels are put back (hires_levels.h).
mkgp2_aurora_changed(aurora_gx gfx/texture.cpp
  [=[    minLod = 0.f;
    maxLod = 1000.f;
    if (!mipsEnabled) {
]=] [=[    const float larger = std::log2(static_cast<float>(ref->size.width) / std::max(static_cast<float>(texObj.width()), 1.f));
    minLod = mipsEnabled ? std::max(minLod + larger, 0.f) : 0.f;
    if (minLod <= larger) {
      minLod = 0.f;
    }
    maxLod = std::max((mipsEnabled ? maxLod : 0.f) + larger, 0.f);
    if (!mipsEnabled) {
]=]
  [=[if ((ref && ref->hasArbitraryMips) || !mipsEnabled) {]=] [=[if (!mipsEnabled) {]=])
mkgp2_aurora_changed(aurora_gx gx/shader_info.cpp
  [=[const float replacementScale = static_cast<float>(tex.ref->size.width) / std::max(width, 1.f);
]=] [=[const float replacementScale = 1.f; /* hires_levels.h: levels stand where the original's size is */
]=])
mkgp2_aurora_changed(aurora_gx gx/texture.cpp
  [=[#include "shader_info.hpp"
]=] [=[#include "shader_info.hpp"
#include "hires_levels.h"
]=]
  [=[      use_replacement(gfx::texture_replacement::find_source_replacement(obj, *keys->sourceKey), handle, replacementId);
    }
  }
  if (!handle) {
    if (!keys.has_value()) {
      keys = hash_texture_source(obj, nullptr, BuildSourceKeyForDebug);
]=] [=[      use_replacement(gfx::texture_replacement::find_source_replacement(obj, *keys->sourceKey), handle, replacementId);
      mkgp2pc_take_levels(obj, handle, texture_source_size(obj.format(), obj.width(), obj.height(), obj.mip_count()));
    }
  }
  if (!handle) {
    if (!keys.has_value()) {
      keys = hash_texture_source(obj, nullptr, BuildSourceKeyForDebug);
]=]
  # Textures made while a scene loads (gx_shim.cpp, "Textures made while
  # loading"): made as at a draw, but kept only by their content, so that the
  # first draw finds them instead of handing them to the GPU in the race.
  [=[void end_frame() noexcept {
  const auto streamingStats]=] [=[uint64_t mkgp2pc_make_ahead(const GXTexObj* texObj, const GXTlutObj* tlutObj) noexcept {
  GXTexObj_ obj = *reinterpret_cast<const GXTexObj_*>(texObj);
  obj.set_no_cache(true);
  const uint64_t before = s_stats.uploadBytes;
  if (tlutObj != nullptr) {
    GXTlutObj_ tlut = *reinterpret_cast<const GXTlutObj_*>(tlutObj);
    tlut.set_no_cache(true);
    (void)resolve_static_palette_texture(obj, tlut);
  } else {
    (void)resolve_static_texture(obj);
  }
  return s_stats.uploadBytes - before;
}

void end_frame() noexcept {
  const auto streamingStats]=])

if (MINGW)
  # link_census.py --gfx --os windows compiles the glue itself (it has to
  # match names with and without the COFF underscore); see dawn_mingw.cpp
  # and dawn_peek_z.cpp for the files left here.
  add_executable(mkgp2-gfx dawn_mingw.cpp dawn_peek_z.cpp dawn_lose.cpp dawn_memory.cpp)
  # gdi32 / user32: the dump's window picture (shot_win32.c)
  target_link_libraries(mkgp2-gfx PRIVATE dawn::webgpu_dawn gdi32 user32)
  target_compile_options(mkgp2-gfx PRIVATE -femulated-tls)
else ()
  add_executable(mkgp2-gfx dawn_peek_z.cpp dawn_lose.cpp dawn_memory.cpp video_aurora.c input_pad.c gx_shim.cpp audio_musyx.c sound_console.c shot_win32.c port_ui.cpp port_menu.cpp port_settings.cpp port_settings_menu.cpp debug_overlay.cpp diag.c gfxtest.c jpeg_min.c)
  target_include_directories(mkgp2-gfx PRIVATE "${MKGP2_ROOT}/port/platform/include")
  # frame pointers: the stack lines of a dump follow them (diag.c)
  target_compile_options(mkgp2-gfx PRIVATE -fno-omit-frame-pointer)
endif ()
target_link_libraries(mkgp2-gfx PRIVATE aurora::core aurora::gx aurora::vi)
target_link_options(mkgp2-gfx PRIVATE "@${MKGP2_LINK_RSP}")
set_property(TARGET mkgp2-gfx PROPERTY LINK_DEPENDS "${MKGP2_LINK_RSP}")

# The same executable with sanitizers (docs/port/sanitize.md):
# -DMKGP2_SANITIZE=<clang's -fsanitize list> adds the target mkgp2-gfx-san,
# whose game objects and link inputs come from
# `link_census.py <dirs> --gfx --link --sanitize <list>` (build/pc-gfx-san).
# Aurora's libraries are the same as mkgp2-gfx's, without sanitizers.
set(MKGP2_SANITIZE "" CACHE STRING "sanitizers of mkgp2-gfx-san (empty: no such target)")
if (MKGP2_SANITIZE AND NOT MINGW)
  set(MKGP2_SAN_LINK_RSP "${MKGP2_ROOT}/build/pc-gfx-san/gfx_link.rsp" CACHE FILEPATH "link inputs from link_census.py --gfx --sanitize")
  get_target_property(_mkgp2_srcs mkgp2-gfx SOURCES)
  add_executable(mkgp2-gfx-san ${_mkgp2_srcs})
  target_include_directories(mkgp2-gfx-san PRIVATE "${MKGP2_ROOT}/port/platform/include")
  target_compile_options(mkgp2-gfx-san PRIVATE -fno-omit-frame-pointer -fsanitize=${MKGP2_SANITIZE} -fsanitize-recover=all -O1)
  target_link_libraries(mkgp2-gfx-san PRIVATE aurora::core aurora::gx aurora::vi)
  target_link_options(mkgp2-gfx-san PRIVATE "@${MKGP2_SAN_LINK_RSP}")
  set_property(TARGET mkgp2-gfx-san PROPERTY LINK_DEPENDS "${MKGP2_SAN_LINK_RSP}")
endif ()
