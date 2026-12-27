// SPDX-License-Identifier: GPL-3.0-only

#include "artwork_memory.hpp"

#include <algorithm>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace lunanx::ui
{
namespace
{
constexpr std::uint64_t kMegabyte = 1024ull * 1024;
constexpr std::uint64_t kGigabyte = 1024 * kMegabyte;
}

std::uint64_t DeviceMemoryBytes()
{
#if defined(_WIN32)
    MEMORYSTATUSEX status {};
    status.dwLength = sizeof status;
    return GlobalMemoryStatusEx(&status) ? static_cast<std::uint64_t>(status.ullTotalPhys) : 0;
#elif defined(_SC_PHYS_PAGES) && defined(_SC_PAGESIZE)
    const long pages = sysconf(_SC_PHYS_PAGES), page = sysconf(_SC_PAGESIZE);
    return pages > 0 && page > 0 ? static_cast<std::uint64_t>(pages) * static_cast<std::uint64_t>(page) : 0;
#else
    return 0;
#endif
}

int AutomaticArtworkCacheMb(std::uint64_t device_memory)
{
    // Unknown: the handhelds' value, which every device can afford.
    if (device_memory == 0) return 48;
    // A little under the round sizes: a "1 GB" device reports less.
    if (device_memory < 900 * kMegabyte) return 24;
    if (device_memory <= 3 * kGigabyte + 256 * kMegabyte) return 48;
    if (device_memory <= 6 * kGigabyte + 512 * kMegabyte) return 64;
    if (device_memory <= 12 * kGigabyte + 512 * kMegabyte) return 96;
    return 128;
}

ArtworkBudget ArtworkBudgetFor(int artwork_cache_mb, std::uint64_t device_memory)
{
    const int originals_mb = artwork_cache_mb > 0 ? std::clamp(artwork_cache_mb, 8, 256)
                                                  : AutomaticArtworkCacheMb(device_memory);
    // The small devices keep Kronos256's measured bounds; above 3 GB, twice.
    const bool roomy = device_memory > 3 * kGigabyte + 256 * kMegabyte;
    ArtworkBudget budget;
    budget.originals = static_cast<std::size_t>(originals_mb) * kMegabyte;
    budget.resized = static_cast<std::size_t>(roomy ? 48 : 24) * kMegabyte;
    budget.textures = static_cast<std::size_t>(roomy ? 64 : 32) * kMegabyte;
    return budget;
}

ArtworkBudget CurrentArtworkBudget(int artwork_cache_mb)
{
    static const std::uint64_t memory = DeviceMemoryBytes();
    return ArtworkBudgetFor(artwork_cache_mb, memory);
}

} // namespace lunanx::ui
