// SPDX-License-Identifier: GPL-3.0-only

#include "decoder_history.hpp"
#include "app_paths.hpp"
#include "atomic_file_replace.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace lunanx
{
namespace
{
std::string Path() { return AppHomePath() + "/decoder_history.txt"; }
}

DecoderHistory NextDecoderHistory(DecoderHistory history, const DecoderSessionReport& session)
{
    // A short session says little, unless the decoder failed in it.
    const bool troubled = session.failed || session.restarts > 0 || session.overloads >= 3;
    if (troubled && (session.seconds >= 20 || session.failed))
    {
        history.level = std::min(kDecoderHistoryLevels, history.level + 1);
        history.clean_sessions = 0;
        return history;
    }
    if (session.seconds >= 120 && session.overloads == 0 && session.restarts == 0 && history.level > 0)
    {
        if (++history.clean_sessions >= 3)
        {
            --history.level;
            history.clean_sessions = 0;
        }
    }
    return history;
}

DecoderCapability DecoderHistoryCapability(int level)
{
    switch (std::clamp(level, 0, kDecoderHistoryLevels))
    {
    case 1: return {0, 30, 20, 0, false};
    case 2: return {720, 30, 15, 0, true};
    case 3: return {720, 30, 10, 0, true};
    default: return {};
    }
}

DecoderCapability CombineDecoderCapability(DecoderCapability a, const DecoderCapability& b)
{
    const auto lower = [](int x, int y) { return x <= 0 ? y : y <= 0 ? x : std::min(x, y); };
    a.max_height = lower(a.max_height, b.max_height);
    a.max_fps = lower(a.max_fps, b.max_fps);
    a.max_mbps = lower(a.max_mbps, b.max_mbps);
    a.max_height_at_60 = lower(a.max_height_at_60, b.max_height_at_60);
    a.modest = a.modest || b.modest;
    return a;
}

DecoderHistory LoadDecoderHistory()
{
    std::ifstream file(Path());
    DecoderHistory history;
    int level = 0, clean = 0;
    if (file >> level >> clean)
    {
        history.level = std::clamp(level, 0, kDecoderHistoryLevels);
        history.clean_sessions = std::clamp(clean, 0, 3);
    }
    return history;
}

bool SaveDecoderHistory(const DecoderHistory& history)
{
    PrepareAppStorage();
    std::ostringstream text;
    text << history.level << ' ' << history.clean_sessions << '\n';
    return WriteFileAtomically(Path(), text.str());
}

} // namespace lunanx
