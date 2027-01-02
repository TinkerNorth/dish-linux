// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/ScreenVideoDecoder.h"

#include "core/screen/HdrColorMath.h"
#include "core/thread/MpscQueue.h"
#include "architecture/TrackedMutex.h"
#include "source/screen/GStreamerHwDecoder.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#ifdef DISH_HAS_FFMPEG
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_drm.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
#include <libavutil/pixfmt.h>
}
#endif

#ifdef DISH_HAS_OPENH264
#include <wels/codec_api.h>
#endif

namespace dish::source::screen {

namespace {

constexpr int kWatchdogPollMs = 100;
constexpr std::size_t kMaxConsecutiveErrorsBeforeFallback = 16;
constexpr std::uint32_t kFpsWindowFrames = 16;
// Bounded 1 ms initial pull instead of 15 ms blocking stall (D-101 P0-L1).
constexpr std::uint64_t kGstFirstPullTimeoutNs = 1'000'000ULL;
#ifdef DISH_HAS_FFMPEG
constexpr std::size_t kInputBufferPadding = AV_INPUT_BUFFER_PADDING_SIZE;
#else
constexpr std::size_t kInputBufferPadding = 64U;
#endif

GstCodecKind toGstCodecKind(VideoCodecId codec) noexcept {
    switch (codec) {
    case VideoCodecId::Av1:
        return GstCodecKind::Av1;
    case VideoCodecId::Hevc:
        return GstCodecKind::Hevc;
    case VideoCodecId::H264:
        return GstCodecKind::H264;
    }
    return GstCodecKind::H264;
}

std::optional<GstHwBackendKind> toGstBackendKind(DecoderBackend backend) noexcept {
    switch (backend) {
    case DecoderBackend::GStreamerVa:
        return GstHwBackendKind::Va;
    case DecoderBackend::GStreamerVaapi:
        return GstHwBackendKind::Vaapi;
    case DecoderBackend::GStreamerNvdec:
        return GstHwBackendKind::Nvdec;
    case DecoderBackend::GStreamerV4l2:
        return GstHwBackendKind::V4l2;
    case DecoderBackend::Vulkan:
    case DecoderBackend::Vaapi:
    case DecoderBackend::Cuda:
    case DecoderBackend::V4l2M2m:
    case DecoderBackend::Software:
        return std::nullopt;
    }
    return std::nullopt;
}

#if defined(DISH_HAS_FFMPEG) || defined(DISH_HAS_OPENH264)
bool copyI420ToNv12(const std::uint8_t* ySrc, int yLinesize, const std::uint8_t* uSrc,
                    int uLinesize, const std::uint8_t* vSrc, int vLinesize, int w, int h,
                    VideoFrame& dst) noexcept {
    if (w <= 0 || h <= 0 || ySrc == nullptr || uSrc == nullptr || vSrc == nullptr ||
        yLinesize < w) {
        return false;
    }

    const auto uw = static_cast<std::uint32_t>(w);
    const auto uh = static_cast<std::uint32_t>(h);
    const std::uint32_t uvW = (uw + 1U) / 2U;
    const std::uint32_t uvH = (uh + 1U) / 2U;
    if (uLinesize < static_cast<int>(uvW) || vLinesize < static_cast<int>(uvW)) { return false; }

    dst.dmaBuf.reset();
    dst.format = VideoPixelFormat::Nv12;
    dst.yStride = uw;
    dst.uvStride = uvW * 2U;
    dst.yPlane.resize(static_cast<std::size_t>(dst.yStride) * static_cast<std::size_t>(uh));
    dst.uvPlane.resize(static_cast<std::size_t>(dst.uvStride) * static_cast<std::size_t>(uvH));

    for (std::uint32_t row = 0U; row < uh; ++row) {
        std::memcpy(
            dst.yPlane.data() +
                (static_cast<std::size_t>(row) * static_cast<std::size_t>(dst.yStride)),
            ySrc + (static_cast<std::ptrdiff_t>(row) * static_cast<std::ptrdiff_t>(yLinesize)), uw);
    }
    for (std::uint32_t row = 0U; row < uvH; ++row) {
        const std::uint8_t* uRow =
            uSrc + (static_cast<std::ptrdiff_t>(row) * static_cast<std::ptrdiff_t>(uLinesize));
        const std::uint8_t* vRow =
            vSrc + (static_cast<std::ptrdiff_t>(row) * static_cast<std::ptrdiff_t>(vLinesize));
        std::uint8_t* uvOut = dst.uvPlane.data() + (static_cast<std::size_t>(row) *
                                                    static_cast<std::size_t>(dst.uvStride));
        for (std::uint32_t col = 0U; col < uvW; ++col) {
            const std::size_t dstIdx = static_cast<std::size_t>(col) * 2U;
            uvOut[dstIdx] = uRow[col];
            uvOut[dstIdx + 1U] = vRow[col];
        }
    }
    return true;
}
#endif

int computePollTimeoutMs(const dish::screen::DecoderLoad& load, std::uint64_t nowUs) noexcept {
    const std::uint64_t nextUs = load.nextUs();
    if (nextUs == dish::screen::DecoderLoad::kNever) { return kWatchdogPollMs; }
    if (nextUs <= nowUs) { return 1; }
    const std::uint64_t deltaMs = (nextUs - nowUs + 999ULL) / 1'000ULL;
    return static_cast<int>(
        std::clamp<std::uint64_t>(deltaMs, 1ULL, static_cast<std::uint64_t>(kWatchdogPollMs)));
}

#ifdef DISH_HAS_OPENH264

struct OpenedOpenH264 {
    ISVCDecoder* decoder = nullptr;

    void reset() noexcept {
        if (decoder != nullptr) {
            decoder->Uninitialize();
            WelsDestroyDecoder(decoder);
            decoder = nullptr;
        }
    }
};

bool tryOpenOpenH264(VideoCodecId codecId, OpenedOpenH264& out) noexcept {
    out.reset();
    if (codecId != VideoCodecId::H264) { return false; }

    ISVCDecoder* dec = nullptr;
    if (WelsCreateDecoder(&dec) != 0 || dec == nullptr) { return false; }

    SDecodingParam param{};
    param.sVideoProperty.size = static_cast<unsigned int>(sizeof(param.sVideoProperty));
    param.sVideoProperty.eVideoBsType = VIDEO_BITSTREAM_AVC;
    param.eEcActiveIdc = ERROR_CON_SLICE_COPY;
    param.bParseOnly = false;
    if (dec->Initialize(&param) != cmResultSuccess) {
        WelsDestroyDecoder(dec);
        return false;
    }

    int traceLevel = WELS_LOG_QUIET;
    dec->SetOption(DECODER_OPTION_TRACE_LEVEL, &traceLevel);
    // Keep OpenH264's default synchronous single-thread decode (m_iThreadCount = 0)
    // on our dedicated VideoDecode thread: avoids frame-level buffering latency
    // and OpenH264's WelsThreadCreate SCHED_FIFO call that aborts on glibc 2.34+.

    out.decoder = dec;
    return true;
}

#endif // DISH_HAS_OPENH264

#ifdef DISH_HAS_FFMPEG

constexpr int kAvErrorEagain = -EAGAIN;
constexpr unsigned kAvErrorEofTag =
    static_cast<unsigned>('E') | (static_cast<unsigned>('O') << 8U) |
    (static_cast<unsigned>('F') << 16U) | (static_cast<unsigned>(' ') << 24U);
constexpr int kAvErrorEof = -static_cast<int>(kAvErrorEofTag);
constexpr std::int64_t kAvNoPtsValue = static_cast<std::int64_t>(UINT64_C(0x8000000000000000));
constexpr int kVaapiExtraHwFrames = 4;

AVCodecID toAvCodecId(VideoCodecId codec) noexcept {
    switch (codec) {
    case VideoCodecId::Av1:
        return AV_CODEC_ID_AV1;
    case VideoCodecId::Hevc:
        return AV_CODEC_ID_HEVC;
    case VideoCodecId::H264:
        return AV_CODEC_ID_H264;
    }
    return AV_CODEC_ID_H264;
}

const char* v4l2DecoderName(VideoCodecId codec) noexcept {
    switch (codec) {
    case VideoCodecId::Av1:
        return "av1_v4l2m2m";
    case VideoCodecId::Hevc:
        return "hevc_v4l2m2m";
    case VideoCodecId::H264:
        return "h264_v4l2m2m";
    }
    return "h264_v4l2m2m";
}

bool hasNvidiaCuvidRuntime() noexcept {
    void* handle = ::dlopen("libnvcuvid.so.1", RTLD_LAZY | RTLD_LOCAL);
    if (handle == nullptr) { return false; }
    ::dlclose(handle);
    return true;
}

bool isValidHwDeviceType(AVHWDeviceType type) noexcept { return type != AV_HWDEVICE_TYPE_NONE; }

AVHWDeviceType hwDeviceTypeFor(DecoderBackend backend) noexcept {
    switch (backend) {
    case DecoderBackend::Vulkan:
        return av_hwdevice_find_type_by_name("vulkan");
    case DecoderBackend::Vaapi:
        return AV_HWDEVICE_TYPE_VAAPI;
    case DecoderBackend::Cuda:
        return AV_HWDEVICE_TYPE_CUDA;
    case DecoderBackend::V4l2M2m:
    case DecoderBackend::GStreamerVa:
    case DecoderBackend::GStreamerVaapi:
    case DecoderBackend::GStreamerNvdec:
    case DecoderBackend::GStreamerV4l2:
    case DecoderBackend::Software:
        return AV_HWDEVICE_TYPE_NONE;
    }
    return AV_HWDEVICE_TYPE_NONE;
}

AVPixelFormat hwPixelFormatFor(DecoderBackend backend) noexcept {
    switch (backend) {
    case DecoderBackend::Vulkan:
        return AV_PIX_FMT_VULKAN;
    case DecoderBackend::Vaapi:
        return AV_PIX_FMT_VAAPI;
    case DecoderBackend::Cuda:
        return AV_PIX_FMT_CUDA;
    case DecoderBackend::V4l2M2m:
        return AV_PIX_FMT_DRM_PRIME;
    case DecoderBackend::GStreamerVa:
    case DecoderBackend::GStreamerVaapi:
    case DecoderBackend::GStreamerNvdec:
    case DecoderBackend::GStreamerV4l2:
    case DecoderBackend::Software:
        return AV_PIX_FMT_NONE;
    }
    return AV_PIX_FMT_NONE;
}

bool codecSupportsHwType(const AVCodec* codec, AVHWDeviceType type) noexcept {
    if (codec == nullptr || !isValidHwDeviceType(type)) { return false; }
    for (int i = 0;; ++i) {
        const AVCodecHWConfig* cfg = avcodec_get_hw_config(codec, i);
        if (cfg == nullptr) { break; }
        if ((static_cast<unsigned>(cfg->methods) &
             static_cast<unsigned>(AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)) != 0U &&
            cfg->device_type == type) {
            return true;
        }
    }
    return false;
}

struct HwFormatState {
    AVPixelFormat wanted = AV_PIX_FMT_NONE;
    bool rejected = false;
};

AVPixelFormat selectHwFormatCallback(AVCodecContext* ctx, const AVPixelFormat* pixFmts) noexcept {
    auto* state = static_cast<HwFormatState*>(ctx->opaque);
    if (state == nullptr || pixFmts == nullptr) { return AV_PIX_FMT_NONE; }
    for (const AVPixelFormat* p = pixFmts; *p != AV_PIX_FMT_NONE; ++p) {
        if (*p == state->wanted) { return *p; }
    }
    // Reject the hardware backend instead of silently falling back to 1-thread
    // CPU software decode on graphics-only Vulkan or partial-HW GPUs.
    state->rejected = true;
    return AV_PIX_FMT_NONE;
}

struct OpenedCodec {
    AVCodecContext* ctx = nullptr;
    AVBufferRef* hwDevice = nullptr;
    std::unique_ptr<HwFormatState> hwState;
    DecoderBackend backend = DecoderBackend::Software;

    void reset() noexcept {
        if (ctx != nullptr) { avcodec_free_context(&ctx); }
        if (hwDevice != nullptr) { av_buffer_unref(&hwDevice); }
        hwState.reset();
    }
};

// Minimal valid 16x16 H.264 Baseline Annex-B SPS + PPS + I_PCM IDR slice used
// to probe whether a Vulkan GPU actually exposes Vulkan Video decode queues
// (FFmpeg defers Vulkan Video queue checks until parsing the first SPS).
std::vector<std::uint8_t> makeH264ProbePacket() {
    std::vector<std::uint8_t> out = {
        0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0xC0, 0x0A, 0xDD, 0xC4, 0x00, 0x00, 0x00, 0x01,
        0x68, 0xCE, 0x38, 0x80, 0x00, 0x00, 0x00, 0x01, 0x65, 0x88, 0x84, 0x86, 0x80,
    };
    out.insert(out.end(), 256U, 0x80U);
    out.insert(out.end(), 64U, 0x80U);
    out.insert(out.end(), 64U, 0x80U);
    out.push_back(0x80U);
    return out;
}

// Minimal valid 16x16 HEVC Main Annex-B VPS + SPS + PPS + IDR_W_RADL slice
// used to probe whether a Vulkan GPU exposes VK_KHR_video_decode_h265.
std::vector<std::uint8_t> makeHevcProbePacket() {
    return {
        // VPS (NAL type 32)
        0x00,
        0x00,
        0x00,
        0x01,
        0x40,
        0x01,
        0x0C,
        0x01,
        0xFF,
        0xFF,
        0x01,
        0x60,
        0x00,
        0x00,
        0x03,
        0x00,
        0x90,
        0x00,
        0x00,
        0x03,
        0x00,
        0x00,
        0x03,
        0x00,
        0x3C,
        0x95,
        0x98,
        0x09,
        // SPS (NAL type 33): 16x16, Main profile, 8-bit 4:2:0
        0x00,
        0x00,
        0x00,
        0x01,
        0x42,
        0x01,
        0x01,
        0x01,
        0x60,
        0x00,
        0x00,
        0x03,
        0x00,
        0x90,
        0x00,
        0x00,
        0x03,
        0x00,
        0x00,
        0x03,
        0x00,
        0x3C,
        0xA0,
        0x20,
        0x20,
        0x20,
        0x59,
        0x65,
        0x95,
        0x9A,
        0x49,
        0x32,
        0xBC,
        0x04,
        0x04,
        0x00,
        0x00,
        0x03,
        0x00,
        0x04,
        0x00,
        0x00,
        0x03,
        0x00,
        0xF0,
        0x20,
        // PPS (NAL type 34)
        0x00,
        0x00,
        0x00,
        0x01,
        0x44,
        0x01,
        0xC1,
        0x73,
        0xD1,
        0x89,
        // IDR_W_RADL (NAL type 19)
        0x00,
        0x00,
        0x00,
        0x01,
        0x26,
        0x01,
        0xAF,
        0x08,
        0x40,
        0x2A,
        0x80,
        0x00,
        0x00,
        0x03,
        0x00,
        0x00,
        0x03,
        0x00,
        0x00,
        0x10,
    };
}

// Minimal valid 16x16 HEVC Main10 (10-bit 4:2:0, BT.2020 + SMPTE ST 2084 PQ
// VUI) Annex-B VPS + SPS + PPS + IDR_N_LP slice used to probe whether a Linux
// hardware decoder (Vulkan Video / VA-API / NVDEC) supports HEVC Main10 + P010.
std::vector<std::uint8_t> makeHevcMain10ProbePacket() {
    return {
        0x00, 0x00, 0x00, 0x01, 0x40, 0x01, 0x0C, 0x01, 0xFF, 0xFF, 0x02, 0x20, 0x00, 0x00,
        0x03, 0x00, 0x90, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x1E, 0x95, 0x98, 0x09,
        0x00, 0x00, 0x00, 0x01, 0x42, 0x01, 0x01, 0x02, 0x20, 0x00, 0x00, 0x03, 0x00, 0x90,
        0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x1E, 0xA0, 0x88, 0x44, 0xD9, 0x65, 0x66,
        0xAB, 0xCA, 0xF0, 0x16, 0xA1, 0x22, 0x01, 0x20, 0x80, 0x00, 0x00, 0x03, 0x00, 0x80,
        0x00, 0x00, 0x0C, 0x84, 0x00, 0x00, 0x00, 0x01, 0x44, 0x01, 0xC1, 0x73, 0xD0, 0x89,
        0x00, 0x00, 0x00, 0x01, 0x28, 0x01, 0xAF, 0x1D, 0x80, 0xEE, 0x23, 0x8C, 0x24,
    };
}

// Minimal valid 64x64 AV1 Profile 0 (8-bit 4:2:0) OBU stream (Temporal
// Delimiter + reduced_still_picture Sequence Header + Frame Header) used to
// trigger FFmpeg av1dec::get_pixel_format() and validate Vulkan / VA-API AV1
// hardware decode support (eliminates RDNA 2 Vulkan AV1 false positives).
std::vector<std::uint8_t> makeAv1ProbePacket() {
    return {
        // OBU_TEMPORAL_DELIMITER (size 0)
        0x12,
        0x00,
        // OBU_SEQUENCE_HEADER (size 6): profile=0, still=1, reduced=1, 64x64, 8-bit 4:2:0
        0x0A,
        0x06,
        0x18,
        0x15,
        0x7F,
        0xFC,
        0x00,
        0x08,
        // OBU_FRAME_HEADER (size 5): render_diff=0, uniform 1x1 tile, q=64, no loop filter
        0x1A,
        0x05,
        0x50,
        0x00,
        0x00,
        0x00,
        0x20,
    };
}

// Minimal valid 64x64 AV1 Profile 0 Main10 (10-bit 4:2:0, BT.2020 + SMPTE ST
// 2084 PQ color config) OBU stream for hardware 10-bit AV1 probing.
std::vector<std::uint8_t> makeAv1Main10ProbePacket() {
    return {
        // OBU_TEMPORAL_DELIMITER (size 0)
        0x12,
        0x00,
        // OBU_SEQUENCE_HEADER (size 9): profile=0, still=1, reduced=1, 64x64, 10-bit BT.2020 PQ
        0x0A,
        0x09,
        0x18,
        0x15,
        0x7F,
        0xFC,
        0x0A,
        0x12,
        0x20,
        0x12,
        0x08,
        // OBU_FRAME_HEADER (size 5): render_diff=0, uniform 1x1 tile, q=64, no loop filter
        0x1A,
        0x05,
        0x50,
        0x00,
        0x00,
        0x00,
        0x20,
    };
}

bool probeHwPacketDecode(OpenedCodec& probe, std::vector<std::uint8_t> data) noexcept {
    if (probe.ctx == nullptr || probe.hwState == nullptr) { return false; }
    data.resize(data.size() + AV_INPUT_BUFFER_PADDING_SIZE, 0U);

    AVPacket* pkt = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    if (pkt == nullptr || frame == nullptr) {
        if (pkt != nullptr) { av_packet_free(&pkt); }
        if (frame != nullptr) { av_frame_free(&frame); }
        return false;
    }

    pkt->data = data.data();
    pkt->size = static_cast<int>(data.size() - AV_INPUT_BUFFER_PADDING_SIZE);
    const int sendRc = avcodec_send_packet(probe.ctx, pkt);
    bool ok = (sendRc == 0) && !probe.hwState->rejected && (probe.ctx->hw_frames_ctx != nullptr);
    if (ok) {
        const int recvRc = avcodec_receive_frame(probe.ctx, frame);
        if (recvRc < 0 && recvRc != kAvErrorEagain && recvRc != kAvErrorEof) { ok = false; }
        if (probe.hwState->rejected) { ok = false; }
    }

    av_frame_free(&frame);
    av_packet_free(&pkt);
    return ok;
}

bool probeVulkanDecodeSupport(VideoCodecId codecId, OpenedCodec& probe) noexcept {
    std::vector<std::uint8_t> data;
    if (codecId == VideoCodecId::Av1) {
        data = makeAv1ProbePacket();
    } else if (codecId == VideoCodecId::Hevc) {
        data = makeHevcProbePacket();
    } else {
        data = makeH264ProbePacket();
    }
    return probeHwPacketDecode(probe, std::move(data));
}

bool tryOpenBackend(VideoCodecId codecId, DecoderBackend backend, OpenedCodec& out) noexcept {
    out.reset();
    if (toGstBackendKind(backend).has_value()) { return false; }

    const AVCodec* decoder = nullptr;
    if (backend == DecoderBackend::V4l2M2m) {
        decoder = avcodec_find_decoder_by_name(v4l2DecoderName(codecId));
    } else {
        decoder = avcodec_find_decoder(toAvCodecId(codecId));
    }
    if (decoder == nullptr) { return false; }

    AVBufferRef* hwDev = nullptr;
    AVPixelFormat hwPixFmt = AV_PIX_FMT_NONE;
    if (backend == DecoderBackend::Vulkan || backend == DecoderBackend::Vaapi ||
        backend == DecoderBackend::Cuda) {
        if (backend == DecoderBackend::Cuda && !hasNvidiaCuvidRuntime()) { return false; }
        const AVHWDeviceType devType = hwDeviceTypeFor(backend);
        if (!isValidHwDeviceType(devType) || !codecSupportsHwType(decoder, devType)) {
            return false;
        }
        if (av_hwdevice_ctx_create(&hwDev, devType, nullptr, nullptr, 0) < 0 || hwDev == nullptr) {
            return false;
        }
        hwPixFmt = hwPixelFormatFor(backend);
    }

    AVCodecContext* ctx = avcodec_alloc_context3(decoder);
    if (ctx == nullptr) {
        if (hwDev != nullptr) { av_buffer_unref(&hwDev); }
        return false;
    }

    ctx->flags = static_cast<int>(static_cast<unsigned>(ctx->flags) |
                                  static_cast<unsigned>(AV_CODEC_FLAG_LOW_DELAY));
    ctx->flags2 = static_cast<int>(static_cast<unsigned>(ctx->flags2) |
                                   static_cast<unsigned>(AV_CODEC_FLAG2_FAST));
    ctx->err_recognition = 0;

    std::unique_ptr<HwFormatState> hwState;
    if (hwDev != nullptr) {
        hwState = std::make_unique<HwFormatState>();
        hwState->wanted = hwPixFmt;
        ctx->hw_device_ctx = av_buffer_ref(hwDev);
        ctx->opaque = hwState.get();
        ctx->get_format = &selectHwFormatCallback;
        ctx->thread_count = 1;
        if (backend == DecoderBackend::Vaapi) {
            // Retain enough VA-API decode surfaces for VideoFrameExchange
            // triple-buffering plus one previous frame in GPU flight.
            ctx->extra_hw_frames = kVaapiExtraHwFrames;
        }
    } else if (backend == DecoderBackend::Software) {
        const unsigned hwThreads = std::thread::hardware_concurrency();
        ctx->thread_type = FF_THREAD_SLICE;
        ctx->thread_count = static_cast<int>(std::clamp(hwThreads, 1U, 4U));
    }

    if (avcodec_open2(ctx, decoder, nullptr) < 0) {
        avcodec_free_context(&ctx);
        if (hwDev != nullptr) { av_buffer_unref(&hwDev); }
        return false;
    }

    out.ctx = ctx;
    out.hwDevice = hwDev;
    out.hwState = std::move(hwState);
    out.backend = backend;
    return true;
}

// Pre-allocated pool of AVFrame shells for zero-copy DRM_PRIME DMA-BUF export.
// Eliminates per-frame av_frame_alloc() + std::shared_ptr allocations on the
// VideoDecode thread and recycles retired slots back over a lock-free ring so
// the Qt render thread never calls av_frame_free() in steady state.
class DmaBufFramePool {
  public:
    static constexpr std::size_t kPoolSize = 8U;

    DmaBufFramePool() noexcept : epoch_(nextDmaBufPoolEpoch()) {
        for (std::uint32_t i = 0U; i < static_cast<std::uint32_t>(kPoolSize); ++i) {
            shells_[i] = av_frame_alloc();
            if (shells_[i] != nullptr) { freeSlots_[freeCount_++] = i; }
        }
    }

    std::uint64_t epoch() const noexcept { return epoch_; }

    ~DmaBufFramePool() noexcept {
        for (AVFrame*& shell : shells_) {
            if (shell != nullptr) { av_frame_free(&shell); }
        }
    }

    DmaBufFramePool(const DmaBufFramePool&) = delete;
    DmaBufFramePool& operator=(const DmaBufFramePool&) = delete;
    DmaBufFramePool(DmaBufFramePool&&) = delete;
    DmaBufFramePool& operator=(DmaBufFramePool&&) = delete;

    // Called exclusively on the VideoDecode thread.
    bool acquireForExport(const AVFrame* hwFrame, AVFrame*& outFrame,
                          DmaBufLease& outLease) noexcept {
        outFrame = nullptr;
        outLease.reset();
        reclaimReturned();
        if (freeCount_ == 0U) { return false; }

        const std::uint32_t idx = freeSlots_[--freeCount_];
        AVFrame* shell = shells_[idx];
        av_frame_unref(shell);

        bool mapped = false;
        if (hwFrame->format == AV_PIX_FMT_DRM_PRIME) {
            mapped = av_frame_ref(shell, hwFrame) >= 0;
        } else if (hwFrame->format == AV_PIX_FMT_VAAPI) {
            shell->format = AV_PIX_FMT_DRM_PRIME;
            mapped = av_hwframe_map(shell, hwFrame, AV_HWFRAME_MAP_READ) == 0;
        }
        if (!mapped || shell->data[0] == nullptr) {
            av_frame_unref(shell);
            freeSlots_[freeCount_++] = idx;
            return false;
        }

        slotRefs_[idx].store(1U, std::memory_order_release);
        liveOwners_.fetch_add(1U, std::memory_order_relaxed);
        outFrame = shell;
        outLease = DmaBufLease{this, idx, &retainSlot, &releaseSlot};
        return true;
    }

    // Called by the decoder on close/fallback; destroys the pool immediately if
    // no leases remain in GPU flight, otherwise defers destruction to the last
    // lease release.
    void detachDecoder() noexcept {
        if (liveOwners_.fetch_sub(1U, std::memory_order_acq_rel) == 1U) { delete this; }
    }

  private:
    void reclaimReturned() noexcept {
        while (const std::optional<std::uint32_t> slot = returned_.tryPop()) {
            const std::uint32_t idx = *slot;
            if (idx < static_cast<std::uint32_t>(kPoolSize) && shells_[idx] != nullptr) {
                av_frame_unref(shells_[idx]);
                if (freeCount_ < kPoolSize) { freeSlots_[freeCount_++] = idx; }
            }
        }
    }

    static void retainSlot(void* rawPool, std::uint32_t idx) noexcept {
        auto* pool = static_cast<DmaBufFramePool*>(rawPool);
        pool->slotRefs_[idx].fetch_add(1U, std::memory_order_relaxed);
    }

    static void releaseSlot(void* rawPool, std::uint32_t idx) noexcept {
        auto* pool = static_cast<DmaBufFramePool*>(rawPool);
        if (pool->slotRefs_[idx].fetch_sub(1U, std::memory_order_acq_rel) != 1U) { return; }
        // Capacity 16 exceeds kPoolSize (8), so push always succeeds immediately.
        static_cast<void>(pool->returned_.push([idx](std::uint32_t& dst) { dst = idx; }));
        if (pool->liveOwners_.fetch_sub(1U, std::memory_order_acq_rel) == 1U) { delete pool; }
    }

    std::array<AVFrame*, kPoolSize> shells_{};
    std::array<std::atomic<std::uint32_t>, kPoolSize> slotRefs_{};
    std::array<std::uint32_t, kPoolSize> freeSlots_{};
    std::size_t freeCount_ = 0U;
    dish::thread::MpscQueue<std::uint32_t, 16> returned_;
    // 1 for the decoder owner + 1 per leased slot currently alive.
    std::atomic<std::uint32_t> liveOwners_{1U};
    std::uint64_t epoch_ = 0ULL;
};

// Attempts zero-copy DRM_PRIME DMA-BUF export from a hardware AVFrame (VA-API
// or V4L2-M2M). Attaches a pooled zero-alloc DmaBufLease inside DmaBufSurface
// so FFmpeg's decoder pool never overwrites the surface while Qt renders it.
bool exportDmaBuf(const AVFrame* hwFrame, DmaBufFramePool* pool, VideoFrame& dst) noexcept {
    if (pool == nullptr) { return false; }
    AVFrame* ownedDrmFrame = nullptr;
    DmaBufLease lease;
    if (!pool->acquireForExport(hwFrame, ownedDrmFrame, lease)) { return false; }

    const auto* desc = reinterpret_cast<const AVDRMFrameDescriptor*>(ownedDrmFrame->data[0]);
    if (desc->nb_objects <= 0 || desc->nb_layers <= 0 || desc->nb_layers > 4) { return false; }

    std::array<std::uint32_t, 4> layerFormats{};
    std::array<std::uint32_t, 4> layerPlaneCounts{};
    const auto layerCount = static_cast<std::size_t>(desc->nb_layers);
    for (std::size_t li = 0U; li < layerCount; ++li) {
        layerFormats[li] = desc->layers[li].format;
        layerPlaneCounts[li] = static_cast<std::uint32_t>(std::max(0, desc->layers[li].nb_planes));
    }

    bool isP010 = false;
    if (!validateDmaBufLayerFormats(layerFormats, layerPlaneCounts, layerCount, isP010)) {
        return false;
    }

    DmaBufSurface surface;
    surface.codedWidth = static_cast<std::uint32_t>(std::max(0, ownedDrmFrame->width));
    surface.codedHeight = static_cast<std::uint32_t>(std::max(0, ownedDrmFrame->height));
    surface.poolEpoch = pool->epoch();
    if (hwFrame->format == AV_PIX_FMT_VAAPI) {
        const auto vaSurface =
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(hwFrame->data[3]));
        surface.surfaceId = vaSurface != 0ULL ? vaSurface : dmaBufFdSurfaceId(desc->objects[0].fd);
    } else {
        surface.surfaceId = dmaBufFdSurfaceId(desc->objects[0].fd);
    }
    surface.lease = std::move(lease);

    std::uint32_t outPlane = 0U;
    for (int li = 0; li < desc->nb_layers && outPlane < 2U; ++li) {
        const AVDRMLayerDescriptor& layer = desc->layers[li];
        for (int pi = 0; pi < layer.nb_planes && outPlane < 2U; ++pi) {
            const AVDRMPlaneDescriptor& plane = layer.planes[pi];
            if (plane.object_index < 0 || plane.object_index >= desc->nb_objects ||
                plane.pitch <= 0) {
                return false;
            }
            const AVDRMObjectDescriptor& obj = desc->objects[plane.object_index];
            if (obj.fd < 0) { return false; }
            const int dupFd = ::fcntl(obj.fd, F_DUPFD_CLOEXEC, 0);
            if (dupFd < 0) { return false; }
            DmaBufPlane& dstPlane = surface.planes[outPlane];
            dstPlane.fd = dupFd;
            dstPlane.offset = static_cast<std::uint32_t>(std::max<std::ptrdiff_t>(0, plane.offset));
            dstPlane.stride = static_cast<std::uint32_t>(plane.pitch);
            dstPlane.modifier = obj.format_modifier;
            if (outPlane == 0U) {
                dstPlane.drmFormat = isP010 ? kDrmFormatR16 : kDrmFormatR8;
            } else {
                dstPlane.drmFormat = isP010 ? kDrmFormatGr1616 : kDrmFormatGr88;
            }
            ++outPlane;
        }
    }

    if (outPlane != 2U) { return false; }
    surface.planeCount = outPlane;
    surface.drmFourcc = isP010 ? kDrmFormatP010 : kDrmFormatNv12;
    dst.format = isP010 ? VideoPixelFormat::P010 : VideoPixelFormat::Nv12;
    dst.dmaBuf = std::move(surface);
    return true;
}

// Copies a software or transferred AVFrame into tightly packed NV12 or P010
// CPU planes inside the pre-allocated triple-buffer slot.
bool copyCpuPlanes(const AVFrame* swFrame, VideoFrame& dst) noexcept {
    const int w = swFrame->width;
    const int h = swFrame->height;
    if (w <= 0 || h <= 0) { return false; }

    dst.dmaBuf.reset();
    const auto uw = static_cast<std::uint32_t>(w);
    const auto uh = static_cast<std::uint32_t>(h);
    const std::uint32_t uvW = (uw + 1U) / 2U;
    const std::uint32_t uvH = (uh + 1U) / 2U;

    if (swFrame->format == AV_PIX_FMT_NV12) {
        dst.format = VideoPixelFormat::Nv12;
        dst.yStride = uw;
        dst.uvStride = uvW * 2U;
        dst.yPlane.resize(static_cast<std::size_t>(dst.yStride) * uh);
        dst.uvPlane.resize(static_cast<std::size_t>(dst.uvStride) * uvH);
        for (std::uint32_t row = 0; row < uh; ++row) {
            std::memcpy(
                dst.yPlane.data() + (static_cast<std::size_t>(row) * dst.yStride),
                swFrame->data[0] + (static_cast<std::ptrdiff_t>(row) * swFrame->linesize[0]), uw);
        }
        for (std::uint32_t row = 0; row < uvH; ++row) {
            std::memcpy(dst.uvPlane.data() + (static_cast<std::size_t>(row) * dst.uvStride),
                        swFrame->data[1] +
                            (static_cast<std::ptrdiff_t>(row) * swFrame->linesize[1]),
                        dst.uvStride);
        }
        return true;
    }

    if (swFrame->format == AV_PIX_FMT_YUV420P || swFrame->format == AV_PIX_FMT_YUVJ420P) {
        return copyI420ToNv12(swFrame->data[0], swFrame->linesize[0], swFrame->data[1],
                              swFrame->linesize[1], swFrame->data[2], swFrame->linesize[2], w, h,
                              dst);
    }

    if (swFrame->format == AV_PIX_FMT_P010LE) {
        dst.format = VideoPixelFormat::P010;
        dst.yStride = uw * 2U;
        dst.uvStride = uvW * 4U;
        dst.yPlane.resize(static_cast<std::size_t>(dst.yStride) * uh);
        dst.uvPlane.resize(static_cast<std::size_t>(dst.uvStride) * uvH);
        for (std::uint32_t row = 0; row < uh; ++row) {
            std::memcpy(dst.yPlane.data() + (static_cast<std::size_t>(row) * dst.yStride),
                        swFrame->data[0] +
                            (static_cast<std::ptrdiff_t>(row) * swFrame->linesize[0]),
                        dst.yStride);
        }
        for (std::uint32_t row = 0; row < uvH; ++row) {
            std::memcpy(dst.uvPlane.data() + (static_cast<std::size_t>(row) * dst.uvStride),
                        swFrame->data[1] +
                            (static_cast<std::ptrdiff_t>(row) * swFrame->linesize[1]),
                        dst.uvStride);
        }
        return true;
    }

    if (swFrame->format == AV_PIX_FMT_YUV420P10LE) {
        dst.format = VideoPixelFormat::P010;
        dst.yStride = uw * 2U;
        dst.uvStride = uvW * 4U;
        dst.yPlane.resize(static_cast<std::size_t>(dst.yStride) * uh);
        dst.uvPlane.resize(static_cast<std::size_t>(dst.uvStride) * uvH);
        for (std::uint32_t row = 0; row < uh; ++row) {
            const auto* srcY = reinterpret_cast<const std::uint16_t*>(
                swFrame->data[0] + (static_cast<std::ptrdiff_t>(row) * swFrame->linesize[0]));
            auto* outY = reinterpret_cast<std::uint16_t*>(
                dst.yPlane.data() + (static_cast<std::size_t>(row) * dst.yStride));
            for (std::uint32_t col = 0; col < uw; ++col) {
                outY[col] = static_cast<std::uint16_t>(static_cast<std::uint32_t>(srcY[col]) << 6U);
            }
        }
        for (std::uint32_t row = 0; row < uvH; ++row) {
            const auto* srcU = reinterpret_cast<const std::uint16_t*>(
                swFrame->data[1] + (static_cast<std::ptrdiff_t>(row) * swFrame->linesize[1]));
            const auto* srcV = reinterpret_cast<const std::uint16_t*>(
                swFrame->data[2] + (static_cast<std::ptrdiff_t>(row) * swFrame->linesize[2]));
            auto* outUv = reinterpret_cast<std::uint16_t*>(
                dst.uvPlane.data() + (static_cast<std::size_t>(row) * dst.uvStride));
            for (std::uint32_t col = 0; col < uvW; ++col) {
                const std::size_t dstIdx = static_cast<std::size_t>(col) * 2U;
                outUv[dstIdx] =
                    static_cast<std::uint16_t>(static_cast<std::uint32_t>(srcU[col]) << 6U);
                outUv[dstIdx + 1U] =
                    static_cast<std::uint16_t>(static_cast<std::uint32_t>(srcV[col]) << 6U);
            }
        }
        return true;
    }

    // YUV 4:4:4 (8-bit and 10-bit) Desktop Mode decode support: downsample 2x2
    // chroma cleanly into NV12 / P010 planes when the shader path expects
    // semi-planar Y+UV textures without dropping the frame.
    if (swFrame->format == AV_PIX_FMT_YUV444P || swFrame->format == AV_PIX_FMT_YUVJ444P) {
        dst.format = VideoPixelFormat::Nv12;
        dst.yStride = uw;
        dst.uvStride = uvW * 2U;
        dst.yPlane.resize(static_cast<std::size_t>(dst.yStride) * uh);
        dst.uvPlane.resize(static_cast<std::size_t>(dst.uvStride) * uvH);
        for (std::uint32_t row = 0; row < uh; ++row) {
            std::memcpy(
                dst.yPlane.data() + (static_cast<std::size_t>(row) * dst.yStride),
                swFrame->data[0] + (static_cast<std::ptrdiff_t>(row) * swFrame->linesize[0]), uw);
        }
        for (std::uint32_t row = 0; row < uvH; ++row) {
            const std::uint32_t srcRow = std::min(row * 2U, uh - 1U);
            const std::uint8_t* srcU =
                swFrame->data[1] + (static_cast<std::ptrdiff_t>(srcRow) * swFrame->linesize[1]);
            const std::uint8_t* srcV =
                swFrame->data[2] + (static_cast<std::ptrdiff_t>(srcRow) * swFrame->linesize[2]);
            std::uint8_t* outUv =
                dst.uvPlane.data() + (static_cast<std::size_t>(row) * dst.uvStride);
            for (std::uint32_t col = 0; col < uvW; ++col) {
                const std::uint32_t srcCol = std::min(col * 2U, uw - 1U);
                const std::size_t dstOff = static_cast<std::size_t>(col) * 2U;
                outUv[dstOff] = srcU[srcCol];
                outUv[dstOff + 1U] = srcV[srcCol];
            }
        }
        return true;
    }

    if (swFrame->format == AV_PIX_FMT_YUV444P10LE) {
        dst.format = VideoPixelFormat::P010;
        dst.yStride = uw * 2U;
        dst.uvStride = uvW * 4U;
        dst.yPlane.resize(static_cast<std::size_t>(dst.yStride) * uh);
        dst.uvPlane.resize(static_cast<std::size_t>(dst.uvStride) * uvH);
        for (std::uint32_t row = 0; row < uh; ++row) {
            const auto* srcY = reinterpret_cast<const std::uint16_t*>(
                swFrame->data[0] + (static_cast<std::ptrdiff_t>(row) * swFrame->linesize[0]));
            auto* outY = reinterpret_cast<std::uint16_t*>(
                dst.yPlane.data() + (static_cast<std::size_t>(row) * dst.yStride));
            for (std::uint32_t col = 0; col < uw; ++col) {
                outY[col] = static_cast<std::uint16_t>(static_cast<std::uint32_t>(srcY[col]) << 6U);
            }
        }
        for (std::uint32_t row = 0; row < uvH; ++row) {
            const std::uint32_t srcRow = std::min(row * 2U, uh - 1U);
            const auto* srcU = reinterpret_cast<const std::uint16_t*>(
                swFrame->data[1] + (static_cast<std::ptrdiff_t>(srcRow) * swFrame->linesize[1]));
            const auto* srcV = reinterpret_cast<const std::uint16_t*>(
                swFrame->data[2] + (static_cast<std::ptrdiff_t>(srcRow) * swFrame->linesize[2]));
            auto* outUv = reinterpret_cast<std::uint16_t*>(
                dst.uvPlane.data() + (static_cast<std::size_t>(row) * dst.uvStride));
            for (std::uint32_t col = 0; col < uvW; ++col) {
                const std::uint32_t srcCol = std::min(col * 2U, uw - 1U);
                const std::size_t dstOff = static_cast<std::size_t>(col) * 2U;
                outUv[dstOff] =
                    static_cast<std::uint16_t>(static_cast<std::uint32_t>(srcU[srcCol]) << 6U);
                outUv[dstOff + 1U] =
                    static_cast<std::uint16_t>(static_cast<std::uint32_t>(srcV[srcCol]) << 6U);
            }
        }
        return true;
    }

    return false;
}

#endif // DISH_HAS_FFMPEG

} // namespace

std::optional<VideoCodecId> videoCodecFromWireName(std::string_view wireName) noexcept {
    if (wireName == "av1") { return VideoCodecId::Av1; }
    if (wireName == "hevc" || wireName == "h265") { return VideoCodecId::Hevc; }
    if (wireName == "h264" || wireName == "avc") { return VideoCodecId::H264; }
    return std::nullopt;
}

bool validateDmaBufLayerFormats(const std::array<std::uint32_t, 4>& layerFormats,
                                const std::array<std::uint32_t, 4>& layerPlaneCounts,
                                std::size_t layerCount, bool& isP010) noexcept {
    isP010 = false;
    if (layerCount == 1U) {
        if (layerPlaneCounts[0] != 2U) { return false; }
        if (layerFormats[0] == kDrmFormatNv12) {
            isP010 = false;
            return true;
        }
        if (layerFormats[0] == kDrmFormatP010) {
            isP010 = true;
            return true;
        }
        return false;
    }
    if (layerCount == 2U) {
        if (layerPlaneCounts[0] != 1U || layerPlaneCounts[1] != 1U) { return false; }
        if (layerFormats[0] == kDrmFormatR8 && layerFormats[1] == kDrmFormatGr88) {
            isP010 = false;
            return true;
        }
        if (layerFormats[0] == kDrmFormatR16 && layerFormats[1] == kDrmFormatGr1616) {
            isP010 = true;
            return true;
        }
        return false;
    }
    return false;
}

OpenedVideoDecoders probeVideoDecoders() {
    OpenedVideoDecoders opened;
    constexpr std::array<VideoCodecId, 3> kCodecs = {VideoCodecId::Av1, VideoCodecId::Hevc,
                                                     VideoCodecId::H264};
    const auto slotFor = [&opened](VideoCodecId codec) -> OpenedVideoCodec& {
        switch (codec) {
        case VideoCodecId::Av1:
            return opened.av1;
        case VideoCodecId::Hevc:
            return opened.hevc;
        case VideoCodecId::H264:
            return opened.h264;
        }
        return opened.h264;
    };

#ifdef DISH_HAS_FFMPEG
    // Strictly LGPL runtime validation (D-101 P0-L1): prefer zero-copy
    // DRM_PRIME DMA-BUF backends (VA-API -> V4L2-M2M) BEFORE Vulkan so Steam
    // Deck / AMD / Intel GPUs never drop to CPU PCIe readback!
    constexpr std::array<DecoderBackend, 5> kLadder = {
        DecoderBackend::Vaapi, DecoderBackend::V4l2M2m,  DecoderBackend::Vulkan,
        DecoderBackend::Cuda,  DecoderBackend::Software,
    };

    for (const VideoCodecId codec : kCodecs) {
        OpenedVideoCodec& target = slotFor(codec);
        bool hwMain10Ok = false;
        bool hasHw = false;
        for (const DecoderBackend backend : kLadder) {
            // Only probe software AV1 when hardware decode is already present.
            if (codec == VideoCodecId::Av1 && backend == DecoderBackend::Software && !hasHw) {
                continue;
            }
            OpenedCodec probe;
            if (!tryOpenBackend(codec, backend, probe)) { continue; }
            if ((backend == DecoderBackend::Vulkan ||
                 (backend == DecoderBackend::Vaapi && codec == VideoCodecId::Av1)) &&
                !probeVulkanDecodeSupport(codec, probe)) {
                probe.reset();
                continue;
            }
            target.backends.push_back(backend);
            if (backend != DecoderBackend::Software) { hasHw = true; }
            probe.reset();

            if ((codec == VideoCodecId::Hevc || codec == VideoCodecId::Av1) && !hwMain10Ok &&
                (backend == DecoderBackend::Vaapi || backend == DecoderBackend::Vulkan ||
                 backend == DecoderBackend::Cuda)) {
                OpenedCodec main10Probe;
                if (tryOpenBackend(codec, backend, main10Probe)) {
                    hwMain10Ok = probeHwPacketDecode(
                        main10Probe, codec == VideoCodecId::Av1 ? makeAv1Main10ProbePacket()
                                                                : makeHevcMain10ProbePacket());
                    main10Probe.reset();
                }
            }
        }
        target.hwMain10 = hwMain10Ok;
#ifdef DISH_HAS_OPENH264
        if (codec == VideoCodecId::H264 &&
            std::find(target.backends.begin(), target.backends.end(), DecoderBackend::Software) ==
                target.backends.end()) {
            OpenedOpenH264 probe;
            if (tryOpenOpenH264(codec, probe)) {
                target.backends.push_back(DecoderBackend::Software);
                probe.reset();
            }
        }
#endif
    }
#else
    // AppImage / FFmpeg-free builds: probe host GStreamer 1.0 zero-copy DMA-BUF
    // hardware decode factories via runtime dlopen (zero DT_NEEDED) for AV1,
    // HEVC & H.264, then append bundled BSD-2-Clause Cisco OpenH264 for H.264.
    constexpr std::array<DecoderBackend, 4> kGstLadder = {
        DecoderBackend::GStreamerVa,
        DecoderBackend::GStreamerVaapi,
        DecoderBackend::GStreamerNvdec,
        DecoderBackend::GStreamerV4l2,
    };

    for (const VideoCodecId codec : kCodecs) {
        OpenedVideoCodec& target = slotFor(codec);
        const GstCodecKind gstCodec = toGstCodecKind(codec);
        bool gstHdr10Ok = false;
        for (const DecoderBackend backend : kGstLadder) {
            const auto gstKind = toGstBackendKind(backend);
            if (gstKind.has_value() && probeGStreamerHwDecoder(gstCodec, *gstKind)) {
                target.backends.push_back(backend);
                if ((codec == VideoCodecId::Hevc || codec == VideoCodecId::Av1) && !gstHdr10Ok &&
                    probeGStreamerHwHdr10(*gstKind, gstCodec)) {
                    gstHdr10Ok = true;
                }
            }
        }
        target.hwMain10 = gstHdr10Ok;
#ifdef DISH_HAS_OPENH264
        if (codec == VideoCodecId::H264) {
            OpenedOpenH264 probe;
            if (tryOpenOpenH264(codec, probe)) {
                target.backends.push_back(DecoderBackend::Software);
                probe.reset();
            }
        }
#endif
    }
#endif
    return opened;
}

VideoCapabilities videoCapabilitiesFromOpened(const OpenedVideoDecoders& opened) {
    VideoCapabilities caps;
    const auto appendCodec = [&caps](VideoCodecId codec, const OpenedVideoCodec& probed) {
        if (probed.backends.empty()) { return; }
        const bool hasHw =
            std::any_of(probed.backends.begin(), probed.backends.end(),
                        [](DecoderBackend b) { return b != DecoderBackend::Software; });
        // Only advertise AV1 when hardware decode is available (avoid slow CPU AV1 fallback).
        if (codec == VideoCodecId::Av1 && !hasHw) { return; }

        ProbedVideoCodec entry;
        entry.codec = codec;
        entry.wireName = videoCodecWireName(codec);
        entry.backends = probed.backends;
        entry.hdr10 = hasHw && (codec == VideoCodecId::Hevc || codec == VideoCodecId::Av1) &&
                      dish::screen::shouldAdvertiseHdr10(probed.hwMain10, probed.hwMain10,
                                                         probed.hwMain10);
        // DMA-BUF export and screen_nv12.frag render NV12/P010 4:2:0 only;
        // do not advertise 4:4:4 until native 4:4:4 decode + render exists.
        entry.chroma444 = false;

        caps.advertisedCodecs.push_back(entry.wireName);
        caps.codecs.push_back(std::move(entry));
    };

    appendCodec(VideoCodecId::Av1, opened.av1);
    appendCodec(VideoCodecId::Hevc, opened.hevc);
    appendCodec(VideoCodecId::H264, opened.h264);
    return caps;
}

VideoCapabilities probeVideoCapabilities() {
    return videoCapabilitiesFromOpened(probeVideoDecoders());
}

struct ScreenVideoDecoder::Impl {
    enum class Engine : std::uint8_t {
        None,
        Ffmpeg,
        OpenH264,
        GStreamer,
    };

    Engine engine = Engine::None;
    GStreamerHwSession gst;
    bool gstOpenedHdr10 = false;
    bool gstOpenedDmaBuf = false;
#ifdef DISH_HAS_OPENH264
    OpenedOpenH264 openh264;
#endif
#ifdef DISH_HAS_FFMPEG
    OpenedCodec opened;
    AVPacket* pkt = nullptr;
    AVFrame* frame = nullptr;
    AVFrame* stagingFrame = nullptr;
    AVFrame* swFrame = nullptr;
    DmaBufFramePool* dmaPool = nullptr;

    Impl() noexcept
        : pkt(av_packet_alloc()), frame(av_frame_alloc()), stagingFrame(av_frame_alloc()),
          swFrame(av_frame_alloc()) {}

    ~Impl() noexcept {
        closeActive();
        if (pkt != nullptr) { av_packet_free(&pkt); }
        if (frame != nullptr) { av_frame_free(&frame); }
        if (stagingFrame != nullptr) { av_frame_free(&stagingFrame); }
        if (swFrame != nullptr) { av_frame_free(&swFrame); }
    }
#else
    Impl() noexcept = default;
    ~Impl() noexcept { closeActive(); }
#endif

    void closeActive() noexcept {
        gst.close();
#ifdef DISH_HAS_OPENH264
        openh264.reset();
#endif
#ifdef DISH_HAS_FFMPEG
        if (dmaPool != nullptr) {
            dmaPool->detachDecoder();
            dmaPool = nullptr;
        }
        opened.reset();
#endif
        engine = Engine::None;
    }
};

ScreenVideoDecoder::ScreenVideoDecoder(
    VideoCodecId codec, const std::vector<DecoderBackend>& ladder, std::uint32_t expectedFps,
    dish::screen::DecoderLink& link, const dish::screen::StreamClock& clock,
    VideoFrameExchange& exchange, const Callbacks& callbacks, int externalWakeFd, bool streamHdr10,
    std::uint32_t maxFrameBytes, const PriorityRequester* priority)
    : codec_(codec), ladder_(ladder), expectedFps_(expectedFps > 0U ? expectedFps : 60U),
      link_(link), clock_(clock), exchange_(exchange), callbacks_(callbacks),
      wakeFd_(externalWakeFd >= 0 ? externalWakeFd : openWakeFd()), ownsWakeFd_(externalWakeFd < 0),
      streamHdr10_(streamHdr10),
      maxFrameBytes_(maxFrameBytes > 0U ? maxFrameBytes : kDefaultMaxFrameBytes),
      priority_(priority), impl_(new Impl()) {}

ScreenVideoDecoder::~ScreenVideoDecoder() {
    stop();
    delete impl_;
    impl_ = nullptr;
    if (ownsWakeFd_ && wakeFd_ >= 0) {
        ::close(wakeFd_);
        wakeFd_ = -1;
    }
}

std::uint32_t ScreenVideoDecoder::resetLinkForLiveReopen(dish::screen::DecoderLink& link,
                                                         const Callbacks& callbacks) noexcept {
    const std::uint32_t nextLife = link.life.fetch_add(1U, std::memory_order_acq_rel) + 1U;
    dish::screen::ReadyFrame stale;
    while (link.ready.pop(&stale, 1U) == 1U) {
        const std::uint8_t staleSlot = stale.slot;
        link.givenBack.push(&staleSlot, 1U);
    }
    if (callbacks.requestRecoveryWake != nullptr) {
        callbacks.requestRecoveryWake(callbacks.context);
    }
    return nextLife;
}

bool ScreenVideoDecoder::openAtLadderIndex(std::size_t index) noexcept {
    if (impl_ == nullptr || index >= ladder_.size()) { return false; }
    impl_->closeActive();
    for (std::size_t i = index; i < ladder_.size(); ++i) {
        const DecoderBackend backend = ladder_[i];
        if (const auto gstKind = toGstBackendKind(backend); gstKind.has_value()) {
            const bool wantHdr10 = streamHdr10_.load(std::memory_order_acquire);
            if (impl_->gst.open(toGstCodecKind(codec_), *gstKind, wantHdr10,
                                exchange_.dmaBufAllowed(), expectedFps_)) {
                impl_->engine = Impl::Engine::GStreamer;
                impl_->gstOpenedHdr10 = wantHdr10;
                impl_->gstOpenedDmaBuf = impl_->gst.zeroCopyDmaBufActive();
                ladderIndex_ = i;
                activeBackend_.store(backend, std::memory_order_release);
                return true;
            }
            continue;
        }
#ifdef DISH_HAS_FFMPEG
        if (tryOpenBackend(codec_, backend, impl_->opened)) {
            if (backend != DecoderBackend::Software) {
                impl_->dmaPool = new (std::nothrow) DmaBufFramePool();
            }
            impl_->engine = Impl::Engine::Ffmpeg;
            ladderIndex_ = i;
            activeBackend_.store(backend, std::memory_order_release);
            return true;
        }
#endif
#ifdef DISH_HAS_OPENH264
        if (backend == DecoderBackend::Software && tryOpenOpenH264(codec_, impl_->openh264)) {
            impl_->engine = Impl::Engine::OpenH264;
            ladderIndex_ = i;
            activeBackend_.store(backend, std::memory_order_release);
            return true;
        }
#endif
    }
    return false;
}

void ScreenVideoDecoder::closeCodec() noexcept {
    if (impl_ != nullptr) { impl_->closeActive(); }
}

bool ScreenVideoDecoder::fallbackToNextBackend() noexcept {
    closeCodec();
    link_.behind.store(false, std::memory_order_release);
    link_.decode10us.store(0U, std::memory_order_release);
    if (!openAtLadderIndex(ladderIndex_ + 1U)) {
        link_.takesKeyframe.store(false, std::memory_order_release);
        failed_.store(true, std::memory_order_release);
        if (callbacks_.onFatalDecoderFailure != nullptr) {
            callbacks_.onFatalDecoderFailure(callbacks_.context);
        }
        return false;
    }
    link_.life.fetch_add(1U, std::memory_order_release);
    link_.takesKeyframe.store(true, std::memory_order_release);
    if (callbacks_.requestRecoveryWake != nullptr) {
        callbacks_.requestRecoveryWake(callbacks_.context);
    }
    return true;
}

bool ScreenVideoDecoder::start() {
    if (wakeFd_ < 0 || ladder_.empty() || thread_.joinable()) { return false; }
    // Reset any previous stream's render-thread DMA-BUF rejection so a fresh
    // stream or window switch retries zero-copy DMA-BUF first.
    exchange_.setDmaBufAllowed(true);
    if (!openAtLadderIndex(0U)) {
        failed_.store(true, std::memory_order_release);
        return false;
    }
    link_.takesKeyframe.store(true, std::memory_order_release);
    stopping_.store(false, std::memory_order_release);
    failed_.store(false, std::memory_order_release);
    thread_ = std::thread([this] { run(); });
    return true;
}

void ScreenVideoDecoder::stop() {
    stopping_.store(true, std::memory_order_release);
    link_.takesKeyframe.store(false, std::memory_order_release);
    if (thread_.joinable()) {
        wake();
        thread_.join();
    }
    closeCodec();
}

void ScreenVideoDecoder::run() noexcept {
    const thread::ScopedThreadRole role(thread::ThreadRole::VideoDecode);
    pthread_setname_np(pthread_self(), "dish-video-dec");
    if (priority_ != nullptr) { priority_->request(thread::ThreadRole::VideoDecode); }

    dish::screen::DecoderLoad load;
    std::vector<std::uint8_t> packetBuf;
    const std::size_t initialPacketCap =
        std::max<std::size_t>(maxFrameBytes_, std::size_t{256U} * std::size_t{1024U}) +
        kInputBufferPadding;
    packetBuf.reserve(initialPacketCap);

    std::size_t consecutiveErrors = 0U;
    std::array<std::uint64_t, kFpsWindowFrames> frameTimes{};
    std::size_t frameTimeCount = 0U;
    std::size_t frameTimeHead = 0U;
    bool lastPublishedBehind = false;
    std::uint64_t lastSubmittedUs = 0ULL;
    std::uint32_t lastSubmittedFrameId = 0U;
    bool lastSubmittedHdr10 = streamHdr10_.load(std::memory_order_acquire);

    auto publishLoad = [&](std::uint64_t atUs) noexcept {
        load.judge(link_.ready.depth(), atUs);
        const bool nowBehind = load.isBehind();
        const std::uint16_t nowDecode10us = load.decode10us(atUs);
        link_.behind.store(nowBehind, std::memory_order_release);
        link_.decode10us.store(nowDecode10us, std::memory_order_release);
        const bool behindChanged = nowBehind != lastPublishedBehind;
        lastPublishedBehind = nowBehind;
        if (behindChanged && callbacks_.requestRecoveryWake != nullptr) {
            callbacks_.requestRecoveryWake(callbacks_.context);
        }
    };

    auto computeFps10x = [&](std::uint64_t decodedUs) noexcept -> std::uint32_t {
        frameTimes[frameTimeHead] = decodedUs;
        frameTimeHead = (frameTimeHead + 1U) % kFpsWindowFrames;
        if (frameTimeCount < kFpsWindowFrames) { ++frameTimeCount; }
        std::uint32_t fps10x = expectedFps_ * 10U;
        if (frameTimeCount >= 2U) {
            const std::size_t oldestIdx =
                (frameTimeHead + kFpsWindowFrames - frameTimeCount) % kFpsWindowFrames;
            const std::uint64_t spanUs = decodedUs - frameTimes[oldestIdx];
            if (spanUs > 0ULL) {
                fps10x = static_cast<std::uint32_t>(
                    (static_cast<std::uint64_t>(frameTimeCount - 1U) * 10'000'000ULL) / spanUs);
            }
        }
        return fps10x;
    };

    auto finishDecodedFrame = [&](std::uint32_t outFrameId, std::uint64_t submitUs,
                                  std::uint64_t decodedUs, bool published) noexcept {
        load.left(outFrameId, decodedUs);
        publishLoad(decodedUs);

        // Push DecodedFrame into DecoderLink BEFORE publishing to
        // VideoFrameExchange and ringing notifyFd so consumers woken by a new
        // frame always observe the matching DecodedFrame entry immediately.
        const dish::screen::DecodedFrame df{outFrameId, published, decodedUs};
        link_.decoded.push(&df, 1U);

        if (published) {
            const std::uint32_t fps10x = computeFps10x(decodedUs);
            const std::uint64_t decodeDurUs = decodedUs >= submitUs ? (decodedUs - submitUs) : 0ULL;
            const auto delayMs = static_cast<std::uint32_t>(decodeDurUs / 1'000ULL);
            exchange_.publishWrite(fps10x, delayMs);
            // Only wake MediaReceive on recovery / behind state changes (already
            // triggered inside publishLoad and fallbackToNextBackend), avoiding
            // 60-240 unnecessary eventfd writes/sec on steady-state frames (P1-L5).
        }
    };

    auto recordDecodeError = [&](bool forceFallback, bool& didFallback) noexcept -> bool {
        didFallback = false;
        ++consecutiveErrors;
        if (forceFallback || consecutiveErrors >= kMaxConsecutiveErrorsBeforeFallback) {
            if (!fallbackToNextBackend()) { return false; }
            load.startOver();
            lastPublishedBehind = false;
            consecutiveErrors = 0U;
            didFallback = true;
        }
        return true;
    };

    auto drainGStreamerSamples = [&](std::uint64_t firstTimeoutNs, std::uint64_t submitUs,
                                     std::uint32_t fallbackFrameId, bool& drainedAny,
                                     bool& didFallback) noexcept -> bool {
        drainedAny = false;
        didFallback = false;
        std::uint64_t timeoutNs = firstTimeoutNs;
        for (;;) {
            VideoFrame& dst = exchange_.beginWrite();
            std::uint32_t outFrameId = fallbackFrameId;
            const GstPullStatus status = impl_->gst.pullFrame(dst, outFrameId, timeoutNs);
            timeoutNs = 0ULL;
            if (status == GstPullStatus::Empty) { break; }
            if (status == GstPullStatus::Error) { return recordDecodeError(false, didFallback); }
            drainedAny = true;
            consecutiveErrors = 0U;
            const std::uint64_t decodedUs = clock_.nowUs();
            dst.frameId = outFrameId;
            dst.captureTimeUs = submitUs;
            dst.decodedAtUs = decodedUs;
            const bool hdrNow = streamHdr10_.load(std::memory_order_acquire) || lastSubmittedHdr10;
            // Preserve GStreamer caps colorimetry when it already identified
            // BT.2020 PQ; only promote SDR -> HDR10 from stream metadata.
            if (hdrNow) { dst.colorSpace = dish::screen::VideoColorSpace::Bt2020PqHdr10; }
            finishDecodedFrame(outFrameId, submitUs, decodedUs, true);
        }
        return true;
    };

    while (!stopping_.load(std::memory_order_acquire)) {
        const std::uint64_t nowUs = clock_.nowUs();
        if (load.hasStopped(nowUs)) {
            if (!fallbackToNextBackend()) { break; }
            load.startOver();
            lastPublishedBehind = false;
            consecutiveErrors = 0U;
            continue;
        }

        dish::screen::ReadyFrame ready;
        if (link_.ready.pop(&ready, 1U) == 0U) {
            if (impl_->engine == Impl::Engine::GStreamer) {
                bool drainedAny = false;
                bool didFallback = false;
                if (!drainGStreamerSamples(0ULL, lastSubmittedUs, lastSubmittedFrameId, drainedAny,
                                           didFallback)) {
                    break;
                }
                if (drainedAny || didFallback) { continue; }
            }

            // Re-evaluate DecoderLoad on idle ticks so the 100 ms BEHIND escape
            // (teach) clears BEHIND and decode10us resets to 0 after 2 s IDLE.
            publishLoad(nowUs);
            if (load.hasStopped(nowUs)) {
                if (!fallbackToNextBackend()) { break; }
                load.startOver();
                lastPublishedBehind = false;
                consecutiveErrors = 0U;
                continue;
            }
            pollfd pfd{};
            pfd.fd = wakeFd_;
            pfd.events = POLLIN;
            const int timeoutMs = computePollTimeoutMs(load, nowUs);
            const int rc = ::poll(&pfd, 1, timeoutMs);
            if (rc > 0 &&
                (static_cast<unsigned>(pfd.revents) & static_cast<unsigned>(POLLIN)) != 0U) {
                drainWakeFd(wakeFd_);
            }
            continue;
        }

        const std::uint32_t expectedLife = link_.life.load(std::memory_order_acquire);
        if (ready.life != expectedLife || ready.bytes == nullptr || ready.len == 0U) {
            const std::uint8_t slot = ready.slot;
            link_.givenBack.push(&slot, 1U);
            continue;
        }

        packetBuf.resize(static_cast<std::size_t>(ready.len) + kInputBufferPadding);
        std::memcpy(packetBuf.data(), ready.bytes, ready.len);
        std::memset(packetBuf.data() + ready.len, 0, kInputBufferPadding);
        const std::uint8_t slot = ready.slot;
        link_.givenBack.push(&slot, 1U);

        if (impl_->engine == Impl::Engine::GStreamer) {
            const bool wantHdr10 = ready.hdr10 || streamHdr10_.load(std::memory_order_acquire);
            const bool wantDmaBuf = exchange_.dmaBufAllowed();
            // Law S-1 & AppImage DMA-BUF fallback (DESK-EDGE-17): reopen cleanly
            // when HDR10 <-> SDR toggles live OR when ScreenVideoItem rejected
            // DMA-BUF EGL import, bumping link_.life, draining stale queued
            // frames back to givenBack, and requesting an immediate IDR wake.
            if ((wantHdr10 != impl_->gstOpenedHdr10 || (impl_->gstOpenedDmaBuf && !wantDmaBuf)) &&
                ladderIndex_ < ladder_.size()) {
                if (const auto gstKind = toGstBackendKind(ladder_[ladderIndex_]);
                    gstKind.has_value()) {
                    if (impl_->gst.open(toGstCodecKind(codec_), *gstKind, wantHdr10, wantDmaBuf,
                                        expectedFps_)) {
                        impl_->gstOpenedHdr10 = wantHdr10;
                        impl_->gstOpenedDmaBuf = impl_->gst.zeroCopyDmaBufActive();
                        lastSubmittedHdr10 = wantHdr10;
                        static_cast<void>(resetLinkForLiveReopen(link_, callbacks_));
                        if (!ready.keyframe) { continue; }
                    } else if (!fallbackToNextBackend()) {
                        return;
                    }
                }
            }
            const std::uint64_t submitUs = clock_.nowUs();
            lastSubmittedUs = submitUs;
            lastSubmittedFrameId = ready.frame;
            lastSubmittedHdr10 = wantHdr10;
            load.given(ready.frame, submitUs);
            if (!impl_->gst.pushAccessUnit(packetBuf.data(), ready.len, ready.frame, submitUs)) {
                bool didFallback = false;
                if (!recordDecodeError(false, didFallback)) { return; }
                continue;
            }
            bool drainedAny = false;
            bool didFallback = false;
            if (!drainGStreamerSamples(kGstFirstPullTimeoutNs, submitUs, ready.frame, drainedAny,
                                       didFallback)) {
                return;
            }
            if (!drainedAny && !didFallback) { publishLoad(clock_.nowUs()); }
            continue;
        }

#ifdef DISH_HAS_OPENH264
        if (impl_->engine == Impl::Engine::OpenH264) {
            const std::uint64_t submitUs = clock_.nowUs();
            load.given(ready.frame, submitUs);
            SBufferInfo bufInfo{};
            bufInfo.uiInBsTimeStamp = ready.frame;
            std::array<unsigned char*, 3> pData{};
            const DECODING_STATE state = impl_->openh264.decoder->DecodeFrameNoDelay(
                packetBuf.data(), static_cast<int>(ready.len), pData.data(), &bufInfo);
            if (bufInfo.iBufferStatus == 1) {
                consecutiveErrors = 0U;
                const std::uint64_t decodedUs = clock_.nowUs();
                const std::uint32_t outFrameId =
                    bufInfo.uiOutYuvTimeStamp != 0ULL
                        ? static_cast<std::uint32_t>(bufInfo.uiOutYuvTimeStamp)
                        : ready.frame;
                const auto& sys = bufInfo.UsrData.sSystemBuffer;
                const unsigned char* ySrc = pData[0] != nullptr ? pData[0] : bufInfo.pDst[0];
                const unsigned char* uSrc = pData[1] != nullptr ? pData[1] : bufInfo.pDst[1];
                const unsigned char* vSrc = pData[2] != nullptr ? pData[2] : bufInfo.pDst[2];

                VideoFrame& dst = exchange_.beginWrite();
                dst.frameId = outFrameId;
                dst.width = static_cast<std::uint32_t>(std::max(0, sys.iWidth));
                dst.height = static_cast<std::uint32_t>(std::max(0, sys.iHeight));
                dst.captureTimeUs = submitUs;
                dst.decodedAtUs = decodedUs;
                dst.range = VideoColorRange::Limited;
                dst.colorSpace = dish::screen::VideoColorSpace::Bt709Sdr;

                const bool published =
                    copyI420ToNv12(ySrc, sys.iStride[0], uSrc, sys.iStride[1], vSrc, sys.iStride[1],
                                   sys.iWidth, sys.iHeight, dst);
                finishDecodedFrame(outFrameId, submitUs, decodedUs, published);
            } else if (state != dsErrorFree) {
                bool didFallback = false;
                if (!recordDecodeError(false, didFallback)) { return; }
            } else {
                publishLoad(clock_.nowUs());
            }
            continue;
        }
#endif

#ifdef DISH_HAS_FFMPEG
        if (impl_->engine == Impl::Engine::Ffmpeg) {
            av_packet_unref(impl_->pkt);
            impl_->pkt->data = packetBuf.data();
            impl_->pkt->size = static_cast<int>(ready.len);
            impl_->pkt->pts = static_cast<std::int64_t>(ready.frame);
            impl_->pkt->dts = kAvNoPtsValue;

            bool packetAccepted = false;
            bool backendReplaced = false;
            while (!packetAccepted && !stopping_.load(std::memory_order_acquire)) {
                const std::uint64_t submitUs = clock_.nowUs();
                const int sendRc = avcodec_send_packet(impl_->opened.ctx, impl_->pkt);
                if (sendRc == 0) {
                    packetAccepted = true;
                    load.given(ready.frame, submitUs);
                } else if (sendRc != kAvErrorEagain) {
                    const bool hwRejected =
                        impl_->opened.hwState != nullptr && impl_->opened.hwState->rejected;
                    bool didFallback = false;
                    if (!recordDecodeError(hwRejected, didFallback)) { return; }
                    if (didFallback && hwRejected && impl_->engine == Impl::Engine::Ffmpeg) {
                        // Retry this exact keyframe on the newly opened FFmpeg backend.
                        continue;
                    }
                    break;
                }

                // Collapse multi-frame drains to the newest decoded picture so
                // burst completions never waste GPU upload/DMA-BUF export on
                // stale intermediate frames (D-101 P0-L1), zero per-frame allocs.
                bool drainedAnyFrame = false;
                bool hasLatestFrame = false;
                std::uint32_t latestFrameId = ready.frame;
                std::uint64_t latestDecodedUs = submitUs;
                AVFrame* latestFrame = impl_->frame;
                AVFrame* scratchFrame = impl_->stagingFrame;
                if (latestFrame == nullptr || scratchFrame == nullptr) { break; }

                for (;;) {
                    AVFrame* target = hasLatestFrame ? scratchFrame : latestFrame;
                    av_frame_unref(target);
                    const int recvRc = avcodec_receive_frame(impl_->opened.ctx, target);
                    if (recvRc == kAvErrorEagain || recvRc == kAvErrorEof) { break; }
                    if (recvRc < 0) {
                        const bool hwRejected =
                            impl_->opened.hwState != nullptr && impl_->opened.hwState->rejected;
                        bool didFallback = false;
                        if (!recordDecodeError(hwRejected, didFallback)) { return; }
                        if (didFallback) { backendReplaced = true; }
                        break;
                    }

                    drainedAnyFrame = true;
                    consecutiveErrors = 0U;
                    const std::uint64_t decodedUs = clock_.nowUs();
                    const std::uint32_t outFrameId = target->pts != kAvNoPtsValue
                                                         ? static_cast<std::uint32_t>(target->pts)
                                                         : ready.frame;

                    if (hasLatestFrame) {
                        // Retire superseded frame from DecoderLoad without GPU upload.
                        finishDecodedFrame(latestFrameId, submitUs, latestDecodedUs, false);
                        std::swap(latestFrame, scratchFrame);
                    }
                    hasLatestFrame = true;
                    latestFrameId = outFrameId;
                    latestDecodedUs = decodedUs;
                }

                if (hasLatestFrame && !backendReplaced) {
                    VideoFrame& dst = exchange_.beginWrite();
                    dst.frameId = latestFrameId;
                    dst.width = static_cast<std::uint32_t>(std::max(0, latestFrame->width));
                    dst.height = static_cast<std::uint32_t>(std::max(0, latestFrame->height));
                    dst.captureTimeUs = submitUs;
                    dst.decodedAtUs = latestDecodedUs;
                    dst.range = latestFrame->color_range == AVCOL_RANGE_JPEG
                                    ? VideoColorRange::Full
                                    : VideoColorRange::Limited;
                    const bool streamHdr10 = streamHdr10_.load(std::memory_order_acquire);
                    const bool frameSignalsHdr10 =
                        ready.hdr10 || streamHdr10 ||
                        latestFrame->color_trc == AVCOL_TRC_SMPTE2084 ||
                        (latestFrame->color_primaries == AVCOL_PRI_BT2020 &&
                         (latestFrame->format == AV_PIX_FMT_P010LE ||
                          latestFrame->format == AV_PIX_FMT_YUV420P10LE ||
                          latestFrame->format == AV_PIX_FMT_YUV444P10LE));
                    dst.colorSpace = frameSignalsHdr10
                                         ? dish::screen::VideoColorSpace::Bt2020PqHdr10
                                         : dish::screen::VideoColorSpace::Bt709Sdr;

                    bool published = false;
                    const bool isHw = latestFrame->hw_frames_ctx != nullptr ||
                                      latestFrame->format == AV_PIX_FMT_DRM_PRIME ||
                                      latestFrame->format == AV_PIX_FMT_VAAPI ||
                                      latestFrame->format == AV_PIX_FMT_VULKAN ||
                                      latestFrame->format == AV_PIX_FMT_CUDA;
                    if (isHw) {
                        if (exchange_.dmaBufAllowed() &&
                            exportDmaBuf(latestFrame, impl_->dmaPool, dst)) {
                            published = true;
                        } else {
                            av_frame_unref(impl_->swFrame);
                            if (av_hwframe_transfer_data(impl_->swFrame, latestFrame, 0) == 0) {
                                published = copyCpuPlanes(impl_->swFrame, dst);
                            }
                        }
                    } else {
                        published = copyCpuPlanes(latestFrame, dst);
                    }

                    finishDecodedFrame(latestFrameId, submitUs, latestDecodedUs, published);
                }
                impl_->frame = latestFrame;
                impl_->stagingFrame = scratchFrame;
                av_frame_unref(impl_->stagingFrame);

                if (backendReplaced) { break; }

                // Evaluate 4-waiting BEHIND rule even when receive returned EAGAIN.
                if (!drainedAnyFrame) {
                    publishLoad(clock_.nowUs());
                    if (!packetAccepted) {
                        // Guard against a broken driver returning EAGAIN on both send & receive.
                        bool didFallback = false;
                        if (!recordDecodeError(false, didFallback)) { return; }
                        break;
                    }
                }
            }
        }
#endif
    }
}

} // namespace dish::source::screen
