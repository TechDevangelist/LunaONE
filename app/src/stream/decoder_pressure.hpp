// SPDX-License-Identifier: GPL-3.0-only
// The bitrate ceiling while the player's decoder falls behind. A player that
// has to empty its decode queue (the pictures arrived faster than it could
// show them) rejects the stream until the next keyframe; each time, the REMB
// ceiling comes down by a quarter, at most every 4 s and never under a
// quarter of the original or 2 Mbit/s. After 20 s without falling behind it
// climbs back by a tenth every 10 s. A slow decoder (an old phone, a
// handheld's software decoder) then gets a stream it can keep up with
// instead of a latency that grows until the picture freezes.
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>

namespace lunanx::video
{

class DecoderPressure
{
  public:
    using Clock = std::chrono::steady_clock;

    explicit DecoderPressure(std::uint32_t ceiling_bps)
        : original_(ceiling_bps), ceiling_(ceiling_bps),
          floor_(std::min(ceiling_bps, std::max<std::uint32_t>(2'000'000u, ceiling_bps / 4)))
    {
    }

    // `overloads`: how many times the decoder has fallen behind so far. The
    // new ceiling when it changes, otherwise 0.
    std::uint32_t Update(std::uint32_t overloads, Clock::time_point now)
    {
        using namespace std::chrono_literals;
        if (overloads != seen_)
        {
            seen_ = overloads;
            last_overload_ = now;
            if (cut_ && now - last_cut_ < 4s) return 0;
            const std::uint32_t lower = std::max(floor_, ceiling_ / 100u * 75u);
            if (lower >= ceiling_) return 0;
            cut_ = true;
            last_cut_ = now;
            ceiling_ = lower;
            return ceiling_;
        }
        if (ceiling_ >= original_ || now - last_overload_ < 20s || (raised_ && now - last_raise_ < 10s)) return 0;
        raised_ = true;
        last_raise_ = now;
        ceiling_ = std::min(original_, ceiling_ + original_ / 10u);
        return ceiling_;
    }

    std::uint32_t Ceiling() const { return ceiling_; }

  private:
    std::uint32_t original_, ceiling_, floor_;
    std::uint32_t seen_ = 0;
    bool cut_ = false, raised_ = false;
    Clock::time_point last_overload_ {}, last_cut_ {}, last_raise_ {};
};

} // namespace lunanx::video
