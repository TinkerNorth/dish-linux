// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Runtime-dlopen GStreamer 1.0 hardware video decoder for AppImage / FFmpeg-free
// builds. Loads libgstreamer-1.0.so.0, libgstapp-1.0.so.0, libgstvideo-1.0.so.0,
// libgstallocators-1.0.so.0 (optional, for zero-copy DMA-BUF export), and
// libgobject-2.0.so.0 with RTLD_NODELETE at runtime (zero DT_NEEDED, zero
// build-time GStreamer headers) and probes host GPU hardware decoder factories:
//   - vah264dec / vahevcdec / vaav1dec         (modern VA-API: AMD Mesa, Intel iHD)
//   - vaapih264dec / vaapihevcdec / vaapiav1dec (legacy VA-API: AMD, Intel, nvidia-vaapi)
//   - nvh264dec / nvhevcdec / nvav1dec         (NVIDIA NVDEC via gst-plugins-bad nvcodec)
//   - v4l2h264dec / v4l2hevcdec / v4l2av1dec   (ARM Linux V4L2-M2M SoCs)
//
// Prefers zero-copy video/x-raw(memory:DMABuf) directly from the hardware
// decoder without videoconvert CPU readback, falling back to CPU semi-planar
// NV12/P010 only when the host driver does not negotiate DMA-BUF memory caps.

#pragma once

#include "source/screen/VideoFrameSurface.h"

#include <cstddef>
#include <cstdint>

namespace dish::source::screen {

enum class GstHwBackendKind : std::uint8_t {
    Va,
    Vaapi,
    Nvdec,
    V4l2,
};

enum class GstCodecKind : std::uint8_t {
    H264,
    Hevc,
    Av1,
};

enum class GstPullStatus : std::uint8_t {
    Frame,
    Empty,
    Error,
};

constexpr const char* gstHwFactoryName(GstCodecKind codec, GstHwBackendKind kind) noexcept {
    switch (kind) {
    case GstHwBackendKind::Va:
        if (codec == GstCodecKind::Av1) { return "vaav1dec"; }
        return codec == GstCodecKind::Hevc ? "vahevcdec" : "vah264dec";
    case GstHwBackendKind::Vaapi:
        if (codec == GstCodecKind::Av1) { return "vaapiav1dec"; }
        return codec == GstCodecKind::Hevc ? "vaapihevcdec" : "vaapih264dec";
    case GstHwBackendKind::Nvdec:
        if (codec == GstCodecKind::Av1) { return "nvav1dec"; }
        return codec == GstCodecKind::Hevc ? "nvhevcdec" : "nvh264dec";
    case GstHwBackendKind::V4l2:
        if (codec == GstCodecKind::Av1) { return "v4l2av1dec"; }
        return codec == GstCodecKind::Hevc ? "v4l2hevcdec" : "v4l2h264dec";
    }
    return "vah264dec";
}

constexpr const char* gstHwFactoryName(bool isHevc, GstHwBackendKind kind) noexcept {
    return gstHwFactoryName(isHevc ? GstCodecKind::Hevc : GstCodecKind::H264, kind);
}

// Runtime-probes whether host GStreamer 1.0 can instantiate and transition the
// specified hardware decoder pipeline to GST_STATE_READY.
bool probeGStreamerHwDecoder(GstCodecKind codec, GstHwBackendKind kind) noexcept;
bool probeGStreamerHwDecoder(bool isHevc, GstHwBackendKind kind) noexcept;

// Runtime-probes whether host GStreamer 1.0 HEVC/AV1 hardware decoder accepts
// 10-bit Main10 P010_10LE output caps.
bool probeGStreamerHwHdr10(GstHwBackendKind kind, GstCodecKind codec = GstCodecKind::Hevc) noexcept;

// Parses a GStreamer `drm-format` caps field such as "NV12:0x0100000000000001"
// or "P010:0x020000001022bb03" and extracts its 64-bit DRM format modifier.
// Returns kDrmFormatModInvalid if absent or unparsable.
std::uint64_t parseGstDmaBufModifier(const char* drmFormat) noexcept;

class GStreamerHwSession {
  public:
    GStreamerHwSession() noexcept = default;
    ~GStreamerHwSession() noexcept { close(); }

    GStreamerHwSession(const GStreamerHwSession&) = delete;
    GStreamerHwSession& operator=(const GStreamerHwSession&) = delete;

    bool open(GstCodecKind codec, GstHwBackendKind kind, bool preferP010 = false,
              bool allowDmaBuf = true) noexcept;
    bool open(bool isHevc, GstHwBackendKind kind, bool preferP010 = false) noexcept {
        return open(isHevc ? GstCodecKind::Hevc : GstCodecKind::H264, kind, preferP010, true);
    }
    void close() noexcept;
    bool isOpen() const noexcept { return pipeline_ != nullptr; }
    bool zeroCopyDmaBufActive() const noexcept { return dmaBufPipeline_; }

    bool pushAccessUnit(const std::uint8_t* data, std::size_t size, std::uint32_t frameId) noexcept;
    GstPullStatus pullFrame(VideoFrame& dst, std::uint32_t& outFrameId,
                            std::uint64_t timeoutNs) noexcept;

  private:
    void* pipeline_ = nullptr;
    void* appsrc_ = nullptr;
    void* appsink_ = nullptr;
    void* bus_ = nullptr;
    void* samplePool_ = nullptr;
    bool dmaBufPipeline_ = false;
};

} // namespace dish::source::screen
