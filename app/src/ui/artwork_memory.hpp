// SPDX-License-Identifier: GPL-3.0-only
// How much memory the interface's artwork may hold, by kind, from the
// « Cache des jaquettes » setting and the device's memory. Kronos256 measured
// on an RK3566 handheld (1 GB) that 32 MB of GPU textures, 24 MB of resized
// pictures and 48 MB of decoded originals keep a full browse of the library
// flat at about 257 MB; devices with more memory get proportionally more.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace lunanx::ui
{

// The setting's sizes in MB; 0 is « Automatique ».
inline constexpr std::array ArtworkCacheSizes{0, 24, 48, 64, 96, 128};

struct ArtworkBudget
{
    // Decoded pictures as they were fetched.
    std::size_t originals = 0;
    // Pictures resized to where they are drawn, on a software renderer.
    std::size_t resized = 0;
    // Pictures uploaded to the GPU.
    std::size_t textures = 0;
};

// The device's physical memory in bytes, 0 when it cannot be read.
std::uint64_t DeviceMemoryBytes();

// The decoded-artwork size « Automatique » picks for a device: 24 MB under
// 1 GB, 48 MB up to 3 GB (the handhelds, Google TV), 64, 96 then 128 MB.
int AutomaticArtworkCacheMb(std::uint64_t device_memory);

// The three budgets for the setting (0: automatic) on this device.
ArtworkBudget ArtworkBudgetFor(int artwork_cache_mb, std::uint64_t device_memory);

// The same for the device it runs on.
ArtworkBudget CurrentArtworkBudget(int artwork_cache_mb);

} // namespace lunanx::ui
