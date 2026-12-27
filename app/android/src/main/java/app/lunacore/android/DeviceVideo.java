// SPDX-License-Identifier: GPL-3.0-only
package app.lunacore.android;

import android.app.ActivityManager;
import android.content.Context;
import android.media.MediaCodecInfo;
import android.media.MediaCodecList;
import android.media.MediaFormat;
import android.os.Build;
import android.util.Range;

import java.util.List;

// What this device's H.264 decoder and memory sustain, read once at start
// for the Automatic video engine: the decoder Android picks for a game
// stream, whether it is hardware, whether it has a low-latency mode, and the
// largest picture it decodes at 60 and at 30 frames a second, from its
// measured performance points when it publishes them.
final class DeviceVideo {
    String decoder = "";
    boolean hardware = true;
    boolean lowLatency;
    // 0: no limit known.
    int maxHeight, maxHeightAt60, maxFps;
    boolean modest;
    int memoryMb;

    static DeviceVideo probe(Context context) {
        DeviceVideo device = new DeviceVideo();
        long memory = 0;
        boolean lowRam = false;
        try {
            ActivityManager manager = context.getSystemService(ActivityManager.class);
            ActivityManager.MemoryInfo info = new ActivityManager.MemoryInfo();
            manager.getMemoryInfo(info);
            memory = info.totalMem;
            lowRam = manager.isLowRamDevice();
        } catch (RuntimeException unavailable) {
            // Unknown memory: no limit from it.
        }
        device.memoryMb = (int) Math.min(Integer.MAX_VALUE, memory / (1024 * 1024));
        try {
            MediaCodecList list = new MediaCodecList(MediaCodecList.REGULAR_CODECS);
            String name = list.findDecoderForFormat(MediaFormat.createVideoFormat("video/avc", 1920, 1080));
            if (name == null) name = list.findDecoderForFormat(MediaFormat.createVideoFormat("video/avc", 1280, 720));
            MediaCodecInfo chosen = null;
            for (MediaCodecInfo info : list.getCodecInfos()) {
                if (!info.isEncoder() && info.getName().equals(name)) {
                    chosen = info;
                    break;
                }
            }
            if (chosen != null) {
                device.decoder = chosen.getName();
                device.hardware = Build.VERSION.SDK_INT >= 29 ? chosen.isHardwareAccelerated()
                                                              : !softwareName(chosen.getName());
                MediaCodecInfo.CodecCapabilities caps = chosen.getCapabilitiesForType("video/avc");
                if (Build.VERSION.SDK_INT >= 30)
                    device.lowLatency = caps.isFeatureSupported(MediaCodecInfo.CodecCapabilities.FEATURE_LowLatency);
                MediaCodecInfo.VideoCapabilities video = caps.getVideoCapabilities();
                boolean p1080at60 = sustains(video, 1920, 1080, 60);
                boolean p1080at30 = sustains(video, 1920, 1080, 30);
                boolean p720at60 = sustains(video, 1280, 720, 60);
                if (!p1080at30) device.maxHeight = 720;
                if (!p1080at60) device.maxHeightAt60 = 720;
                if (!p720at60 && !p1080at60) device.maxFps = 30;
            }
        } catch (RuntimeException unavailable) {
            // No usable list: MediaCodec picks its default decoder.
        }
        // A device Android itself calls low on memory, or without a hardware
        // decoder: its bitrate follows the network's delay instead of holding
        // the ceiling. The others keep their mode; the sessions' history
        // (decoder_history) catches those that fall behind anyway.
        device.modest = lowRam || !device.hardware;
        return device;
    }

    // Android's own software decoders.
    static boolean softwareName(String name) {
        return name.startsWith("OMX.google.") || name.startsWith("c2.android.");
    }

    // Whether the decoder keeps up with this size and rate: its measured
    // performance points (Android 10) or achievable frame rates first, then
    // what it declares.
    private static boolean sustains(MediaCodecInfo.VideoCapabilities video, int width, int height, int fps) {
        try {
            if (!video.isSizeSupported(width, height)) return false;
            if (Build.VERSION.SDK_INT >= 29) {
                List<MediaCodecInfo.VideoCapabilities.PerformancePoint> points = video.getSupportedPerformancePoints();
                if (points != null && !points.isEmpty()) {
                    MediaCodecInfo.VideoCapabilities.PerformancePoint wanted =
                        new MediaCodecInfo.VideoCapabilities.PerformancePoint(width, height, fps);
                    for (MediaCodecInfo.VideoCapabilities.PerformancePoint point : points)
                        if (point.covers(wanted)) return true;
                    return false;
                }
            }
            Range<Double> measured = video.getAchievableFrameRatesFor(width, height);
            if (measured != null) return measured.getUpper() >= fps * 0.9;
            return video.areSizeAndRateSupported(width, height, fps);
        } catch (RuntimeException unknown) {
            return true;
        }
    }

    String summary() {
        return "decoder=" + (decoder.isEmpty() ? "default" : decoder) + " hardware=" + hardware +
               " low_latency_feature=" + lowLatency + " max_height=" + maxHeight + " max_height_60=" + maxHeightAt60 +
               " max_fps=" + maxFps + " modest=" + modest + " memory_mb=" + memoryMb +
               " cores=" + Runtime.getRuntime().availableProcessors() + " sdk=" + Build.VERSION.SDK_INT +
               " hardware_name=" + Build.HARDWARE + " board=" + Build.BOARD;
    }
}
