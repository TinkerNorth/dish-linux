// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/ScreenVideoDecoder.h"

#include "core/thread/TrackedMutex.h"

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

namespace dish::source::screen {

namespace {

#ifdef DISH_HAS_FFMPEG

constexpr int kAvErrorEagain = -EAGAIN;
constexpr unsigned kAvErrorEofTag =
    static_cast<unsigned>('E') | (static_cast<unsigned>('O') << 8U) |
    (static_cast<unsigned>('F') << 16U) | (static_cast<unsigned>(' ') << 24U);
constexpr int kAvErrorEof = -static_cast<int>(kAvErrorEofTag);
constexpr std::int64_t kAvNoPtsValue = static_cast<std::int64_t>(UINT64_C(0x8000000000000000));

constexpr int kWatchdogPollMs = 100;
constexpr std::size_t kMaxConsecutiveErrorsBeforeFallback = 16;
constexpr std::uint32_t kFpsWindowFrames = 16;
constexpr int kVaapiExtraHwFrames = 4;

AVCodecID toAvCodecId(VideoCodecId codec) noexcept {
    return codec == VideoCodecId::Hevc ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264;
}

const char* v4l2DecoderName(VideoCodecId codec) noexcept {
    return codec == VideoCodecId::Hevc ? "hevc_v4l2m2m" : "h264_v4l2m2m";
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

bool probeVulkanDecodeSupport(VideoCodecId codecId, OpenedCodec& probe) noexcept {
    if (probe.ctx == nullptr || probe.hwState == nullptr) { return false; }
    std::vector<std::uint8_t> data =
        codecId == VideoCodecId::Hevc ? makeHevcProbePacket() : makeH264ProbePacket();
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

bool tryOpenBackend(VideoCodecId codecId, DecoderBackend backend, OpenedCodec& out) noexcept {
    out.reset();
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

std::shared_ptr<void> makeOwnedAvFrame(AVFrame* ownedFrame) noexcept {
    if (ownedFrame == nullptr) { return {}; }
    return {ownedFrame, [](void* p) noexcept {
                auto* frame = static_cast<AVFrame*>(p);
                av_frame_free(&frame);
            }};
}

// Attempts zero-copy DRM_PRIME DMA-BUF export from a hardware AVFrame (VA-API
// or V4L2-M2M). Attaches a ref-counted AVFrame owner inside DmaBufSurface so
// FFmpeg's decoder pool never overwrites the surface while Qt renders it.
bool exportDmaBuf(const AVFrame* hwFrame, VideoFrame& dst) noexcept {
    AVFrame* ownedDrmFrame = nullptr;
    if (hwFrame->format == AV_PIX_FMT_DRM_PRIME) {
        ownedDrmFrame = av_frame_alloc();
        if (ownedDrmFrame == nullptr || av_frame_ref(ownedDrmFrame, hwFrame) < 0) {
            if (ownedDrmFrame != nullptr) { av_frame_free(&ownedDrmFrame); }
            return false;
        }
    } else if (hwFrame->format == AV_PIX_FMT_VAAPI) {
        ownedDrmFrame = av_frame_alloc();
        if (ownedDrmFrame == nullptr) { return false; }
        ownedDrmFrame->format = AV_PIX_FMT_DRM_PRIME;
        if (av_hwframe_map(ownedDrmFrame, hwFrame, AV_HWFRAME_MAP_READ) != 0) {
            av_frame_free(&ownedDrmFrame);
            return false;
        }
    }
    if (ownedDrmFrame == nullptr || ownedDrmFrame->data[0] == nullptr) {
        if (ownedDrmFrame != nullptr) { av_frame_free(&ownedDrmFrame); }
        return false;
    }

    std::shared_ptr<void> owner = makeOwnedAvFrame(ownedDrmFrame);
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
    surface.owner = std::move(owner);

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
            const std::uint8_t* uRow =
                swFrame->data[1] + (static_cast<std::ptrdiff_t>(row) * swFrame->linesize[1]);
            const std::uint8_t* vRow =
                swFrame->data[2] + (static_cast<std::ptrdiff_t>(row) * swFrame->linesize[2]);
            std::uint8_t* uvOut =
                dst.uvPlane.data() + (static_cast<std::size_t>(row) * dst.uvStride);
            for (std::uint32_t col = 0; col < uvW; ++col) {
                const std::size_t dstIdx = static_cast<std::size_t>(col) * 2U;
                uvOut[dstIdx] = uRow[col];
                uvOut[dstIdx + 1U] = vRow[col];
            }
        }
        return true;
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

    return false;
}

int computePollTimeoutMs(const dish::screen::DecoderLoad& load, std::uint64_t nowUs) noexcept {
    const std::uint64_t nextUs = load.nextUs();
    if (nextUs == dish::screen::DecoderLoad::kNever) { return kWatchdogPollMs; }
    if (nextUs <= nowUs) { return 1; }
    const std::uint64_t deltaMs = (nextUs - nowUs + 999ULL) / 1'000ULL;
    return static_cast<int>(
        std::clamp<std::uint64_t>(deltaMs, 1ULL, static_cast<std::uint64_t>(kWatchdogPollMs)));
}

#endif // DISH_HAS_FFMPEG

} // namespace

std::optional<VideoCodecId> videoCodecFromWireName(std::string_view wireName) noexcept {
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

VideoCapabilities probeVideoCapabilities() {
    VideoCapabilities caps;
#ifdef DISH_HAS_FFMPEG
    // Strictly LGPL runtime validation: probe HEVC then H.264 along the full
    // Linux priority ladder (Vulkan Video -> VA-API -> CUDA/NVDEC -> V4L2-M2M -> SW).
    constexpr std::array<VideoCodecId, 2> kCodecs = {VideoCodecId::Hevc, VideoCodecId::H264};
    constexpr std::array<DecoderBackend, 5> kLadder = {
        DecoderBackend::Vulkan,  DecoderBackend::Vaapi,    DecoderBackend::Cuda,
        DecoderBackend::V4l2M2m, DecoderBackend::Software,
    };

    for (const VideoCodecId codec : kCodecs) {
        ProbedVideoCodec entry;
        entry.codec = codec;
        entry.wireName = videoCodecWireName(codec);
        for (const DecoderBackend backend : kLadder) {
            OpenedCodec probe;
            if (!tryOpenBackend(codec, backend, probe)) { continue; }
            if (backend == DecoderBackend::Vulkan && !probeVulkanDecodeSupport(codec, probe)) {
                probe.reset();
                continue;
            }
            entry.backends.push_back(backend);
            probe.reset();
        }
        if (!entry.backends.empty()) {
            caps.advertisedCodecs.push_back(entry.wireName);
            caps.codecs.push_back(std::move(entry));
        }
    }
#endif
    return caps;
}

struct ScreenVideoDecoder::Impl {
#ifdef DISH_HAS_FFMPEG
    OpenedCodec opened;
    AVPacket* pkt = nullptr;
    AVFrame* frame = nullptr;
    AVFrame* swFrame = nullptr;

    Impl() noexcept : pkt(av_packet_alloc()), frame(av_frame_alloc()), swFrame(av_frame_alloc()) {}

    ~Impl() noexcept {
        opened.reset();
        if (pkt != nullptr) { av_packet_free(&pkt); }
        if (frame != nullptr) { av_frame_free(&frame); }
        if (swFrame != nullptr) { av_frame_free(&swFrame); }
    }
#endif
};

ScreenVideoDecoder::ScreenVideoDecoder(VideoCodecId codec,
                                       const std::vector<DecoderBackend>& ladder,
                                       std::uint32_t expectedFps, dish::screen::DecoderLink& link,
                                       const dish::screen::StreamClock& clock,
                                       VideoFrameExchange& exchange, const Callbacks& callbacks,
                                       int externalWakeFd)
    : codec_(codec), ladder_(ladder), expectedFps_(expectedFps > 0U ? expectedFps : 60U),
      link_(link), clock_(clock), exchange_(exchange), callbacks_(callbacks),
      wakeFd_(externalWakeFd >= 0 ? externalWakeFd : openWakeFd()), ownsWakeFd_(externalWakeFd < 0),
      impl_(new Impl()) {}

ScreenVideoDecoder::~ScreenVideoDecoder() {
    stop();
    delete impl_;
    impl_ = nullptr;
    if (ownsWakeFd_ && wakeFd_ >= 0) {
        ::close(wakeFd_);
        wakeFd_ = -1;
    }
}

bool ScreenVideoDecoder::openAtLadderIndex(std::size_t index) noexcept {
    if (index >= ladder_.size()) { return false; }
#ifdef DISH_HAS_FFMPEG
    for (std::size_t i = index; i < ladder_.size(); ++i) {
        if (tryOpenBackend(codec_, ladder_[i], impl_->opened)) {
            ladderIndex_ = i;
            activeBackend_.store(ladder_[i], std::memory_order_release);
            return true;
        }
    }
#endif
    return false;
}

void ScreenVideoDecoder::closeCodec() noexcept {
#ifdef DISH_HAS_FFMPEG
    if (impl_ != nullptr) { impl_->opened.reset(); }
#endif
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

#ifdef DISH_HAS_FFMPEG
    dish::screen::DecoderLoad load;
    std::vector<std::uint8_t> packetBuf;
    packetBuf.reserve(std::size_t{256U} * std::size_t{1024U});

    std::size_t consecutiveErrors = 0U;
    std::array<std::uint64_t, kFpsWindowFrames> frameTimes{};
    std::size_t frameTimeCount = 0U;
    std::size_t frameTimeHead = 0U;
    bool lastPublishedBehind = false;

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

        packetBuf.resize(static_cast<std::size_t>(ready.len) + AV_INPUT_BUFFER_PADDING_SIZE);
        std::memcpy(packetBuf.data(), ready.bytes, ready.len);
        std::memset(packetBuf.data() + ready.len, 0, AV_INPUT_BUFFER_PADDING_SIZE);
        const std::uint8_t slot = ready.slot;
        link_.givenBack.push(&slot, 1U);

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
                ++consecutiveErrors;
                if (hwRejected || consecutiveErrors >= kMaxConsecutiveErrorsBeforeFallback) {
                    if (!fallbackToNextBackend()) { return; }
                    load.startOver();
                    lastPublishedBehind = false;
                    consecutiveErrors = 0U;
                    backendReplaced = true;
                    if (hwRejected) {
                        // Retry this exact keyframe on the newly opened backend.
                        backendReplaced = false;
                        continue;
                    }
                }
                break;
            }

            bool drainedAnyFrame = false;
            for (;;) {
                av_frame_unref(impl_->frame);
                const int recvRc = avcodec_receive_frame(impl_->opened.ctx, impl_->frame);
                if (recvRc == kAvErrorEagain || recvRc == kAvErrorEof) { break; }
                if (recvRc < 0) {
                    const bool hwRejected =
                        impl_->opened.hwState != nullptr && impl_->opened.hwState->rejected;
                    ++consecutiveErrors;
                    if (hwRejected || consecutiveErrors >= kMaxConsecutiveErrorsBeforeFallback) {
                        if (!fallbackToNextBackend()) { return; }
                        load.startOver();
                        lastPublishedBehind = false;
                        consecutiveErrors = 0U;
                        backendReplaced = true;
                    }
                    break;
                }

                drainedAnyFrame = true;
                consecutiveErrors = 0U;
                const std::uint64_t decodedUs = clock_.nowUs();
                const std::uint32_t outFrameId = impl_->frame->pts != kAvNoPtsValue
                                                     ? static_cast<std::uint32_t>(impl_->frame->pts)
                                                     : ready.frame;

                load.left(outFrameId, decodedUs);
                publishLoad(decodedUs);

                // Compute rolling FPS (tenths of fps).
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
                            (static_cast<std::uint64_t>(frameTimeCount - 1U) * 10'000'000ULL) /
                            spanUs);
                    }
                }

                VideoFrame& dst = exchange_.beginWrite();
                dst.frameId = outFrameId;
                dst.width = static_cast<std::uint32_t>(std::max(0, impl_->frame->width));
                dst.height = static_cast<std::uint32_t>(std::max(0, impl_->frame->height));
                dst.captureTimeUs = submitUs;
                dst.decodedAtUs = decodedUs;
                dst.range = impl_->frame->color_range == AVCOL_RANGE_JPEG
                                ? VideoColorRange::Full
                                : VideoColorRange::Limited;

                bool published = false;
                const bool isHw = impl_->frame->hw_frames_ctx != nullptr ||
                                  impl_->frame->format == AV_PIX_FMT_DRM_PRIME ||
                                  impl_->frame->format == AV_PIX_FMT_VAAPI ||
                                  impl_->frame->format == AV_PIX_FMT_VULKAN ||
                                  impl_->frame->format == AV_PIX_FMT_CUDA;
                if (isHw) {
                    if (exchange_.dmaBufAllowed() && exportDmaBuf(impl_->frame, dst)) {
                        published = true;
                    } else {
                        av_frame_unref(impl_->swFrame);
                        if (av_hwframe_transfer_data(impl_->swFrame, impl_->frame, 0) == 0) {
                            published = copyCpuPlanes(impl_->swFrame, dst);
                        }
                    }
                } else {
                    published = copyCpuPlanes(impl_->frame, dst);
                }

                const std::uint64_t decodeDurUs =
                    decodedUs >= submitUs ? (decodedUs - submitUs) : 0ULL;
                if (published) {
                    const auto delayMs = static_cast<std::uint32_t>(decodeDurUs / 1'000ULL);
                    exchange_.publishWrite(fps10x, delayMs);
                }

                const dish::screen::DecodedFrame df{outFrameId, published, decodedUs};
                link_.decoded.push(&df, 1U);
                if (published && callbacks_.requestRecoveryWake != nullptr) {
                    callbacks_.requestRecoveryWake(callbacks_.context);
                }
            }

            if (backendReplaced) { break; }

            // Evaluate 4-waiting BEHIND rule even when receive returned EAGAIN.
            if (!drainedAnyFrame) {
                publishLoad(clock_.nowUs());
                if (!packetAccepted) {
                    // Guard against a broken driver returning EAGAIN on both send & receive.
                    ++consecutiveErrors;
                    if (consecutiveErrors >= kMaxConsecutiveErrorsBeforeFallback) {
                        if (!fallbackToNextBackend()) { return; }
                        load.startOver();
                        lastPublishedBehind = false;
                        consecutiveErrors = 0U;
                    }
                    break;
                }
            }
        }
    }
#endif
}

} // namespace dish::source::screen
