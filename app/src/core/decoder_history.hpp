// SPDX-License-Identifier: GPL-3.0-only
// What the last sessions taught about this device's decoder. A session in
// which it fell behind (queues it had to empty, a decoder it had to restart)
// makes the next ones lighter, one step at a time; three long sessions
// without trouble give a step back. The Automatic video engine applies it
// (playback_preferences.hpp, DecoderCapability).
#pragma once

#include "playback_preferences.hpp"

namespace lunanx
{

struct DecoderHistory
{
    // 0: nothing learned. 1: 30 FPS at most. 2: also 720p, 15 Mbit/s and a
    // bitrate that follows the network. 3: also 10 Mbit/s and the decoder in
    // its standard mode (no low-latency keys).
    int level = 0;
    // Long sessions without trouble since the last change.
    int clean_sessions = 0;
};

inline constexpr int kDecoderHistoryLevels = 3;

// How a session went.
struct DecoderSessionReport
{
    int seconds = 0;
    // Times the decoder fell behind (decode queue emptied, pictures rejected).
    int overloads = 0;
    // Times the decoder was restarted (stalled, or failed).
    int restarts = 0;
    // The session ended because the decoder failed.
    bool failed = false;
};

// The history after one more session.
DecoderHistory NextDecoderHistory(DecoderHistory history, const DecoderSessionReport& session);

// The limits a level puts on the stream.
DecoderCapability DecoderHistoryCapability(int level);

// The stricter of two capabilities: each known limit, the lower one.
DecoderCapability CombineDecoderCapability(DecoderCapability a, const DecoderCapability& b);

// Kept in the data folder (decoder_history.txt).
DecoderHistory LoadDecoderHistory();
bool SaveDecoderHistory(const DecoderHistory& history);

} // namespace lunanx
