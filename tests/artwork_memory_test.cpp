// SPDX-License-Identifier: GPL-3.0-only
// The artwork caches stay within their byte budgets, least recently used
// first out, and the budgets follow the setting and the device's memory.
#include "ui/artwork_memory.hpp"
#include "ui/byte_lru.hpp"

#include <cassert>
#include <string>
#include <vector>

using namespace lunanx::ui;

int main()
{
    constexpr std::uint64_t MB = 1024ull * 1024, GB = 1024 * MB;
    // Automatic: from the device's memory.
    assert(AutomaticArtworkCacheMb(0) == 48);
    assert(AutomaticArtworkCacheMb(512 * MB) == 24);
    assert(AutomaticArtworkCacheMb(1 * GB - 40 * MB) == 48);
    assert(AutomaticArtworkCacheMb(2 * GB) == 48);
    assert(AutomaticArtworkCacheMb(4 * GB) == 64);
    assert(AutomaticArtworkCacheMb(8 * GB) == 96);
    assert(AutomaticArtworkCacheMb(16 * GB) == 128);
    // Kronos256's bounds on a 1 GB handheld; a chosen size wins.
    auto budget = ArtworkBudgetFor(0, 1 * GB);
    assert(budget.originals == 48 * MB && budget.resized == 24 * MB && budget.textures == 32 * MB);
    budget = ArtworkBudgetFor(96, 1 * GB);
    assert(budget.originals == 96 * MB && budget.resized == 24 * MB);
    budget = ArtworkBudgetFor(0, 16 * GB);
    assert(budget.originals == 128 * MB && budget.resized == 48 * MB && budget.textures == 64 * MB);
    assert(DeviceMemoryBytes() > 0);

    // The cache: least recently used out first, the newest always kept.
    ByteLru<int> cache(100);
    std::vector<std::string> evicted;
    cache.on_evict = [&](const std::string& key, int&) { evicted.push_back(key); };
    cache.Put("a", 1, 40);
    cache.Put("b", 2, 40);
    assert(cache.Bytes() == 80 && cache.Size() == 2);
    assert(cache.Find("a") && *cache.Find("a") == 1);  // "a" now the most recent
    cache.Put("c", 3, 40);                               // 120 > 100: "b" goes
    assert(evicted == std::vector<std::string>{"b"});
    assert(cache.Contains("a") && cache.Contains("c") && !cache.Contains("b"));
    assert(cache.Bytes() == 80);
    // Replacing a key counts its new size only.
    cache.Put("a", 4, 10);
    assert(cache.Bytes() == 50 && *cache.Peek("a") == 4);
    // An entry larger than the whole budget stays, alone.
    cache.Put("huge", 5, 500);
    assert(cache.Size() == 1 && cache.Contains("huge") && cache.Bytes() == 500);
    // A smaller budget trims at once; without trimming, Put lets it grow.
    cache.Put("d", 6, 10, false);
    assert(cache.Size() == 2);
    cache.SetBudget(20);
    assert(cache.Size() == 1 && cache.Contains("d"));
    cache.Clear();
    assert(cache.Size() == 0 && cache.Bytes() == 0);
    // Browsing far more pictures than fit never holds more than the budget
    // plus the newest one.
    ByteLru<std::vector<unsigned char>> pictures(48 * MB);
    for (int i = 0; i < 2000; ++i)
    {
        const std::size_t bytes = (i % 7 == 0 ? 3 : 1) * MB;
        pictures.Put("cover" + std::to_string(i), {}, bytes);
        assert(pictures.Bytes() <= 48 * MB);
    }
    return 0;
}
