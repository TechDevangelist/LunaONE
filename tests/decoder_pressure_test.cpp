// SPDX-License-Identifier: GPL-3.0-only
// The bitrate ceiling comes down while the decoder falls behind, and back up
// once it keeps up.
#include "core/decoder_history.hpp"
#include "stream/decoder_pressure.hpp"

#include <cstdlib>
#include <filesystem>

#include <cassert>

using namespace std::chrono_literals;
using lunanx::video::DecoderPressure;

int main()
{
    const auto start = DecoderPressure::Clock::time_point {} + 1h;
    DecoderPressure pressure(20'000'000);
    // Nothing reported: nothing changes.
    assert(pressure.Update(0, start) == 0 && pressure.Ceiling() == 20'000'000);
    // Falling behind: a quarter less, at most every 4 s.
    assert(pressure.Update(1, start + 1s) == 15'000'000);
    assert(pressure.Update(2, start + 2s) == 0 && pressure.Ceiling() == 15'000'000);
    assert(pressure.Update(3, start + 6s) == 11'250'000);
    // Never under a quarter of the original (or 2 Mbit/s).
    auto when = start + 6s;
    for (std::uint32_t overloads = 4; overloads < 20; ++overloads)
    {
        when += 5s;
        pressure.Update(overloads, when);
    }
    assert(pressure.Ceiling() == 5'000'000);
    // Kept up for 20 s: back up by a tenth every 10 s, to the original.
    assert(pressure.Update(19, when + 19s) == 0);
    assert(pressure.Update(19, when + 20s) == 7'000'000);
    assert(pressure.Update(19, when + 25s) == 0);
    assert(pressure.Update(19, when + 30s) == 9'000'000);
    for (int step = 4; step < 20; ++step) pressure.Update(19, when + std::chrono::seconds(step * 10));
    assert(pressure.Ceiling() == 20'000'000);
    // A low ceiling has a floor of 2 Mbit/s, or the ceiling itself.
    DecoderPressure low(5'000'000);
    assert(low.Update(1, start) == 3'750'000);
    assert(low.Update(2, start + 5s) == 2'812'500 || low.Ceiling() == 2'812'500);
    DecoderPressure tiny(1'500'000);
    assert(tiny.Update(1, start) == 0 && tiny.Ceiling() == 1'500'000);

    // The history: a troubled session makes the next ones lighter, one step
    // at a time; three long clean sessions give a step back.
    using namespace lunanx;
    DecoderHistory history;
    history = NextDecoderHistory(history, {10, 5, 0, false});  // too short to say
    assert(history.level == 0);
    history = NextDecoderHistory(history, {60, 4, 0, false});
    assert(history.level == 1);
    history = NextDecoderHistory(history, {5, 0, 0, true});    // a failure counts at once
    assert(history.level == 2);
    history = NextDecoderHistory(history, {300, 0, 1, false});
    history = NextDecoderHistory(history, {300, 0, 1, false});
    assert(history.level == 3);
    for (int session = 0; session < 2; ++session) history = NextDecoderHistory(history, {600, 0, 0, false});
    assert(history.level == 3 && history.clean_sessions == 2);
    history = NextDecoderHistory(history, {600, 0, 0, false});
    assert(history.level == 2 && history.clean_sessions == 0);
    history = NextDecoderHistory(history, {60, 0, 0, false});  // short: no credit
    assert(history.clean_sessions == 0);
    assert(DecoderHistoryCapability(0).max_fps == 0 && DecoderHistoryCapability(1).max_fps == 30);
    assert(DecoderHistoryCapability(2).max_height == 720 && DecoderHistoryCapability(2).modest);
    assert(DecoderHistoryCapability(3).max_mbps == 10);
    const auto combined = CombineDecoderCapability({0, 60, 20, 720, false}, {1080, 30, 0, 0, true});
    assert(combined.max_height == 1080 && combined.max_fps == 30 && combined.max_mbps == 20 &&
           combined.max_height_at_60 == 720 && combined.modest);
    // Kept in the data folder.
    const auto directory = std::filesystem::temp_directory_path() / "lunaone-decoder-history-test";
    std::filesystem::remove_all(directory);
#ifdef _WIN32
    _putenv_s("LUNAONE_DATA_DIR", directory.string().c_str());
#else
    setenv("LUNAONE_DATA_DIR", directory.c_str(), 1);
#endif
    assert(LoadDecoderHistory().level == 0);
    assert(SaveDecoderHistory({2, 1}));
    assert(LoadDecoderHistory().level == 2 && LoadDecoderHistory().clean_sessions == 1);
    std::filesystem::remove_all(directory);
    return 0;
}
