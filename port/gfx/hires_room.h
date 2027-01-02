// Room for high-resolution pictures in the 32-bit address space
// (docs/port/hires_textures.md "When the address space gets short").
// Implemented in gx_shim.cpp, called by Aurora's texture_replacement.cpp,
// which is compiled from a changed copy (port/gfx/CMakeLists.txt).
#pragma once
#include <cstdint>
#include <filesystem>

// On Aurora's loading threads, before a picture is loaded: the bytes set
// aside for it, or 0 when it must not be loaded.
std::uint64_t mkgp2pc_hires_admit(const std::filesystem::path& png) noexcept;
// Few enough loaded pictures wait for the GPU: another may be loaded.
bool mkgp2pc_hires_queue_free() noexcept;
// The picture is on the GPU or dropped (UINT64_MAX: all are).
void mkgp2pc_hires_release(std::uint64_t room) noexcept;
// A picture that could not be read (broken, cut off, or gone from the
// folder): counted for the menu, the log and the settings program.
// A picture did not load on a loading thread: true (after a moment) when it
// is worth another try because mkgp2-hires is replacing pictures.
bool mkgp2pc_hires_again(int tries) noexcept;
void mkgp2pc_hires_unreadable(const std::filesystem::path& png) noexcept;
