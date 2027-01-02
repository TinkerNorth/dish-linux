// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// All-GPU LGPL/BSD Linux hardware + software video decoder for Protocol 6 screen
// streaming.
//
// Distro (.deb/.rpm) and Flatpak builds link LGPL libavcodec + libavutil and
// probe the FFmpeg priority ladder:
//   1. Vulkan Video  (AV_HWDEVICE_TYPE_VULKAN — AMD RADV/Steam Deck, Intel ANV, NVIDIA 555+, NVK)
//   2. VA-API        (AV_HWDEVICE_TYPE_VAAPI  — AMD Mesa, Intel iHD/i965, nvidia-vaapi-driver;
//                     exports zero-copy AV_PIX_FMT_DRM_PRIME DMA-BUF descriptors)
//   3. NVDEC / CUDA  (AV_HWDEVICE_TYPE_CUDA   — native NVIDIA proprietary via runtime dlopen
//                     of libnvcuvid.so.1)
//   4. V4L2-M2M      (h264_v4l2m2m / hevc_v4l2m2m — ARM Linux SBCs: RPi, Rockchip, Qualcomm, MTK)
//   5. LGPL CPU SW   (h264 / hevc, AV_CODEC_FLAG_LOW_DELAY, FF_THREAD_SLICE)
//
// Self-contained AppImage builds omit FFmpeg (DISH_USE_FFMPEG=OFF) and instead
// probe host GStreamer 1.0 hardware decoders via runtime dlopen (zero DT_NEEDED:
// vah264dec/vahevcdec, vaapih264dec/vaapihevcdec, nvh264dec/nvhevcdec,
// v4l2h264dec/v4l2hevcdec) with bundled BSD-2-Clause Cisco OpenH264 software
// H.264 decode as the guaranteed fallback.
//
// Always runtime-validates decoders before advertising codecs in viewer.video[]
// so Fedora ffmpeg-free or partial-HW hosts never claim a codec they cannot
// decode.

#pragma once

#include "core/screen/DecoderLoad.h"
#include "core/screen/StreamClock.h"
#include "core/screen/ViewerLink.h"
#include "source/screen/ScreenMediaSocket.h"
#include "source/screen/VideoFrameSurface.h"
#include "source/system/ThreadPriority.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace dish::source::screen {

enum class VideoCodecId : std::uint8_t {
    H264,
    Hevc,
    Av1,
};

enum class DecoderBackend : std::uint8_t {
    Vulkan,
    Vaapi,
    Cuda,
    V4l2M2m,
    GStreamerVa,
    GStreamerVaapi,
    GStreamerNvdec,
    GStreamerV4l2,
    Software,
};

constexpr const char* videoCodecWireName(VideoCodecId codec) noexcept {
    switch (codec) {
    case VideoCodecId::Av1:
        return "av1";
    case VideoCodecId::Hevc:
        return "hevc";
    case VideoCodecId::H264:
        return "h264";
    }
    return "h264";
}

constexpr const char* decoderBackendName(DecoderBackend backend) noexcept {
    switch (backend) {
    case DecoderBackend::Vulkan:
        return "vulkan";
    case DecoderBackend::Vaapi:
        return "vaapi";
    case DecoderBackend::Cuda:
        return "cuda";
    case DecoderBackend::V4l2M2m:
        return "v4l2-m2m";
    case DecoderBackend::GStreamerVa:
        return "gst-va";
    case DecoderBackend::GStreamerVaapi:
        return "gst-vaapi";
    case DecoderBackend::GStreamerNvdec:
        return "gst-nvdec";
    case DecoderBackend::GStreamerV4l2:
        return "gst-v4l2";
    case DecoderBackend::Software:
        return "software";
    }
    return "software";
}

struct ProbedVideoCodec {
    VideoCodecId codec = VideoCodecId::H264;
    std::string wireName;
    std::vector<DecoderBackend> backends; // Ordered highest-priority first
    bool hdr10 = false;                   // True iff HW Main10 + P010 decode probed cleanly
    bool chroma444 = false;               // True iff YUV 4:4:4 decode path supported
};

struct VideoCapabilities {
    std::vector<ProbedVideoCodec> codecs;
    std::vector<std::string> advertisedCodecs; // For POST /api/screen viewer.video[]

    bool supports(VideoCodecId codec) const noexcept {
        for (const auto& entry : codecs) {
            if (entry.codec == codec && !entry.backends.empty()) { return true; }
        }
        return false;
    }

    bool hdr10Supported(VideoCodecId codec) const noexcept {
        const ProbedVideoCodec* entry = find(codec);
        return entry != nullptr && entry->hdr10;
    }

    const ProbedVideoCodec* find(VideoCodecId codec) const noexcept {
        for (const auto& entry : codecs) {
            if (entry.codec == codec) { return &entry; }
        }
        return nullptr;
    }
};

struct OpenedVideoCodec {
    std::vector<DecoderBackend> backends; // Ordered highest-priority first
    bool hwMain10 = false;
};

struct OpenedVideoDecoders {
    OpenedVideoCodec av1;
    OpenedVideoCodec hevc;
    OpenedVideoCodec h264;
};

// Runtime-probes available LGPL hardware and software video decoders by opening
// actual codec contexts, reporting what opened without applying offer policy.
OpenedVideoDecoders probeVideoDecoders();

// Pure mapping from probed decoders to the capabilities offered in viewer.video[].
VideoCapabilities videoCapabilitiesFromOpened(const OpenedVideoDecoders& opened);

// Convenience composition: probes decoders and maps them to viewer capabilities.
VideoCapabilities probeVideoCapabilities();

// Parses "hevc" / "h265" / "h264" / "avc" into VideoCodecId.
std::optional<VideoCodecId> videoCodecFromWireName(std::string_view wireName) noexcept;

// Validates that an AVDRMFrameDescriptor's layer layout represents a strictly
// 2-plane semi-planar NV12 (NV12 or R8+GR88) or P010 (P010 or R16+GR32)
// surface, rejecting 3-plane formats such as DRM_FORMAT_YUV420.
bool validateDmaBufLayerFormats(const std::array<std::uint32_t, 4>& layerFormats,
                                const std::array<std::uint32_t, 4>& layerPlaneCounts,
                                std::size_t layerCount, bool& isP010) noexcept;

// Dedicated VideoDecode thread pulling assembled frames from DecoderLink,
// decoding with lowest-latency settings along the priority ladder, updating
// DecoderLoad (M6 BEHIND + M7 decode10us + 2 s stall watchdog + backend
// fallback), and publishing into VideoFrameExchange with zero TrackedMutex locks.
class ScreenVideoDecoder {
  public:
    struct Callbacks {
        void* context = nullptr;
        void (*requestRecoveryWake)(void* context) = nullptr;
        void (*onFatalDecoderFailure)(void* context) = nullptr;
    };

    static constexpr std::uint32_t kDefaultMaxFrameBytes = 2U * 1024U * 1024U;

    // DESK-EDGE-17: bumps DecoderLink::life, drains queued pre-reopen frames
    // returning every slot to givenBack, and invokes requestRecoveryWake (IDR)
    // so live GStreamer HDR/DMA-BUF reopens never stall on missing references.
    static std::uint32_t resetLinkForLiveReopen(dish::screen::DecoderLink& link,
                                                const Callbacks& callbacks) noexcept;

    ScreenVideoDecoder(VideoCodecId codec, const std::vector<DecoderBackend>& ladder,
                       std::uint32_t expectedFps, dish::screen::DecoderLink& link,
                       const dish::screen::StreamClock& clock, VideoFrameExchange& exchange,
                       const Callbacks& callbacks, int externalWakeFd = -1,
                       bool streamHdr10 = false,
                       std::uint32_t maxFrameBytes = kDefaultMaxFrameBytes,
                       const PriorityRequester* priority = nullptr);
    ~ScreenVideoDecoder();

    ScreenVideoDecoder(const ScreenVideoDecoder&) = delete;
    ScreenVideoDecoder& operator=(const ScreenVideoDecoder&) = delete;

    bool start();
    void stop();

    // Non-blocking wake called by ScreenMediaReceiver::wakes.frameReady.
    void wake() const noexcept { signalWakeFd(wakeFd_); }

    // Lock-free HDR10 <-> SDR hint update (Law S-1: zero one-way HDR10 latch,
    // zero locks/allocs on VideoDecode).
    void setStreamHdr10(bool enabled) noexcept {
        const bool prev = streamHdr10_.exchange(enabled, std::memory_order_acq_rel);
        if (prev != enabled && wakeFd_ >= 0) { wake(); }
    }
    bool streamHdr10() const noexcept { return streamHdr10_.load(std::memory_order_acquire); }

    DecoderBackend activeBackend() const noexcept {
        return activeBackend_.load(std::memory_order_acquire);
    }

    bool failed() const noexcept { return failed_.load(std::memory_order_acquire); }

  private:
    struct Impl;

    void run() noexcept;
    bool openAtLadderIndex(std::size_t index) noexcept;
    void closeCodec() noexcept;
    bool fallbackToNextBackend() noexcept;

    VideoCodecId codec_ = VideoCodecId::H264;
    std::vector<DecoderBackend> ladder_;
    std::size_t ladderIndex_ = 0U;
    std::uint32_t expectedFps_ = 60U;
    dish::screen::DecoderLink& link_;
    const dish::screen::StreamClock& clock_;
    VideoFrameExchange& exchange_;
    Callbacks callbacks_{};

    int wakeFd_ = -1;
    bool ownsWakeFd_ = true;
    std::atomic<bool> streamHdr10_{false};
    std::uint32_t maxFrameBytes_ = kDefaultMaxFrameBytes;
    const PriorityRequester* priority_ = nullptr;
    std::atomic<bool> stopping_{false};
    std::atomic<bool> failed_{false};
    std::atomic<DecoderBackend> activeBackend_{DecoderBackend::Software};
    std::thread thread_;
    Impl* impl_ = nullptr;
};

} // namespace dish::source::screen
