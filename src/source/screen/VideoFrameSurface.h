// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Decoded video frame surface and wait-free triple-buffered VideoFrameExchange
// bridging dish_core's VideoDecode thread and Dish's Qt 6 QRhi render thread.
// Supports both zero-copy Linux DMA-BUF descriptors (VA-API / Vulkan DRM_PRIME)
// and pre-allocated CPU NV12/P010 planes fallback with zero locks and zero
// steady-state allocations.

#pragma once

#include "core/screen/HdrColorMath.h"
#include "core/screen/ViewerLink.h"

#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace dish::source::screen {

// Standard DRM FourCC codes (matches <drm/drm_fourcc.h> without requiring
// libdrm headers at compile time).
inline constexpr std::uint32_t kDrmFormatR8 = 0x20203852U;     // 'R8  '
inline constexpr std::uint32_t kDrmFormatGr88 = 0x38385247U;   // 'GR88'
inline constexpr std::uint32_t kDrmFormatR16 = 0x20363152U;    // 'R16 '
inline constexpr std::uint32_t kDrmFormatGr1616 = 0x32335247U; // 'GR32'
inline constexpr std::uint32_t kDrmFormatNv12 = 0x3231564EU;   // 'NV12'
inline constexpr std::uint32_t kDrmFormatP010 = 0x30313050U;   // 'P010'
inline constexpr std::uint64_t kDrmFormatModInvalid = 0x00FFFFFFFFFFFFFFULL;

// Monotonic process-wide epoch generator for DMA-BUF surface pools. Each
// newly constructed decoder pool receives a distinct non-zero epoch so
// render-thread EGLImageKHR caches flush immediately on reconnect/resolution
// change without pinning old GEM BOs.
inline std::uint64_t nextDmaBufPoolEpoch() noexcept {
    static std::atomic<std::uint64_t> counter{0ULL};
    return counter.fetch_add(1ULL, std::memory_order_relaxed) + 1ULL;
}

// Derives a stable underlying hardware buffer identity from a DMA-BUF fd's
// kernel (st_dev, st_ino) pair via fstat(). Returns 0 if unavailable, which
// instructs the renderer to bypass EGLImageKHR caching for that frame.
inline std::uint64_t dmaBufFdSurfaceId(int fd) noexcept {
    if (fd < 0) { return 0ULL; }
    struct stat st{};
    if (::fstat(fd, &st) != 0 || st.st_ino == 0U) { return 0ULL; }
    std::uint64_t h =
        (static_cast<std::uint64_t>(st.st_dev) << 32U) ^ static_cast<std::uint64_t>(st.st_ino);
    h ^= h >> 30U;
    h *= 0xBF58476D1CE4E5B9ULL;
    h ^= h >> 27U;
    h *= 0x94D049BB133111EBULL;
    h ^= h >> 31U;
    return h == 0ULL ? 1ULL : h;
}

enum class VideoPixelFormat : std::uint8_t {
    Nv12, // 8-bit 4:2:0 semi-planar (Y R8 + UV RG8)
    P010, // 10-bit 4:2:0 semi-planar in MSB of 16-bit (Y R16 + UV RG16)
};

enum class VideoColorRange : std::uint8_t {
    Limited, // BT.709 limited range (16..235 / 16..240 for 8-bit)
    Full,    // Full 0..255 range
};

struct DmaBufPlane {
    int fd = -1; // Owned dup'd fd (closed by DmaBufSurface)
    std::uint32_t offset = 0U;
    std::uint32_t stride = 0U;
    std::uint64_t modifier = kDrmFormatModInvalid;
    std::uint32_t drmFormat = 0U; // Per-plane DRM format (R8/GR88/R16/GR32)
};

// Zero-allocation value-type lease for a pre-allocated DMA-BUF decoder frame
// pool slot. Copying retains the slot via an atomic refcount inside the pool;
// destroying recycles the slot back to VideoDecode over a lock-free ring
// without running av_frame_free() on the Qt render thread.
struct DmaBufLease {
    using SlotOpFn = void (*)(void* pool, std::uint32_t slotIndex) noexcept;

    void* pool = nullptr;
    std::uint32_t slotIndex = 0U;
    SlotOpFn retain = nullptr;
    SlotOpFn release = nullptr;

    DmaBufLease() noexcept = default;
    DmaBufLease(void* p, std::uint32_t idx, SlotOpFn retainFn, SlotOpFn releaseFn) noexcept
        : pool(p), slotIndex(idx), retain(retainFn), release(releaseFn) {}

    ~DmaBufLease() noexcept { reset(); }

    DmaBufLease(const DmaBufLease& other) noexcept
        : pool(other.pool), slotIndex(other.slotIndex), retain(other.retain),
          release(other.release) {
        if (pool != nullptr && retain != nullptr) { retain(pool, slotIndex); }
    }

    DmaBufLease& operator=(const DmaBufLease& other) noexcept {
        if (this != &other) {
            reset();
            pool = other.pool;
            slotIndex = other.slotIndex;
            retain = other.retain;
            release = other.release;
            if (pool != nullptr && retain != nullptr) { retain(pool, slotIndex); }
        }
        return *this;
    }

    DmaBufLease(DmaBufLease&& other) noexcept
        : pool(std::exchange(other.pool, nullptr)), slotIndex(other.slotIndex),
          retain(std::exchange(other.retain, nullptr)),
          release(std::exchange(other.release, nullptr)) {}

    DmaBufLease& operator=(DmaBufLease&& other) noexcept {
        if (this != &other) {
            reset();
            pool = std::exchange(other.pool, nullptr);
            slotIndex = other.slotIndex;
            retain = std::exchange(other.retain, nullptr);
            release = std::exchange(other.release, nullptr);
        }
        return *this;
    }

    void reset() noexcept {
        if (pool != nullptr && release != nullptr) { release(pool, slotIndex); }
        pool = nullptr;
        slotIndex = 0U;
        retain = nullptr;
        release = nullptr;
    }
};

struct DmaBufSurface {
    std::uint32_t drmFourcc = kDrmFormatNv12;
    std::uint32_t codedWidth = 0U;
    std::uint32_t codedHeight = 0U;
    std::uint32_t planeCount = 0U;
    // Underlying hardware surface identity (e.g. VASurfaceID or DMA-BUF inode
    // hash). Zero means unknown identity -> bypass EGLImageKHR caching.
    std::uint64_t surfaceId = 0ULL;
    // Monotonic pool epoch; changes invalidate cached EGLImageKHR handles.
    std::uint64_t poolEpoch = 0ULL;
    std::array<DmaBufPlane, 4> planes{};
    // Retains a pooled FFmpeg VA-API / V4L2-M2M AVFrame slot so the decoder
    // pool never overwrites this GPU surface while queued or sampled by Qt.
    DmaBufLease lease;

    DmaBufSurface() noexcept = default;
    ~DmaBufSurface() noexcept { closeAll(); }

    DmaBufSurface(const DmaBufSurface&) = delete;
    DmaBufSurface& operator=(const DmaBufSurface&) = delete;

    DmaBufSurface(DmaBufSurface&& other) noexcept
        : drmFourcc(other.drmFourcc), codedWidth(other.codedWidth), codedHeight(other.codedHeight),
          planeCount(other.planeCount), surfaceId(other.surfaceId), poolEpoch(other.poolEpoch),
          planes(other.planes), lease(std::move(other.lease)) {
        other.planeCount = 0U;
        other.surfaceId = 0ULL;
        other.poolEpoch = 0ULL;
        for (auto& p : other.planes) { p.fd = -1; }
    }

    DmaBufSurface& operator=(DmaBufSurface&& other) noexcept {
        if (this != &other) {
            closeAll();
            drmFourcc = other.drmFourcc;
            codedWidth = other.codedWidth;
            codedHeight = other.codedHeight;
            planeCount = other.planeCount;
            surfaceId = other.surfaceId;
            poolEpoch = other.poolEpoch;
            planes = other.planes;
            lease = std::move(other.lease);
            other.planeCount = 0U;
            other.surfaceId = 0ULL;
            other.poolEpoch = 0ULL;
            for (auto& p : other.planes) { p.fd = -1; }
        }
        return *this;
    }

    void closeAll() noexcept {
        for (auto& p : planes) {
            if (p.fd >= 0) {
                ::close(p.fd);
                p.fd = -1;
            }
        }
        planeCount = 0U;
        surfaceId = 0ULL;
        poolEpoch = 0ULL;
        lease.reset();
    }
};

struct VideoFrame {
    std::uint32_t frameId = 0U;
    std::uint64_t generation = 0ULL;
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
    // Optional visible crop region inside the coded/buffer dimensions (e.g.
    // GStreamer GstVideoCropMeta or non-16-aligned HEVC/H.264 surfaces).
    // When visibleWidth/visibleHeight are 0, the full width x height is visible.
    std::uint32_t cropX = 0U;
    std::uint32_t cropY = 0U;
    std::uint32_t visibleWidth = 0U;
    std::uint32_t visibleHeight = 0U;
    VideoPixelFormat format = VideoPixelFormat::Nv12;
    VideoColorRange range = VideoColorRange::Limited;
    dish::screen::VideoColorSpace colorSpace = dish::screen::VideoColorSpace::Bt709Sdr;
    std::uint64_t captureTimeUs = 0ULL;
    std::uint64_t decodedAtUs = 0ULL;

    std::uint32_t effectiveVisibleWidth() const noexcept {
        return (visibleWidth > 0U && cropX + visibleWidth <= width) ? visibleWidth : width;
    }

    std::uint32_t effectiveVisibleHeight() const noexcept {
        return (visibleHeight > 0U && cropY + visibleHeight <= height) ? visibleHeight : height;
    }

    // Zero-copy Linux DMA-BUF path (set when VA-API/Vulkan exports DRM_PRIME).
    std::optional<DmaBufSurface> dmaBuf;

    // CPU upload fallback (NV12 or P010 tightly packed by row stride). Kept
    // allocated across recycled triple-buffer slots for zero steady-state allocs.
    std::vector<std::uint8_t> yPlane;
    std::uint32_t yStride = 0U;
    std::vector<std::uint8_t> uvPlane;
    std::uint32_t uvStride = 0U;

    bool isHdr10() const noexcept {
        return colorSpace == dish::screen::VideoColorSpace::Bt2020PqHdr10;
    }

    bool valid() const noexcept {
        if (width == 0U || height == 0U) { return false; }
        if (dmaBuf.has_value() && dmaBuf->planeCount >= 2U) { return true; }
        const std::uint32_t uvW = (width + 1U) / 2U;
        const std::uint32_t minYStride = format == VideoPixelFormat::P010 ? (width * 2U) : width;
        const std::uint32_t minUvStride =
            format == VideoPixelFormat::P010 ? (uvW * 4U) : (uvW * 2U);
        return !yPlane.empty() && !uvPlane.empty() && yStride >= minYStride &&
               uvStride >= minUvStride;
    }
};

struct PictureStats {
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
    std::uint32_t fps10x = 0U; // Tenths of a frame per second
    std::uint32_t delayMs = 0U;
    std::uint64_t framesDecoded = 0ULL;
};

// Lock-free wait-free 3-slot triple buffer (single producer: VideoDecode thread,
// single consumer: Qt QRhi render thread). Acquire/release atomic exchange only.
class VideoFrameExchange {
  public:
    VideoFrameExchange() noexcept = default;
    VideoFrameExchange(const VideoFrameExchange&) = delete;
    VideoFrameExchange& operator=(const VideoFrameExchange&) = delete;

    // Optional close-on-exec non-blocking eventfd signalled on every published
    // frame so the GUI thread wakes via QSocketNotifier with zero locks and
    // zero allocations on the VideoDecode thread.
    void setNotifyEventFd(int eventFd) noexcept {
        notifyFd_.store(eventFd, std::memory_order_release);
    }

    // Render-thread feedback flag: cleared if the active Qt graphics backend or
    // EGL driver cannot import DMA-BUF surfaces, causing ScreenVideoDecoder to
    // immediately switch to av_hwframe_transfer_data() + CPU plane upload.
    bool dmaBufAllowed() const noexcept { return allowDmaBuf_.load(std::memory_order_acquire); }
    void setDmaBufAllowed(bool allowed) noexcept {
        allowDmaBuf_.store(allowed, std::memory_order_release);
    }

    // Producer side (VideoDecode thread exclusively).
    VideoFrame& beginWrite() noexcept { return slots_[producerSlot_]; }

    void publishWrite(std::uint32_t fps10x, std::uint32_t delayMs) noexcept {
        VideoFrame& frame = slots_[producerSlot_];
        const std::uint64_t serial = frameSerial_.fetch_add(1ULL, std::memory_order_release) + 1ULL;
        frame.generation = serial;
        frameCount_.fetch_add(1ULL, std::memory_order_release);

        width_.store(frame.width, std::memory_order_relaxed);
        height_.store(frame.height, std::memory_order_relaxed);
        fps10x_.store(fps10x, std::memory_order_relaxed);
        delayMs_.store(delayMs, std::memory_order_relaxed);

        const std::uint32_t packed = (producerSlot_ & kSlotMask) | kFreshFlag;
        const std::uint32_t prev = shared_.exchange(packed, std::memory_order_acq_rel);
        producerSlot_ = prev & kSlotMask;

        const int fd = notifyFd_.load(std::memory_order_acquire);
        if (fd >= 0) { writeWakeEvent(fd); }
    }

    // Wait-free hardware cursor mailbox published from LaneReceiver's 0x07
    // CURSOR downlink and consumed by ScreenVideoItem on the GUI thread.
    dish::screen::CursorMailbox& cursorMailbox() noexcept { return cursorMailbox_; }
    const dish::screen::CursorMailbox& cursorMailbox() const noexcept { return cursorMailbox_; }

    // Consumer side (Qt render thread exclusively). Swaps in a newer frame if
    // available and returns a pointer that remains owned by the consumer until
    // the next acquireLatest(). Never races with publishClear() / clear().
    const VideoFrame* acquireLatest() noexcept {
        const std::uint32_t cur = shared_.load(std::memory_order_acquire);
        if ((cur & kFreshFlag) != 0U) {
            const std::uint32_t prev =
                shared_.exchange(consumerSlot_ & kSlotMask, std::memory_order_acq_rel);
            consumerSlot_ = prev & kSlotMask;
        }
        const VideoFrame& f = slots_[consumerSlot_];
        return f.valid() ? &f : nullptr;
    }

    // Wait-free clear safe while the Qt render thread is live (call only when
    // the producer thread is stopped). Publishes an invalid sentinel through
    // the producer protocol without ever touching consumerSlot_, so an active
    // render thread can never observe a torn frame or closed DMA-BUF fd.
    void publishClear() noexcept {
        auto resetSlot = [](VideoFrame& slot) noexcept {
            slot.frameId = 0U;
            slot.width = 0U;
            slot.height = 0U;
            slot.cropX = 0U;
            slot.cropY = 0U;
            slot.visibleWidth = 0U;
            slot.visibleHeight = 0U;
            slot.generation = 0ULL;
            slot.colorSpace = dish::screen::VideoColorSpace::Bt709Sdr;
            slot.dmaBuf.reset();
        };
        // Step 1: publish an empty sentinel into shared_ via producerSlot_.
        resetSlot(slots_[producerSlot_]);
        width_.store(0U, std::memory_order_relaxed);
        height_.store(0U, std::memory_order_relaxed);
        fps10x_.store(0U, std::memory_order_relaxed);
        delayMs_.store(0U, std::memory_order_relaxed);
        frameCount_.store(0ULL, std::memory_order_release);

        const std::uint32_t packed = (producerSlot_ & kSlotMask) | kFreshFlag;
        const std::uint32_t prev = shared_.exchange(packed, std::memory_order_acq_rel);
        producerSlot_ = prev & kSlotMask;
        // Step 2: immediately release any DMA-BUF held in the swapped-out
        // shared slot (now exclusively owned by the producer).
        resetSlot(slots_[producerSlot_]);

        const int fd = notifyFd_.load(std::memory_order_acquire);
        if (fd >= 0) { writeWakeEvent(fd); }
    }

    // Backwards-compatible alias: always uses the wait-free publishClear()
    // protocol so clearing a stopped stream never races a live render thread.
    void clear() noexcept { publishClear(); }

    PictureStats stats() const noexcept {
        return PictureStats{
            width_.load(std::memory_order_relaxed),      height_.load(std::memory_order_relaxed),
            fps10x_.load(std::memory_order_relaxed),     delayMs_.load(std::memory_order_relaxed),
            frameCount_.load(std::memory_order_acquire),
        };
    }

    std::uint64_t frameCount() const noexcept {
        return frameCount_.load(std::memory_order_acquire);
    }

  private:
    static bool writeWakeEvent(int fd) noexcept {
        const std::uint64_t one = 1ULL;
        return ::write(fd, &one, sizeof(one)) == static_cast<ssize_t>(sizeof(one));
    }

    static constexpr std::uint32_t kSlotMask = 0x03U;
    static constexpr std::uint32_t kFreshFlag = 0x04U;
    static constexpr std::uint32_t kInitialProducerSlot = 0U;
    static constexpr std::uint32_t kInitialConsumerSlot = 1U;
    static constexpr std::uint32_t kInitialSharedSlot = 2U;

    std::array<VideoFrame, 3> slots_{};
    std::uint32_t producerSlot_ = kInitialProducerSlot;
    std::uint32_t consumerSlot_ = kInitialConsumerSlot;
    std::atomic<std::uint32_t> shared_{kInitialSharedSlot};

    std::atomic<std::uint32_t> width_{0U};
    std::atomic<std::uint32_t> height_{0U};
    std::atomic<std::uint32_t> fps10x_{0U};
    std::atomic<std::uint32_t> delayMs_{0U};
    std::atomic<std::uint64_t> frameCount_{0ULL};
    std::atomic<std::uint64_t> frameSerial_{0ULL};

    std::atomic<int> notifyFd_{-1};
    std::atomic<bool> allowDmaBuf_{true};
    dish::screen::CursorMailbox cursorMailbox_;
};

} // namespace dish::source::screen
