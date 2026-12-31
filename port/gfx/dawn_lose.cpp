/*
 * Takes the graphics device away, for tests of what follows
 * (docs/port/interruptions.md): what a restarted driver, an update or a
 * card that stopped answering does. Only called when a test asks for it.
 *
 * With Direct3D 12 the real thing: Direct3D has one device per adapter and
 * process, so a device asked for here is Dawn's, and RemoveDevice puts it in
 * the state a driver restart leaves. Elsewhere Dawn's own Destroy, which
 * ends in the same callback.
 */
#include <aurora/gfx.hpp>

#include <cstdio>
#ifdef _WIN32
#include <windows.h>
#include <dxgi.h>

static int remove_d3d12_devices() {
  using CreateFactory = HRESULT(WINAPI*)(REFIID, void**);
  using CreateDevice = HRESULT(WINAPI*)(IUnknown*, int, REFIID, void**);
  static const GUID factoryId = {0x770aae78, 0xf26f, 0x4dba, {0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87}}; /* IDXGIFactory1 */
  static const GUID device5Id = {0x8b4f173b, 0x2fea, 0x4b80, {0x8f, 0x58, 0x43, 0x07, 0x19, 0x1a, 0xb9, 0x5d}}; /* ID3D12Device5 */
  HMODULE dxgi = GetModuleHandleA("dxgi.dll"), d3d12 = GetModuleHandleA("d3d12.dll");
  if (dxgi == nullptr || d3d12 == nullptr) {
    return 0; /* another back end */
  }
  const auto createFactory = reinterpret_cast<CreateFactory>(reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory1")));
  const auto createDevice = reinterpret_cast<CreateDevice>(reinterpret_cast<void*>(GetProcAddress(d3d12, "D3D12CreateDevice")));
  IDXGIFactory1* factory = nullptr;
  if (createFactory == nullptr || createDevice == nullptr || FAILED(createFactory(factoryId, reinterpret_cast<void**>(&factory)))) {
    return 0;
  }
  int removed = 0;
  IDXGIAdapter1* adapter = nullptr;
  for (UINT i = 0; SUCCEEDED(factory->EnumAdapters1(i, &adapter)); i++) {
    IUnknown* device = nullptr;
    if (SUCCEEDED(createDevice(adapter, 0xb000 /* feature level 11_0 */, device5Id, reinterpret_cast<void**>(&device)))) {
      using Remove = void(__stdcall*)(IUnknown*);
      void** table = *reinterpret_cast<void***>(device);
      reinterpret_cast<Remove>(table[58])(device); /* ID3D12Device5::RemoveDevice */
      device->Release();
      removed++;
    }
    adapter->Release();
  }
  factory->Release();
  return removed;
}
#endif

extern "C" void mkgp2pc_device_lose(void) {
#ifdef _WIN32
  const int removed = remove_d3d12_devices();
  if (removed > 0) {
    fprintf(stderr, "test: Direct3D 12 device removed (%d adapters)\n", removed);
    return;
  }
#endif
  fprintf(stderr, "test: graphics device destroyed\n");
  wgpu::Device(aurora::gfx::device()).Destroy();
}
