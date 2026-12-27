// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Runtime-dlopen GStreamer 1.0 hardware video decoder for AppImage / FFmpeg-free
// builds. Loads libgstreamer-1.0.so.0, libgstapp-1.0.so.0, libgstvideo-1.0.so.0,
// and libgobject-2.0.so.0 with RTLD_NODELETE at runtime (zero DT_NEEDED, zero
// build-time GStreamer headers) and probes host GPU hardware decoder factories:
//   - vah264dec / vahevcdec         (modern VA-API: AMD Mesa, Intel iHD)
//   - vaapih264dec / vaapihevcdec   (legacy VA-API: AMD, Intel, nvidia-vaapi)
//   - nvh264dec / nvhevcdec         (NVIDIA NVDEC via gst-plugins-bad nvcodec)
//   - v4l2h264dec / v4l2hevcdec     (ARM Linux V4L2-M2M SoCs)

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

enum class GstPullStatus : std::uint8_t {
    Frame,
    Empty,
    Error,
};

constexpr const char* gstHwFactoryName(bool isHevc, GstHwBackendKind kind) noexcept {
    switch (kind) {
    case GstHwBackendKind::Va:
        return isHevc ? "vahevcdec" : "vah264dec";
    case GstHwBackendKind::Vaapi:
        return isHevc ? "vaapihevcdec" : "vaapih264dec";
    case GstHwBackendKind::Nvdec:
        return isHevc ? "nvhevcdec" : "nvh264dec";
    case GstHwBackendKind::V4l2:
        return isHevc ? "v4l2hevcdec" : "v4l2h264dec";
    }
    return isHevc ? "vahevcdec" : "vah264dec";
}

// Runtime-probes whether host GStreamer 1.0 can instantiate and transition the
// specified hardware decoder pipeline to GST_STATE_READY.
bool probeGStreamerHwDecoder(bool isHevc, GstHwBackendKind kind) noexcept;

// Runtime-probes whether host GStreamer 1.0 HEVC hardware decoder accepts
// 10-bit Main10 P010_10LE output caps.
bool probeGStreamerHwHdr10(GstHwBackendKind kind) noexcept;

class GStreamerHwSession {
  public:
    GStreamerHwSession() noexcept = default;
    ~GStreamerHwSession() noexcept { close(); }

    GStreamerHwSession(const GStreamerHwSession&) = delete;
    GStreamerHwSession& operator=(const GStreamerHwSession&) = delete;

    bool open(bool isHevc, GstHwBackendKind kind, bool preferP010 = false) noexcept;
    void close() noexcept;
    bool isOpen() const noexcept { return pipeline_ != nullptr; }

    bool pushAccessUnit(const std::uint8_t* data, std::size_t size, std::uint32_t frameId) noexcept;
    GstPullStatus pullFrame(VideoFrame& dst, std::uint32_t& outFrameId,
                            std::uint64_t timeoutNs) noexcept;

  private:
    void* pipeline_ = nullptr;
    void* appsrc_ = nullptr;
    void* appsink_ = nullptr;
    void* bus_ = nullptr;
};

} // namespace dish::source::screen
