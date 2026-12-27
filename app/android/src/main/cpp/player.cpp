// SPDX-License-Identifier: GPL-3.0-only

#include "player.hpp"
#include "core/runtime_journal.hpp"
#include "core/decoder_history.hpp"
#include "core/playback_preferences.hpp"
#include "core/i18n.hpp"
#include "stream/performance_overlay.hpp"
#include "stream/audio/AudioLatencyPolicy.hpp"
#include "stream/audio/OpusRecovery.hpp"
#include "stream/audio/PcmBuffer.hpp"
#include "stream/DecodeQueuePolicy.hpp"
#include "webrtc/luna_stream_session.hpp"

#include <aaudio/AAudio.h>
#include <media/NdkMediaCodec.h>
#include <opus.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <initializer_list>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace lunaone::android
{
namespace
{
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

std::mutex input_mutex;
std::condition_variable input_changed;
lunanx::input::GamepadState gamepad;
lunanx::input::GamepadSlots extra_gamepads;
// Keyboard keys waiting for the game, under input_mutex.
struct PendingKey
{
    std::string key;
    lunanx::input::KeyLocation location;
    bool down;
};
std::vector<PendingKey> pending_keys;
// Mouse movements, buttons and wheel waiting for the game, under input_mutex.
struct PendingMouse
{
    MouseKind kind;
    int a, b;
    double x, y;
};
std::vector<PendingMouse> pending_mouse;
// The game being played, for its on-screen keyboard, under session_mutex.
std::mutex session_mutex;
lunanx::LunaStreamSession* active_session = nullptr;

// Publishes the session while it lives.
struct ActiveSession
{
    explicit ActiveSession(lunanx::LunaStreamSession& session)
    {
        std::lock_guard lock(session_mutex);
        active_session = &session;
    }
    ~ActiveSession()
    {
        std::lock_guard lock(session_mutex);
        active_session = nullptr;
    }
    ActiveSession(const ActiveSession&) = delete;
    ActiveSession& operator=(const ActiveSession&) = delete;
};

// The device as DeviceVideo.java read it, under device_mutex.
std::mutex device_mutex;
DeviceVideo device_video;

// The capability the Automatic engine keeps to: the device's measured limits
// and what the last sessions taught.
void ApplyDecoderCapability()
{
    DeviceVideo device;
    {
        std::lock_guard lock(device_mutex);
        device = device_video;
    }
    const lunanx::DecoderCapability measured {device.max_height, device.max_fps, 0, device.max_height_at_60,
                                              device.modest};
    const auto history = lunanx::LoadDecoderHistory();
    lunanx::SetDecoderCapability(
        lunanx::CombineDecoderCapability(measured, lunanx::DecoderHistoryCapability(history.level)));
}

// How the decoder is set up, from the video engine and the device.
struct VideoSetup
{
    // A decoder by name, or empty for Android's default.
    std::string decoder;
    // The name of the decoder Android picks by default, to know its maker.
    std::string default_name;
    // The low-latency keys: Android 11's, and its maker's own.
    bool low_latency = true;
    // Performance: every maker's keys, whatever the decoder, and the decoder
    // clocked for real time (operating rate).
    bool every_vendor = false;
    bool operating_rate = false;
    int fps = 60;
};

// The makers' own low-latency keys, by the decoder's name.
std::vector<const char*> VendorLowLatencyKeys(std::string name, bool every_vendor)
{
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const auto from = [&name](std::initializer_list<const char*> prefixes) {
        return std::any_of(prefixes.begin(), prefixes.end(), [&name](const char* prefix) { return name.starts_with(prefix); });
    };
    std::vector<const char*> keys;
    if (every_vendor || from({"c2.qti.", "omx.qcom.", "c2.qcom."}))
    {
        keys.push_back("vendor.qti-ext-dec-low-latency.enable");
        keys.push_back("vendor.qti-ext-dec-picture-order.enable");
    }
    if (every_vendor || from({"c2.amlogic.", "omx.amlogic."})) keys.push_back("vendor.low-latency.enable");
    if (every_vendor || from({"c2.exynos.", "omx.exynos.", "c2.sec."})) keys.push_back("vendor.rtc-ext-dec-low-latency.enable");
    if (every_vendor || from({"c2.mtk.", "omx.mtk."})) keys.push_back("vdec-lowlatency");
    if (every_vendor || from({"c2.hisi.", "omx.hisi."}))
        keys.push_back("vendor.hisi-ext-low-latency-video-dec.video-scene-for-low-latency-req");
    return keys;
}

class Video
{
  public:
    Video(ANativeWindow* surface, const lunanx::PlaybackPreferences& settings, VideoSetup setup)
        : surface_(surface), setup_(std::move(setup)), profile_(lunanx::PlaybackDisplay(settings)),
          queue_limit_(lunanx::video::MaximumBurstAccessUnits(settings.fps))
    {
        if (!Open(0) && !Open(1) && !Open(2))
            throw std::runtime_error("Impossible de démarrer MediaCodec pour le flux H.264.");
        worker_ = std::thread([this] { Decode(); });
    }

    ~Video()
    {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        wake_.notify_one();
        if (worker_.joinable())
            worker_.join();
        if (codec_) AMediaCodec_stop(codec_.get());
    }

    bool Submit(std::span<const std::uint8_t> bytes, std::uint32_t timestamp)
    {
        const auto now = Clock::now();
        std::lock_guard lock(mutex_);
        if (queue_.size() >= queue_limit_ || queued_bytes_ >= lunanx::video::MaximumBurstQueueBytes ||
            bytes.size() > lunanx::video::MaximumBurstQueueBytes - queued_bytes_ ||
            (!queue_.empty() && now - queue_.front().arrival >
                std::chrono::milliseconds(lunanx::video::MaximumBurstQueueDelayMs)))
        {
            // The decoder fell behind: the pictures waiting go, and the stream
            // starts again from a keyframe. Rejecting the picture tells the
            // session, which lowers the bitrate while it happens.
            queue_.clear();
            queued_bytes_ = 0;
            needs_idr_ = true;
            discontinuity_ = true;
            ++generation_;
            ++queue_resets_;
        }
        if (bytes.size() > lunanx::video::MaximumBurstQueueBytes ||
            (needs_idr_ && !lunanx::video::IsH264Keyframe(bytes)))
            return false;
        queue_.push_back({{bytes.begin(), bytes.end()}, now, timestamp, discontinuity_, generation_});
        queued_bytes_ += bytes.size();
        peak_queue_.store(std::max(peak_queue_.load(std::memory_order_relaxed),
            static_cast<std::uint32_t>(queue_.size())), std::memory_order_relaxed);
        needs_idr_ = false;
        discontinuity_ = false;
        wake_.notify_one();
        return true;
    }

    std::uint64_t Frames() const { return frames_; }
    // The decoder failed for good: every level was tried.
    int Error() const { return failed_; }
    std::uint32_t QueueResets() const { return queue_resets_; }
    std::uint32_t LateFrames() const { return late_frames_; }
    std::uint32_t PeakQueue() const { return peak_queue_; }
    std::uint32_t Restarts() const { return restarts_; }
    int Height() const { return decoded_height_; }

  private:
    struct Packet
    {
        std::vector<std::uint8_t> bytes;
        Clock::time_point arrival;
        std::uint32_t timestamp;
        bool discontinuity;
        std::uint32_t generation;
    };

    struct Picture
    {
        std::size_t index;
        std::chrono::microseconds pts;
    };

    // Level 0: as set up. 1: the same decoder in its standard mode (no
    // low-latency keys), for one that stalls or fails with them. 2: Android's
    // software decoder, for a hardware decoder that keeps failing.
    bool Open(int level)
    {
        using Format = std::unique_ptr<AMediaFormat, decltype(&AMediaFormat_delete)>;
        const bool low_latency = level == 0 && setup_.low_latency;
        std::vector<std::string> names;
        if (level < 2) names.push_back(setup_.decoder);
        else names = {"c2.android.avc.decoder", "OMX.google.h264.decoder"};
        for (const auto& name : names)
        {
            codec_.reset(name.empty() ? AMediaCodec_createDecoderByType("video/avc")
                                      : AMediaCodec_createCodecByName(name.c_str()));
            if (!codec_) continue;
            Format format(AMediaFormat_new(), &AMediaFormat_delete);
            if (!format) return false;
            AMediaFormat_setString(format.get(), AMEDIAFORMAT_KEY_MIME, "video/avc");
            AMediaFormat_setInt32(format.get(), AMEDIAFORMAT_KEY_WIDTH, profile_.width);
            AMediaFormat_setInt32(format.get(), AMEDIAFORMAT_KEY_HEIGHT, profile_.height);
            AMediaFormat_setInt32(format.get(), AMEDIAFORMAT_KEY_FRAME_RATE, profile_.fps);
            if (low_latency)
            {
                // Without these, many SoCs hold several pictures before the
                // first output, which adds latency and lets the decode queue
                // overflow. Android 11's key for every decoder; the makers'
                // own for theirs (every maker's in Performance).
                AMediaFormat_setInt32(format.get(), "low-latency", 1);
                for (const char* key : VendorLowLatencyKeys(name.empty() ? setup_.default_name : name,
                                                            setup_.every_vendor))
                    AMediaFormat_setInt32(format.get(), key, 1);
                if (setup_.every_vendor)
                    AMediaFormat_setInt32(format.get(),
                        "vendor.hisi-ext-low-latency-video-dec.video-scene-for-low-latency-rdy", -1);
                AMediaFormat_setInt32(format.get(), "priority", 0);  // Real time.
                if (setup_.operating_rate)
                    AMediaFormat_setInt32(format.get(), "operating-rate", 32767);
            }
            // A decoder that rejects the keys is configured again without.
            bool configured = AMediaCodec_configure(codec_.get(), format.get(), surface_, nullptr, 0) == AMEDIA_OK;
            if (!configured && low_latency)
            {
                codec_.reset(name.empty() ? AMediaCodec_createDecoderByType("video/avc")
                                          : AMediaCodec_createCodecByName(name.c_str()));
                if (!codec_) continue;
                Format plain(AMediaFormat_new(), &AMediaFormat_delete);
                if (!plain) return false;
                AMediaFormat_setString(plain.get(), AMEDIAFORMAT_KEY_MIME, "video/avc");
                AMediaFormat_setInt32(plain.get(), AMEDIAFORMAT_KEY_WIDTH, profile_.width);
                AMediaFormat_setInt32(plain.get(), AMEDIAFORMAT_KEY_HEIGHT, profile_.height);
                AMediaFormat_setInt32(plain.get(), AMEDIAFORMAT_KEY_FRAME_RATE, profile_.fps);
                configured = AMediaCodec_configure(codec_.get(), plain.get(), surface_, nullptr, 0) == AMEDIA_OK;
                low_latency_ = false;
            }
            else
            {
                low_latency_ = configured && low_latency;
            }
            if (configured && AMediaCodec_start(codec_.get()) == AMEDIA_OK)
            {
                level_ = level;
                lunanx::LogRuntimeEvent("android", "video_decoder", "name=" + (name.empty() ? "default" : name) +
                    " level=" + std::to_string(level) + " low_latency=" + (low_latency_ ? "yes" : "no"));
                return true;
            }
            codec_.reset();
        }
        return false;
    }

    // The decoder stalled or failed: the next level, from a keyframe, instead
    // of ending the game. False once every level was tried.
    bool Restart(const std::string& reason)
    {
        lunanx::LogRuntimeEvent("android", "video_decoder_restart", "reason=" + reason +
            " level=" + std::to_string(level_) + " frames=" + std::to_string(frames_.load()));
        if (codec_)
        {
            AMediaCodec_stop(codec_.get());
            codec_.reset();
        }
        ++restarts_;
        bool opened = false;
        for (int level = std::min(level_ + 1, 2); level <= 2 && !opened && restarts_ <= 4; ++level)
            opened = Open(level);
        {
            std::lock_guard lock(mutex_);
            queue_.clear();
            queued_bytes_ = 0;
            needs_idr_ = true;
            discontinuity_ = false;
            ++generation_;
        }
        error_ = 0;
        in_flight_ = 0;
        first_ = true;
        last_output_ = Clock::now();
        stalled_inputs_since_ = {};
        return opened;
    }

    void UpdateFormat()
    {
        const auto format = std::unique_ptr<AMediaFormat, decltype(&AMediaFormat_delete)>(
            AMediaCodec_getOutputFormat(codec_.get()), &AMediaFormat_delete);
        int32_t width = 0, height = 0, left = 0, top = 0, right = 0, bottom = 0;
        if (format && AMediaFormat_getInt32(format.get(), AMEDIAFORMAT_KEY_WIDTH, &width) &&
            AMediaFormat_getInt32(format.get(), AMEDIAFORMAT_KEY_HEIGHT, &height))
        {
            if (AMediaFormat_getInt32(format.get(), "crop-left", &left) &&
                AMediaFormat_getInt32(format.get(), "crop-right", &right) &&
                AMediaFormat_getInt32(format.get(), "crop-top", &top) &&
                AMediaFormat_getInt32(format.get(), "crop-bottom", &bottom) && right >= left && bottom >= top)
            {
                width = right - left + 1;
                height = bottom - top + 1;
            }
            decoded_height_.store(height, std::memory_order_relaxed);
            lunanx::LogRuntimeEvent("android", "decoded_format",
                "width=" + std::to_string(width) + " height=" + std::to_string(height));
        }
    }

    std::optional<Picture> ReadPicture()
    {
        for (int i = 0; i < 8; ++i)
        {
            AMediaCodecBufferInfo info{};
            const auto index = AMediaCodec_dequeueOutputBuffer(codec_.get(), &info, 0);
            if (index == AMEDIACODEC_INFO_TRY_AGAIN_LATER)
                break;
            if (index == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED)
            {
                UpdateFormat();
                continue;
            }
            if (index == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) continue;
            if (index < 0)
            {
                error_ = static_cast<int>(index);
                break;
            }
            last_output_ = Clock::now();
            in_flight_ = 0;
            if (!(info.flags & AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG))
                return Picture{static_cast<std::size_t>(index), std::chrono::microseconds(info.presentationTimeUs)};
            if (const auto status = AMediaCodec_releaseOutputBuffer(codec_.get(), index, false); status != AMEDIA_OK)
            {
                error_ = status;
                break;
            }
        }
        return {};
    }

    // Game streaming: show the newest decoded picture at once. A picture that a
    // newer one overtook in the same burst is released without rendering, so
    // the display never queues behind the stream. The former schedule held
    // every picture about 30 ms before display.
    void Present()
    {
        std::optional<Picture> newest;
        for (int i = 0; i < 8 && !error_; ++i)
        {
            auto picture = ReadPicture();
            if (!picture)
                break;
            if (newest)
            {
                ++late_frames_;
                if (const auto status = AMediaCodec_releaseOutputBuffer(codec_.get(), newest->index, false);
                    status != AMEDIA_OK)
                {
                    error_ = status;
                    return;
                }
            }
            newest = picture;
        }
        if (!newest || error_)
            return;
        const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(
            Clock::now().time_since_epoch()).count();
        if (const auto status = AMediaCodec_releaseOutputBufferAtTime(codec_.get(), newest->index, now);
            status != AMEDIA_OK)
        {
            error_ = status;
            return;
        }
        ++frames_;
    }

    // A decoder that takes pictures without giving any back for 2.5 s (or
    // 4 s before its first one), or that refuses input as long, is stuck.
    bool Stalled(Clock::time_point now) const
    {
        const auto quiet = now - last_output_;
        const int expected = std::max(10, setup_.fps * 2);
        if (in_flight_ >= expected && quiet >= (frames_ > 0 ? 2500ms : 4000ms)) return true;
        return stalled_inputs_since_ != Clock::time_point {} && now - stalled_inputs_since_ >= 2500ms &&
               quiet >= 2500ms;
    }

    void Decode() noexcept
    {
        std::uint32_t start_time = 0;
        last_output_ = Clock::now();
        for (;;)
        {
            Packet packet{};
            {
                std::unique_lock lock(mutex_);
                // Also the polling period for decoded pictures.
                wake_.wait_for(lock, 1ms, [this] { return stopping_ || !queue_.empty(); });
                if (stopping_) return;
                if (!queue_.empty())
                {
                    packet = std::move(queue_.front());
                    queue_.pop_front();
                    queued_bytes_ -= packet.bytes.size();
                }
            }
            const auto now = Clock::now();
            if (error_ || Stalled(now))
            {
                const int error = error_;
                if (!Restart(error ? "error " + std::to_string(error) : std::string("stall")))
                {
                    failed_ = error ? error : static_cast<int>(AMEDIA_ERROR_UNKNOWN);
                    return;
                }
                continue;
            }
            if (packet.discontinuity)
            {
                const auto status = AMediaCodec_flush(codec_.get());
                if (status != AMEDIA_OK)
                {
                    error_ = status;
                    continue;
                }
                packet.discontinuity = false;
                first_ = true;
                in_flight_ = 0;
                last_output_ = now;
            }
            // Free available output buffers before waiting for another input slot.
            Present();
            if (error_ || packet.bytes.empty()) continue;

            const auto index = AMediaCodec_dequeueInputBuffer(codec_.get(), 1500);
            if (index == AMEDIACODEC_INFO_TRY_AGAIN_LATER)
            {
                if (stalled_inputs_since_ == Clock::time_point {}) stalled_inputs_since_ = now;
                std::lock_guard lock(mutex_);
                if (!needs_idr_ && packet.generation == generation_)
                {
                    queued_bytes_ += packet.bytes.size();
                    queue_.push_front(std::move(packet));
                }
                continue;
            }
            stalled_inputs_since_ = {};
            if (index < 0)
            {
                error_ = static_cast<int>(index);
                continue;
            }
            std::size_t capacity = 0;
            auto* buffer = AMediaCodec_getInputBuffer(codec_.get(), index, &capacity);
            if (!buffer || capacity < packet.bytes.size())
            {
                error_ = AMEDIA_ERROR_MALFORMED;
                continue;
            }
            if (first_)
            {
                start_time = packet.timestamp;
                first_ = false;
            }
            std::memcpy(buffer, packet.bytes.data(), packet.bytes.size());
            const auto pts = static_cast<std::uint32_t>(packet.timestamp - start_time) * 1'000'000ULL / 90'000;
            const auto status = AMediaCodec_queueInputBuffer(codec_.get(), index, 0, packet.bytes.size(), pts, 0);
            if (status != AMEDIA_OK)
            {
                error_ = status;
                continue;
            }
            ++in_flight_;
        }
    }

    ANativeWindow* surface_;
    const VideoSetup setup_;
    const lunanx::input::DisplayRequest profile_;
    std::unique_ptr<AMediaCodec, decltype(&AMediaCodec_delete)> codec_{nullptr, &AMediaCodec_delete};
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Packet> queue_;
    const std::size_t queue_limit_;
    std::size_t queued_bytes_ = 0;
    std::atomic<std::uint64_t> frames_ = 0;
    std::atomic<int> error_ = 0, failed_ = 0, decoded_height_ = 0;
    std::atomic<std::uint32_t> queue_resets_{0}, late_frames_{0}, peak_queue_{0}, restarts_{0};
    std::uint32_t generation_ = 0;
    bool needs_idr_ = true, discontinuity_ = false, stopping_ = false;
    // Decode thread only.
    bool low_latency_ = false, first_ = true;
    int level_ = 0;
    int in_flight_ = 0;
    Clock::time_point last_output_ {}, stalled_inputs_since_ {};
    std::thread worker_;
};

class Audio
{
  public:
    explicit Audio(const lunanx::PlaybackPreferences& settings)
        : volume_(settings.volume), buffer_(settings.buffer_ms)
    {
        if (!settings.audio) return;
        decoder_.reset(opus_decoder_create(48'000, 2, nullptr));
        AAudioStreamBuilder* builder = nullptr;
        if (!decoder_ || AAudio_createStreamBuilder(&builder) != AAUDIO_OK)
            return;
        AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
        AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
        AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
        AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
        AAudioStreamBuilder_setSampleRate(builder, 48'000);
        AAudioStreamBuilder_setChannelCount(builder, 2);
        AAudioStreamBuilder_setDataCallback(builder, Render, this);
        if (AAudioStreamBuilder_openStream(builder, &stream_) != AAUDIO_OK)
            stream_ = nullptr;
        AAudioStreamBuilder_delete(builder);
    }

    ~Audio()
    {
        if (stream_)
        {
            AAudioStream_requestStop(stream_);
            AAudioStream_close(stream_);
        }
    }

    void Submit(std::span<const std::uint8_t> bytes, std::uint16_t sequence)
    {
        if (!stream_)
            return;
        const int frames = recovery_.Decode(decoder_.get(), bytes, sequence, pcm_);
        if (frames <= 0)
            return;
        const auto samples = static_cast<std::size_t>(frames) * 2;
        lunanx::audio::ApplyVolume({pcm_.data(), samples}, volume_);
        const auto queued = buffer_.Submit({pcm_.data(), samples});
        if (!started_ && queued >= buffer_.Target())
            started_ = AAudioStream_requestStart(stream_) == AAUDIO_OK;
    }

    std::uint32_t Underruns() const { return buffer_.Underruns(); }
    std::uint32_t Dropped() const { return buffer_.Dropped(); }
    std::uint32_t Trimmed() const { return buffer_.TrimmedFrames(); }
    int TargetMs() const { return buffer_.TargetMs(); }
    // Device underruns, which the playback buffer cannot see.
    std::int32_t DeviceUnderruns() const { return stream_ ? AAudioStream_getXRunCount(stream_) : 0; }

  private:
    static aaudio_data_callback_result_t Render(AAudioStream*, void* userdata, void* data, std::int32_t frames)
    {
        auto& audio = *static_cast<Audio*>(userdata);
        audio.buffer_.Render({static_cast<std::int16_t*>(data), static_cast<std::size_t>(frames) * 2});
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }

    std::unique_ptr<OpusDecoder, decltype(&opus_decoder_destroy)> decoder_{nullptr, &opus_decoder_destroy};
    AAudioStream* stream_{};
    const int volume_;
    lunanx::audio::PcmBuffer buffer_;
    std::array<std::int16_t, 5760 * 2> pcm_{};
    lunanx::audio::OpusRecovery recovery_;
    bool started_ = false;
};
}

void SetDeviceVideo(DeviceVideo device)
{
    {
        std::lock_guard lock(device_mutex);
        device_video = std::move(device);
    }
    ApplyDecoderCapability();
}

void QueueKey(std::string key, int location, bool down)
{
    {
        std::lock_guard lock(input_mutex);
        if (pending_keys.size() < 256)
            pending_keys.push_back({std::move(key),
                                    location >= 1 && location <= 3 ? static_cast<lunanx::input::KeyLocation>(location)
                                                                   : lunanx::input::KeyLocation::Standard,
                                    down});
    }
    input_changed.notify_one();
}

void QueueMouse(MouseKind kind, int a, int b, double x_percent, double y_percent)
{
    {
        std::lock_guard lock(input_mutex);
        // Movements add up in the session; a long burst keeps only its sum.
        if (kind == MouseKind::Motion && !pending_mouse.empty() && pending_mouse.back().kind == MouseKind::Motion)
        {
            auto& last = pending_mouse.back();
            last.a += a;
            last.b += b;
            last.x = x_percent;
            last.y = y_percent;
        }
        else if (pending_mouse.size() < 256)
        {
            pending_mouse.push_back({kind, a, b, x_percent, y_percent});
        }
    }
    input_changed.notify_one();
}

bool MouseCaptured()
{
    std::lock_guard lock(session_mutex);
    return active_session && active_session->PointerRelative();
}

std::uint64_t GameCursorRevision()
{
    std::lock_guard lock(session_mutex);
    return active_session ? active_session->CursorRevision() : 0;
}

std::shared_ptr<const lunanx::input::CursorImage> GameCursor()
{
    std::lock_guard lock(session_mutex);
    return active_session ? active_session->GameCursor() : nullptr;
}

void ReleaseKeyboardMouse()
{
    {
        std::lock_guard lock(input_mutex);
        pending_keys.clear();
        pending_mouse.clear();
    }
    std::lock_guard lock(session_mutex);
    if (active_session) active_session->ReleaseKeyboardMouse();
}

std::optional<lunanx::ui::GameKeyboardView> GameKeyboard(lunanx::input::ControllerFamily family)
{
    std::lock_guard lock(session_mutex);
    if (!active_session) return std::nullopt;
    active_session->SetControllerFamily(family);
    return active_session->Keyboard();
}

bool PlayingGame()
{
    std::lock_guard lock(session_mutex);
    return active_session != nullptr;
}

std::uint64_t GameKeyboardRevision()
{
    std::lock_guard lock(session_mutex);
    return active_session ? active_session->KeyboardRevision() : 0;
}

bool TouchGameKeyboard(int phase, std::uint64_t finger, float x, float y, float width, float height, float max_unit)
{
    using Touch = lunanx::LunaStreamSession::KeyboardTouch;
    static constexpr Touch kPhases[] = {Touch::Down, Touch::Move, Touch::Up, Touch::Cancel};
    std::lock_guard lock(session_mutex);
    return active_session && active_session->TouchKeyboard(kPhases[phase & 3], finger, x, y, width, height, max_unit);
}

void ToggleGameKeyboard()
{
    std::lock_guard lock(session_mutex);
    if (active_session) active_session->ToggleKeyboard();
}

void UpdateGamepad(lunanx::input::GamepadState state)
{
    {
        std::lock_guard lock(input_mutex);
        if (gamepad == state) return;
        gamepad = state;
    }
    input_changed.notify_one();
}

void UpdateExtraGamepad(std::size_t slot, std::optional<lunanx::input::GamepadState> state)
{
    if (!slot || slot >= extra_gamepads.size()) return;
    {
        std::lock_guard lock(input_mutex);
        if (extra_gamepads[slot] == state) return;
        extra_gamepads[slot] = state;
    }
    input_changed.notify_one();
}

void Play(const lunanx::luna::LunaClient& client, lunanx::luna::Game game, ANativeWindow* surface,
          const lunanx::PlaybackPreferences& settings, const std::string& decoder,
          const std::function<bool()>& cancelled,
          const std::function<void(const std::string&)>& status,
          const std::function<void(const std::string&)>& metrics)
{
    if (cancelled())
        return;
    // The video engine: Performance asks every low-latency mode; Automatic
    // the device's own, unless the last sessions showed its decoder fails
    // with them; Compatibility the decoder's standard mode.
    DeviceVideo device;
    {
        std::lock_guard lock(device_mutex);
        device = device_video;
    }
    auto history = lunanx::LoadDecoderHistory();
    VideoSetup setup;
    setup.decoder = decoder;
    setup.default_name = device.decoder;
    setup.fps = settings.fps;
    const bool standard_mode = settings.video_engine == lunanx::VideoEngine::Compatibility ||
        (settings.video_engine == lunanx::VideoEngine::Automatic && history.level >= lunanx::kDecoderHistoryLevels);
    setup.low_latency = settings.low_delay && !standard_mode;
    setup.every_vendor = settings.video_engine == lunanx::VideoEngine::Performance;
    setup.operating_rate = settings.video_engine == lunanx::VideoEngine::Performance;
    lunanx::LogRuntimeEvent("android", "video_engine", "engine=" + std::to_string(static_cast<int>(settings.video_engine)) +
        " history_level=" + std::to_string(history.level) + " height=" + std::to_string(settings.height) +
        " fps=" + std::to_string(settings.fps) + " mbps=" + std::to_string(settings.mbps) +
        " priority=" + std::to_string(static_cast<int>(settings.priority)) +
        " low_latency=" + (setup.low_latency ? "yes" : "no"));
    const auto started = Clock::now();
    Video video(surface, settings, std::move(setup));
    Audio audio(settings);
    // What the session teaches about the decoder, for the next ones.
    struct Learn
    {
        Video& video;
        lunanx::DecoderHistory& history;
        Clock::time_point started;
        bool failed = false;
        ~Learn()
        {
            try
            {
                const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - started).count();
                const lunanx::DecoderSessionReport report {static_cast<int>(seconds),
                    static_cast<int>(video.QueueResets()), static_cast<int>(video.Restarts()), failed};
                const auto next = lunanx::NextDecoderHistory(history, report);
                if (next.level != history.level || next.clean_sessions != history.clean_sessions)
                {
                    lunanx::SaveDecoderHistory(next);
                    lunanx::LogRuntimeEvent("android", "decoder_history", "level=" + std::to_string(next.level) +
                        " clean=" + std::to_string(next.clean_sessions));
                    ApplyDecoderCapability();
                }
            }
            catch (...) {}
        }
    } learn {video, history, started};
    std::mutex status_mutex;
    std::string latest_status;
    lunanx::LunaStreamSession session(client, std::move(game), {
        [&](auto bytes, auto pts) { return video.Submit(bytes, pts); },
        [&](auto bytes, auto sequence) { audio.Submit(bytes, sequence); },
        [&](const std::string& value) {
            std::lock_guard lock(status_mutex);
            latest_status = value;
        }});
    session.Start();
    const ActiveSession published(session);
    std::string failure;
    try
    {
        Clock::time_point first_video{};
        Clock::time_point next_metrics{};
        lunanx::PerformanceOverlay overlay(settings.diagnostics);
        bool overlay_shown = false;
        bool rendering = false;
        while (!session.Finished() && !cancelled())
        {
            if (const int error = video.Error())
            {
                learn.failed = true;
                throw std::runtime_error(lunanx::TrFormat("MediaCodec a interrompu le décodage ({}).", {std::to_string(error)}));
            }
            if (!rendering)
            {
                std::string message;
                {
                    std::lock_guard lock(status_mutex);
                    message.swap(latest_status);
                }
                if (video.Frames() > 0)
                {
                    status({});
                    rendering = true;
                }
                else if (!message.empty())
                {
                    status(message);
                }
                if (first_video == Clock::time_point{} && session.Stats().video_units > 0)
                    first_video = Clock::now();
                if (first_video != Clock::time_point{} && Clock::now() - first_video > 12s && !rendering)
                {
                    learn.failed = true;
                    throw std::runtime_error("Le flux vidéo est reçu, mais MediaCodec n’a affiché aucune image.");
                }
            }
            lunanx::input::GamepadState sent_input;
            lunanx::input::GamepadSlots extra;
            std::vector<PendingKey> keys;
            std::vector<PendingMouse> mouse;
            {
                std::lock_guard lock(input_mutex);
                sent_input = gamepad;
                extra = extra_gamepads;
                keys.swap(pending_keys);
                mouse.swap(pending_mouse);
            }
            // LB + RB + View: the technical info; View + Menu held 5 seconds: the game is left.
            const auto sent = overlay.Update(sent_input);
            if (overlay.TakeLeave()) break;
            session.SetGamepad(sent);
            for (std::size_t slot = 1; slot < extra.size(); ++slot)
                session.SetExtraGamepad(slot, extra[slot]);
            // The keyboard: a controller of its own, or keys; Space + Escape leaves.
            bool leave = false;
            for (const auto& [key, location, down] : keys)
                leave = session.SendKey(key, location, down) || leave;
            if (leave) break;
            // The mouse: the controller's right stick after a click, or a
            // mouse, as the game accepts.
            for (const auto& event : mouse)
            {
                if (event.kind == MouseKind::Motion) session.SendMouseMotion(event.a, event.b, event.x, event.y);
                else if (event.kind == MouseKind::Button) session.SendMouseButton(event.a, event.b != 0);
                else session.SendMouseWheel(event.a, event.b);
            }
            const auto now = Clock::now();
            if (overlay_shown != overlay.Visible() || now >= next_metrics)
            {
                overlay.Sample({session.Stats().received_bytes, video.Frames()});
                if (overlay.Visible())
                    metrics(overlay.Format({}, -1, video.Height()));
                else if (overlay_shown)
                    metrics("");
                overlay_shown = overlay.Visible();
                next_metrics = now + 1s;
            }
            std::unique_lock lock(input_mutex);
            input_changed.wait_for(lock, 6ms, [&] {
                return gamepad != sent_input || extra_gamepads != extra || !pending_keys.empty() || !pending_mouse.empty();
            });
        }
        failure = session.Error();
    }
    catch (...)
    {
        session.Stop(true);
        throw;
    }
    session.Stop(true);
    const auto counters = session.Stats();
    lunanx::LogRuntimeEvent("android", "stream_metrics", "frames=" + std::to_string(video.Frames()) +
        " queue_resets=" + std::to_string(video.QueueResets()) +
        " decoder_restarts=" + std::to_string(video.Restarts()) +
        " queue_peak=" + std::to_string(video.PeakQueue()) +
        " late_frames=" + std::to_string(video.LateFrames()) +
        " audio_underruns=" + std::to_string(audio.Underruns()) +
        " audio_dropped=" + std::to_string(audio.Dropped()) +
        " audio_trimmed_frames=" + std::to_string(audio.Trimmed()) +
        " audio_target_ms=" + std::to_string(audio.TargetMs()) +
        " audio_device_underruns=" + std::to_string(audio.DeviceUnderruns()) +
        " video_units=" + std::to_string(counters.video_units) +
        " audio_packets=" + std::to_string(counters.audio_packets) +
        " gamepad_changes=" + std::to_string(counters.gamepad_changes));
    if (!cancelled() && !failure.empty())
        throw std::runtime_error(failure);
}
} // namespace lunaone::android
