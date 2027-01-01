/*
 * How much of the graphics card's memory the game takes, for the log: the
 * port has to run on other people's cards too (docs/port/requirements.md).
 * Windows is asked itself (IDXGIAdapter3::QueryVideoMemoryInfo) when Direct3D
 * draws; elsewhere than on Windows Dawn adds up what it made.
 *
 * And for tests, filling it (MKGP2PC_GFXTEST_GPU_FULL, gfxtest.c).
 */
#include <aurora/gfx.hpp>

#include <cstdint>
#include <cstdio>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#include <dxgi1_4.h>

/* The adapter this process has the most memory on, or none. */
static bool gpu_look(uint64_t& used, uint64_t& budget) {
  using CreateFactory = HRESULT(WINAPI*)(REFIID, void**);
  static const GUID factoryId = {0x770aae78, 0xf26f, 0x4dba, {0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87}};  /* IDXGIFactory1 */
  static const GUID adapter3Id = {0x645967a4, 0x1392, 0x4310, {0xa7, 0x98, 0x80, 0x53, 0xce, 0x3e, 0x93, 0xfd}}; /* IDXGIAdapter3 */
  static std::vector<IDXGIAdapter3*> adapters;
  static bool asked;
  if (!asked) {
    asked = true;
    /* Not beside Vulkan: nobody has asked DXGI for anything then, and under
     * Wine the first question now and then never came back (3 of 20 starts
     * on a busy machine, census.md 113). Dawn's Direct3D has long been
     * through it. */
    wgpu::AdapterInfo info;
    wgpu::Device(aurora::gfx::device()).GetAdapterInfo(&info);
    if (info.backendType != wgpu::BackendType::D3D12 && info.backendType != wgpu::BackendType::D3D11) {
      return false;
    }
    HMODULE dxgi = GetModuleHandleA("dxgi.dll");
    const auto create = dxgi == nullptr ? nullptr : reinterpret_cast<CreateFactory>(reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory1")));
    IDXGIFactory1* factory = nullptr;
    if (create == nullptr || FAILED(create(factoryId, reinterpret_cast<void**>(&factory)))) {
      return false;
    }
    IDXGIAdapter1* adapter = nullptr;
    for (UINT i = 0; SUCCEEDED(factory->EnumAdapters1(i, &adapter)); i++) {
      IDXGIAdapter3* a = nullptr;
      if (SUCCEEDED(adapter->QueryInterface(adapter3Id, reinterpret_cast<void**>(&a)))) {
        adapters.push_back(a);
      }
      adapter->Release();
    }
    factory->Release();
  }
  used = budget = 0;
  for (IDXGIAdapter3* a : adapters) {
    DXGI_QUERY_VIDEO_MEMORY_INFO info = {};
    if (SUCCEEDED(a->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)) && info.CurrentUsage > used) {
      used = info.CurrentUsage;
      budget = info.Budget;
    }
  }
  return used != 0;
}
#else
#include <dawn/native/DawnNative.h>

static bool gpu_look(uint64_t& used, uint64_t& budget) {
  const auto info = dawn::native::ComputeEstimatedMemoryUsageInfo(aurora::gfx::device().Get());
  used = info.texturesUsage + info.buffersUsage;
  budget = 0;
  return used != 0;
}
#endif

/* Whether the "card" is the processor, and its name. Dawn calls WARP an
 * integrated GPU with Direct3D 12 (Windows Server 2022, CI), so Aurora's own
 * test for a processor lets it pass: 0x1414 is Microsoft, who makes no
 * graphics cards. */
extern "C" int mkgp2pc_gpu_is_cpu(char* name, size_t size) {
  wgpu::AdapterInfo info;
  wgpu::Device(aurora::gfx::device()).GetAdapterInfo(&info);
  snprintf(name, size, "%.*s", (int)info.device.length, info.device.data);
  return info.vendorID == 0x1414 || info.adapterType == wgpu::AdapterType::CPU;
}

/* One line; called where the space of the process is reported. */
extern "C" void mkgp2pc_gpu_report(void) {
  static uint64_t most;
  uint64_t used, budget;
  if (!gpu_look(used, budget)) {
    return;
  }
  most = used > most ? used : most;
  char of[80] = "";
  if (budget != 0) {
    snprintf(of, sizeof(of), "; the system lets it have %llu MB", (unsigned long long)(budget >> 20));
  }
  fprintf(stderr, "gpu: %llu MB of graphics memory in use (most seen here %llu MB)%s\n", (unsigned long long)(used >> 20),
          (unsigned long long)(most >> 20), of);
}

/* One more texture of 256 MB, never given back: in the end the program has
 * to stop and say why. */
extern "C" void mkgp2pc_gpu_fill(int n) {
  static std::vector<wgpu::Texture> kept;
  wgpu::TextureDescriptor d;
  d.label = "test: fills the graphics memory";
  d.size = {8192, 8192, 1};
  d.format = wgpu::TextureFormat::RGBA8Unorm;
  d.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst;
  fprintf(stderr, "test: %d MB of textures\n", 256 * n);
  kept.push_back(wgpu::Device(aurora::gfx::device()).CreateTexture(&d));
}
